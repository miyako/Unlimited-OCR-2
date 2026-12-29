#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "result.hpp"
#include "model.hpp"
#include "image.hpp"
#include "tokenizer.hpp"
#include "engine.hpp"

// Port of unlimitedocr_c.frontend: prompt construction, visual-placeholder
// accounting and prepared-request assembly.

namespace unlimitedocr::frontend {

constexpr std::int32_t kBosTokenId = 0;
constexpr std::int32_t kEosTokenId = 1;
constexpr std::int32_t kPadTokenId = 2;
constexpr std::int32_t kImageTokenId = 128815;
constexpr std::int32_t kBpeVocabSize = 128000;
constexpr std::int32_t kModelVocabSize = 129280;
constexpr std::int32_t kV2PageTokenId = 128827;
constexpr std::uint32_t kGlobalViewSize = 1024;
constexpr std::uint32_t kLocalViewSize = 640;
constexpr std::uint32_t kPatchSize = 16;
constexpr std::uint32_t kDownsampleRatio = 4;
constexpr std::uint32_t kMaxLength = 32768;
constexpr std::uint32_t kV2MaxLength = 131072;

inline constexpr const char* kSinglePrompt = "<image>document parsing.";
inline constexpr const char* kMultiPrompt = "<image>Multi page parsing.";
inline constexpr const char* kV2Prompt = "<PAGE><image>Multi page parsing.";

struct Preset {
    std::string name;
    std::uint32_t base_size;
    std::uint32_t image_size;
    bool crop_mode;
};

const Preset& preset_gundam();
const Preset& preset_base();
Result<const Preset*> resolve_preset(const std::string& name);

std::uint32_t global_visual_token_count(std::uint32_t image_size = kGlobalViewSize);
std::uint32_t crop_visual_token_count(std::uint32_t grid_w, std::uint32_t grid_h);
std::uint32_t local_queries(std::uint32_t image_size = kLocalViewSize);

std::string render_prompt(const std::string& prompt);

struct PreparedDocument {
    inference::PreparedRequest request;
    std::vector<image::View> views; // owned pixel storage; request.views points into these
    std::string rendered_prompt;
    std::uint32_t crop_grid_w = 1;
    std::uint32_t crop_grid_h = 1;
    std::string mode;
};

// prepare_image: single image, preset profile, model family.
Result<PreparedDocument> prepare_image(const image::Image& image,
                                       model::ModelFamily family,
                                       const Preset& preset,
                                       const inference::Tokenizer& tokenizer,
                                       const std::string& prompt,
                                       std::uint32_t max_new_tokens,
                                       std::uint32_t max_length = kMaxLength);

// prepare_pages: ordered global 1024px views for one bounded document window.
// For v2 `pages` may include one lookahead page; owned_pages/lookahead are
// handled by the caller through Engine::document_window.
Result<PreparedDocument> prepare_pages(const std::vector<image::Image>& pages,
                                       model::ModelFamily family,
                                       const inference::Tokenizer& tokenizer,
                                       const std::string& prompt,
                                       std::uint32_t max_new_tokens,
                                       std::uint32_t max_length = kMaxLength);

} // namespace unlimitedocr::frontend
