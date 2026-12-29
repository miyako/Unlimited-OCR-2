// Port of unlimitedocr_c.parsing: strict parsing of Unlimited-OCR v1/v2
// layout output into immutable typed records.
#include "unlimitedocr/layout.hpp"

#include <cctype>
#include <cstring>

#include "nlohmann/json.hpp"

namespace unlimitedocr::document {
namespace {

// Python str.isspace() over UTF-8: ASCII whitespace plus the Unicode space
// separators Python recognizes.
bool py_isspace_at(const std::string& s, std::size_t pos, std::size_t& width) {
    if (pos >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    if (c < 0x80) {
        width = 1;
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
               c == '\f' || c == 0x1C || c == 0x1D || c == 0x1E || c == 0x1F ||
               c == 0x85;
    }
    // Decode one UTF-8 code point.
    std::uint32_t cp = 0;
    int len = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    else { width = 1; return false; }
    if (pos + len > s.size()) { width = 1; return false; }
    for (int i = 1; i < len; ++i) {
        const unsigned char cc = static_cast<unsigned char>(s[pos + i]);
        if ((cc & 0xC0) != 0x80) { width = 1; return false; }
        cp = (cp << 6) | (cc & 0x3F);
    }
    width = static_cast<std::size_t>(len);
    switch (cp) {
    case 0x00A0: case 0x1680: case 0x2000: case 0x2001: case 0x2002:
    case 0x2003: case 0x2004: case 0x2005: case 0x2006: case 0x2007:
    case 0x2008: case 0x2009: case 0x200A: case 0x2028: case 0x2029:
    case 0x202F: case 0x205F: case 0x3000:
        return true;
    default:
        return false;
    }
}

std::size_t skip_space(const std::string& text, std::size_t pos) {
    while (pos < text.size()) {
        std::size_t w = 0;
        if (!py_isspace_at(text, pos, w)) break;
        pos += w;
    }
    return pos;
}

bool is_kind_char_start(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

// _KIND = [A-Za-z_][A-Za-z_0-9-]*  (Python re is ASCII here because the
// pattern only lists ASCII ranges)
std::size_t match_kind(const std::string& text, std::size_t pos) {
    if (pos >= text.size() || !is_kind_char_start(text[pos])) return pos;
    ++pos;
    while (pos < text.size()) {
        const char c = text[pos];
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
            ++pos;
        } else break;
    }
    return pos;
}

// _LEVEL = <LEVEL([0-9]+)>
struct LevelMatch { std::size_t end; unsigned long value; };
bool match_level(const std::string& text, std::size_t pos, LevelMatch& out) {
    static constexpr const char* kPrefix = "<LEVEL";
    constexpr std::size_t kLen = 6;
    if (text.compare(pos, kLen, kPrefix) != 0) return false;
    std::size_t p = pos + kLen;
    if (p >= text.size() || !std::isdigit(static_cast<unsigned char>(text[p]))) return false;
    unsigned long value = 0;
    while (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p]))) {
        value = value * 10 + static_cast<unsigned long>(text[p] - '0');
        if (value > 1000000) value = 1000000; // clamp; only sign matters later
        ++p;
    }
    if (p >= text.size() || text[p] != '>') return false;
    out.end = p + 1;
    out.value = value;
    return true;
}

// _CONTROL search: returns the offset of the first reserved layout control
// token at or after `start`, or npos. Control tokens are case-sensitive.
std::size_t control_end(const std::string& text, std::size_t start) {
    static const char* kWords[] = {"PAGE", "BLOCK", "FORK", "CHILD", "MERGE", "LEVEL"};
    for (std::size_t i = start; i < text.size(); ++i) {
        if (text[i] != '<') continue;
        std::size_t p = i + 1;
        bool slash = false;
        if (p < text.size() && text[p] == '/') { slash = true; ++p; }
        bool matched = false;
        std::size_t word_end = p;
        for (const char* w : kWords) {
            const std::size_t wl = std::strlen(w);
            if (text.compare(p, wl, w) == 0) {
                word_end = p + wl;
                // lookahead: [\s/>0-9] or end
                if (word_end >= text.size()) { matched = true; break; }
                const char c = text[word_end];
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
                    c == '\f' || c == '/' || c == '>' || std::isdigit(static_cast<unsigned char>(c))) {
                    matched = true;
                    break;
                }
            }
        }
        if (!matched && !slash) {
            // |det / |ref family: "|/?(det|ref)" with lookahead [\s|>] or end
            if (p < text.size() && text[p] == '|') {
                std::size_t q = p + 1;
                bool inner_slash = false;
                if (q < text.size() && text[q] == '/') { inner_slash = true; ++q; }
                for (const char* w : {"det", "ref"}) {
                    const std::size_t wl = std::strlen(w);
                    if (text.compare(q, wl, w) == 0) {
                        const std::size_t we = q + wl;
                        if (we >= text.size()) { matched = true; word_end = we; break; }
                        const char c = text[we];
                        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' ||
                            c == '\f' || c == '|' || c == '>') {
                            matched = true; word_end = we; break;
                        }
                    }
                }
                (void)inner_slash;
            }
        }
        if (!matched) continue;
        return i;
    }
    return std::string::npos;
}

std::size_t content_end(const std::string& text, std::size_t start) {
    const std::size_t m = control_end(text, start);
    return m == std::string::npos ? text.size() : m;
}

[[noreturn]] void parse_fail(const std::string& msg, std::size_t offset) {
    throw OCRParseError(msg, offset);
}

struct Metadata {
    std::string kind;
    std::optional<BBox> bbox;
    std::optional<std::uint32_t> level;
};

// _metadata: parses "label [bbox] <LEVELn> ..." inside a header span.
Metadata parse_metadata(const std::string& header, std::size_t base_offset,
                        int scale, bool require_bbox,
                        const std::string& forced_kind = {}) {
    std::size_t pos = skip_space(header, 0);
    Metadata meta;
    if (forced_kind.empty()) {
        const std::size_t kend = match_kind(header, pos);
        if (kend == pos) parse_fail("expected a block label", base_offset + pos);
        meta.kind = header.substr(pos, kend - pos);
        pos = kend;
    } else {
        meta.kind = forced_kind;
    }
    while (true) {
        pos = skip_space(header, pos);
        if (pos >= header.size()) break;
        if (header[pos] == '[') {
            if (meta.bbox) parse_fail("duplicate bounding box", base_offset + pos);
            // JSON raw_decode of an array: take through the next ']'.
            const std::size_t close = header.find(']', pos);
            if (close == std::string::npos) parse_fail("invalid bounding box", base_offset + pos);
            nlohmann::json coords;
            try {
                coords = nlohmann::json::parse(header.substr(pos, close - pos + 1));
            } catch (...) {
                parse_fail("invalid bounding box", base_offset + pos);
            }
            if (!coords.is_array() || coords.size() != 4) {
                parse_fail("expected four bounding-box coordinates", base_offset + pos);
            }
            double v[4];
            for (int i = 0; i < 4; ++i) {
                const auto& e = coords[i];
                if (!e.is_number()) {
                    parse_fail("bounding-box coordinates must be finite numbers in [0, " +
                               std::to_string(scale) + "]", base_offset + pos);
                }
                v[i] = e.get<double>();
                if (!(v[i] >= 0 && v[i] <= scale)) {
                    parse_fail("bounding-box coordinates must be finite numbers in [0, " +
                               std::to_string(scale) + "]", base_offset + pos);
                }
            }
            if (v[0] > v[2] || v[1] > v[3]) {
                parse_fail("bounding-box coordinates are reversed", base_offset + pos);
            }
            meta.bbox = BBox{v[0] / scale, v[1] / scale, v[2] / scale, v[3] / scale};
            pos = close + 1;
        } else {
            LevelMatch lm;
            if (!match_level(header, pos, lm)) {
                parse_fail("unexpected block metadata", base_offset + pos);
            }
            if (meta.level) parse_fail("duplicate heading level", base_offset + pos);
            if (lm.value < 1) parse_fail("heading level must be positive", base_offset + pos);
            meta.level = static_cast<std::uint32_t>(lm.value);
            pos = lm.end;
        }
    }
    if (require_bbox && !meta.bbox) {
        parse_fail("v1 detection header requires a bounding box", base_offset);
    }
    return meta;
}

std::size_t find_closing(const std::string& text, std::size_t start,
                         const std::string& marker) {
    const std::size_t end = text.find(marker, start);
    if (end == std::string::npos) {
        parse_fail("missing " + marker, start);
    }
    return end;
}

bool starts_with(const std::string& text, std::size_t pos, const std::string& lit) {
    return text.compare(pos, lit.size(), lit) == 0;
}

struct RawBlock {
    std::string kind;
    std::optional<BBox> bbox;
    std::optional<std::uint32_t> heading_level;
    std::string content;
    bool merge_previous = false;
};

Document parse_v1(const std::string& text, std::size_t pos) {
    std::vector<RawBlock> blocks;
    while (pos < text.size()) {
        std::string forced_kind;
        std::size_t start, end;
        if (starts_with(text, pos, "<|ref|>")) {
            const std::size_t label_start = pos + 7;
            const std::size_t label_end = find_closing(text, label_start, "<|/ref|>");
            std::string label = text.substr(label_start, label_end - label_start);
            // strip + fullmatch _KIND
            const std::size_t f = label.find_first_not_of(" \t\n\r\v\f");
            const std::size_t l = label.find_last_not_of(" \t\n\r\v\f");
            label = (f == std::string::npos) ? "" : label.substr(f, l - f + 1);
            const std::size_t kend = match_kind(label, 0);
            if (kend != label.size() || label.empty()) {
                parse_fail("invalid reference label", label_start);
            }
            forced_kind = label;
            pos = skip_space(text, label_end + 8);
            if (!starts_with(text, pos, "<|det|>")) {
                parse_fail("reference label requires a detection header", pos);
            }
            start = pos + 7;
            end = find_closing(text, start, "<|/det|>");
        } else if (starts_with(text, pos, "<|det|>")) {
            start = pos + 7;
            end = find_closing(text, start, "<|/det|>");
        } else {
            if (starts_with(text, pos, "<CHILD>")) {
                parse_fail("unsupported <CHILD> hierarchy", pos);
            }
            parse_fail("unexpected or mixed-format layout control", pos);
        }
        Metadata meta = parse_metadata(text.substr(start, end - start), start, 999,
                                      true, forced_kind);
        start = end + 8; // len("<|/det|>")
        const std::size_t cend = content_end(text, start);
        blocks.push_back({meta.kind, meta.bbox, meta.level,
                          text.substr(start, cend - start), false});
        pos = cend;
    }
    Document doc;
    Page page;
    for (auto& b : blocks) {
        Block blk;
        blk.kind = b.kind;
        blk.label = b.kind;
        blk.bbox = b.bbox;
        blk.heading_level = b.heading_level;
        blk.content = b.content;
        blk.merge_previous = false;
        page.blocks.push_back(std::move(blk));
    }
    page.page_number = 1;
    doc.pages.push_back(std::move(page));
    return doc;
}

Document parse_v2(const std::string& text, std::size_t pos) {
    Document doc;
    Page current;
    current.page_number = 1;
    std::vector<Block> blocks;
    std::optional<std::size_t> merge_offset;
    pos = skip_space(text, pos + 6); // consume first "<PAGE>"
    while (pos < text.size()) {
        if (starts_with(text, pos, "<PAGE>")) {
            if (merge_offset) {
                parse_fail("<MERGE> cannot cross a page boundary", *merge_offset);
            }
            current.blocks = std::move(blocks);
            blocks.clear();
            doc.pages.push_back(std::move(current));
            current = Page{};
            current.page_number = static_cast<std::uint32_t>(doc.pages.size()) + 1;
            pos = skip_space(text, pos + 6);
        } else if (starts_with(text, pos, "<MERGE>")) {
            if (blocks.empty() || merge_offset) {
                parse_fail("<MERGE> requires a preceding block", pos);
            }
            merge_offset = pos;
            pos = skip_space(text, pos + 7);
        } else if (starts_with(text, pos, "<BLOCK>")) {
            const std::size_t hstart = pos + 7;
            const std::size_t hend = find_closing(text, hstart, "<FORK>");
            Metadata meta = parse_metadata(text.substr(hstart, hend - hstart), hstart,
                                          1000, false);
            const std::size_t cstart = hend + 6;
            const std::size_t cend = content_end(text, cstart);
            Block blk;
            blk.kind = meta.kind;
            blk.label = meta.kind;
            blk.bbox = meta.bbox;
            blk.heading_level = meta.level;
            blk.content = text.substr(cstart, cend - cstart);
            blk.merge_previous = merge_offset.has_value();
            blocks.push_back(std::move(blk));
            merge_offset.reset();
            pos = cend;
        } else {
            if (starts_with(text, pos, "<CHILD>")) {
                parse_fail("unsupported <CHILD> hierarchy", pos);
            }
            parse_fail("unexpected or mixed-format layout control", pos);
        }
    }
    if (merge_offset) {
        parse_fail("<MERGE> requires a following block", *merge_offset);
    }
    current.blocks = std::move(blocks);
    doc.pages.push_back(std::move(current));
    return doc;
}

} // namespace

Result<Document> parse_ocr(const std::string& text, std::string document_id,
                           std::string model) {
    try {
        std::size_t pos = skip_space(text, 0);
        if (pos == text.size()) {
            return make_error<Document>(ErrorCode::InvalidOutput, "empty OCR output");
        }
        Document doc;
        if (starts_with(text, pos, "<PAGE>")) {
            doc = parse_v2(text, pos);
        } else if (starts_with(text, pos, "<|det|>") || starts_with(text, pos, "<|ref|>")) {
            doc = parse_v1(text, pos);
        } else {
            return make_error<Document>(ErrorCode::InvalidOutput,
                                        "expected v1 detection markup or a v2 <PAGE> marker");
        }
        doc.document_id = std::move(document_id);
        doc.model = std::move(model);
        doc.raw_text = text;
        // Fill page raw_text: each page's raw slice is not tracked by the
        // upstream parser; reconstruct from blocks is lossy, so store the
        // full text on the document and leave page raw empty.
        return Result<Document>::success(std::move(doc));
    } catch (const OCRParseError& e) {
        return make_error<Document>(ErrorCode::InvalidOutput, e.message(),
                                    "at character " + std::to_string(e.offset()));
    }
}

} // namespace unlimitedocr::document
