#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "result.hpp"

namespace unlimitedocr::image {

struct ImageSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

enum class PixelFormat { RGB8, RGBA8, F16NCHW, F32NCHW };

struct Image {
    ImageSize size;
    PixelFormat format = PixelFormat::RGB8;
    std::vector<std::uint8_t> pixels; // RGB8: row-major HxWx3
};

// Decoded view handed to the native engine: contiguous [3,H,W] float16.
struct View {
    std::vector<std::uint16_t> pixels; // IEEE-754 binary16, NCHW
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t source_index = 0;
    bool local = false; // true = crop/local view, false = global view
};

// Loads a PNG/JPEG/WebP file, applies EXIF orientation and converts to RGB8.
Result<Image> load_image(const std::filesystem::path& path);

// Pillow-compatible preprocessing used by the upstream frontend:
// contain-resize into size x size (BICUBIC), pad centered with gray 127,
// normalize to [-1,1] and emit float16 NCHW.
Result<View> preprocess_view(const Image& image, std::uint32_t size,
                             std::uint32_t source_index = 0, bool local = false);

// gundam profile: dynamic aspect-ratio crop preprocessing.
struct CropGrid {
    std::uint32_t w = 1;
    std::uint32_t h = 1;
};

Result<std::vector<Image>> dynamic_preprocess(const Image& image,
                                              std::uint32_t image_size,
                                              std::uint32_t min_num,
                                              std::uint32_t max_num,
                                              CropGrid& grid_out);

bool supported_extension(const std::string& path);

} // namespace unlimitedocr::image
