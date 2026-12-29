#pragma once

#include <string>
#include "layout.hpp"

// Port of baidu/Unlimited-OCR utils/process_unlimitedOCR2.py: converts raw
// Unlimited-OCR-2 output into evaluation Markdown. V1 output may use the
// plain-text fallback.

namespace unlimitedocr::markdown {

std::string convert_v2(const std::string& raw_text);
std::string convert_v1(const std::string& raw_text);

} // namespace unlimitedocr::markdown
