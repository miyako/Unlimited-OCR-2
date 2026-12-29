#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

#include "unlimitedocr/error.hpp"

namespace uocrcli {

// JSONL event emitter. One JSON object per line, sequence from 1.
class Emitter {
public:
    Emitter(std::string request_id, std::ostream& out);

    void event(const char* name, nlohmann::json fields = {});
    std::uint64_t next_sequence() { return sequence_++; }

private:
    std::string request_id_;
    std::ostream& out_;
    std::uint64_t sequence_ = 1;
    std::string timestamp();
};

// Exit codes per DESIGN.md 5.7.
enum ExitCode : int {
    OK = 0,
    CLI_ERROR = 1,
    INVALID_REQUEST = 2,
    MODEL_ERROR = 3,
    TOKENIZER_ERROR = 4,
    IMAGE_ERROR = 5,
    INFERENCE_ERROR = 6,
    RESOURCE_ERROR = 7,
    TIMEOUT = 8,
    OUTPUT_ERROR = 9,
    UNSUPPORTED = 10,
    INTERNAL_ERROR = 11
};

std::string exit_code_name(int code);
std::string cli_version();
std::string protocol_version();

// Map engine ErrorCode to CLI exit code.
int exit_code_for(const unlimitedocr::ErrorCode code);

} // namespace uocrcli
