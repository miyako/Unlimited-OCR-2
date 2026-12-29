#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "result.hpp"
#include "model.hpp"
#include "image.hpp"
#include "tokenizer.hpp"

// Thin RAII adapter over the upstream `unlimitedocr` C ABI
// (engine/upstream/include/unlimitedocr.h).

namespace unlimitedocr::inference {

enum class Backend { Auto, CPU, Metal, CUDA };

const char* backend_name(Backend backend) noexcept;
Result<Backend> parse_backend(const std::string& name);

struct EngineOptions {
    std::string model_path;      // .uocr weights
    Backend backend = Backend::Auto;
    std::string resource_path;   // Metal metallib/kernel directory ("" = default)
    std::uint32_t max_batch = 1;
    std::uint32_t max_prompt_tokens = 0; // 0 = engine default
    std::uint32_t max_gen_tokens = 0;    // 0 = engine default
    std::uint64_t memory_budget_bytes = 0;
    bool warmup = false;
    bool profile = false;
};

struct PreparedView {
    // pixels are IEEE-754 binary16, contiguous [3,H,W]
    const std::uint16_t* pixels = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool local = false;
};

struct PreparedRequest {
    std::vector<TokenId> input_ids;
    std::vector<std::uint8_t> image_mask;
    std::vector<PreparedView> views;
    std::uint32_t crop_grid_w = 1;
    std::uint32_t crop_grid_h = 1;
    std::uint32_t max_new_tokens = 0;
};

struct GenerationResult {
    std::vector<TokenId> token_ids;
    std::uint64_t prompt_tokens = 0;
    std::uint64_t completion_tokens = 0;
    bool reached_eos = false;
    std::uint64_t elapsed_ms = 0;
};

class Engine {
public:
    Engine() = default;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) noexcept;
    Engine& operator=(Engine&&) noexcept;

    static Result<std::unique_ptr<Engine>> open(const EngineOptions& options);

    Result<GenerationResult> generate(const PreparedRequest& request);

    // V2 base-mode document session (bounded-window streaming).
    Result<bool> document_begin(std::uint32_t max_page_tokens);
    Result<GenerationResult> document_window(const PreparedRequest& request,
                                             std::uint64_t first_page,
                                             std::uint32_t owned_pages,
                                             std::uint32_t lookahead);
    void document_end();
    bool document_active() const { return document_active_; }

    void close();
    bool is_open() const noexcept;
    std::string backend_name() const;
    std::string last_error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool document_active_ = false;
};

} // namespace unlimitedocr::inference
