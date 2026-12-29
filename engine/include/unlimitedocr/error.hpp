#pragma once

#include <cstdint>
#include <string>

namespace unlimitedocr {

enum class ErrorCode : std::uint32_t {
    Ok = 0,
    InvalidArgument,
    InvalidRequest,
    ModelLoadFailed,
    TokenizerFailed,
    ImageDecodeFailed,
    PreprocessingFailed,
    InferenceFailed,
    OutOfMemory,
    Timeout,
    Cancelled,
    UnsupportedBackend,
    UnsupportedModel,
    InvalidOutput,
    IoError,
    InternalError
};

struct Error {
    ErrorCode code = ErrorCode::Ok;
    std::string message;
    std::string details;
    bool retryable = false;

    explicit operator bool() const noexcept { return code != ErrorCode::Ok; }
};

const char* error_code_name(ErrorCode code) noexcept;

} // namespace unlimitedocr
