// Port of baidu/Unlimited-OCR utils/process_unlimitedOCR2.py: converts raw
// Unlimited-OCR-2 output into evaluation Markdown. Faithful behavioral port;
// regex constructs that std::regex cannot express (lookbehind, unicode
// whitespace classes) are implemented as manual scanners.
#include "unlimitedocr/markdown.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace unlimitedocr::markdown {
namespace {

// ---------------------------------------------------------------------------
// Small string utilities (byte-oriented; all syntax tokens are ASCII)
// ---------------------------------------------------------------------------

bool ascii_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// Python str.isspace()/re \s over UTF-8. Returns width in bytes.
bool py_space_at(const std::string& s, std::size_t pos, std::size_t& width) {
    if (pos >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    if (c < 0x80) {
        width = 1;
        return c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0x1C || c == 0x1D ||
               c == 0x1E || c == 0x1F || c == 0x85;
    }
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

// Python str.strip()/isspace() for the ASCII-dominated cases; treats UTF-8
// continuation safely because multibyte chars never equal ASCII space.
std::string py_strip(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e) {
        std::size_t w = 0;
        if (!py_space_at(s, b, w)) break;
        b += w;
    }
    while (e > b) {
        // find start of last code point
        std::size_t start = e - 1;
        while (start > b && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
        std::size_t w = 0;
        if (!py_space_at(s, start, w) || start + w != e) break;
        e = start;
    }
    return s.substr(b, e - b);
}

bool py_strip_empty(const std::string& s) { return py_strip(s).empty(); }

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool iequals_at(const std::string& s, std::size_t pos, const char* lit) {
    const std::size_t n = std::strlen(lit);
    if (pos + n > s.size()) return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[pos + i])) !=
            std::tolower(static_cast<unsigned char>(lit[i]))) return false;
    }
    return true;
}

std::size_t skip_ws(const std::string& s, std::size_t pos) {
    while (pos < s.size()) {
        std::size_t w = 0;
        if (!py_space_at(s, pos, w)) break;
        pos += w;
    }
    return pos;
}

// Match "<" then optional '/' then keyword (icase), returning end or npos.
// Used for <PAGE>, <BLOCK>, <FORK>, <MERGE>, <LEVELn> style tokens.
struct TokenMatch {
    std::size_t end = std::string::npos;
    std::size_t content_start = std::string::npos; // after '>' or keyword end
};

// Generic: match `< \s* /? \s* WORD \s* >` with icase WORD. digits flag
// allows trailing \d* before optional [>}] for LEVEL.
std::size_t match_angle_token(const std::string& s, std::size_t pos,
                              const char* word, bool allow_trailing_digits,
                              bool optional_close_bracket) {
    if (pos >= s.size() || s[pos] != '<') return std::string::npos;
    std::size_t p = pos + 1;
    p = skip_ws(s, p);
    if (p < s.size() && s[p] == '/') ++p;
    p = skip_ws(s, p);
    const std::size_t wl = std::strlen(word);
    if (!iequals_at(s, p, word)) return std::string::npos;
    p += wl;
    if (allow_trailing_digits) {
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) ++p;
    }
    p = skip_ws(s, p);
    if (optional_close_bracket && p < s.size() && (s[p] == '>' || s[p] == '}')) {
        ++p;
    } else if (p < s.size() && s[p] == '>') {
        ++p;
    } else {
        return std::string::npos;
    }
    return p;
}

// PAGE_SPLIT_RE = <\s*/?\s*PAGE\s*\d*\s*>
std::vector<std::pair<std::size_t, std::size_t>> find_all_page_splits(
    const std::string& s) {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const std::size_t e = match_angle_token(s, i, "PAGE", true, false);
        if (e != std::string::npos) out.emplace_back(i, e);
    }
    return out;
}

// MERGE_RE = <\s*/?\s*MERGE\s*>
bool match_merge(const std::string& s, std::size_t pos, std::size_t& end) {
    const std::size_t e = match_angle_token(s, pos, "MERGE", false, false);
    if (e == std::string::npos) return false;
    end = e;
    return true;
}

bool contains_merge(const std::string& s, std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
        std::size_t e;
        if (match_merge(s, i, e) && e <= end) return true;
    }
    return false;
}

std::string remove_merge_tokens(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        std::size_t e;
        if (match_merge(s, i, e)) { i = e; continue; }
        out += s[i++];
    }
    return out;
}

// STRAY_TOKEN_RE alternatives, tried in order at each '<'.
// Returns end offset or npos.
std::size_t match_stray(const std::string& s, std::size_t pos) {
    if (pos >= s.size() || s[pos] != '<') return std::string::npos;
    std::size_t p = pos + 1;
    // alt1: <[|｜]/?[a-zA-Z_]+[|｜]>
    if (p < s.size() && (s[p] == '|' || (s[p] == '\xEF' && p + 2 < s.size() &&
        static_cast<unsigned char>(s[p+1]) == 0xBD &&
        static_cast<unsigned char>(s[p+2]) == 0x9C))) {
        std::size_t q = p;
        const std::size_t bar_len = (s[q] == '|') ? 1 : 3;
        q += bar_len;
        if (q < s.size() && s[q] == '/') ++q;
        const std::size_t name_start = q;
        while (q < s.size() &&
               (std::isalpha(static_cast<unsigned char>(s[q])) || s[q] == '_')) ++q;
        if (q == name_start) return std::string::npos;
        // require closing bar
        std::size_t close_len = 0;
        if (q < s.size() && s[q] == '|') close_len = 1;
        else if (q + 2 < s.size() && static_cast<unsigned char>(s[q]) == 0xEF &&
                 static_cast<unsigned char>(s[q+1]) == 0xBD &&
                 static_cast<unsigned char>(s[q+2]) == 0x9C) close_len = 3;
        else return std::string::npos;
        q += close_len;
        if (q < s.size() && s[q] == '>') return q + 1;
        return std::string::npos;
    }
    // alt2: <image> icase
    {
        std::size_t e = match_angle_token(s, pos, "image", false, false);
        if (e != std::string::npos) return e;
    }
    // alt3/4/5/7: PAGE / BLOCK / FORK / MERGE with \d* only for PAGE;
    // LEVEL: <\s*/?\s*LEVEL\s*\d*\s*[>}]?  (optional close!)
    static const char* kWords[] = {"PAGE", "BLOCK", "FORK", "LEVEL", "MERGE"};
    for (const char* w : kWords) {
        if (std::strcmp(w, "LEVEL") == 0) {
            // < \s* /? \s* LEVEL \s* \d* \s* [>}]?
            if (s[pos] != '<') continue;
            std::size_t q = skip_ws(s, pos + 1);
            if (q < s.size() && s[q] == '/') ++q;
            q = skip_ws(s, q);
            if (!iequals_at(s, q, "LEVEL")) continue;
            q += 5;
            q = skip_ws(s, q);
            while (q < s.size() && std::isdigit(static_cast<unsigned char>(s[q]))) ++q;
            q = skip_ws(s, q);
            if (q < s.size() && (s[q] == '>' || s[q] == '}')) ++q;
            return q;
        }
        const bool digits = std::strcmp(w, "PAGE") == 0;
        std::size_t e = match_angle_token(s, pos, w, digits, false);
        if (e != std::string::npos) return e;
    }
    return std::string::npos;
}

std::string remove_stray_tokens(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t e = match_stray(s, i);
        if (e != std::string::npos) { i = e; continue; }
        out += s[i++];
    }
    return out;
}

// ---------------------------------------------------------------------------
// BLOCK_RE manual matcher
// ---------------------------------------------------------------------------

struct BBoxNums { int v[8]; int n = 0; };

// \[\s*(-?\d+)\s*[,，]\s*(-?\d+)...  -- 4 required + optional extras, then \]
bool match_bbox_list(const std::string& s, std::size_t pos, BBoxNums& out,
                     std::size_t& end) {
    if (pos >= s.size() || s[pos] != '[') return false;
    std::size_t p = pos + 1;
    out.n = 0;
    auto read_int = [&](bool first) -> bool {
        p = skip_ws(s, p);
        bool neg = false;
        if (p < s.size() && s[p] == '-') { neg = true; ++p; }
        if (p >= s.size() || !std::isdigit(static_cast<unsigned char>(s[p]))) return false;
        long v = 0;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
            v = v * 10 + (s[p] - '0');
            if (v > 1000000000) v = 1000000000;
            ++p;
        }
        if (neg) v = -v;
        if (out.n < 8) out.v[out.n] = static_cast<int>(v);
        ++out.n;
        (void)first;
        return true;
    };
    auto read_sep = [&]() -> bool {
        p = skip_ws(s, p);
        if (p < s.size() && s[p] == ',') { ++p; return true; }
        // fullwidth comma U+FF0C = EF BC 8C
        if (p + 2 < s.size() && static_cast<unsigned char>(s[p]) == 0xEF &&
            static_cast<unsigned char>(s[p+1]) == 0xBC &&
            static_cast<unsigned char>(s[p+2]) == 0x8C) { p += 3; return true; }
        return false;
    };
    if (!read_int(true)) return false;
    for (int i = 1; i < 4; ++i) {
        if (!read_sep() || !read_int(false)) return false;
    }
    // (?:\s*[,，]\s*-?\d+)*  extras
    while (true) {
        std::size_t save = p;
        p = skip_ws(s, p);
        bool sep = false;
        if (p < s.size() && s[p] == ',') { ++p; sep = true; }
        else if (p + 2 < s.size() && static_cast<unsigned char>(s[p]) == 0xEF &&
                 static_cast<unsigned char>(s[p+1]) == 0xBC &&
                 static_cast<unsigned char>(s[p+2]) == 0x8C) { p += 3; sep = true; }
        if (!sep) { p = save; break; }
        std::size_t before = p;
        if (!read_int(false)) { p = before; break; }
    }
    p = skip_ws(s, p);
    if (p >= s.size() || s[p] != ']') return false;
    ++p;
    end = p;
    return true;
}

// <\s*/?\s*LEVEL\s*(\d*)\s*[>}]?  -> returns end; digits may be empty
bool match_level_tag(const std::string& s, std::size_t pos, std::size_t& end,
                     bool& has_digits, long& digits) {
    if (s[pos] != '<') return false;
    std::size_t p = skip_ws(s, pos + 1);
    if (p < s.size() && s[p] == '/') ++p;
    p = skip_ws(s, p);
    if (!iequals_at(s, p, "LEVEL")) return false;
    p += 5;
    p = skip_ws(s, p);
    has_digits = false;
    digits = 0;
    if (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
        has_digits = true;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
            digits = digits * 10 + (s[p] - '0');
            if (digits > 1000000) digits = 1000000;
            ++p;
        }
    }
    p = skip_ws(s, p);
    if (p < s.size() && (s[p] == '>' || s[p] == '}')) ++p;
    end = p;
    return true;
}

struct BlockMatch {
    std::size_t end = std::string::npos;
    std::string label;
    bool has_level = false;
    long level = 0;
    bool has_bbox = false;
    int bbox[4] = {0, 0, 0, 0};
};

// BLOCK_RE.finditer equivalent: scan for '<' and try full match.
bool match_block_re(const std::string& s, std::size_t pos, BlockMatch& m) {
    if (pos >= s.size() || s[pos] != '<') return false;
    std::size_t p = pos + 1;
    p = skip_ws(s, p);
    if (!iequals_at(s, p, "BLOCK")) return false;
    p += 5;
    p = skip_ws(s, p);
    if (p >= s.size() || s[p] != '>') return false;
    ++p;
    p = skip_ws(s, p);
    // label: [a-zA-Z_]+
    const std::size_t ls = p;
    while (p < s.size() &&
           (std::isalpha(static_cast<unsigned char>(s[p])) || s[p] == '_')) ++p;
    if (p == ls) return false;
    m.label = s.substr(ls, p - ls);
    // optional metadata: LEVEL-first or bbox-first
    std::size_t save = p;
    p = skip_ws(s, p);
    // Try LEVEL-first: <LEVEL...> then optional bbox
    if (p < s.size() && s[p] == '<') {
        std::size_t le; bool hd; long dv;
        if (match_level_tag(s, p, le, hd, dv)) {
            m.has_level = hd;
            m.level = dv;
            p = skip_ws(s, le);
            if (p < s.size() && s[p] == '[') {
                BBoxNums bb; std::size_t be;
                if (match_bbox_list(s, p, bb, be)) {
                    m.has_bbox = true;
                    for (int i = 0; i < 4; ++i) m.bbox[i] = bb.v[i];
                    p = be;
                }
            }
        } else {
            p = save;
            p = skip_ws(s, p);
        }
    } else {
        p = save;
        p = skip_ws(s, p);
    }
    if (!m.has_level && !m.has_bbox) {
        // bbox-first alternative: \[bbox\] then optional LEVEL
        if (p < s.size() && s[p] == '[') {
            BBoxNums bb; std::size_t be;
            if (match_bbox_list(s, p, bb, be)) {
                m.has_bbox = true;
                for (int i = 0; i < 4; ++i) m.bbox[i] = bb.v[i];
                p = skip_ws(s, be);
                if (p < s.size() && s[p] == '<') {
                    std::size_t le; bool hd; long dv;
                    if (match_level_tag(s, p, le, hd, dv)) {
                        m.has_level = hd;
                        m.level = dv;
                        p = le;
                    }
                }
            }
        }
    }
    // trailing \s*(?:<\s*FORK\s*>)?
    p = skip_ws(s, p);
    {
        std::size_t fe = match_angle_token(s, p, "FORK", false, false);
        if (fe != std::string::npos) p = fe;
    }
    m.end = p;
    return true;
}

// ---------------------------------------------------------------------------
// BARE_BLOCK_RE manual matcher + fix pass
// ---------------------------------------------------------------------------

const std::set<std::string>& bare_labels() {
    static const std::set<std::string> labels = [] {
        std::set<std::string> s = {
            "text", "title", "header", "footer", "page_number", "image",
            "figure", "chart", "seal", "table", "image_caption",
            "image_footnote", "page_footnote", "equation", "ref_text",
            "aside_text", "algorithm" };
        const char* bases[] = {"text","title","header","footer","page_number",
                               "image","figure","chart","seal","table",
                               "image_caption","image_footnote","page_footnote",
                               "equation","ref_text","aside_text","algorithm"};
        for (const char* b : bases) {
            s.insert(std::string("cross_") + b);
            s.insert(std::string("append_") + b);
        }
        return s;
    }();
    return labels;
}

// BARE_BLOCK_RE capture group content: label [LEVELn]? [bbox>=4 nums]
// preceded by lookbehind (<FORK>|<PAGE>|\n|^) and optional <|det|> prefix.
struct BareMatch {
    std::size_t insert_pos = std::string::npos; // where "<BLOCK>" is inserted
    std::size_t end = std::string::npos;
};

bool match_bare_at(const std::string& s, std::size_t pos, BareMatch& m) {
    // optional <[|｜]\s*det\s*[|｜]>
    std::size_t p = pos;
    if (p < s.size() && s[p] == '<') {
        std::size_t q = p + 1;
        if (q < s.size() && (s[q] == '|' || (static_cast<unsigned char>(s[q]) == 0xEF))) {
            // full det-token match
            const std::size_t det_end = match_angle_token(s, p, "", false, false);
            (void)det_end;
            // manual: < bar ws det ws bar >
            auto bar_len = [&](std::size_t at) -> std::size_t {
                if (at < s.size() && s[at] == '|') return 1;
                if (at + 2 < s.size() && static_cast<unsigned char>(s[at]) == 0xEF &&
                    static_cast<unsigned char>(s[at+1]) == 0xBD &&
                    static_cast<unsigned char>(s[at+2]) == 0x9C) return 3;
                return 0;
            };
            std::size_t bl = bar_len(q);
            if (bl) {
                q += bl;
                q = skip_ws(s, q);
                if (iequals_at(s, q, "det")) {
                    q += 3;
                    q = skip_ws(s, q);
                    bl = bar_len(q);
                    if (bl && q + bl < s.size() && s[q + bl] == '>') {
                        p = q + bl + 1;
                    }
                }
            }
        }
    }
    // label [a-zA-Z_][a-zA-Z_0-9]*
    const std::size_t ls = p;
    if (ls >= s.size() || !(std::isalpha(static_cast<unsigned char>(s[ls])) || s[ls] == '_'))
        return false;
    p = ls + 1;
    while (p < s.size() &&
           (std::isalnum(static_cast<unsigned char>(s[p])) || s[p] == '_')) ++p;
    const std::string label = s.substr(ls, p - ls);
    // optional LEVEL: \s*<\s*/?\s*LEVEL\s*\d*\s*[>}]?
    {
        std::size_t q = skip_ws(s, p);
        if (q < s.size() && s[q] == '<') {
            std::size_t le; bool hd; long dv;
            if (match_level_tag(s, q, le, hd, dv)) p = le;
        }
    }
    // \s*\[ bbox with >=4 comma-separated ints \]
    {
        std::size_t q = skip_ws(s, p);
        if (q >= s.size() || s[q] != '[') return false;
        BBoxNums bb; std::size_t be;
        // BARE requires {3,} extra => at least 4 numbers total, and the
        // match_bbox_list already requires >=4; also allow trailing [^\]]*
        if (!match_bbox_list(s, q, bb, be)) return false;
        // verify there were at least 4 numeric fields (match_bbox_list enforces)
        p = be;
    }
    const std::string low = to_lower(label);
    if (!bare_labels().count(low)) return false;
    m.insert_pos = ls;
    m.end = p;
    return true;
}

// Returns text with "<BLOCK>" inserted before bare block declarations.
std::string fix_bare_blocks(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 64);
    std::size_t i = 0;
    while (i < text.size()) {
        // candidate positions: after "<FORK>" / "<PAGE>" (icase), after '\n',
        // or at start. We scan linearly: whenever we're at such a boundary,
        // try a bare match.
        bool boundary = (i == 0) || text[i - 1] == '\n';
        if (!boundary && i >= 6) {
            // check preceding 6 bytes == <FORK> icase
            if (iequals_at(text, i - 6, "<FORK>")) boundary = true;
        }
        if (!boundary && i >= 6) {
            if (iequals_at(text, i - 6, "<PAGE>")) boundary = true;
        }
        // Note: lookbehind alternatives are zero-width; position i must be
        // exactly after the token. Also the token itself may contain spaces?
        // Lookbehind is literal "<FORK>"/"<PAGE>" so exact 6 bytes icase.
        if (boundary) {
            BareMatch bm;
            if (match_bare_at(text, i, bm)) {
                // emit everything up to insert_pos, then <BLOCK>, continue
                out.append(text, i, bm.insert_pos - i);
                out += "<BLOCK>";
                i = bm.insert_pos;
                continue;
            }
        }
        out += text[i++];
    }
    // second sub: \n\s*<FORK>\s*(?=<BLOCK>) -> \n
    std::string res;
    res.reserve(out.size());
    for (std::size_t p = 0; p < out.size(); ++p) {
        if (out[p] == '\n') {
            std::size_t q = skip_ws(out, p + 1);
            std::size_t fe = match_angle_token(out, q, "FORK", false, false);
            if (fe != std::string::npos) {
                std::size_t r = skip_ws(out, fe);
                // lookahead literal <BLOCK> icase
                if (r + 6 <= out.size() && out[r] == '<' &&
                    iequals_at(out, r + 1, "BLOCK") &&
                    r + 6 < out.size() && out[r + 6] == '>') {
                    res += '\n';
                    p = fe - 1; // continue after <FORK> token; spaces before <BLOCK> remain? 
                    // Python replaces whole match "\n\s*<FORK>\s*" with "\n",
                    // so consume through the \s* after </FORK>.
                    p = r - 1;
                    continue;
                }
            }
        }
        res += out[p];
    }
    return res;
}

// ---------------------------------------------------------------------------
// Parsed block model for markdown conversion
// ---------------------------------------------------------------------------

struct MdBlock {
    std::string label;      // lowercased
    std::vector<int> bbox;  // raw ints or empty
    bool has_level = false;
    int level = 0;
    std::string content;
    int page = 1;
    bool merge_prev = false;
};

std::string base_type(const std::string& label) {
    if (label.rfind("append_", 0) == 0) return label.substr(7);
    if (label.rfind("cross_", 0) == 0) return label.substr(6);
    return label;
}

std::vector<MdBlock> parse_blocks(const std::string& raw) {
    const std::string text = fix_bare_blocks(raw);
    // PAGE_SPLIT_RE.split
    std::vector<std::pair<std::size_t, std::size_t>> splits = find_all_page_splits(text);
    std::vector<std::string> segments;
    std::size_t prev = 0;
    for (auto& sp : splits) {
        segments.push_back(text.substr(prev, sp.first - prev));
        prev = sp.second;
    }
    segments.push_back(text.substr(prev));
    if (!segments.empty() && py_strip_empty(segments.front())) {
        segments.erase(segments.begin());
    }
    std::vector<MdBlock> blocks;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const std::string& seg = segments[i];
        const int page_no = static_cast<int>(i) + 1;
        if (py_strip_empty(seg)) continue;
        // BLOCK_RE.finditer
        std::vector<std::pair<std::size_t, BlockMatch>> matches;
        for (std::size_t p = 0; p < seg.size(); ++p) {
            if (seg[p] != '<') continue;
            BlockMatch m;
            if (match_block_re(seg, p, m)) {
                matches.emplace_back(p, m);
                p = m.end - 1;
            }
        }
        if (matches.empty()) {
            std::string content = py_strip(remove_merge_tokens(seg));
            blocks.push_back({"__raw__", {}, false, 0, content, page_no, false});
            continue;
        }
        for (std::size_t j = 0; j < matches.size(); ++j) {
            const std::size_t mstart = matches[j].first;
            const BlockMatch& m = matches[j].second;
            const std::size_t gap_begin = (j == 0) ? 0 : matches[j - 1].second.end;
            const std::size_t gap_end = mstart;
            const bool merge_prev = contains_merge(seg, gap_begin, gap_end);
            if (j == 0) {
                std::string pre = remove_stray_tokens(remove_merge_tokens(
                    seg.substr(0, mstart)));
                pre = py_strip(pre);
                if (!pre.empty()) {
                    blocks.push_back({"__raw__", {}, false, 0, pre, page_no, false});
                }
            }
            const std::size_t cend = (j + 1 < matches.size()) ? matches[j + 1].first
                                                            : seg.size();
            std::string content = py_strip(remove_merge_tokens(seg.substr(m.end, cend - m.end)));
            MdBlock b;
            b.label = to_lower(m.label);
            b.has_level = m.has_level;
            b.level = static_cast<int>(m.level);
            if (m.has_bbox) {
                b.bbox.assign(m.bbox, m.bbox + 4);
            }
            b.content = content;
            b.page = page_no;
            b.merge_prev = merge_prev;
            blocks.push_back(std::move(b));
        }
    }
    return blocks;
}

std::vector<MdBlock> merge_adjacent_titles(std::vector<MdBlock> blocks) {
    if (blocks.empty()) return blocks;
    std::vector<MdBlock> out;
    out.push_back(blocks.front());
    for (std::size_t i = 1; i < blocks.size(); ++i) {
        MdBlock& prev = out.back();
        const MdBlock& blk = blocks[i];
        if (blk.label == "title" && prev.label == "title" &&
            blk.page == prev.page && blk.has_level && prev.has_level &&
            blk.level == prev.level) {
            if (!prev.content.empty()) {
                if (!blk.content.empty()) prev.content += "\n" + blk.content;
            } else {
                prev.content = blk.content;
            }
            continue;
        }
        out.push_back(blk);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Union-find grouping
// ---------------------------------------------------------------------------

const std::set<std::string>& chain_types() {
    static const std::set<std::string> s = {"text", "table"};
    return s;
}

const std::set<std::string>& image_labels() {
    static const std::set<std::string> s = {"image", "figure", "picture",
                                            "chart", "img", "seal"};
    return s;
}

const std::set<std::string>& noise_content() {
    static const std::set<std::string> s = {"[non-text]", "[unreadable]",
                                            "[image]", "[figure]"};
    return s;
}

struct DSU {
    std::vector<int> parent;
    explicit DSU(int n) : parent(n) { for (int i = 0; i < n; ++i) parent[i] = i; }
    int find(int x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    }
    void unite(int a, int b) {
        int ra = find(a), rb = find(b);
        if (ra != rb) parent[std::max(ra, rb)] = std::min(ra, rb);
    }
};

std::vector<std::vector<int>> build_groups(const std::vector<MdBlock>& blocks) {
    const int n = static_cast<int>(blocks.size());
    DSU dsu(n);
    // pages_with[base] = set of pages containing that base type
    std::map<std::string, std::set<int>> pages_with;
    for (const auto& blk : blocks) {
        const std::string b = base_type(blk.label);
        if (blk.label != "__raw__" && chain_types().count(b)) {
            pages_with[b].insert(blk.page);
        }
    }
    auto table_adjacent = [&](int tail_page, int cur_page) {
        if (cur_page - tail_page <= 1) return true;
        for (int p = tail_page + 1; p < cur_page; ++p) {
            auto it = pages_with.find("table");
            if (it != pages_with.end() && it->second.count(p)) return false;
        }
        return true;
    };
    std::map<std::string, int> open_chain;
    for (int i = 0; i < n; ++i) {
        const MdBlock& blk = blocks[i];
        const std::string label = blk.label;
        const std::string base = base_type(label);
        if (label == "__raw__" || !chain_types().count(base)) continue;
        if (label.rfind("append_", 0) == 0) {
            auto it = open_chain.find(base);
            if (it == open_chain.end()) continue;
            if (base == "table" && !table_adjacent(blocks[it->second].page, blk.page)) {
                open_chain.erase(base);
                continue;
            }
            dsu.unite(it->second, i);
            open_chain[base] = i;
        } else if (label.rfind("cross_", 0) == 0) {
            open_chain[base] = i;
        } else if (base == "table") {
            open_chain[base] = i;
        }
    }
    for (int i = 0; i < n; ++i) {
        const MdBlock& blk = blocks[i];
        if (!blk.merge_prev || i == 0) continue;
        const MdBlock& pblk = blocks[i - 1];
        if (pblk.page != blk.page) continue;
        auto titleish = [](const std::string& l) {
            return l == "title" || base_type(l) == "text";
        };
        if (titleish(blk.label) && titleish(pblk.label)) {
            dsu.unite(i - 1, i);
        }
    }
    std::map<int, std::vector<int>> groups;
    for (int i = 0; i < n; ++i) groups[dsu.find(i)].push_back(i);
    std::vector<std::vector<int>> out;
    for (auto& kv : groups) {
        // sort roots by first member index
        out.push_back(std::move(kv.second));
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.front() < b.front(); });
    return out;
}

// ---------------------------------------------------------------------------
// Table fragment merging
// ---------------------------------------------------------------------------

std::string strip_tags(const std::string& s) {
    std::string out;
    bool in_tag = false;
    for (char c : s) {
        if (c == '<') in_tag = true;
        else if (c == '>') in_tag = false;
        else if (!in_tag) out += c;
    }
    return out;
}

std::string row_key(const std::string& tr_html) {
    std::string txt = strip_tags(tr_html);
    // fullwidth->ASCII for FF01..FF5E
    for (char& c : txt) {
        // operate on UTF-8 bytes: EF BC 81..EF BD 9E map; do byte-level:
        (void)c;
    }
    // Do the width fold on code points via UTF-8 decode.
    std::string folded;
    for (std::size_t i = 0; i < txt.size();) {
        unsigned char c = static_cast<unsigned char>(txt[i]);
        if (c < 0x80) { folded += txt[i++]; continue; }
        int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        if (i + len > txt.size()) { folded += txt[i++]; continue; }
        std::uint32_t cp = 0;
        if (len == 3) {
            cp = ((c & 0x0F) << 12) |
                 ((static_cast<unsigned char>(txt[i+1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(txt[i+2]) & 0x3F);
        } else {
            cp = c; // leave multibyte unchanged for len!=3 (FF range is 3-byte)
        }
        if (cp >= 0xFF01 && cp <= 0xFF5E) {
            cp -= 0xFEE0;
            folded += static_cast<char>(cp);
        } else {
            folded.append(txt, i, len);
        }
        i += len;
    }
    // ncells = count of <td / <th (icase)
    int ncells = 0;
    for (std::size_t i = 0; i + 3 <= folded.size(); ++i) {
        if (folded[i] == '<' &&
            (iequals_at(folded, i + 1, "td") || iequals_at(folded, i + 1, "th"))) {
            // ensure word boundary: next char not alpha
            const char n = (i + 3 < folded.size()) ? folded[i + 3] : '\0';
            if (!(std::isalpha(static_cast<unsigned char>(n)))) ++ncells;
            i += 2;
        }
    }
    // ''.join(txt.split()).lower()
    std::string compact;
    bool ws = false;
    for (char c : folded) {
        if (ascii_is_space(c)) { ws = true; continue; }
        if (ws) { /* skip */ }
        ws = false;
        compact += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    // Wait: Python removes ALL whitespace, not collapse. Fix: build without ws.
    std::string nospace;
    for (char c : folded) {
        if (!ascii_is_space(c)) nospace += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    (void)compact;
    return std::to_string(ncells) + "\x1f" + nospace;
}

// TR_RE = <tr\b[^>]*>.*?</tr> icase dotall
std::vector<std::pair<std::size_t, std::size_t>> find_trs(const std::string& s) {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (std::size_t i = 0; i + 3 < s.size(); ++i) {
        if (s[i] != '<') continue;
        if (!iequals_at(s, i + 1, "tr")) continue;
        const char n = s[i + 3];
        if (std::isalnum(static_cast<unsigned char>(n)) || n == '_') continue;
        // <tr\b[^>]*>  -- find '>' 
        std::size_t gt = s.find('>', i + 3);
        if (gt == std::string::npos) break;
        const std::string close = "</tr>";
        std::size_t end = std::string::npos;
        // search icase for </tr>
        for (std::size_t j = gt + 1; j + 5 <= s.size(); ++j) {
            if (iequals_at(s, j, close.c_str())) { end = j + 5; break; }
        }
        if (end == std::string::npos) continue;
        out.emplace_back(i, end);
        i = end - 1;
    }
    return out;
}

std::string merge_table_fragments(const std::vector<std::string>& frags_in) {
    std::vector<std::string> frags;
    for (auto& f : frags_in) {
        std::string t = py_strip(f);
        if (!t.empty()) frags.push_back(t);
    }
    if (frags.size() <= 1) return frags.empty() ? "" : frags[0];
    auto trs0 = find_trs(frags[0]);
    if (trs0.empty()) {
        std::string joined;
        for (std::size_t i = 0; i < frags.size(); ++i) {
            if (i) joined += "\n\n";
            joined += frags[i];
        }
        return joined;
    }
    std::vector<std::string> base_rows;
    for (auto& r : trs0) base_rows.push_back(frags[0].substr(r.first, r.second - r.first));
    std::vector<std::string> base_keys;
    for (auto& r : base_rows) base_keys.push_back(row_key(r));
    std::vector<std::string> out_rows = base_rows;
    std::vector<std::string> extra;
    for (std::size_t fi = 1; fi < frags.size(); ++fi) {
        auto trs = find_trs(frags[fi]);
        if (trs.empty()) {
            extra.push_back(py_strip(frags[fi]));
            continue;
        }
        std::vector<std::string> rows;
        for (auto& r : trs) rows.push_back(frags[fi].substr(r.first, r.second - r.first));
        int skip = 0;
        const int max_head = std::min<int>(5, static_cast<int>(rows.size()));
        for (int r = 0; r < max_head; ++r) {
            if (skip < static_cast<int>(base_keys.size()) &&
                row_key(rows[r]) == base_keys[skip]) {
                ++skip;
            } else break;
        }
        for (int r = skip; r < static_cast<int>(rows.size()); ++r) out_rows.push_back(rows[r]);
    }
    // TABLE_OPEN_RE on frags[0]
    std::string table_open = "<table>";
    for (std::size_t i = 0; i + 6 < frags[0].size(); ++i) {
        if (frags[0][i] == '<' && iequals_at(frags[0], i + 1, "table")) {
            const char n = frags[0][i + 6];
            if (!(std::isalnum(static_cast<unsigned char>(n)) || n == '_')) {
                std::size_t gt = frags[0].find('>', i);
                if (gt != std::string::npos) {
                    table_open = frags[0].substr(i, gt - i + 1);
                    break;
                }
            }
        }
    }
    std::string merged = table_open;
    for (auto& r : out_rows) merged += r;
    merged += "</table>";
    if (!extra.empty()) {
        merged += "\n\n";
        for (std::size_t i = 0; i < extra.size(); ++i) {
            if (i) merged += "\n\n";
            merged += extra[i];
        }
    }
    return merged;
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

int scale_coord(int v) { return std::max(0, std::min(1000, v)); }

std::vector<std::string> render_blocks(const std::vector<MdBlock>& blocks,
                                       const std::vector<std::vector<int>>& groups) {
    std::vector<std::string> items;
    for (const auto& members : groups) {
        const MdBlock& head = blocks[members.front()];
        const std::string base = (head.label == "__raw__") ? "__raw__" : base_type(head.label);
        std::vector<std::string> contents;
        for (int k : members) {
            const std::string& c = blocks[k].content;
            if (!c.empty() && !noise_content().count(to_lower(c))) contents.push_back(c);
        }
        if (base == "__raw__") {
            if (!contents.empty()) items.push_back(contents.front());
            continue;
        }
        if (image_labels().count(base)) {
            if (!head.bbox.empty()) {
                items.push_back("![](page" + std::to_string(head.page) + "_" +
                    std::to_string(scale_coord(head.bbox[0])) + "_" +
                    std::to_string(scale_coord(head.bbox[1])) + "_" +
                    std::to_string(scale_coord(head.bbox[2])) + "_" +
                    std::to_string(scale_coord(head.bbox[3])) + ".jpg)");
            }
            if (!contents.empty()) items.push_back(contents.front());
            continue;
        }
        if (contents.empty()) continue;
        // DROP_LABELS is empty in upstream
        if (base == "title") {
            const int lv = std::max(1, head.has_level ? head.level : 1);
            std::string joined;
            for (auto& c : contents) joined += c;
            if (py_strip(remove_stray_tokens(joined)).empty()) continue;
            items.push_back(std::string(lv, '#') + " " + joined);
            continue;
        }
        if (base == "table") {
            if (contents.size() > 1) {
                items.push_back(merge_table_fragments(contents));
            } else {
                items.push_back(contents.front());
            }
            continue;
        }
        std::string joined;
        for (auto& c : contents) joined += c;
        items.push_back(joined);
    }
    return items;
}

int head_level_of(const std::string& item) {
    std::size_t i = item.find_first_not_of(" \t\n\r");
    if (i == std::string::npos || item[i] != '#') return 0;
    int n = 0;
    while (i < item.size() && item[i] == '#') { ++n; ++i; }
    return n;
}

bool is_heading_item(const std::string& item) {
    std::size_t i = item.find_first_not_of(" \t\n\r");
    return i != std::string::npos && item[i] == '#';
}

std::string heading_body(const std::string& item, int level) {
    std::size_t i = item.find_first_not_of(" \t\n\r");
    i += level;
    while (i < item.size() && ascii_is_space(item[i])) ++i;
    return item.substr(i);
}

std::vector<std::string> single_root_titles(std::vector<std::string> items) {
    std::vector<int> idxs;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (is_heading_item(items[i])) idxs.push_back(static_cast<int>(i));
    }
    if (idxs.size() <= 1) return items;
    std::vector<int> levels;
    int min_lv = 1 << 30;
    for (int i : idxs) {
        int lv = head_level_of(items[i]);
        levels.push_back(lv);
        min_lv = std::min(min_lv, lv);
    }
    int count_min = 0;
    for (int lv : levels) if (lv == min_lv) ++count_min;
    if (count_min <= 1) return items;
    const int first_lv = levels.front();
    for (std::size_t k = 0; k < idxs.size(); ++k) {
        const int i = idxs[k];
        std::string body = heading_body(items[i], levels[k]);
        const int new_lv = (k == 0) ? 1 : std::max(2, levels[k] - first_lv + 2);
        items[i] = std::string(new_lv, '#') + " " + body;
    }
    return items;
}

std::vector<std::string> fold_head_ws(std::vector<std::string> items) {
    for (auto& it : items) {
        if (!is_heading_item(it)) continue;
        std::size_t i = it.find_first_not_of(" \t\n\r");
        int n = 0;
        while (i + n < it.size() && it[i + n] == '#') ++n;
        std::string body = it.substr(i + n);
        // re.sub(r'\s+', ' ', body).strip()
        std::string folded;
        bool in_ws = true; // leading -> strip
        for (char c : body) {
            if (ascii_is_space(c)) {
                if (!in_ws) { folded += ' '; in_ws = true; }
            } else {
                folded += c;
                in_ws = false;
            }
        }
        while (!folded.empty() && folded.back() == ' ') folded.pop_back();
        it = it.substr(0, i) + std::string(n, '#') + " " + folded;
    }
    return items;
}

std::vector<std::string> drop_empty_heads(std::vector<std::string> items) {
    std::vector<std::string> out;
    for (auto& it : items) {
        if (is_heading_item(it)) {
            int lv = head_level_of(it);
            if (py_strip(heading_body(it, lv)).empty()) continue;
        }
        out.push_back(it);
    }
    return out;
}

// _fix_span_attrs
std::string fix_span_attrs(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        // match colspan|rowspan = "..." (icase)
        bool matched = false;
        for (const char* name : {"colspan", "rowspan"}) {
            const std::size_t nl = std::strlen(name);
            if (i + nl <= text.size() && iequals_at(text, i, name)) {
                // word boundary before: not alpha/digit/_
                if (i > 0) {
                    const char prev = text[i - 1];
                    if (std::isalnum(static_cast<unsigned char>(prev)) || prev == '_') continue;
                }
                std::size_t p = i + nl;
                p = skip_ws(text, p);
                if (p >= text.size() || text[p] != '=') continue;
                ++p;
                p = skip_ws(text, p);
                if (p >= text.size() || text[p] != '"') continue;
                const std::size_t vs = ++p;
                while (p < text.size() && text[p] != '"') ++p;
                if (p >= text.size()) continue;
                const std::string val = text.substr(vs, p - vs);
                // int(val) check
                bool is_int = !val.empty();
                std::size_t k = 0;
                if (k < val.size() && (val[k] == '-' || val[k] == '+')) ++k;
                if (k >= val.size()) is_int = false;
                for (; k < val.size(); ++k) {
                    if (!std::isdigit(static_cast<unsigned char>(val[k]))) { is_int = false; break; }
                }
                std::string replacement;
                if (is_int) {
                    replacement = std::string(name) + "=\"" + val + "\"";
                    // preserve original name case? Python returns m.group(0)
                    // which is original text — keep original name.
                    replacement = text.substr(i, nl) + "=\"" + val + "\"";
                } else {
                    // first \d+ in val else "1"
                    std::string num;
                    for (char c : val) {
                        if (std::isdigit(static_cast<unsigned char>(c))) { num += c; break; }
                    }
                    if (num.empty()) num = "1";
                    replacement = text.substr(i, nl) + "=\"" + num + "\"";
                }
                out += replacement;
                i = p; // skip closing quote
                matched = true;
                break;
            }
        }
        if (!matched) out += text[i];
    }
    return out;
}

// Remove lines consisting solely of a bbox list.
std::string drop_bbox_only_lines(const std::string& text) {
    std::istringstream in(text);
    std::string line, out;
    bool first = true;
    while (std::getline(in, line)) {
        if (!first) out += '\n';
        first = false;
        std::string t = py_strip(line);
        bool is_bbox_line = !t.empty() && t.front() == '[' && t.back() == ']';
        if (is_bbox_line) {
            // [\s*-?\d+\s*,\s*-?\d+\s*,\s*-?\d+\s*,\s*-?\d+\s*(,\s*-?\d+)*\s*]
            std::size_t p = 1;
            auto skip = [&]() { while (p < t.size() && ascii_is_space(t[p])) ++p; };
            auto num = [&]() -> bool {
                skip();
                if (p < t.size() && t[p] == '-') ++p;
                if (p >= t.size() || !std::isdigit(static_cast<unsigned char>(t[p]))) return false;
                while (p < t.size() && std::isdigit(static_cast<unsigned char>(t[p]))) ++p;
                return true;
            };
            auto comma = [&]() -> bool {
                skip();
                if (p < t.size() && (t[p] == ',' ||
                    (static_cast<unsigned char>(t[p]) == 0xEF && p + 2 < t.size() &&
                     static_cast<unsigned char>(t[p+1]) == 0xBC &&
                     static_cast<unsigned char>(t[p+2]) == 0x8C))) {
                    p += (t[p] == ',') ? 1 : 3;
                    return true;
                }
                return false;
            };
            bool ok = num();
            for (int i = 0; i < 3 && ok; ++i) ok = comma() && num();
            while (ok) {
                std::size_t save = p;
                if (comma() && num()) continue;
                p = save;
                break;
            }
            skip();
            if (ok && p < t.size() && t[p] == ']') {
                ++p;
                skip();
                ok = (p == t.size());
            } else ok = false;
            if (ok) continue; // drop line
        }
        out += line;
    }
    return out;
}

std::string collapse_blank_lines(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    int run = 0;
    for (char c : text) {
        if (c == '\n') {
            ++run;
            if (run <= 2) out += c;
        } else {
            run = 0;
            out += c;
        }
    }
    return out;
}

std::vector<std::string> split_blank_lines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && py_strip_empty(cur)) {
                out.push_back(cur);
                cur.clear();
            } else if (!cur.empty()) {
                // keep accumulating; blank line boundary is "\n\n"
            }
        }
    }
    (void)out;
    // Python str.split('\n\n') — implement directly.
    out.clear();
    std::size_t start = 0;
    while (true) {
        std::size_t pos = text.find("\n\n", start);
        if (pos == std::string::npos) { out.push_back(text.substr(start)); break; }
        out.push_back(text.substr(start, pos - start));
        start = pos + 2;
    }
    return out;
}

std::string join_double_newline(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) out += "\n\n";
        out += items[i];
    }
    return out;
}

std::string convert_impl(const std::string& raw) {
    std::string text = py_strip(raw);
    if (text.rfind("```markdown", 0) == 0) {
        text = py_strip(text.substr(11));
    }
    if (text.size() >= 3 && text.compare(text.size() - 3, 3, "```") == 0) {
        text = py_strip(text.substr(0, text.size() - 3));
    }
    auto blocks = parse_blocks(text);
    blocks = merge_adjacent_titles(std::move(blocks));
    auto groups = build_groups(blocks);
    auto items = render_blocks(blocks, groups);
    items = drop_empty_heads(std::move(items));
    items = fold_head_ws(std::move(items));
    text = join_double_newline(items);

    // literal replacements
    {
        std::string tmp;
        tmp.reserve(text.size());
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text.compare(i, 10, "\\coloneqq") == 0) { tmp += ":="; i += 9; }
            else if (text.compare(i, 10, "\\eqqcolon") == 0) { tmp += "=:"; i += 9; }
            else tmp += text[i];
        }
        text = std::move(tmp);
    }
    text = remove_stray_tokens(text);
    text = fix_span_attrs(text);
    text = drop_bbox_only_lines(text);
    // [ \t]+\n -> \n
    {
        std::string tmp;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if ((text[i] == ' ' || text[i] == '\t')) {
                std::size_t j = i;
                while (j < text.size() && (text[j] == ' ' || text[j] == '\t')) ++j;
                if (j < text.size() && text[j] == '\n') { i = j - 1; continue; }
                tmp.append(text, i, j - i);
                i = j - 1;
            } else tmp += text[i];
        }
        text = std::move(tmp);
    }
    text = collapse_blank_lines(text);
    text = py_strip(text);
    auto parts = split_blank_lines(text);
    parts = single_root_titles(std::move(parts));
    return join_double_newline(parts);
}

} // namespace

std::string convert_v2(const std::string& raw_text) {
    return convert_impl(raw_text);
}

std::string convert_v1(const std::string& raw_text) {
    // V1 has no layout markup; the markdown representation is the raw text.
    return raw_text;
}

} // namespace unlimitedocr::markdown
