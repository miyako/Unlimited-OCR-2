// Image loading and Pillow-compatible preprocessing for the Unlimited-OCR
// frontend. Ports the relevant semantics of:
//   PIL.Image.open + ImageOps.exif_transpose + convert("RGB")
//   PIL.Image.resize (BICUBIC, src/libImaging/Resample.c, 8bpc path)
//   PIL.ImageOps.contain / pad
//   numpy float32 -> float16 conversion in preprocess_view
#include "unlimitedocr/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>

#define STB_IMAGE_IMPLEMENTATION
#include "stb/stb_image.h"

namespace unlimitedocr::image {
namespace {

constexpr std::int32_t kPrecisionBits = 22; // Pillow PRECISION_BITS = 32-8-2
constexpr double kBicubicSupport = 2.0;

double bicubic_filter(double x) {
    constexpr double a = -0.5;
    if (x < 0.0) x = -x;
    if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
    if (x < 2.0) return (((x - 5.0) * x + 8.0) * x - 4.0) * a;
    return 0.0;
}

struct Coeffs {
    std::vector<std::int32_t> bounds; // 2 entries per output pixel: xmin, count
    std::vector<std::int32_t> k;      // ksize fixed-point weights per output
    std::uint32_t ksize = 0;
};

// Pillow precompute_coeffs() + normalize_coeffs_8bpc(), in_size -> out_size.













static Coeffs precompute_coeffs(std::uint32_t in_size, std::uint32_t out_size) {
    // Pillow: filterscale = scale = inSize / outSize; support scaled when > 1.
    const double scale = static_cast<double>(in_size) / static_cast<double>(out_size);
    double filterscale = scale;
    if (filterscale < 1.0) filterscale = 1.0;
    const double support = kBicubicSupport * filterscale;
    const std::uint32_t ksize =
        static_cast<std::uint32_t>(std::ceil(support)) * 2 + 1;

    Coeffs out;
    out.ksize = ksize;
    out.bounds.resize(static_cast<std::size_t>(out_size) * 2);
    std::vector<double> weights(static_cast<std::size_t>(out_size) * ksize, 0.0);
    const double inv_filterscale = 1.0 / filterscale;

    for (std::uint32_t xx = 0; xx < out_size; ++xx) {
        const double center = (xx + 0.5) * scale; // in0 == 0
        int xmin = static_cast<int>(center - support + 0.5);
        if (xmin < 0) xmin = 0;
        int xmax = static_cast<int>(center + support + 0.5);
        if (xmax > static_cast<int>(in_size)) xmax = static_cast<int>(in_size);
        const int count = xmax - xmin;
        double ww = 0.0;
        double* k = &weights[static_cast<std::size_t>(xx) * ksize];
        for (int x = 0; x < count; ++x) {
            const double w = bicubic_filter(
                (x + xmin - center + 0.5) * inv_filterscale);
            k[x] = w;
            ww += w;
        }
        if (ww != 0.0) {
            for (int x = 0; x < count; ++x) k[x] /= ww;
        }
        out.bounds[xx * 2] = xmin;
        out.bounds[xx * 2 + 1] = count;
    }

    // normalize_coeffs_8bpc: fixed-point with PRECISION_BITS, half away from
    // zero via the (int)(±0.5 + w * 2^PRECISION_BITS) truncation idiom.
    const double scale_fp = static_cast<double>(1 << kPrecisionBits);
    out.k.resize(static_cast<std::size_t>(out_size) * ksize);
    for (std::size_t i = 0; i < out.k.size(); ++i) {
        const double w = weights[i];
        out.k[i] = static_cast<std::int32_t>(
            w < 0.0 ? -0.5 + w * scale_fp : 0.5 + w * scale_fp);
    }
    return out;
}

// clip8(): the fixed-point accumulator already carries a +0.5 rounding
// offset; shift right by PRECISION_BITS (arithmetic) and clamp to [0,255].
inline std::uint8_t clip8(std::int64_t v) {
    v >>= kPrecisionBits;
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<std::uint8_t>(v);
}

// _ImagingResampleHorizontal_8bpc / _ImagingResampleVertical_8bpc for RGB
// triplets. Pillow stores RGB as 4 bytes/pixel (RGBX); the math is identical
// per channel, so a 3-channel buffer is equivalent.
using RgbImage = std::vector<std::uint8_t>; // H*W*3 row-major

RgbImage resample_horizontal(const RgbImage& in, std::uint32_t in_w,
                             std::uint32_t in_h, std::uint32_t out_w,
                             const Coeffs& cx, std::uint32_t y0,
                             std::uint32_t y1) {
    const std::uint32_t rows = y1 - y0;
    RgbImage out(static_cast<std::size_t>(rows) * out_w * 3);
    const std::int32_t rounding = 1 << (kPrecisionBits - 1);
    for (std::uint32_t yy = 0; yy < rows; ++yy) {
        const std::uint8_t* line_in = in.data() +
            (static_cast<std::size_t>(yy + y0) * in_w) * 3;
        std::uint8_t* line_out = out.data() + static_cast<std::size_t>(yy) * out_w * 3;
        for (std::uint32_t xx = 0; xx < out_w; ++xx) {
            const int xmin = cx.bounds[xx * 2];
            const int xmax = cx.bounds[xx * 2 + 1];
            const std::int32_t* k = &cx.k[static_cast<std::size_t>(xx) * cx.ksize];
            std::int64_t ss0 = rounding, ss1 = rounding, ss2 = rounding;
            for (int x = 0; x < xmax; ++x) {
                const std::uint8_t* px = line_in + static_cast<std::size_t>(x + xmin) * 3;
                const std::int32_t w = k[x];
                ss0 += static_cast<std::int64_t>(px[0]) * w;
                ss1 += static_cast<std::int64_t>(px[1]) * w;
                ss2 += static_cast<std::int64_t>(px[2]) * w;
            }
            std::uint8_t* dst = line_out + static_cast<std::size_t>(xx) * 3;
            dst[0] = clip8(ss0);
            dst[1] = clip8(ss1);
            dst[2] = clip8(ss2);
        }
    }
    return out;
}

RgbImage resample_vertical(const RgbImage& in, std::uint32_t in_w,
                           std::uint32_t in_h, std::uint32_t out_h,
                           const Coeffs& cy) {
    RgbImage out(static_cast<std::size_t>(out_h) * in_w * 3);
    const std::int32_t rounding = 1 << (kPrecisionBits - 1);
    for (std::uint32_t yy = 0; yy < out_h; ++yy) {
        const int ymin = cy.bounds[yy * 2];
        const int ymax = cy.bounds[yy * 2 + 1];
        const std::int32_t* k = &cy.k[static_cast<std::size_t>(yy) * cy.ksize];
        std::uint8_t* line_out = out.data() + static_cast<std::size_t>(yy) * in_w * 3;
        for (std::uint32_t xx = 0; xx < in_w; ++xx) {
            std::int64_t ss0 = rounding, ss1 = rounding, ss2 = rounding;
            for (int y = 0; y < ymax; ++y) {
                const std::uint8_t* px = in.data() +
                    (static_cast<std::size_t>(y + ymin) * in_w + xx) * 3;
                const std::int32_t w = k[y];
                ss0 += static_cast<std::int64_t>(px[0]) * w;
                ss1 += static_cast<std::int64_t>(px[1]) * w;
                ss2 += static_cast<std::int64_t>(px[2]) * w;
            }
            std::uint8_t* dst = line_out + static_cast<std::size_t>(xx) * 3;
            dst[0] = clip8(ss0);
            dst[1] = clip8(ss1);
            dst[2] = clip8(ss2);
        }
    }
    return out;
}

// PIL.Image.resize(size, resample=BICUBIC) for RGB images.
RgbImage resize_rgb(const RgbImage& in, std::uint32_t in_w, std::uint32_t in_h,
                    std::uint32_t out_w, std::uint32_t out_h) {
    if (out_w == in_w && out_h == in_h) return in;
    const bool need_h = out_w != in_w;
    const bool need_v = out_h != in_h;
    // Pillow: vertical pass first only when height shrink dominates
    // ((in_h - out_h) > 0 && (in_h - out_h) > (in_w - out_w) * 2).
    const bool vertical_first =
        (static_cast<std::int64_t>(in_h) > out_h) &&
        (static_cast<std::int64_t>(in_h) - out_h) >
            (static_cast<std::int64_t>(in_w) - out_w) * 2;

    Coeffs cx, cy;
    if (need_v) cy = precompute_coeffs(in_h, out_h);
    if (need_h) cx = precompute_coeffs(in_w, out_w);

    const RgbImage* current = &in;
    std::uint32_t cur_w = in_w, cur_h = in_h;
    RgbImage temp;
    std::uint32_t temp_w = 0, temp_h = 0;

    auto run_horizontal = [&](std::uint32_t y0, std::uint32_t y1) {
        temp = resample_horizontal(*current, cur_w, cur_h, out_w, cx, y0, y1);
        temp_w = out_w;
        temp_h = y1 - y0;
    };
    auto run_vertical = [&]() {
        temp = resample_vertical(*current, cur_w, cur_h, out_h, cy);
        temp_w = cur_w;
        temp_h = out_h;
    };

    if (!vertical_first) {
        if (need_h) {
            // Pillow restricts the horizontal pass to the rows the vertical
            // pass will actually read (ybox_first..ybox_last) as an
            // optimization; restricting changes nothing numerically, so run
            // the full height for simplicity.
            run_horizontal(0, cur_h);
            current = &temp; cur_w = temp_w; cur_h = temp_h;
        }
        if (need_v) {
            run_vertical();
            current = &temp; cur_w = temp_w; cur_h = temp_h;
        }
    } else {
        if (need_v) {
            run_vertical();
            current = &temp; cur_w = temp_w; cur_h = temp_h;
        }
        if (need_h) {
            run_horizontal(0, cur_h);
            current = &temp; cur_w = temp_w; cur_h = temp_h;
        }
    }
    return *current;
}

// ---------------------------------------------------------------------------
// EXIF orientation (JPEG APP1 / PNG eXIf) -> PIL.ImageOps.exif_transpose
// ---------------------------------------------------------------------------

std::uint16_t read_u16(const std::uint8_t* p, bool le) {
    return le ? static_cast<std::uint16_t>(p[0] | (p[1] << 8))
              : static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}
std::uint32_t read_u32(const std::uint8_t* p, bool le) {
    return le ? static_cast<std::uint32_t>(p[0]) | (p[1] << 8) |
                     (static_cast<std::uint32_t>(p[2]) << 16) |
                     (static_cast<std::uint32_t>(p[3]) << 24)
              : (static_cast<std::uint32_t>(p[0]) << 24) |
                    (static_cast<std::uint32_t>(p[1]) << 16) |
                    (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

// Parses a TIFF block (starting at the byte order mark) and returns the
// EXIF orientation tag (0x0112) or 0 when absent/invalid.
int tiff_orientation(const std::uint8_t* tiff, std::size_t size) {
    if (size < 8) return 0;
    bool le;
    if (tiff[0] == 'I' && tiff[1] == 'I') le = true;
    else if (tiff[0] == 'M' && tiff[1] == 'M') le = false;
    else return 0;
    if (read_u16(tiff + 2, le) != 42) return 0;
    const std::uint32_t ifd0 = read_u32(tiff + 4, le);
    if (ifd0 + 2 > size) return 0;
    const std::uint16_t entries = read_u16(tiff + ifd0, le);
    for (std::uint32_t i = 0; i < entries; ++i) {
        const std::size_t off = ifd0 + 2 + i * 12;
        if (off + 12 > size) return 0;
        if (read_u16(tiff + off, le) != 0x0112) continue;
        // type SHORT=3, count>=1; value stored inline (first 2 bytes).
        return read_u16(tiff + off + 8, le);
    }
    return 0;
}

// Extracts EXIF orientation from the raw file bytes. Returns 0 when none.
int file_orientation(const std::vector<std::uint8_t>& data) {
    // JPEG: scan markers for APP1 "Exif\0\0".
    if (data.size() > 4 && data[0] == 0xFF && data[1] == 0xD8) {
        std::size_t pos = 2;
        while (pos + 4 <= data.size()) {
            if (data[pos] != 0xFF) { ++pos; continue; }
            const std::uint8_t marker = data[pos + 1];
            if (marker == 0xD8 || marker == 0x01 ||
                (marker >= 0xD0 && marker <= 0xD7)) {
                pos += 2;
                continue;
            }
            if (marker == 0xDA) break; // start of scan
            const std::uint32_t len =
                (static_cast<std::uint32_t>(data[pos + 2]) << 8) | data[pos + 3];
            if (len < 2 || pos + 2 + len > data.size()) break;
            if (marker == 0xE1 && len >= 8 &&
                std::memcmp(data.data() + pos + 4, "Exif\0\0", 6) == 0) {
                return tiff_orientation(data.data() + pos + 10,
                                        pos + 2 + len - (pos + 10));
            }
            pos += 2 + len;
        }
        return 0;
    }
    // PNG: walk chunks for "eXIf".
    if (data.size() > 8 && std::memcmp(data.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
        std::size_t pos = 8;
        while (pos + 12 <= data.size()) {
            const std::uint32_t len =
                (static_cast<std::uint32_t>(data[pos]) << 24) |
                (static_cast<std::uint32_t>(data[pos + 1]) << 16) |
                (static_cast<std::uint32_t>(data[pos + 2]) << 8) | data[pos + 3];
            if (std::memcmp(data.data() + pos + 4, "eXIf", 4) == 0) {
                return tiff_orientation(data.data() + pos + 8,
                                        std::min<std::size_t>(len, data.size() - pos - 8));
            }
            if (std::memcmp(data.data() + pos + 4, "IEND", 4) == 0) break;
            pos += 12 + len;
        }
    }
    return 0;
}

// PIL.ImageOps.exif_transpose on an RGB buffer.
RgbImage apply_orientation(const RgbImage& in, std::uint32_t& w, std::uint32_t& h,
                           int orientation) {
    if (orientation <= 1 || orientation > 8 || (w == 0 && h == 0)) return in;
    const auto px = [&](std::uint32_t x, std::uint32_t y, int c) {
        return in[(static_cast<std::size_t>(y) * w + x) * 3 + c];
    };
    std::uint32_t nw = w, nh = h;
    if (orientation >= 5) std::swap(nw, nh);
    RgbImage out(static_cast<std::size_t>(nw) * nh * 3);
    for (std::uint32_t y = 0; y < nh; ++y) {
        for (std::uint32_t x = 0; x < nw; ++x) {
            // Map destination (x,y) back to source coordinates per EXIF spec.
            std::uint32_t sx = x, sy = y;
            switch (orientation) {
            case 2: sx = w - 1 - x; sy = y; break;
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;
            case 4: sx = x; sy = h - 1 - y; break;
            case 5: sx = y; sy = x; break;              // transpose
            case 6: sx = y; sy = h - 1 - x; break;      // rotate 270 CW -> PIL ROTATE_270
            case 7: sx = w - 1 - y; sy = h - 1 - x; break; // transverse
            case 8: sx = w - 1 - y; sy = x; break;      // rotate 90 CW -> PIL ROTATE_90
            default: break;
            }
            for (int c = 0; c < 3; ++c) {
                out[(static_cast<std::size_t>(y) * nw + x) * 3 + c] = px(sx, sy, c);
            }
        }
    }
    w = nw;
    h = nh;
    return out;
}

} // namespace
} // namespace unlimitedocr::image

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

namespace unlimitedocr::image {

bool supported_extension(const std::string& path) {
    std::string ext;
    auto dot = path.find_last_of('.');
    if (dot != std::string::npos) {
        ext = path.substr(dot);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp";
}

Result<Image> load_image(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return make_error<Image>(ErrorCode::ImageDecodeFailed,
                                 "cannot open image file: " + path.string());
    }
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
    if (data.empty()) {
        return make_error<Image>(ErrorCode::ImageDecodeFailed,
                                 "image file is empty: " + path.string());
    }
    int w = 0, h = 0, channels = 0;
    std::uint8_t* raw = stbi_load_from_memory(data.data(),
                                              static_cast<int>(data.size()),
                                              &w, &h, &channels, 3);
    if (!raw || w <= 0 || h <= 0) {
        const char* reason = stbi_failure_reason();
        if (raw) stbi_image_free(raw);
        return make_error<Image>(ErrorCode::ImageDecodeFailed,
                                 "unable to decode image: " + path.string(),
                                 reason ? reason : "unknown decoder error");
    }
    Image image;
    image.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
    image.format = PixelFormat::RGB8;
    image.pixels.assign(raw, raw + static_cast<std::size_t>(w) * h * 3);
    stbi_image_free(raw);

    const int orientation = file_orientation(data);
    if (orientation > 1) {
        std::uint32_t nw = image.size.width, nh = image.size.height;
        image.pixels = apply_orientation(image.pixels, nw, nh, orientation);
        image.size = {nw, nh};
    }
    return Result<Image>::success(std::move(image));
}

namespace {

// Python round(): banker's rounding (half to even), matching
// ImageOps.contain / pad centering.
std::int64_t py_round(double v) {
    return static_cast<std::int64_t>(std::nearbyint(v));
}

// ImageOps.contain: resize preserving aspect to fit (S,S); returns new size.
std::pair<std::uint32_t, std::uint32_t> contain_size(std::uint32_t w,
                                                     std::uint32_t h,
                                                     std::uint32_t S) {
    if (h == 0) return {S, 0};
    const double im_ratio = static_cast<double>(w) / h;
    const double dest_ratio = 1.0; // size is (S,S)
    std::uint32_t tw = S, th = S;
    if (im_ratio != dest_ratio) {
        if (im_ratio > dest_ratio) {
            th = static_cast<std::uint32_t>(
                py_round(static_cast<double>(h) / w * S));
            if (th != S) tw = S;
        } else {
            tw = static_cast<std::uint32_t>(
                py_round(static_cast<double>(w) / h * S));
            if (tw != S) th = S;
        }
    }
    if (tw == 0 || th == 0) return {tw, th};
    return {tw, th};
}

// float32 -> IEEE-754 binary16, round to nearest even (numpy astype).
std::uint16_t f32_to_f16(float f) {
    std::uint32_t x;
    std::memcpy(&x, &f, 4);
    const std::uint32_t sign = (x >> 16) & 0x8000u;
    std::int32_t exp = static_cast<std::int32_t>((x >> 23) & 0xFF) - 127 + 15;
    std::uint32_t mant = x & 0x7FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<std::uint16_t>(sign);
        mant |= 0x800000u;
        const int shift = 14 - exp; // 14 = 23 - 10
        std::uint32_t half_mant = mant >> shift;
        const std::uint32_t rem = mant & ((1u << shift) - 1);
        const std::uint32_t halfway = 1u << (shift - 1);
        if (rem > halfway || (rem == halfway && (half_mant & 1))) ++half_mant;
        return static_cast<std::uint16_t>(sign | half_mant);
    }
    if (exp >= 31) {
        return static_cast<std::uint16_t>(sign | 0x7C00u);
    }
    std::uint32_t half = sign | (static_cast<std::uint32_t>(exp) << 10) |
                         (mant >> 13);
    const std::uint32_t rem = mant & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (half & 1))) {
        ++half;
        // Rounding overflow into exponent is handled naturally by ++half
        // only when mantissa was all ones; mask check:
        if ((half & 0x7C00u) == 0 && half > 0x7BFFu) {
            // became infinity
        }
    }
    return static_cast<std::uint16_t>(half);
}

} // namespace

Result<View> preprocess_view(const Image& image, std::uint32_t size,
                             std::uint32_t source_index, bool local) {
    if (image.size.width == 0 || image.size.height == 0) {
        return make_error<View>(ErrorCode::ImageDecodeFailed,
                                "cannot preprocess an empty image");
    }
    // ImageOps.pad -> contain + centered fill(127) to (size,size).
    auto [tw, th] = contain_size(image.size.width, image.size.height, size);
    RgbImage canvas(static_cast<std::size_t>(size) * size * 3, 127);
    if (tw > 0 && th > 0) {
        RgbImage resized = resize_rgb(image.pixels, image.size.width,
                                      image.size.height, tw, th);
        const std::int64_t x = py_round((static_cast<double>(size) - tw) * 0.5);
        const std::int64_t y = py_round((static_cast<double>(size) - th) * 0.5);
        const std::int64_t ox = resized.size() ==
                static_cast<std::size_t>(tw) * th * 3 && tw == size ? 0 : x;
        const std::int64_t oy = th == size ? 0 : y;
        // Pillow pastes at (x,0) when width differs else (0,y); since contain
        // preserves aspect, exactly one of tw/th differs from size.
        const std::int64_t px_x = (tw != size) ? x : 0;
        const std::int64_t px_y = (th != size) ? y : 0;
        (void)ox; (void)oy;
        for (std::uint32_t row = 0; row < th; ++row) {
            const std::uint8_t* src = resized.data() +
                static_cast<std::size_t>(row) * tw * 3;
            std::uint8_t* dst = canvas.data() +
                (static_cast<std::size_t>(row + px_y) * size + px_x) * 3;
            std::memcpy(dst, src, static_cast<std::size_t>(tw) * 3);
        }
    }

    // arr/255 -> (arr-0.5)/0.5 -> CHW -> float16.
    View view;
    view.width = size;
    view.height = size;
    view.source_index = source_index;
    view.local = local;
    view.pixels.resize(static_cast<std::size_t>(3) * size * size);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::uint8_t* px = canvas.data() +
                (static_cast<std::size_t>(y) * size + x) * 3;
            for (int c = 0; c < 3; ++c) {
                const float v =
                    (static_cast<float>(px[c]) / 255.0f - 0.5f) / 0.5f;
                view.pixels[(static_cast<std::size_t>(c) * size + y) * size + x] =
                    f32_to_f16(v);
            }
        }
    }
    return Result<View>::success(std::move(view));
}

Result<std::vector<Image>> dynamic_preprocess(const Image& image,
                                              std::uint32_t image_size,
                                              std::uint32_t min_num,
                                              std::uint32_t max_num,
                                              CropGrid& grid_out) {
    const std::uint32_t w = image.size.width, h = image.size.height;
    if (w == 0 || h == 0) {
        return make_error<std::vector<Image>>(ErrorCode::ImageDecodeFailed,
                                              "cannot preprocess an empty image");
    }
    const double aspect = static_cast<double>(w) / h;
    // target_ratios: (i,j) with min_num <= i*j <= max_num, sorted by i*j.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ratios;
    for (std::uint32_t n = min_num; n <= max_num; ++n) {
        for (std::uint32_t i = 1; i <= n; ++i) {
            for (std::uint32_t j = 1; j <= n; ++j) {
                if (i * j >= min_num && i * j <= max_num) {
                    ratios.emplace_back(i, j);
                }
            }
        }
    }
    std::sort(ratios.begin(), ratios.end(),
              [](const auto& a, const auto& b) { return a.first * a.second < b.first * b.second; });

    // find_closest_aspect_ratio.
    double best_diff = HUGE_VAL;
    std::pair<std::uint32_t, std::uint32_t> best{1, 1};
    const double area = static_cast<double>(w) * h;
    for (const auto& r : ratios) {
        const double target = static_cast<double>(r.first) / r.second;
        const double diff = std::fabs(aspect - target);
        if (diff < best_diff) {
            best_diff = diff;
            best = r;
        } else if (diff == best_diff) {
            if (area > 0.5 * image_size * image_size * r.first * r.second) {
                best = r;
            }
        }
    }
    const std::uint32_t tw = image_size * best.first;
    const std::uint32_t th = image_size * best.second;
    const std::uint32_t blocks = best.first * best.second;
    RgbImage resized = resize_rgb(image.pixels, w, h, tw, th);

    std::vector<Image> crops;
    crops.reserve(blocks);
    const std::uint32_t tiles_x = tw / image_size;
    for (std::uint32_t i = 0; i < blocks; ++i) {
        const std::uint32_t bx = (i % tiles_x) * image_size;
        const std::uint32_t by = (i / tiles_x) * image_size;
        Image crop;
        crop.size = {image_size, image_size};
        crop.format = PixelFormat::RGB8;
        crop.pixels.resize(static_cast<std::size_t>(image_size) * image_size * 3);
        for (std::uint32_t row = 0; row < image_size; ++row) {
            const std::uint8_t* src = resized.data() +
                (static_cast<std::size_t>(by + row) * tw + bx) * 3;
            std::uint8_t* dst = crop.pixels.data() +
                static_cast<std::size_t>(row) * image_size * 3;
            std::memcpy(dst, src, static_cast<std::size_t>(image_size) * 3);
        }
        crops.push_back(std::move(crop));
    }
    grid_out = {best.first, best.second};
    return Result<std::vector<Image>>::success(std::move(crops));
}

} // namespace unlimitedocr::image
