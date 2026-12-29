#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "protocol.hpp"
#include "request.hpp"
#include "unlimitedocr/engine.hpp"
#include "unlimitedocr/frontend.hpp"
#include "unlimitedocr/image.hpp"
#include "unlimitedocr/model.hpp"
#include "unlimitedocr/tokenizer.hpp"

namespace uocrcli {

struct RunnerConfig {
    unlimitedocr::inference::Backend backend = unlimitedocr::inference::Backend::Auto;
    std::string resource_path;
    double timeout_seconds = 1800.0;
    std::string profile = "base"; // base|gundam
    std::uint32_t window_pages = 1;
    std::uint32_t max_page_tokens = 20000;
    std::uint64_t max_output_tokens = 0;
    std::uint64_t memory_budget_bytes = 0;
    std::uint32_t max_pages = 0;
};

// Runs one validated request end-to-end, emitting JSONL events.
// Returns the process exit code.
int run_request(const Request& request, const RunnerConfig& config,
                Emitter& emitter, std::ostream& diagnostic);

} // namespace uocrcli
