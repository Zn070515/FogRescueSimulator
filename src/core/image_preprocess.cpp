#include "fogrescue/core/image_preprocess.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace fogrescue::core {
namespace {

struct Rgb
{
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

auto read_pixel(Frame const& frame, int x, int y) -> Rgb
{
    const std::uint8_t* pixels = frame.data();
    const std::size_t stride = frame.stride();
    const std::size_t channels = frame.channels();
    const std::uint8_t* p =
        pixels + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * channels;
    Rgb out;
    switch (frame.pixel_format()) {
        case PixelFormat::kRgb8:
            out.r = p[0];
            out.g = p[1];
            out.b = p[2];
            break;
        case PixelFormat::kBgr8:
            out.b = p[0];
            out.g = p[1];
            out.r = p[2];
            break;
        case PixelFormat::kGray8:
            out.r = p[0];
            out.g = p[0];
            out.b = p[0];
            break;
    }
    return out;
}

auto to_model_channels(Rgb const& rgb, ColorOrder order) noexcept -> Rgb
{
    if (order == ColorOrder::kBgr) {
        return Rgb{rgb.b, rgb.g, rgb.r};
    }
    return rgb;
}

auto sample_nearest(Frame const& frame, int dst_x, int dst_y, int dst_w, int dst_h,
                    ColorOrder order) -> Rgb
{
    const int src_w = frame.width();
    const int src_h = frame.height();
    int sx = static_cast<int>((static_cast<double>(dst_x) + 0.5) * static_cast<double>(src_w) /
                              static_cast<double>(dst_w));
    int sy = static_cast<int>((static_cast<double>(dst_y) + 0.5) * static_cast<double>(src_h) /
                              static_cast<double>(dst_h));
    sx = std::clamp(sx, 0, src_w - 1);
    sy = std::clamp(sy, 0, src_h - 1);
    return to_model_channels(read_pixel(frame, sx, sy), order);
}

auto sample_bilinear(Frame const& frame, int dst_x, int dst_y, int dst_w, int dst_h,
                     ColorOrder order) -> Rgb
{
    const int src_w = frame.width();
    const int src_h = frame.height();
    const double fx = (static_cast<double>(dst_x) + 0.5) * static_cast<double>(src_w) /
                          static_cast<double>(dst_w) -
                      0.5;
    const double fy = (static_cast<double>(dst_y) + 0.5) * static_cast<double>(src_h) /
                          static_cast<double>(dst_h) -
                      0.5;
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const int x1 = x0 + 1;
    const int y1 = y0 + 1;
    const double tx = fx - static_cast<double>(x0);
    const double ty = fy - static_cast<double>(y0);
    const int cx0 = std::clamp(x0, 0, src_w - 1);
    const int cx1 = std::clamp(x1, 0, src_w - 1);
    const int cy0 = std::clamp(y0, 0, src_h - 1);
    const int cy1 = std::clamp(y1, 0, src_h - 1);

    const Rgb p00 = to_model_channels(read_pixel(frame, cx0, cy0), order);
    const Rgb p10 = to_model_channels(read_pixel(frame, cx1, cy0), order);
    const Rgb p01 = to_model_channels(read_pixel(frame, cx0, cy1), order);
    const Rgb p11 = to_model_channels(read_pixel(frame, cx1, cy1), order);
    const double w00 = (1.0 - tx) * (1.0 - ty);
    const double w10 = tx * (1.0 - ty);
    const double w01 = (1.0 - tx) * ty;
    const double w11 = tx * ty;
    return Rgb{p00.r * w00 + p10.r * w10 + p01.r * w01 + p11.r * w11,
               p00.g * w00 + p10.g * w10 + p01.g * w01 + p11.g * w11,
               p00.b * w00 + p10.b * w10 + p01.b * w01 + p11.b * w11};
}

auto normalize_channel(double value, int channel, ModelNormalization const& normalize) -> float
{
    const double normalized =
        (value * normalize.scale - normalize.mean[static_cast<std::size_t>(channel)]) /
        normalize.stddev[static_cast<std::size_t>(channel)];
    return static_cast<float>(normalized);
}

}  // namespace

auto preprocess_frame(Frame const& frame, ModelProfile const& profile) -> std::vector<float>
{
    if (profile.layout != TensorLayout::kNchw && profile.layout != TensorLayout::kNhwc) {
        throw ModelProfileError("unsupported tensor layout");
    }
    if (profile.input_shape.size() != 4) {
        throw ModelProfileError("profile input_shape must have 4 dimensions");
    }
    const int dst_w = profile.input_width();
    const int dst_h = profile.input_height();
    if (dst_w <= 0 || dst_h <= 0) {
        throw ModelProfileError("profile input dimensions must be positive");
    }

    const auto plane_size = static_cast<std::size_t>(dst_h) * static_cast<std::size_t>(dst_w);
    std::vector<float> tensor(plane_size * 3U);

    for (int y = 0; y < dst_h; ++y) {
        for (int x = 0; x < dst_w; ++x) {
            Rgb sample;
            if (profile.resize == ResizeMode::kNearest) {
                sample = sample_nearest(frame, x, y, dst_w, dst_h, profile.color_order);
            } else {
                sample = sample_bilinear(frame, x, y, dst_w, dst_h, profile.color_order);
            }
            const float c0 = normalize_channel(sample.r, 0, profile.normalize);
            const float c1 = normalize_channel(sample.g, 1, profile.normalize);
            const float c2 = normalize_channel(sample.b, 2, profile.normalize);
            if (profile.layout == TensorLayout::kNchw) {
                const auto pixel_index =
                    static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) +
                    static_cast<std::size_t>(x);
                tensor[pixel_index] = c0;
                tensor[plane_size + pixel_index] = c1;
                tensor[2U * plane_size + pixel_index] = c2;
            } else {
                const auto base = (static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w) +
                                   static_cast<std::size_t>(x)) *
                                  3U;
                tensor[base] = c0;
                tensor[base + 1U] = c1;
                tensor[base + 2U] = c2;
            }
        }
    }
    return tensor;
}

}  // namespace fogrescue::core
