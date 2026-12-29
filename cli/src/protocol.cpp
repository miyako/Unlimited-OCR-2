#include "protocol.hpp"

#include <chrono>
#include <ctime>
#include <ostream>

#include "unlimitedocr/error.hpp"

namespace uocrcli {

std::string Emitter::timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<int>(ms.count()));
    return buf;
}

Emitter::Emitter(std::string request_id, std::ostream& out)
    : request_id_(std::move(request_id)), out_(out) {}

void Emitter::event(const char* name, nlohmann::json fields) {
    nlohmann::json e;
    e["protocol"] = 1;
    e["request_id"] = request_id_;
    e["event"] = name;
    e["sequence"] = sequence_++;
    e["timestamp"] = timestamp();
    if (fields.is_object()) {
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            e[it.key()] = it.value();
        }
    }
    out_ << e.dump() << '\n';
    out_.flush();
}

std::string exit_code_name(int code) {
    switch (code) {
    case OK: return "OK";
    case CLI_ERROR: return "CLI_ERROR";
    case INVALID_REQUEST: return "INVALID_REQUEST";
    case MODEL_ERROR: return "MODEL_ERROR";
    case TOKENIZER_ERROR: return "TOKENIZER_ERROR";
    case IMAGE_ERROR: return "IMAGE_ERROR";
    case INFERENCE_ERROR: return "INFERENCE_ERROR";
    case RESOURCE_ERROR: return "RESOURCE_ERROR";
    case TIMEOUT: return "TIMEOUT";
    case OUTPUT_ERROR: return "OUTPUT_ERROR";
    case UNSUPPORTED: return "UNSUPPORTED";
    case INTERNAL_ERROR: return "INTERNAL_ERROR";
    default: return "INTERNAL_ERROR";
    }
}

std::string protocol_version() { return "1"; }

int exit_code_for(const unlimitedocr::ErrorCode code) {
    using unlimitedocr::ErrorCode;
    switch (code) {
    case ErrorCode::Ok: return OK;
    case ErrorCode::InvalidArgument: return CLI_ERROR;
    case ErrorCode::InvalidRequest: return INVALID_REQUEST;
    case ErrorCode::ModelLoadFailed: return MODEL_ERROR;
    case ErrorCode::TokenizerFailed: return TOKENIZER_ERROR;
    case ErrorCode::ImageDecodeFailed:
    case ErrorCode::PreprocessingFailed: return IMAGE_ERROR;
    case ErrorCode::InferenceFailed: return INFERENCE_ERROR;
    case ErrorCode::OutOfMemory: return RESOURCE_ERROR;
    case ErrorCode::Timeout: return TIMEOUT;
    case ErrorCode::Cancelled: return TIMEOUT;
    case ErrorCode::UnsupportedBackend:
    case ErrorCode::UnsupportedModel: return UNSUPPORTED;
    case ErrorCode::IoError: return OUTPUT_ERROR;
    case ErrorCode::InvalidOutput:
    case ErrorCode::InternalError: return INTERNAL_ERROR;
    }
    return INTERNAL_ERROR;
}

} // namespace uocrcli
