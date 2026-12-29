#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace uocrcli {

struct PageInput {
    std::uint32_t page_number = 0;
    std::string image;
};

struct DocumentInput {
    std::string document_id;
    std::vector<PageInput> pages;
};

struct RequestOptions {
    // 0/empty means "use the CLI default" (RunnerConfig).
    std::string profile;
    std::uint32_t max_page_tokens = 0;
    std::uint64_t max_output_tokens = 0;
    std::uint32_t window_pages = 0;
    std::uint64_t memory_budget_bytes = 0;
    double temperature = 0.0;
    std::string backend;      // "" = CLI default
    std::uint32_t threads = 0;
};

struct Request {
    std::string request_id;
    std::string operation;    // parse|batch|parse_pages|stream_pages|inspect
    std::string model_id;
    std::string model_path;
    std::string tokenizer_path;
    RequestOptions options;
    std::vector<DocumentInput> documents;
};

// Validates and decodes a request JSON object. Returns error JSON string on
// failure (empty on success).
struct RequestResult {
    bool ok = false;
    Request request;
    std::string error; // human readable
};

RequestResult parse_request(const nlohmann::json& j);

bool valid_uuid(const std::string& s);

} // namespace uocrcli
