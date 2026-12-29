#include "unlimitedocr/error.hpp"

namespace unlimitedocr {

const char* error_code_name(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::Ok: return "OK";
    case ErrorCode::InvalidArgument: return "INVALID_ARGUMENT";
    case ErrorCode::InvalidRequest: return "INVALID_REQUEST";
    case ErrorCode::ModelLoadFailed: return "MODEL_ERROR";
    case ErrorCode::TokenizerFailed: return "TOKENIZER_ERROR";
    case ErrorCode::ImageDecodeFailed: return "IMAGE_ERROR";
    case ErrorCode::PreprocessingFailed: return "IMAGE_ERROR";
    case ErrorCode::InferenceFailed: return "INFERENCE_ERROR";
    case ErrorCode::OutOfMemory: return "RESOURCE_ERROR";
    case ErrorCode::Timeout: return "TIMEOUT";
    case ErrorCode::Cancelled: return "CANCELLED";
    case ErrorCode::UnsupportedBackend: return "UNSUPPORTED";
    case ErrorCode::UnsupportedModel: return "UNSUPPORTED";
    case ErrorCode::InvalidOutput: return "INTERNAL_ERROR";
    case ErrorCode::IoError: return "INTERNAL_ERROR";
    case ErrorCode::InternalError: return "INTERNAL_ERROR";
    }
    return "INTERNAL_ERROR";
}

} // namespace unlimitedocr
