#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "result.hpp"

// Port of unlimitedocr_c.parsing: strict parsing of Unlimited-OCR v1/v2
// layout output into immutable typed records. Content is verbatim.

namespace unlimitedocr::document {

struct BBox {
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0; // normalized [0,1], top-left origin
};

struct Block {
    std::string kind;      // normalized category (may be "unknown")
    std::string label;     // original upstream label, verbatim
    std::optional<std::uint32_t> heading_level;
    std::optional<BBox> bbox;
    std::string content;   // original block content
    bool merge_previous = false;
};

struct Page {
    std::uint32_t page_number = 0;
    std::vector<Block> blocks;
    std::string raw_text;
};

struct Document {
    std::string document_id;
    std::string model;
    std::vector<Page> pages;
    std::string raw_text;
    std::string markdown;
    bool complete = false;
};

class OCRParseError : public std::exception {
public:
    OCRParseError(std::string message, std::size_t offset)
        : message_(std::move(message)), offset_(offset) {}
    const char* what() const noexcept override { return message_.c_str(); }
    std::size_t offset() const { return offset_; }
    std::string message() const { return message_; }
private:
    std::string message_;
    std::size_t offset_;
};

// Parses raw generate() output from v1 or v2. Throws OCRParseError on
// malformed/unsupported layout syntax. Never discards raw content.
Result<Document> parse_ocr(const std::string& text, std::string document_id = {},
                           std::string model = {});

} // namespace unlimitedocr::document
