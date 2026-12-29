#pragma once

#include <optional>
#include <utility>
#include "error.hpp"

namespace unlimitedocr {

template <typename T>
struct Result {
    std::optional<T> value;
    Error error;

    bool ok() const noexcept { return value.has_value() && !error; }

    static Result success(T result) { return {std::move(result), {}}; }
    static Result failure(Error e) { return {std::nullopt, std::move(e)}; }
};

template <typename T>
Result<T> make_error(ErrorCode code, std::string message, std::string details = {},
                     bool retryable = false) {
    return Result<T>::failure(Error{code, std::move(message), std::move(details), retryable});
}

} // namespace unlimitedocr
