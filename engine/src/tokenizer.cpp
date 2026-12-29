#include "unlimitedocr/tokenizer.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "unlimitedocr/uocr_tokenizer.h"
#include "unlimitedocr/frontend.hpp"

namespace unlimitedocr::inference {
namespace fe = unlimitedocr::frontend;

struct Tokenizer::Impl {
    UocrTokenizer* handle = nullptr;
    ~Impl() {
        if (handle) {
            uocr_tok_close(handle);
        }
    }
};

Tokenizer::~Tokenizer() = default;
Tokenizer::Tokenizer(Tokenizer&&) noexcept = default;
Tokenizer& Tokenizer::operator=(Tokenizer&&) noexcept = default;

Result<std::unique_ptr<Tokenizer>> Tokenizer::open(const std::string& path) {
    auto impl = std::make_unique<Impl>();
    char err[512] = {0};
    if (uocr_tok_open(path.c_str(), &impl->handle, err, sizeof(err)) != 0) {
        return make_error<std::unique_ptr<Tokenizer>>(
            ErrorCode::TokenizerFailed,
            std::string("failed to open tokenizer: ") + (err[0] ? err : "unknown error"), path);
    }
    auto tokenizer = std::unique_ptr<Tokenizer>(new Tokenizer());
    tokenizer->impl_ = std::move(impl);
    tokenizer->path_ = path;
    return Result<std::unique_ptr<Tokenizer>>::success(std::move(tokenizer));
}

Result<std::vector<TokenId>> Tokenizer::encode(const std::string& text,
                                               bool add_special_tokens) const {
    if (!impl_ || !impl_->handle) {
        return make_error<std::vector<TokenId>>(ErrorCode::TokenizerFailed,
                                                "tokenizer is not open");
    }
    int32_t* ids = nullptr;
    int64_t len = 0;
    char err[512] = {0};
    int status = uocr_tok_encode(impl_->handle, text.c_str(),
                                 add_special_tokens ? 1 : 0, &ids, &len,
                                 err, sizeof(err));
    if (status != 0) {
        if (ids) uocr_tok_free_ids(ids, len);
        return make_error<std::vector<TokenId>>(
            ErrorCode::TokenizerFailed,
            std::string("tokenizer encode failed: ") + (err[0] ? err : "unknown error"));
    }
    std::vector<TokenId> out;
    out.reserve(static_cast<std::size_t>(len));
    for (int64_t i = 0; i < len; ++i) {
        out.push_back(ids[i]);
    }
    uocr_tok_free_ids(ids, len);
    return Result<std::vector<TokenId>>::success(std::move(out));
}

Result<std::string> Tokenizer::decode(const std::vector<TokenId>& ids,
                                      bool skip_special_tokens) const {
    if (!impl_ || !impl_->handle) {
        return make_error<std::string>(ErrorCode::TokenizerFailed,
                                       "tokenizer is not open");
    }
    char* out = nullptr;
    char err[512] = {0};
    int status = uocr_tok_decode(impl_->handle, ids.data(),
                                 static_cast<int64_t>(ids.size()),
                                 skip_special_tokens ? 1 : 0, &out,
                                 err, sizeof(err));
    if (status != 0) {
        return make_error<std::string>(
            ErrorCode::TokenizerFailed,
            std::string("tokenizer decode failed: ") + (err[0] ? err : "unknown error"));
    }
    std::string text(out ? out : "");
    if (out) {
        uocr_tok_free_string(out);
    }
    return Result<std::string>::success(std::move(text));
}

Result<TokenId> Tokenizer::token_to_id(const std::string& token) const {
    if (!impl_ || !impl_->handle) {
        return make_error<TokenId>(ErrorCode::TokenizerFailed,
                                   "tokenizer is not open");
    }
    int64_t id = uocr_tok_token_to_id(impl_->handle, token.c_str());
    if (id < 0) {
        return make_error<TokenId>(ErrorCode::TokenizerFailed,
                                   "unknown token: " + token);
    }
    return Result<TokenId>::success(static_cast<TokenId>(id));
}

std::uint64_t Tokenizer::vocab_size(bool with_added) const {
    if (!impl_ || !impl_->handle) {
        return 0;
    }
    return uocr_tok_vocab_size(impl_->handle, with_added ? 1 : 0);
}

namespace {

// Reads tokenizer.json as text for the added_tokens count check.
Result<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return make_error<std::string>(ErrorCode::IoError,
                                       "cannot read file: " + path.string());
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return Result<std::string>::success(ss.str());
}

// Minimal scan of the top-level "added_tokens" array length without a full
// JSON parse: the array is a flat list of objects; count occurrences of the
// "id" field inside added_tokens. tokenizer.json is machine-generated, so a
// tolerant scan is sufficient — validation of ids happens via token_to_id.
Result<std::size_t> count_added_tokens(const std::string& json_text) {
    const std::string key = "\"added_tokens\"";
    auto pos = json_text.find(key);
    if (pos == std::string::npos) {
        return make_error<std::size_t>(ErrorCode::InvalidRequest,
                                       "tokenizer.json has no added_tokens array");
    }
    pos = json_text.find('[', pos + key.size());
    if (pos == std::string::npos) {
        return make_error<std::size_t>(ErrorCode::InvalidRequest,
                                       "malformed added_tokens array");
    }
    std::size_t depth = 0;
    bool in_string = false;
    bool escape = false;
    std::size_t count = 0;
    for (std::size_t i = pos; i < json_text.size(); ++i) {
        char c = json_text[i];
        if (escape) { escape = false; continue; }
        if (in_string) {
            if (c == '\\') escape = true;
            else if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') { in_string = true; continue; }
        if (c == '[' || c == '{') {
            if (c == '{' && depth == 1) {
                // Each object directly inside added_tokens counts once.
                ++count;
            }
            ++depth;
        } else if (c == ']' || c == '}') {
            --depth;
            if (depth == 0) {
                return Result<std::size_t>::success(count);
            }
        }
    }
    return make_error<std::size_t>(ErrorCode::InvalidRequest,
                                   "unterminated added_tokens array");
}

} // namespace

Result<model::ModelFamily> validate_tokenizer(
    const Tokenizer& tokenizer, const std::string& tokenizer_json_path,
    model::ModelFamily expected) {
    namespace fe = frontend;
    if (tokenizer.vocab_size(false) != static_cast<std::uint64_t>(fe::kBpeVocabSize)) {
        return make_error<model::ModelFamily>(
            ErrorCode::TokenizerFailed,
            "BPE vocab size mismatch: expected 128000");
    }
    auto check_id = [&](const char* token, std::int32_t want,
                        std::string& error_out) -> bool {
        auto got = tokenizer.token_to_id(token);
        if (!got.ok() || got.value.value() != want) {
            error_out = std::string("token id mismatch for ") + token;
            return false;
        }
        return true;
    };
    std::string id_error;
    if (!check_id("<｜begin▁of▁sentence｜>", fe::kBosTokenId, id_error) ||
        !check_id("<｜end▁of▁sentence｜>", fe::kEosTokenId, id_error) ||
        !check_id("<｜▁pad▁｜>", fe::kPadTokenId, id_error) ||
        !check_id("<image>", fe::kImageTokenId, id_error)) {
        return make_error<model::ModelFamily>(ErrorCode::TokenizerFailed, id_error);
    }

    auto page_id = tokenizer.token_to_id("<PAGE>");
    model::ModelFamily detected =
        (page_id.ok() && page_id.value.value() == fe::kV2PageTokenId)
            ? model::ModelFamily::UnlimitedOCRV2
            : model::ModelFamily::UnlimitedOCRV1;
    if (expected != detected) {
        return make_error<model::ModelFamily>(
            ErrorCode::TokenizerFailed,
            "tokenizer family does not match the requested model");
    }
    if (detected == model::ModelFamily::UnlimitedOCRV2) {
        static const std::pair<const char*, std::int32_t> kV2Tokens[] = {
            {"<PAGE>", 128827}, {"<BLOCK>", 128828},
            {"<FORK>", 128829}, {"<CHILD>", 128830},
        };
        for (const auto& [token, want] : kV2Tokens) {
            auto got = tokenizer.token_to_id(token);
            if (!got.ok() || got.value.value() != want) {
                return make_error<model::ModelFamily>(
                    ErrorCode::TokenizerFailed,
                    std::string("v2 token id mismatch for ") + token);
            }
        }
    }

    // added_tokens count + sibling config.json vocab_size checks.
    auto text = read_file(tokenizer_json_path);
    if (!text.ok()) {
        return make_error<model::ModelFamily>(text.error.code, text.error.message);
    }
    auto added = count_added_tokens(text.value.value());
    if (!added.ok()) {
        return make_error<model::ModelFamily>(added.error.code, added.error.message);
    }
    std::size_t expected_added =
        detected == model::ModelFamily::UnlimitedOCRV2 ? 834 : 830;
    if (added.value.value() != expected_added) {
        return make_error<model::ModelFamily>(
            ErrorCode::TokenizerFailed,
            "added token count mismatch: expected " +
                std::to_string(expected_added));
    }
    std::filesystem::path config_path =
        std::filesystem::path(tokenizer_json_path).parent_path() / "config.json";
    std::ifstream config_in(config_path);
    if (config_in) {
        std::ostringstream ss;
        ss << config_in.rdbuf();
        std::string config_text = ss.str();
        auto vpos = config_text.find("\"vocab_size\"");
        if (vpos != std::string::npos) {
            vpos = config_text.find(':', vpos);
            if (vpos != std::string::npos) {
                ++vpos;
                while (vpos < config_text.size() &&
                       (config_text[vpos] == ' ' || config_text[vpos] == '\t' ||
                        config_text[vpos] == '\n' || config_text[vpos] == '\r')) {
                    ++vpos;
                }
                long long vocab = std::strtoll(config_text.c_str() + vpos, nullptr, 10);
                if (vocab != fe::kModelVocabSize) {
                    return make_error<model::ModelFamily>(
                        ErrorCode::TokenizerFailed,
                        "model vocab_size mismatch: expected 129280");
                }
            }
        }
    }
    return Result<model::ModelFamily>::success(detected);
}

Result<std::string> decode_generated_ids(const std::vector<TokenId>& ids,
                                         const Tokenizer& tokenizer) {
    if (ids.size() > static_cast<std::size_t>(fe::kModelVocabSize) * 4) {
        return make_error<std::string>(ErrorCode::InvalidOutput,
                                       "generated ids length is unreasonable");
    }
    for (TokenId id : ids) {
        if (id < 0 || id >= fe::kModelVocabSize) {
            return make_error<std::string>(ErrorCode::InvalidOutput,
                                           "generated ids contain values outside the model vocabulary");
        }
    }
    auto decoded = tokenizer.decode(ids, false);
    if (!decoded.ok()) {
        return make_error<std::string>(decoded.error.code, decoded.error.message);
    }
    std::string text = decoded.value.value();
    auto eos = tokenizer.decode({fe::kEosTokenId}, false);
    if (eos.ok()) {
        const std::string& eos_text = eos.value.value();
        if (!eos_text.empty() &&
            text.size() >= eos_text.size() &&
            text.compare(text.size() - eos_text.size(), eos_text.size(), eos_text) == 0) {
            text.resize(text.size() - eos_text.size());
        }
    }
    // Python str.strip(): ASCII whitespace plus common Unicode spaces.
    auto is_space = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
               c == '\f' || c == 0x85 || c == 0xA0 || c == 0x1C || c == 0x1D ||
               c == 0x1E || c == 0x1F;
    };
    std::size_t b = 0;
    while (b < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[b]);
        if (c < 0x80) {
            if (!is_space(c)) break;
            ++b;
            continue;
        }
        // Decode one UTF-8 code point to test Unicode whitespace (Zs/Zl/Zp,
        // tab/newline already handled). Covers NBSP handled above plus the
        // common Unicode space separators.
        std::uint32_t cp = 0;
        std::size_t seqlen = 0;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; seqlen = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; seqlen = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; seqlen = 4; }
        else { ++b; continue; }
        if (b + seqlen > text.size()) break;
        bool valid = true;
        for (std::size_t k = 1; k < seqlen; ++k) {
            unsigned char cc = static_cast<unsigned char>(text[b + k]);
            if ((cc & 0xC0) != 0x80) { valid = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        bool space = valid && (cp == 0x2000 || cp == 0x2001 || cp == 0x2002 ||
                               cp == 0x2003 || cp == 0x2004 || cp == 0x2005 ||
                               cp == 0x2006 || cp == 0x2007 || cp == 0x2008 ||
                               cp == 0x2009 || cp == 0x200A || cp == 0x2028 ||
                               cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
                               cp == 0x3000 || cp == 0x1680 || cp == 0xFEFF);
        if (!valid || !space) break;
        b += seqlen;
    }
    std::size_t e = text.size();
    while (e > b) {
        unsigned char c = static_cast<unsigned char>(text[e - 1]);
        if (c < 0x80) {
            if (!is_space(c)) break;
            --e;
            continue;
        }
        // Walk back over a UTF-8 sequence and test its code point.
        std::size_t start = e - 1;
        while (start > b && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
            --start;
        }
        if (start >= e) break;
        unsigned char lead = static_cast<unsigned char>(text[start]);
        std::uint32_t cp = 0;
        std::size_t seqlen = 0;
        if ((lead & 0xE0) == 0xC0) { cp = lead & 0x1F; seqlen = 2; }
        else if ((lead & 0xF0) == 0xE0) { cp = lead & 0x0F; seqlen = 3; }
        else if ((lead & 0xF8) == 0xF0) { cp = lead & 0x07; seqlen = 4; }
        else { --e; continue; }
        if (start + seqlen != e) { --e; continue; }
        for (std::size_t k = 1; k < seqlen; ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(text[start + k]) & 0x3F);
        }
        bool space = (cp == 0x2000 || cp == 0x2001 || cp == 0x2002 ||
                      cp == 0x2003 || cp == 0x2004 || cp == 0x2005 ||
                      cp == 0x2006 || cp == 0x2007 || cp == 0x2008 ||
                      cp == 0x2009 || cp == 0x200A || cp == 0x2028 ||
                      cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
                      cp == 0x3000 || cp == 0x1680 || cp == 0xFEFF);
        if (!space) break;
        e = start;
    }
    text = text.substr(b, e - b);
    return Result<std::string>::success(std::move(text));
}

} // namespace unlimitedocr::inference
