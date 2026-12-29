#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "result.hpp"
#include "model.hpp"

namespace unlimitedocr::inference {

using TokenId = std::int32_t;

// Thin RAII wrapper over the Rust `tokenizers` C ABI (HF tokenizers).
class Tokenizer {
public:
    Tokenizer() = default;
    ~Tokenizer();
    Tokenizer(const Tokenizer&) = delete;
    Tokenizer& operator=(const Tokenizer&) = delete;
    Tokenizer(Tokenizer&& other) noexcept;
    Tokenizer& operator=(Tokenizer&& other) noexcept;

    static Result<std::unique_ptr<Tokenizer>> open(const std::string& path);

    Result<std::vector<TokenId>> encode(const std::string& text,
                                        bool add_special_tokens = false) const;
    Result<std::string> decode(const std::vector<TokenId>& ids,
                               bool skip_special_tokens) const;
    Result<TokenId> token_to_id(const std::string& token) const;

    std::uint64_t vocab_size(bool with_added) const;
    std::string path() const { return path_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string path_;
};

// Port of unlimitedocr_c.frontend.validate_tokenizer: enforces the exact
// upstream token-id contract for v1/v2 and returns the detected family.
Result<model::ModelFamily> validate_tokenizer(const Tokenizer& tokenizer,
                                              const std::string& tokenizer_json_path,
                                              model::ModelFamily expected);

// decode_generated_ids: decode without skipping specials, strip one trailing
// EOS marker, then trim surrounding whitespace.
Result<std::string> decode_generated_ids(const std::vector<TokenId>& ids,
                                         const Tokenizer& tokenizer);

} // namespace unlimitedocr::inference
