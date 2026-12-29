#include "runner.hpp"

#include <chrono>
#include <set>

#include "unlimitedocr/layout.hpp"
#include "unlimitedocr/layout.hpp"
#include "unlimitedocr/markdown.hpp"

namespace uocrcli {
namespace {

using unlimitedocr::ErrorCode;
using unlimitedocr::Result;
namespace fe = unlimitedocr::frontend;
namespace img = unlimitedocr::image;
namespace inf = unlimitedocr::inference;
namespace doc = unlimitedocr::document;
namespace mdl = unlimitedocr::model;

struct Stats {
    std::uint64_t prompt_tokens = 0;
    std::uint64_t completion_tokens = 0;
    std::uint64_t elapsed_ms = 0;
};

nlohmann::json stats_json(const Stats& s) {
    return {{"prompt_tokens", s.prompt_tokens},
            {"completion_tokens", s.completion_tokens},
            {"elapsed_ms", s.elapsed_ms}};
}

nlohmann::json blocks_json(const doc::Document& d) {
    nlohmann::json pages = nlohmann::json::array();
    for (const auto& page : d.pages) {
        nlohmann::json blocks = nlohmann::json::array();
        for (const auto& b : page.blocks) {
            nlohmann::json bj;
            bj["kind"] = b.kind;
            bj["label"] = b.label;
            if (b.heading_level) bj["heading_level"] = *b.heading_level;
            else bj["heading_level"] = nullptr;
            if (b.bbox) {
                bj["bbox"] = {b.bbox->x1, b.bbox->y1, b.bbox->x2, b.bbox->y2};
            } else {
                bj["bbox"] = nullptr;
            }
            bj["content"] = b.content;
            bj["merge_previous"] = b.merge_previous;
            blocks.push_back(std::move(bj));
        }
        nlohmann::json pj;
        pj["page_number"] = page.page_number;
        pj["blocks"] = std::move(blocks);
        pages.push_back(std::move(pj));
    }
    return pages;
}

// Best-effort split of a v2 document-window text into per-owned-page raw
// strings. Each page's markup begins with "<PAGE>"; trailing fragments are
// attached to the last owned page.
std::vector<std::string> split_window_pages(const std::string& text,
                                            std::uint32_t owned) {
    std::vector<std::string> out;
    out.reserve(owned);
    std::size_t pos = 0;
    for (std::uint32_t i = 0; i < owned; ++i) {
        const std::size_t marker = text.find("<PAGE>", pos);
        if (marker == std::string::npos) {
            // No more markers: remaining text belongs to this page if first,
            // otherwise empty.
            out.push_back(i == 0 ? text.substr(pos) : "");
            pos = text.size();
            continue;
        }
        // Find next marker for the end of this page's span.
        const std::size_t next = text.find("<PAGE>", marker + 6);
        const std::size_t end = (next == std::string::npos) ? text.size() : next;
        out.push_back(text.substr(marker, end - marker));
        pos = end;
    }
    // Any leftover text after the last marker span is appended to last page.
    if (!out.empty() && pos < text.size()) {
        // pos currently points at start of next <PAGE> which wasn't consumed
        // only when owned pages all found markers; leftover can't happen
        // because next==npos consumed to end. Guard anyway:
        out.back() += text.substr(pos);
    }
    return out;
}

struct PageOutcome {
    bool attempted = false;
    bool success = false;
    std::string raw_text;
    doc::Document parsed;   // may be empty on parse failure
    bool parse_failed = false;
    std::string parse_error;
    Stats stats;
};

class DocumentRunner {
public:
    DocumentRunner(const Request& request, const RunnerConfig& config,
                   Emitter& emitter, std::ostream& diag)
        : request_(request), config_(config), emitter_(emitter), diag_(diag) {}

    int run() {
        auto started = std::chrono::steady_clock::now();
        deadline_ = started + std::chrono::milliseconds(
            static_cast<long long>(config_.timeout_seconds * 1000.0));
        emitter_.event("request_started", {
            {"operation", request_.operation},
            {"documents", static_cast<std::uint64_t>(request_.documents.size())},
        });

        // Tokenizer.
        tokenizer_path_ = request_.tokenizer_path;
        if (std::filesystem::is_directory(tokenizer_path_)) {
            tokenizer_path_ /= "tokenizer.json";
        }
        auto tok = inf::Tokenizer::open(tokenizer_path_.string());
        if (!tok.ok()) {
            return fail_request(TOKENIZER_ERROR, "TOKENIZER_ERROR",
                                tok.error.message, "tokenizer", true);
        }
        tokenizer_ = std::move(tok.value.value());

        // Detect family, then validate fully.
        auto page_tok = tokenizer_->token_to_id("<PAGE>");
        family_ = (page_tok.ok() && page_tok.value.value() == fe::kV2PageTokenId)
                      ? mdl::ModelFamily::UnlimitedOCRV2
                      : mdl::ModelFamily::UnlimitedOCRV1;
        auto valid = inf::validate_tokenizer(*tokenizer_, tokenizer_path_.string(), family_);
        if (!valid.ok()) {
            return fail_request(TOKENIZER_ERROR, "TOKENIZER_ERROR",
                                valid.error.message, "tokenizer", true);
        }

        // Effective options: request fields override RunnerConfig when set.
        profile_ = request_.options.profile.empty() ? config_.profile
                                                     : request_.options.profile;
        max_page_tokens_ = request_.options.max_page_tokens
                               ? request_.options.max_page_tokens
                               : config_.max_page_tokens;
        window_pages_ = request_.options.window_pages
                            ? request_.options.window_pages
                            : config_.window_pages;
        max_output_tokens_ = request_.options.max_output_tokens
                                 ? request_.options.max_output_tokens
                                 : config_.max_output_tokens;
        memory_budget_bytes_ = request_.options.memory_budget_bytes
                                   ? request_.options.memory_budget_bytes
                                   : config_.memory_budget_bytes;
        if (!request_.options.backend.empty()) {
            auto b = inf::parse_backend(request_.options.backend);
            if (b.ok()) backend_ = b.value.value();
        }

        // Profile.
        std::string profile_name = profile_;
        auto preset_r = fe::resolve_preset(profile_name);
        if (!preset_r.ok()) {
            return fail_request(INVALID_REQUEST, "CLI_ERROR", preset_r.error.message,
                                "profile", false);
        }
        preset_ = preset_r.value.value();

        // Engine capacities (mirroring upstream _ensure_engine sizing).
        std::uint32_t max_doc_pages = 1;
        for (const auto& d : request_.documents) {
            max_doc_pages = std::max<std::uint32_t>(
                max_doc_pages, static_cast<std::uint32_t>(d.pages.size()));
        }
        inf::EngineOptions eopts;
        eopts.model_path = request_.model_path;
        eopts.backend = backend_;
        eopts.resource_path = config_.resource_path;
        eopts.memory_budget_bytes = memory_budget_bytes_;
        if (family_ == mdl::ModelFamily::UnlimitedOCRV1) {
            eopts.max_prompt_tokens = fe::kMaxLength;
            eopts.max_gen_tokens = fe::kMaxLength;
            eopts.warmup = true;
        } else {
            const std::uint64_t prompt_cap =
                std::min<std::uint64_t>(fe::kV2MaxLength,
                    std::max<std::uint64_t>(8192,
                        5 + (max_doc_pages + 1) * 274));
            const std::uint64_t gen_cap =
                std::min<std::uint64_t>(fe::kV2MaxLength,
                    std::max<std::uint64_t>(8192,
                        static_cast<std::uint64_t>(max_doc_pages) *
                            max_page_tokens_ + 256));
            eopts.max_prompt_tokens = static_cast<std::uint32_t>(prompt_cap);
            eopts.max_gen_tokens = static_cast<std::uint32_t>(gen_cap);
        }
        auto engine = inf::Engine::open(eopts);
        if (!engine.ok()) {
            return fail_request(MODEL_ERROR, "MODEL_ERROR", engine.error.message,
                                request_.model_path, true);
        }
        engine_ = std::move(engine.value.value());

        emitter_.event("model_loaded", {
            {"model", {{"id", request_.model_id},
                       {"path", request_.model_path},
                       {"tokenizer", request_.tokenizer_path}}},
            {"family", mdl::family_name(family_)},
            {"backend", engine_->backend_name()},
        });

        // stream_pages requires v2 + metal.
        if (request_.operation == "stream_pages" &&
            (family_ != mdl::ModelFamily::UnlimitedOCRV2 ||
             engine_->backend_name() != "metal")) {
            emitter_.event("error", {
                {"error", {{"code", "UNSUPPORTED"},
                           {"message", "stream_pages requires model v2 and the metal backend"},
                           {"retryable", false}}},
            });
            emitter_.event("request_completed", {
                {"status", "failed"}, {"documents_completed", 0},
                {"documents_failed", static_cast<std::uint64_t>(request_.documents.size())},
                {"elapsed_ms", elapsed_ms(started)},
            });
            return UNSUPPORTED;
        }

        int docs_ok = 0, docs_failed = 0;
        bool any_partial = false;
        for (const auto& d : request_.documents) {
            if (timed_out()) {
                emitter_.event("error", {{"error", {{"code", "TIMEOUT"},
                    {"message", "operation timed out"}, {"retryable", false}}}});
                break;
            }
            const int rc = process_document(d);
            if (rc == 0) ++docs_ok;
            else { ++docs_failed; any_partial = true; }
        }
        const std::string status =
            docs_failed == 0 ? "success"
            : (docs_ok > 0 ? "partial" : "failed");
        emitter_.event("request_completed", {
            {"status", status},
            {"documents_completed", static_cast<std::uint64_t>(docs_ok)},
            {"documents_failed", static_cast<std::uint64_t>(docs_failed)},
            {"elapsed_ms", elapsed_ms(started)},
        });
        if (docs_failed == 0) return OK;
        if (docs_ok > 0) return any_partial ? OK : INFERENCE_ERROR;
        return INFERENCE_ERROR;
    }

private:
    const Request& request_;
    const RunnerConfig& config_;
    Emitter& emitter_;
    std::ostream& diag_;
    std::unique_ptr<inf::Tokenizer> tokenizer_;
    std::unique_ptr<inf::Engine> engine_;
    const fe::Preset* preset_ = nullptr;
    mdl::ModelFamily family_ = mdl::ModelFamily::UnlimitedOCRV1;
    std::filesystem::path tokenizer_path_;
    std::chrono::steady_clock::time_point deadline_{};
    std::string profile_;
    std::uint32_t max_page_tokens_ = 20000;
    std::uint32_t window_pages_ = 1;
    std::uint64_t max_output_tokens_ = 0;
    std::uint64_t memory_budget_bytes_ = 0;
    inf::Backend backend_ = inf::Backend::Auto;

    bool timed_out() const {
        return std::chrono::steady_clock::now() > deadline_;
    }
    static std::uint64_t elapsed_ms(std::chrono::steady_clock::time_point t0) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<
            std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    }

    int fail_request(int code, const char* event_code, const std::string& message,
                     const std::string& path, bool model_error) {
        nlohmann::json details;
        if (!path.empty()) details["path"] = path;
        emitter_.event("error", {{"error", {{"code", event_code},
                                           {"message", message},
                                           {"details", details},
                                           {"retryable", false}}}});
        emitter_.event("request_completed", {
            {"status", "failed"}, {"documents_completed", 0},
            {"documents_failed", static_cast<std::uint64_t>(request_.documents.size())},
            {"elapsed_ms", 0},
        });
        (void)model_error;
        return code;
    }

    // Loads one page image; returns error string or empty.
    Result<img::Image> load_page(const std::string& path) {
        if (!img::supported_extension(path)) {
            return unlimitedocr::make_error<img::Image>(
                ErrorCode::ImageDecodeFailed,
                "unsupported image format (expected .png, .jpg, .jpeg or .webp): " + path);
        }
        return img::load_image(path);
    }

    // Single-page generation shared by v1 docs, v2 single-page docs.
    PageOutcome run_single_page(const img::Image& image, const std::string& doc_id,
                                std::uint32_t page_number) {
        PageOutcome out;
        out.attempted = true;
        auto prep = fe::prepare_image(image, family_, *preset_,
                                      *tokenizer_, "",
                                      max_page_tokens_,
                                      family_ == mdl::ModelFamily::UnlimitedOCRV1
                                          ? fe::kMaxLength : fe::kV2MaxLength);
        if (!prep.ok()) {
            out.success = false;
            out.parse_error = prep.error.message;
            return out;
        }
        auto gen = engine_->generate(prep.value.value().request);
        if (!gen.ok()) {
            out.parse_error = gen.error.message;
            return out;
        }
        auto text = inf::decode_generated_ids(gen.value.value().token_ids, *tokenizer_);
        if (!text.ok()) {
            out.parse_error = text.error.message;
            return out;
        }
        out.raw_text = text.value.value();
        out.stats.prompt_tokens = gen.value.value().prompt_tokens;
        out.stats.completion_tokens = gen.value.value().completion_tokens;
        out.stats.elapsed_ms = gen.value.value().elapsed_ms;
        auto parsed = doc::parse_ocr(out.raw_text, doc_id,
                                     mdl::family_name(family_));
        if (parsed.ok()) {
            out.parsed = std::move(parsed.value.value());
        } else {
            out.parse_failed = true;
            out.parse_error = parsed.error.message;
        }
        out.success = true;
        return out;
    }

    int process_document(const DocumentInput& d) {
        emitter_.event("document_started", {
            {"document_id", d.document_id},
            {"pages", static_cast<std::uint64_t>(d.pages.size())},
        });
        std::vector<PageInput> pages = d.pages;
        if (config_.max_pages > 0 && pages.size() > config_.max_pages) {
            pages.resize(config_.max_pages);
        }

        std::vector<PageOutcome> outcomes(pages.size());
        Stats doc_stats;
        std::string doc_raw;
        bool stream_mode = family_ == mdl::ModelFamily::UnlimitedOCRV2 &&
                           pages.size() > 1;
        bool doc_ok = true;

        if (!stream_mode) {
            for (std::size_t i = 0; i < pages.size(); ++i) {
                if (timed_out()) { doc_ok = false; break; }
                emitter_.event("page_started", {
                    {"document_id", d.document_id},
                    {"page_number", pages[i].page_number},
                });
                auto image = load_page(pages[i].image);
                if (!image.ok()) {
                    emit_page_error(d.document_id, pages[i].page_number, "IMAGE_ERROR",
                                    image.error.message, pages[i].image);
                    outcomes[i].attempted = true;
                    continue;
                }
                outcomes[i] = run_single_page(image.value.value(), d.document_id,
                                              pages[i].page_number);
                if (!outcomes[i].success) {
                    emit_page_error(d.document_id, pages[i].page_number, "INFERENCE_ERROR",
                                    outcomes[i].parse_error, pages[i].image);
                    doc_ok = false;
                    continue;
                }
                emit_page_completed(d, pages[i], outcomes[i]);
                accumulate(doc_stats, outcomes[i].stats);
                if (!doc_raw.empty()) doc_raw += "\n\n";
                doc_raw += outcomes[i].raw_text;
            }
        } else {
            doc_ok = run_v2_document(d, pages, outcomes, doc_stats, doc_raw);
        }

        // document_completed
        std::size_t completed = 0, failed = 0;
        for (auto& o : outcomes) {
            if (o.attempted && o.success) ++completed; else ++failed;
        }
        const std::string doc_status =
            failed == 0 ? "success" : (completed > 0 ? "partial" : "failed");
        std::string markdown;
        markdown = family_ == mdl::ModelFamily::UnlimitedOCRV2
                       ? unlimitedocr::markdown::convert_v2(doc_raw)
                       : unlimitedocr::markdown::convert_v1(doc_raw);
        emitter_.event("document_completed", {
            {"document_id", d.document_id},
            {"status", doc_status},
            {"raw_text", doc_raw},
            {"markdown", markdown},
            {"pages_completed", completed},
            {"pages_failed", failed},
            {"statistics", stats_json(doc_stats)},
        });
        return doc_ok ? 0 : 1;
    }

    void accumulate(Stats& a, const Stats& b) {
        a.prompt_tokens += b.prompt_tokens;
        a.completion_tokens += b.completion_tokens;
        a.elapsed_ms += b.elapsed_ms;
    }

    void emit_page_error(const std::string& doc_id, std::uint32_t page,
                         const char* code, const std::string& message,
                         const std::string& path) {
        nlohmann::json details;
        if (!path.empty()) details["path"] = path;
        emitter_.event("error", {
            {"document_id", doc_id},
            {"page_number", page},
            {"error", {{"code", code}, {"message", message},
                       {"details", details}, {"retryable", false}}},
        });
    }

    void emit_page_completed(const DocumentInput& d, const PageInput& p,
                             const PageOutcome& o) {
        nlohmann::json fields;
        fields["document_id"] = d.document_id;
        fields["page_number"] = p.page_number;
        fields["status"] = "success";
        fields["raw_text"] = o.raw_text;
        nlohmann::json page_blocks = nlohmann::json::array();
        if (!o.parsed.pages.empty()) {
            for (const auto& b : o.parsed.pages.front().blocks) {
                nlohmann::json bj;
                bj["kind"] = b.kind;
                bj["label"] = b.label;
                bj["heading_level"] = b.heading_level ? nlohmann::json(*b.heading_level)
                                                      : nlohmann::json(nullptr);
                bj["bbox"] = b.bbox ? nlohmann::json({b.bbox->x1, b.bbox->y1,
                                                       b.bbox->x2, b.bbox->y2})
                                     : nlohmann::json(nullptr);
                bj["content"] = b.content;
                bj["merge_previous"] = b.merge_previous;
                page_blocks.push_back(std::move(bj));
            }
        }
        fields["blocks"] = std::move(page_blocks);
        if (o.parse_failed) {
            fields["parse_error"] = o.parse_error;
        }
        fields["statistics"] = stats_json(o.stats);
        emitter_.event("page_completed", fields);
    }

    // V2 multi-page document session (bounded windows + lookahead).
    //
    // Window k owns document pages [fp, fp+owned) and reads one lookahead page
    // at fp+owned. The prepared request's views are the global 1024px views of
    // pages [fp, fp+owned+lookahead); on non-first windows the engine reuses
    // view[0]'s encoding internally. The returned text covers exactly the
    // `owned` pages, each introduced by a <PAGE> marker.
    bool run_v2_document(const DocumentInput& d,
                         const std::vector<PageInput>& pages,
                         std::vector<PageOutcome>& outcomes,
                         Stats& doc_stats, std::string& doc_raw) {
        const std::uint32_t n = static_cast<std::uint32_t>(pages.size());
        const std::uint32_t w = std::max<std::uint32_t>(1, window_pages_);

        // Upstream stream_pages admission check.
        const std::uint64_t prompt_capacity = 5 + (w + 1) * 274;
        std::uint64_t output_capacity = static_cast<std::uint64_t>(w) *
                                            max_page_tokens_ + 256;
        if (max_output_tokens_) {
            output_capacity = std::min(output_capacity, max_output_tokens_);
        }
        if (prompt_capacity + output_capacity + 290 > fe::kV2MaxLength) {
            emit_page_error(d.document_id, 1, "INVALID_REQUEST",
                            "window/page limits exceed the v2 context capacity", "");
            return false;
        }

        auto begin = engine_->document_begin(max_page_tokens_);
        if (!begin.ok()) {
            emit_page_error(d.document_id, 1, "INFERENCE_ERROR", begin.error.message, "");
            return false;
        }
        struct SessionGuard {
            inf::Engine* e;
            ~SessionGuard() { e->document_end(); }
        } guard{engine_.get()};

        std::uint64_t first_page = 0;
        std::uint64_t total_tokens = 0;
        bool ok = true;

        while (first_page < n) {
            if (timed_out()) { ok = false; break; }
            const std::uint64_t remaining = n - first_page;
            const std::uint32_t owned = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(w, remaining));
            const bool lookahead = remaining > owned;
            const std::uint32_t n_views = owned + (lookahead ? 1u : 0u);

            // Load window view images (owned pages + optional lookahead).
            std::vector<img::Image> window_images;
            window_images.reserve(n_views);
            bool load_failed = false;
            std::string load_error, load_path;
            for (std::uint32_t i = 0; i < n_views; ++i) {
                const std::uint32_t idx =
                    static_cast<std::uint32_t>(first_page) + i;
                auto image = load_page(pages[idx].image);
                if (!image.ok()) {
                    load_failed = true;
                    load_error = image.error.message;
                    load_path = pages[idx].image;
                    break;
                }
                window_images.push_back(std::move(image.value.value()));
            }
            if (load_failed) {
                emit_page_error(d.document_id,
                                pages[static_cast<std::size_t>(first_page)].page_number,
                                "IMAGE_ERROR", load_error, load_path);
                ok = false;
                break;
            }

            // Owned pages get page_started before inference.
            for (std::uint32_t i = 0; i < owned; ++i) {
                const auto& p = pages[static_cast<std::size_t>(first_page) + i];
                emitter_.event("page_started", {
                    {"document_id", d.document_id},
                    {"page_number", p.page_number},
                });
            }

            std::uint64_t limit = static_cast<std::uint64_t>(owned) *
                                      max_page_tokens_ + 256;
            if (max_output_tokens_) {
                const std::uint64_t remaining_budget =
                    max_output_tokens_ - std::min(total_tokens, max_output_tokens_);
                limit = std::min(limit, remaining_budget);
            }
            if (limit == 0) {
                emit_page_error(d.document_id,
                                pages[static_cast<std::size_t>(first_page)].page_number,
                                "INFERENCE_ERROR",
                                "document output budget exhausted with pages remaining", "");
                ok = false;
                break;
            }

            auto prep = fe::prepare_pages(window_images,
                                          mdl::ModelFamily::UnlimitedOCRV2,
                                          *tokenizer_, "",
                                          static_cast<std::uint32_t>(limit),
                                          fe::kV2MaxLength);
            if (!prep.ok()) {
                emit_page_error(d.document_id,
                                pages[static_cast<std::size_t>(first_page)].page_number,
                                "INFERENCE_ERROR", prep.error.message, "");
                ok = false;
                break;
            }
            auto gen = engine_->document_window(
                prep.value.value().request, first_page, owned, lookahead ? 1u : 0u);
            if (!gen.ok()) {
                emit_page_error(d.document_id,
                                pages[static_cast<std::size_t>(first_page)].page_number,
                                "INFERENCE_ERROR", gen.error.message, "");
                ok = false;
                break;
            }
            auto text = inf::decode_generated_ids(gen.value.value().token_ids,
                                                  *tokenizer_);
            if (!text.ok()) {
                emit_page_error(d.document_id,
                                pages[static_cast<std::size_t>(first_page)].page_number,
                                "INFERENCE_ERROR", text.error.message, "");
                ok = false;
                break;
            }
            const std::string window_text = text.value.value();
            total_tokens += gen.value.value().completion_tokens;

            // Attribute window text to owned pages.
            std::vector<std::string> page_texts =
                split_window_pages(window_text, owned);
            for (std::uint32_t i = 0; i < owned; ++i) {
                const auto& p = pages[static_cast<std::size_t>(first_page) + i];
                PageOutcome po;
                po.attempted = true;
                po.success = true;
                po.raw_text = i < page_texts.size() ? page_texts[i] : "";
                po.stats.prompt_tokens = i == 0 ? gen.value.value().prompt_tokens : 0;
                po.stats.completion_tokens =
                    i == static_cast<std::uint32_t>(page_texts.size()) - 1
                        ? gen.value.value().completion_tokens : 0;
                po.stats.elapsed_ms = i == 0 ? gen.value.value().elapsed_ms : 0;
                // Parse this page's markup (v2 single-page form).
                auto parsed = doc::parse_ocr(po.raw_text, d.document_id,
                                             mdl::family_name(family_));
                if (parsed.ok()) {
                    po.parsed = std::move(parsed.value.value());
                } else {
                    po.parse_failed = true;
                    po.parse_error = parsed.error.message;
                }
                outcomes[static_cast<std::size_t>(first_page) + i] = std::move(po);
                emit_page_completed(d, p, outcomes[static_cast<std::size_t>(first_page) + i]);
            }
            accumulate(doc_stats, gen.value.value().prompt_tokens,
                       gen.value.value().completion_tokens,
                       gen.value.value().elapsed_ms);
            if (!doc_raw.empty()) doc_raw += "\n\n";
            doc_raw += window_text;
            first_page += owned;
            if (!lookahead) break;
        }
        return ok;
    }

    void accumulate(Stats& a, std::uint64_t prompt, std::uint64_t completion,
                    std::uint64_t elapsed) {
        a.prompt_tokens += prompt;
        a.completion_tokens += completion;
        a.elapsed_ms += elapsed;
    }
};

} // namespace

int run_request(const Request& request, const RunnerConfig& config,
                Emitter& emitter, std::ostream& diagnostic) {
    DocumentRunner runner(request, config, emitter, diagnostic);
    return runner.run();
}

} // namespace uocrcli
