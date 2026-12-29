// RAII adapter over the upstream `unlimitedocr` shared C ABI.
#include "unlimitedocr/engine.hpp"

#include <chrono>
#include <cstring>

#include "unlimitedocr.h"

namespace unlimitedocr::inference {

const char* backend_name(Backend backend) noexcept {
    switch (backend) {
    case Backend::Auto: return "auto";
    case Backend::CPU: return "cpu";
    case Backend::Metal: return "metal";
    case Backend::CUDA: return "cuda";
    }
    return "auto";
}

Result<Backend> parse_backend(const std::string& name) {
    if (name == "auto") return Result<Backend>::success(Backend::Auto);
    if (name == "cpu" || name == "cpu-ref") return Result<Backend>::success(Backend::CPU);
    if (name == "metal") return Result<Backend>::success(Backend::Metal);
    if (name == "cuda") return Result<Backend>::success(Backend::CUDA);
    return make_error<Backend>(ErrorCode::UnsupportedBackend,
                               "unknown backend: " + name);
}

struct Engine::Impl {
    uocr_engine* handle = nullptr;
    Backend backend = Backend::Auto;
    ~Impl() {
        if (handle) uocr_engine_close(handle);
    }
};

Engine::~Engine() = default;
Engine::Engine(Engine&&) noexcept = default;
Engine& Engine::operator=(Engine&&) noexcept = default;

Result<std::unique_ptr<Engine>> Engine::open(const EngineOptions& options) {
    if (options.model_path.empty()) {
        return make_error<std::unique_ptr<Engine>>(ErrorCode::ModelLoadFailed,
                                                   "model path is empty");
    }
    Backend backend = options.backend;
    if (backend == Backend::CUDA) {
        return make_error<std::unique_ptr<Engine>>(ErrorCode::UnsupportedBackend,
                                                   "CUDA backend is not implemented");
    }
    const char* backend_c = nullptr;
    switch (backend) {
    case Backend::Auto: backend_c = "auto"; break;
    case Backend::CPU: backend_c = "cpu-ref"; break;
    case Backend::Metal: backend_c = "metal"; break;
    case Backend::CUDA: break;
    }

    uocr_engine_opts opts{};
    opts.model_path = options.model_path.c_str();
    opts.backend = backend_c;
    opts.resource_path = options.resource_path.empty() ? nullptr : options.resource_path.c_str();
    opts.max_batch = options.max_batch;
    opts.max_prompt_tokens = options.max_prompt_tokens;
    opts.max_gen_tokens = options.max_gen_tokens;
    opts.memory_budget_bytes = options.memory_budget_bytes;
    opts.profile = options.profile ? 1u : 0u;

    auto impl = std::make_unique<Impl>();
    impl->backend = backend;
    impl->handle = uocr_engine_open(&opts);
    if (!impl->handle) {
        return make_error<std::unique_ptr<Engine>>(ErrorCode::ModelLoadFailed,
                                                   "failed to open inference engine",
                                                   options.model_path);
    }
    auto engine = std::unique_ptr<Engine>(new Engine());
    engine->impl_ = std::move(impl);
    return Result<std::unique_ptr<Engine>>::success(std::move(engine));
}

namespace {

uocr_prepared_request to_c_request(const PreparedRequest& request,
                                   std::vector<uocr_image_view>& view_storage) {
    view_storage.resize(request.views.size());
    for (std::size_t i = 0; i < request.views.size(); ++i) {
        const auto& v = request.views[i];
        view_storage[i] = {v.pixels, v.width, v.height,
                           UOCR_PIXEL_F16_NCHW,
                           v.local ? UOCR_VIEW_LOCAL : UOCR_VIEW_GLOBAL};
    }
    uocr_prepared_request out{};
    out.input_ids = request.input_ids.data();
    out.image_mask = request.image_mask.data();
    out.n_tokens = static_cast<std::uint32_t>(request.input_ids.size());
    out.views = view_storage.empty() ? nullptr : view_storage.data();
    out.n_views = static_cast<std::uint32_t>(view_storage.size());
    out.crop_grid_w = request.crop_grid_w;
    out.crop_grid_h = request.crop_grid_h;
    out.max_new_tokens = request.max_new_tokens;
    return out;
}

Result<GenerationResult> copy_result(uocr_result* result,
                                     std::uint64_t prompt_tokens,
                                     std::uint64_t elapsed_ms) {
    GenerationResult out;
    out.prompt_tokens = prompt_tokens;
    out.elapsed_ms = elapsed_ms;
    const std::uint32_t count = uocr_result_count(result);
    if (count == 0) {
        uocr_result_free(result);
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            "engine returned no result");
    }
    std::uint32_t n = 0;
    const int32_t* tokens = uocr_result_tokens(result, 0, &n);
    if (tokens && n > 0) {
        out.token_ids.assign(tokens, tokens + n);
    }
    out.completion_tokens = n;
    out.reached_eos = !out.token_ids.empty() && out.token_ids.back() == 1;
    uocr_result_free(result);
    return Result<GenerationResult>::success(std::move(out));
}

} // namespace

Result<GenerationResult> Engine::generate(const PreparedRequest& request) {
    if (!impl_ || !impl_->handle) {
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            "engine is not open");
    }
    if (document_active_) {
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            "a document session is active");
    }
    std::vector<uocr_image_view> views;
    uocr_prepared_request c_req = to_c_request(request, views);
    const auto start = std::chrono::steady_clock::now();
    uocr_result* result = nullptr;
    const int status = uocr_generate_prepared(impl_->handle, &c_req, 1, &result);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    if (status != UOCR_OK || !result) {
        const char* err = impl_->handle ? uocr_last_error(impl_->handle) : nullptr;
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            err ? err : "inference failed",
                                            "uocr_generate_prepared", false);
    }
    return copy_result(result, request.input_ids.size(),
                       static_cast<std::uint64_t>(elapsed));
}

Result<bool> Engine::document_begin(std::uint32_t max_page_tokens) {
    if (!impl_ || !impl_->handle) {
        return make_error<bool>(ErrorCode::InferenceFailed, "engine is not open");
    }
    if (document_active_) {
        return make_error<bool>(ErrorCode::InferenceFailed, "a document session is already active");
    }
    const int status = uocr_document_begin(impl_->handle, max_page_tokens);
    if (status != UOCR_OK) {
        const char* err = uocr_last_error(impl_.get() ? impl_->handle : nullptr);
        return make_error<bool>(ErrorCode::InferenceFailed,
                                err ? err : "uocr_document_begin failed");
    }
    document_active_ = true;
    return Result<bool>::success(true);
}

Result<GenerationResult> Engine::document_window(const PreparedRequest& request,
                                                 std::uint64_t first_page,
                                                 std::uint32_t owned_pages,
                                                 std::uint32_t lookahead) {
    if (!impl_ || !impl_->handle || !document_active_) {
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            "no active document session");
    }
    std::vector<uocr_image_view> views;
    uocr_prepared_request c_req = to_c_request(request, views);
    const auto start = std::chrono::steady_clock::now();
    uocr_result* result = nullptr;
    const int status = uocr_document_generate_window(
        impl_->handle, &c_req, first_page, owned_pages, lookahead, &result);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    if (status != UOCR_OK || !result) {
        const char* err = uocr_last_error(impl_->handle);
        document_active_ = false;
        return make_error<GenerationResult>(ErrorCode::InferenceFailed,
                                            err ? err : "document window failed");
    }
    return copy_result(result, request.input_ids.size(),
                       static_cast<std::uint64_t>(elapsed));
}

void Engine::document_end() {
    if (impl_ && impl_->handle && document_active_) {
        uocr_document_end(impl_->handle);
    }
    document_active_ = false;
}

void Engine::close() {
    document_end();
    impl_.reset();
}

bool Engine::is_open() const noexcept {
    return impl_ && impl_->handle;
}

std::string Engine::backend_name() const {
    if (!impl_ || !impl_->handle) return {};
    const char* name = uocr_engine_backend(impl_->handle);
    return name ? std::string(name) : std::string{};
}

std::string Engine::last_error() const {
    if (!impl_ || !impl_->handle) return {};
    const char* err = uocr_last_error(impl_->handle);
    return err ? std::string(err) : std::string{};
}

} // namespace unlimitedocr::inference
