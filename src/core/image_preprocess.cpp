#include "fogrescue/core/image_preprocess.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "fogrescue/core/checked_math.hpp"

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

auto sample_nearest_at(Frame const& frame, double fx, double fy, ColorOrder order) -> Rgb
{
    const int src_w = frame.width();
    const int src_h = frame.height();
    const int sx = std::clamp(static_cast<int>(std::floor(fx + 0.5)), 0, src_w - 1);
    const int sy = std::clamp(static_cast<int>(std::floor(fy + 0.5)), 0, src_h - 1);
    return to_model_channels(read_pixel(frame, sx, sy), order);
}

auto sample_bilinear_at(Frame const& frame, double fx, double fy, ColorOrder order) -> Rgb
{
    const int src_w = frame.width();
    const int src_h = frame.height();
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

auto sample_nearest(Frame const& frame, int dst_x, int dst_y, int dst_w, int dst_h,
                    ColorOrder order) -> Rgb
{
    const double fx = (static_cast<double>(dst_x) + 0.5) * static_cast<double>(frame.width()) /
                          static_cast<double>(dst_w) -
                      0.5;
    const double fy = (static_cast<double>(dst_y) + 0.5) * static_cast<double>(frame.height()) /
                          static_cast<double>(dst_h) -
                      0.5;
    return sample_nearest_at(frame, fx, fy, order);
}

auto sample_bilinear(Frame const& frame, int dst_x, int dst_y, int dst_w, int dst_h,
                     ColorOrder order) -> Rgb
{
    const double fx = (static_cast<double>(dst_x) + 0.5) * static_cast<double>(frame.width()) /
                          static_cast<double>(dst_w) -
                      0.5;
    const double fy = (static_cast<double>(dst_y) + 0.5) * static_cast<double>(frame.height()) /
                          static_cast<double>(dst_h) -
                      0.5;
    return sample_bilinear_at(frame, fx, fy, order);
}

auto normalize_channel(double value, int channel, ModelNormalization const& normalize) -> float
{
    const double normalized =
        (value * normalize.scale - normalize.mean[static_cast<std::size_t>(channel)]) /
        normalize.stddev[static_cast<std::size_t>(channel)];
    return static_cast<float>(normalized);
}

}  // namespace

auto compute_letterbox_transform(int source_width, int source_height, int model_width,
                                 int model_height, bool letterbox) -> LetterboxTransform
{
    if (source_width <= 0 || source_height <= 0 || model_width <= 0 || model_height <= 0) {
        throw ModelProfileError("image/model dimensions for resize must be positive");
    }
    LetterboxTransform transform;
    transform.source_width = source_width;
    transform.source_height = source_height;
    transform.model_width = model_width;
    transform.model_height = model_height;
    if (!letterbox) {
        transform.scale_x = static_cast<double>(model_width) / static_cast<double>(source_width);
        transform.scale_y = static_cast<double>(model_height) / static_cast<double>(source_height);
        transform.pad_x = 0.0;
        transform.pad_y = 0.0;
        transform.letterboxed = false;
        return transform;
    }
    const double uniform_scale =
        std::min(static_cast<double>(model_width) / static_cast<double>(source_width),
                 static_cast<double>(model_height) / static_cast<double>(source_height));
    transform.scale_x = uniform_scale;
    transform.scale_y = uniform_scale;
    transform.pad_x =
        (static_cast<double>(model_width) - static_cast<double>(source_width) * uniform_scale) /
        2.0;
    transform.pad_y =
        (static_cast<double>(model_height) - static_cast<double>(source_height) * uniform_scale) /
        2.0;
    transform.letterboxed = true;
    return transform;
}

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

    const LetterboxTransform transform = compute_letterbox_transform(
        frame.width(), frame.height(), dst_w, dst_h, profile.letterbox.enabled);
    const double active_width = static_cast<double>(frame.width()) * transform.scale_x;
    const double active_height = static_cast<double>(frame.height()) * transform.scale_y;

    const auto plane_size = checked_mul_size(static_cast<std::size_t>(dst_h),
                                             static_cast<std::size_t>(dst_w), "preprocess plane");
    std::vector<float> tensor(checked_mul_size(plane_size, 3U, "preprocess tensor"));

    for (int y = 0; y < dst_h; ++y) {
        for (int x = 0; x < dst_w; ++x) {
            Rgb sample;
            bool padding = false;
            if (profile.letterbox.enabled) {
                const double px = static_cast<double>(x) + 0.5;
                const double py = static_cast<double>(y) + 0.5;
                if (px < transform.pad_x || px > transform.pad_x + active_width ||
                    py < transform.pad_y || py > transform.pad_y + active_height) {
                    padding = true;
                } else {
                    const double src_fx = (px - transform.pad_x) / transform.scale_x - 0.5;
                    const double src_fy = (py - transform.pad_y) / transform.scale_y - 0.5;
                    if (profile.resize == ResizeMode::kNearest) {
                        sample = sample_nearest_at(frame, src_fx, src_fy, profile.color_order);
                    } else {
                        sample = sample_bilinear_at(frame, src_fx, src_fy, profile.color_order);
                    }
                }
            } else if (profile.resize == ResizeMode::kNearest) {
                sample = sample_nearest(frame, x, y, dst_w, dst_h, profile.color_order);
            } else {
                sample = sample_bilinear(frame, x, y, dst_w, dst_h, profile.color_order);
            }

            float c0 = 0.0F;
            float c1 = 0.0F;
            float c2 = 0.0F;
            if (padding) {
                const double pad = static_cast<double>(profile.letterbox.pad_value);
                c0 = normalize_channel(pad, 0, profile.normalize);
                c1 = normalize_channel(pad, 1, profile.normalize);
                c2 = normalize_channel(pad, 2, profile.normalize);
            } else {
                c0 = normalize_channel(sample.r, 0, profile.normalize);
                c1 = normalize_channel(sample.g, 1, profile.normalize);
                c2 = normalize_channel(sample.b, 2, profile.normalize);
            }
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
