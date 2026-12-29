// Port of unlimitedocr_c.frontend: preset resolution, prompt rendering,
// visual-placeholder accounting and prepared-request assembly.
#include "unlimitedocr/frontend.hpp"

#include <algorithm>
#include <cstring>

namespace unlimitedocr::frontend {

const Preset& preset_gundam() {
    static const Preset p{"gundam", kGlobalViewSize, kLocalViewSize, true};
    return p;
}
const Preset& preset_base() {
    static const Preset p{"base", kGlobalViewSize, kGlobalViewSize, false};
    return p;
}

Result<const Preset*> resolve_preset(const std::string& name) {
    if (name == "gundam") return Result<const Preset*>::success(&preset_gundam());
    if (name == "base") return Result<const Preset*>::success(&preset_base());
    return make_error<const Preset*>(ErrorCode::InvalidArgument,
                                     "unknown preset: " + name);
}

std::uint32_t local_queries(std::uint32_t image_size) {
    return ((image_size / kPatchSize) + kDownsampleRatio - 1) / kDownsampleRatio;
}

std::uint32_t global_visual_token_count(std::uint32_t image_size) {
    const std::uint32_t q = local_queries(image_size);
    return (q + 1) * q + 1;
}

std::uint32_t crop_visual_token_count(std::uint32_t grid_w, std::uint32_t grid_h) {
    if (grid_w == 0 || grid_h == 0) return 0;
    if (grid_w == 1 && grid_h == 1) {
        return global_visual_token_count(kGlobalViewSize);
    }
    const std::uint32_t lq = local_queries(kLocalViewSize);
    return (lq * grid_w + 1) * (lq * grid_h) +
           global_visual_token_count(kGlobalViewSize);
}

std::string render_prompt(const std::string& prompt) {
    // format_messages_plain strips each message and joins them; the plain
    // chat template has an empty system template, so the rendered prompt is
    // the stripped user content.
    const auto first = prompt.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = prompt.find_last_not_of(" \t\r\n");
    return prompt.substr(first, last - first + 1);
}

namespace {

constexpr const char* kImageToken = "<image>";
constexpr std::size_t kImageTokenLen = 7;

std::uint32_t count_occurrences(const std::string& haystack,
                                const std::string& needle) {
    std::uint32_t count = 0;
    std::size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

// _build_token_sequence: split the rendered prompt on "<image>", encode text
// segments, splice IMAGE_TOKEN_ID placeholders, prepend BOS.
Result<inference::PreparedRequest> build_token_sequence(
    const inference::Tokenizer& tokenizer, const std::string& rendered_prompt,
    const std::vector<std::uint32_t>& visual_counts) {
    std::vector<std::string> splits;
    std::size_t start = 0, pos;
    while ((pos = rendered_prompt.find(kImageToken, start)) != std::string::npos) {
        splits.push_back(rendered_prompt.substr(start, pos - start));
        start = pos + kImageTokenLen;
    }
    splits.push_back(rendered_prompt.substr(start));
    if (splits.size() - 1 != visual_counts.size()) {
        return make_error<inference::PreparedRequest>(
            ErrorCode::InvalidRequest,
            "prompt has " + std::to_string(splits.size() - 1) +
                " <image> placeholders but " + std::to_string(visual_counts.size()) +
                " visual spans were provided");
    }

    inference::PreparedRequest request;
    auto append_text = [&](const std::string& text) -> Result<bool> {
        auto enc = tokenizer.encode(text, false);
        if (!enc.ok()) {
            return make_error<bool>(ErrorCode::TokenizerFailed, enc.error.message);
        }
        for (auto id : enc.value.value()) {
            request.input_ids.push_back(id);
            request.image_mask.push_back(0);
        }
        return Result<bool>::success(true);
    };
    for (std::size_t i = 0; i + 1 < splits.size(); ++i) {
        auto r = append_text(splits[i]);
        if (!r.ok()) return make_error<inference::PreparedRequest>(r.error.code, r.error.message, r.error.details, r.error.retryable);
        for (std::uint32_t n = 0; n < visual_counts[i]; ++n) {
            request.input_ids.push_back(kImageTokenId);
            request.image_mask.push_back(1);
        }
    }
    auto tail = append_text(splits.back());
    if (!tail.ok()) return make_error<inference::PreparedRequest>(tail.error.code, tail.error.message, tail.error.details, tail.error.retryable);

    request.input_ids.insert(request.input_ids.begin(), kBosTokenId);
    request.image_mask.insert(request.image_mask.begin(), 0);
    return Result<inference::PreparedRequest>::success(std::move(request));
}

// _max_new_tokens_from_total
std::uint32_t max_new_tokens_from_total(std::uint32_t max_length,
                                        std::uint32_t prompt_tokens,
                                        std::uint32_t explicit_max_new) {
    if (explicit_max_new != UINT32_MAX) return explicit_max_new;
    if (max_length < prompt_tokens) return 0;
    return max_length - prompt_tokens;
}

Result<bool> validate_prompt(model::ModelFamily family,
                              const std::string& prompt, std::uint32_t n_images) {
    if (family != model::ModelFamily::UnlimitedOCRV2) return Result<bool>::success(true);
    if (n_images == 1) {
        if (count_occurrences(prompt, "<PAGE>") != 1 ||
            prompt.find("<PAGE><image>") == std::string::npos) {
            return make_error<bool>(ErrorCode::InvalidRequest,
                                    "v2 single-page prompts require one <PAGE><image> pair");
        }
    } else {
        if (count_occurrences(prompt, "<PAGE>") != n_images ||
            count_occurrences(prompt, "<PAGE><image>") != n_images) {
            return make_error<bool>(ErrorCode::InvalidRequest,
                                    "v2 multi-page prompts require one <PAGE><image> pair per image");
        }
    }
    return Result<bool>::success(true);
}

} // namespace

Result<PreparedDocument> prepare_image(const image::Image& image,
                                       model::ModelFamily family,
                                       const Preset& preset,
                                       const inference::Tokenizer& tokenizer,
                                       const std::string& prompt_in,
                                       std::uint32_t max_new_tokens,
                                       std::uint32_t max_length) {
    std::string prompt = prompt_in.empty()
        ? (family == model::ModelFamily::UnlimitedOCRV2 ? kV2Prompt : kSinglePrompt)
        : prompt_in;
    auto pv = validate_prompt(family, prompt, 1);
    if (!pv.ok()) return make_error<PreparedDocument>(pv.error.code, pv.error.message, pv.error.details, pv.error.retryable);
    const std::string rendered = render_prompt(prompt);

    std::vector<image::View> views;
    image::CropGrid grid;
    std::uint32_t visual_count = 0;
    if (preset.crop_mode) {
        if (image.size.width <= kLocalViewSize && image.size.height <= kLocalViewSize) {
            grid = {1, 1};
        } else {
            const std::uint32_t max_num = family == model::ModelFamily::UnlimitedOCRV2 ? 16 : 32;
            auto crops = image::dynamic_preprocess(image, preset.image_size, 2, max_num, grid);
            if (!crops.ok()) return make_error<PreparedDocument>(crops.error.code, crops.error.message, crops.error.details, crops.error.retryable);
            if (grid.w > 1 || grid.h > 1) {
                views.reserve(crops.value.value().size() + 1);
                for (std::uint32_t i = 0; i < crops.value.value().size(); ++i) {
                    auto v = image::preprocess_view(crops.value.value()[i], preset.image_size, 0, true);
                    if (!v.ok()) return make_error<PreparedDocument>(v.error.code, v.error.message, v.error.details, v.error.retryable);
                    views.push_back(std::move(v.value.value()));
                }
            }
        }
        auto gv = image::preprocess_view(image, preset.base_size, 0, false);
        if (!gv.ok()) return make_error<PreparedDocument>(gv.error.code, gv.error.message, gv.error.details, gv.error.retryable);
        views.push_back(std::move(gv.value.value()));
        visual_count = crop_visual_token_count(grid.w, grid.h);
    } else {
        // base preset: single global view at image_size (1024 > 640 so the
        // Python path passes the original image to ImageOps.pad).
        auto gv = image::preprocess_view(image, preset.image_size, 0, false);
        if (!gv.ok()) return make_error<PreparedDocument>(gv.error.code, gv.error.message, gv.error.details, gv.error.retryable);
        views.push_back(std::move(gv.value.value()));
        visual_count = global_visual_token_count(preset.image_size);
    }

    auto seq = build_token_sequence(tokenizer, rendered, {visual_count});
    if (!seq.ok()) return make_error<PreparedDocument>(seq.error.code, seq.error.message, seq.error.details, seq.error.retryable);
    seq.value.value().max_new_tokens =
        max_new_tokens_from_total(max_length,
                                  static_cast<std::uint32_t>(seq.value.value().input_ids.size()),
                                  max_new_tokens);

    PreparedDocument doc;
    doc.crop_grid_w = grid.w;
    doc.crop_grid_h = grid.h;
    doc.mode = preset.name;
    doc.rendered_prompt = rendered;
    doc.views = std::move(views);
    doc.request = std::move(seq.value.value());
    doc.request.crop_grid_w = grid.w;
    doc.request.crop_grid_h = grid.h;
    // Fill view pointers after the owning vector is final.
    doc.request.views.reserve(doc.views.size());
    for (const auto& v : doc.views) {
        doc.request.views.push_back({v.pixels.data(), v.width, v.height, v.local});
    }
    return Result<PreparedDocument>::success(std::move(doc));
}

Result<PreparedDocument> prepare_pages(const std::vector<image::Image>& pages,
                                       model::ModelFamily family,
                                       const inference::Tokenizer& tokenizer,
                                       const std::string& prompt_in,
                                       std::uint32_t max_new_tokens,
                                       std::uint32_t max_length) {
    if (pages.empty()) {
        return make_error<PreparedDocument>(ErrorCode::InvalidRequest,
                                            "prepare_pages requires at least one image");
    }
    const std::uint32_t image_size = kGlobalViewSize;
    std::string prompt = prompt_in;
    if (prompt.empty()) {
        if (family == model::ModelFamily::UnlimitedOCRV2) {
            prompt = "";
            for (std::size_t i = 0; i < pages.size(); ++i) prompt += "<PAGE><image>";
            prompt += "Multi page parsing.";
        } else {
            prompt = kMultiPrompt;
        }
    }
    auto pv = validate_prompt(family, prompt, static_cast<std::uint32_t>(pages.size()));
    if (!pv.ok()) return make_error<PreparedDocument>(pv.error.code, pv.error.message, pv.error.details, pv.error.retryable);
    const std::string rendered = render_prompt(prompt);

    PreparedDocument doc;
    doc.mode = "multi-page-base";
    doc.crop_grid_w = 1;
    doc.crop_grid_h = 1;
    doc.rendered_prompt = rendered;
    doc.views.reserve(pages.size());
    for (std::uint32_t i = 0; i < pages.size(); ++i) {
        auto v = image::preprocess_view(pages[i], image_size, i, false);
        if (!v.ok()) return make_error<PreparedDocument>(v.error.code, v.error.message, v.error.details, v.error.retryable);
        doc.views.push_back(std::move(v.value.value()));
    }
    const std::uint32_t per_page = global_visual_token_count(image_size);
    std::vector<std::uint32_t> visual_counts;
    if (family == model::ModelFamily::UnlimitedOCRV2) {
        visual_counts.assign(pages.size(), per_page);
    } else {
        visual_counts = {per_page * static_cast<std::uint32_t>(pages.size())};
    }
    auto seq = build_token_sequence(tokenizer, rendered, visual_counts);
    if (!seq.ok()) return make_error<PreparedDocument>(seq.error.code, seq.error.message, seq.error.details, seq.error.retryable);
    seq.value.value().max_new_tokens =
        max_new_tokens_from_total(max_length,
                                  static_cast<std::uint32_t>(seq.value.value().input_ids.size()),
                                  max_new_tokens);
    doc.request = std::move(seq.value.value());
    doc.request.crop_grid_w = 1;
    doc.request.crop_grid_h = 1;
    doc.request.views.reserve(doc.views.size());
    for (const auto& v : doc.views) {
        doc.request.views.push_back({v.pixels.data(), v.width, v.height, v.local});
    }
    return Result<PreparedDocument>::success(std::move(doc));
}

} // namespace unlimitedocr::frontend
