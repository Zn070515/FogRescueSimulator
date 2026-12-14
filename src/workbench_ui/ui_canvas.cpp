#include "ui_canvas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace fogrescue::workbench_ui {
namespace {

auto clamp_rect(RectF rect) noexcept -> RectF
{
    if (rect.w < 1.0f) {
        rect.w = 1.0f;
    }
    if (rect.h < 1.0f) {
        rect.h = 1.0f;
    }
    return rect;
}

auto format_number(double value, char const* format = "%.2f") -> std::string
{
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

}  // namespace

FontHandle::~FontHandle()
{
    unload();
}

auto FontHandle::load(std::string const& path, int base_size) -> bool
{
    unload();
    if (path.empty() || !FileExists(path.c_str())) {
        return false;
    }
    std::array<int, 95> codepoints{};
    for (int i = 0; i < 95; ++i) {
        codepoints[static_cast<std::size_t>(i)] = 32 + i;
    }
    Font loaded =
        LoadFontEx(path.c_str(), base_size, codepoints.data(), static_cast<int>(codepoints.size()));
    if (loaded.texture.id == 0U || loaded.texture.id == GetFontDefault().texture.id) {
        return false;
    }
    SetTextureFilter(loaded.texture, TEXTURE_FILTER_BILINEAR);
    font_ = loaded;
    custom_ = true;
    return true;
}

void FontHandle::unload()
{
    if (custom_) {
        UnloadFont(font_);
        custom_ = false;
        font_ = Font{};
    }
}

auto FontHandle::get() const noexcept -> Font
{
    return custom_ ? font_ : GetFontDefault();
}

auto FontHandle::is_custom() const noexcept -> bool
{
    return custom_;
}

auto text_width(Font font, std::string const& text, float size, float spacing) -> float
{
    if (text.empty()) {
        return 0.0f;
    }
    return MeasureTextEx(font, text.c_str(), size, spacing).x;
}

void draw_text(Font font, std::string const& text, float x, float y, float size, Color color,
               float spacing)
{
    if (text.empty()) {
        return;
    }
    DrawTextEx(font, text.c_str(), Vector2{x, y}, size, spacing, color);
}

void draw_text_centered(Font font, std::string const& text, RectF rect, float size, Color color)
{
    const float width = text_width(font, text, size);
    const float x = rect.x + (rect.w - width) * 0.5f;
    const float y = rect.y + (rect.h - size) * 0.5f;
    draw_text(font, text, x, y, size, color);
}

auto draw_panel(Font font, RectF rect, std::string const& title) -> RectF
{
    rect = clamp_rect(rect);
    DrawRectangleRec(Rectangle{rect.x, rect.y, rect.w, rect.h}, kColorPanel);
    DrawRectangleLinesEx(Rectangle{rect.x, rect.y, rect.w, rect.h}, 1.0f, kColorBorder);
    if (title.empty()) {
        return RectF{rect.x + 8.0f, rect.y + 6.0f, rect.w - 16.0f, rect.h - 12.0f};
    }
    DrawRectangleRec(Rectangle{rect.x, rect.y, rect.w, 26.0f}, kColorPanelAlt);
    draw_text(font, title, rect.x + 10.0f, rect.y + 5.0f, 15.0f, kColorText);
    return RectF{rect.x + 8.0f, rect.y + 32.0f, rect.w - 16.0f, rect.h - 40.0f};
}

auto draw_button(Font font, RectF rect, std::string const& label, bool active, bool enabled,
                 bool interactive, Color accent) -> bool
{
    const Vector2 mouse = GetMousePosition();
    const bool hover = interactive && enabled && rect.contains(mouse);
    const bool clicked = hover && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    Color fill = active ? accent : Color{42, 49, 62, 255};
    if (!enabled) {
        fill = Color{32, 36, 44, 255};
    } else if (hover) {
        fill = active ? Color{108, 176, 255, 255} : Color{55, 65, 82, 255};
    }
    DrawRectangleRounded(Rectangle{rect.x, rect.y, rect.w, rect.h}, 0.18f, 6, fill);
    DrawRectangleRoundedLinesEx(Rectangle{rect.x, rect.y, rect.w, rect.h}, 0.18f, 6, 1.0f,
                                active ? accent : kColorBorder);
    const Color text_color = enabled ? kColorText : kColorMuted;
    draw_text_centered(font, label, rect, std::min(15.0f, rect.h * 0.55f), text_color);
    return clicked;
}

TextureSlot::~TextureSlot()
{
    clear();
}

void TextureSlot::clear()
{
    if (texture_.id != 0U) {
        UnloadTexture(texture_);
        texture_ = Texture2D{};
    }
    width_ = 0;
    height_ = 0;
}

void TextureSlot::update(int width, int height, std::uint8_t const* rgb8, bool point_filter)
{
    if (width <= 0 || height <= 0 || rgb8 == nullptr) {
        return;
    }
    if (valid() && width_ == width && height_ == height) {
        SetTextureFilter(texture_, point_filter ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
        UpdateTexture(texture_, rgb8);
        return;
    }
    clear();
    Image image{};
    image.data = const_cast<std::uint8_t*>(rgb8);
    image.width = width;
    image.height = height;
    image.mipmaps = 1;
    image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8;
    Texture2D loaded = LoadTextureFromImage(image);
    if (loaded.id == 0U) {
        return;
    }
    SetTextureFilter(loaded, point_filter ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    texture_ = loaded;
    width_ = width;
    height_ = height;
}

auto draw_image_fit(Texture2D texture, int tex_width, int tex_height, RectF dest, Color background)
    -> ImagePlacement
{
    dest = clamp_rect(dest);
    DrawRectangleRec(Rectangle{dest.x, dest.y, dest.w, dest.h}, background);
    ImagePlacement placement;
    if (texture.id == 0U || tex_width <= 0 || tex_height <= 0) {
        return placement;
    }
    const float scale_x = dest.w / static_cast<float>(tex_width);
    const float scale_y = dest.h / static_cast<float>(tex_height);
    const float scale = std::min(scale_x, scale_y);
    const float draw_w = static_cast<float>(tex_width) * scale;
    const float draw_h = static_cast<float>(tex_height) * scale;
    const float draw_x = dest.x + (dest.w - draw_w) * 0.5f;
    const float draw_y = dest.y + (dest.h - draw_h) * 0.5f;
    const Rectangle source{0.0f, 0.0f, static_cast<float>(tex_width),
                           static_cast<float>(tex_height)};
    const Rectangle target{draw_x, draw_y, draw_w, draw_h};
    DrawTexturePro(texture, source, target, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
    placement.image_rect = RectF{draw_x, draw_y, draw_w, draw_h};
    placement.scale = scale;
    placement.valid = true;
    return placement;
}

void draw_detections(Font font, ImagePlacement const& placement, int frame_width, int frame_height,
                     std::vector<core::DebugDetection> const& detections, float font_size)
{
    if (!placement.valid || frame_width <= 0 || frame_height <= 0) {
        return;
    }
    const float sx = placement.image_rect.w / static_cast<float>(frame_width);
    const float sy = placement.image_rect.h / static_cast<float>(frame_height);
    for (auto const& detection : detections) {
        const float x = placement.image_rect.x + static_cast<float>(detection.x_px) * sx;
        const float y = placement.image_rect.y + static_cast<float>(detection.y_px) * sy;
        const float w = static_cast<float>(detection.width_px) * sx;
        const float h = static_cast<float>(detection.height_px) * sy;
        DrawRectangleLinesEx(Rectangle{x, y, w, h}, 2.0f, kColorGreen);
        char label[160] = {};
        std::snprintf(label, sizeof(label), "%s %.2f", detection.label.c_str(),
                      detection.confidence);
        const float label_w = text_width(font, label, font_size) + 8.0f;
        const float label_y =
            y > placement.image_rect.y + font_size + 6.0f ? y - font_size - 6.0f : y;
        DrawRectangleRec(Rectangle{x, label_y, label_w, font_size + 4.0f}, Color{10, 24, 16, 220});
        draw_text(font, label, x + 3.0f, label_y + 1.0f, font_size, kColorGreen);
    }
}

void draw_plot(Font font, RectF rect, std::string const& title, std::string const& x_label,
               std::string const& y_label, std::vector<PlotSeries> const& series, float font_size)
{
    rect = clamp_rect(rect);
    draw_text(font, title, rect.x, rect.y, font_size + 2.0f, kColorText);

    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    bool any_point = false;
    for (auto const& line : series) {
        for (auto const& point : line.points) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
                continue;
            }
            any_point = true;
            min_x = std::min(min_x, point.x);
            max_x = std::max(max_x, point.x);
            min_y = std::min(min_y, point.y);
            max_y = std::max(max_y, point.y);
        }
    }
    if (!any_point) {
        draw_text(font, "no data yet", rect.x + 8.0f, rect.y + 26.0f, font_size, kColorMuted);
        return;
    }
    if (!(max_x > min_x)) {
        min_x -= 1.0;
        max_x += 1.0;
    }
    if (!(max_y > min_y)) {
        const double pad = std::fabs(min_y) > 1e-6 ? std::fabs(min_y) * 0.1 : 1.0;
        min_y -= pad;
        max_y += pad;
    } else {
        const double pad = (max_y - min_y) * 0.08;
        min_y -= pad;
        max_y += pad;
    }

    const float left_margin = 52.0f;
    const float right_margin = 8.0f;
    const float top_margin = 34.0f;
    const float bottom_margin = 24.0f;
    const float plot_x = rect.x + left_margin;
    const float plot_y = rect.y + top_margin;
    const float plot_w = std::max(10.0f, rect.w - left_margin - right_margin);
    const float plot_h = std::max(10.0f, rect.h - top_margin - bottom_margin);

    DrawRectangleRec(Rectangle{plot_x, plot_y, plot_w, plot_h}, Color{18, 21, 28, 255});
    for (int i = 0; i <= 4; ++i) {
        const float t = static_cast<float>(i) / 4.0f;
        const float gx = plot_x + plot_w * t;
        const float gy = plot_y + plot_h * t;
        DrawLineEx(Vector2{gx, plot_y}, Vector2{gx, plot_y + plot_h}, 1.0f, Color{42, 48, 60, 255});
        DrawLineEx(Vector2{plot_x, gy}, Vector2{plot_x + plot_w, gy}, 1.0f, Color{42, 48, 60, 255});
        const std::string x_tick = format_number(min_x + (max_x - min_x) * t, "%.1f");
        draw_text(font, x_tick, gx - text_width(font, x_tick, font_size) * 0.5f,
                  plot_y + plot_h + 3.0f, font_size, kColorMuted);
        const double y_value = max_y - (max_y - min_y) * t;
        const std::string y_tick = format_number(y_value, "%.2f");
        draw_text(font, y_tick, plot_x - text_width(font, y_tick, font_size) - 4.0f,
                  gy - font_size * 0.5f, font_size, kColorMuted);
    }
    DrawRectangleLinesEx(Rectangle{plot_x, plot_y, plot_w, plot_h}, 1.0f, kColorBorder);
    draw_text(font, x_label, plot_x + plot_w - text_width(font, x_label, font_size),
              plot_y + plot_h + 4.0f, font_size, kColorMuted);
    draw_text(font, y_label, plot_x + 4.0f, plot_y - font_size - 2.0f, font_size, kColorMuted);
    const float legend_start_x = plot_x + text_width(font, y_label, font_size) + 14.0f;

    const auto map_x = [&](double x) {
        return plot_x + static_cast<float>((x - min_x) / (max_x - min_x)) * plot_w;
    };
    const auto map_y = [&](double y) {
        return plot_y + plot_h - static_cast<float>((y - min_y) / (max_y - min_y)) * plot_h;
    };
    for (std::size_t line_index = 0; line_index < series.size(); ++line_index) {
        auto const& line = series[line_index];
        const float legend_x = legend_start_x + static_cast<float>(line_index) * 118.0f;
        DrawLineEx(Vector2{legend_x, plot_y - 9.0f}, Vector2{legend_x + 14.0f, plot_y - 9.0f}, 2.0f,
                   line.color);
        draw_text(font, line.label, legend_x + 18.0f, plot_y - 16.0f, font_size - 1.0f, kColorText);
        PlotPoint previous{};
        bool has_previous = false;
        for (auto const& point : line.points) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
                has_previous = false;
                continue;
            }
            const Vector2 mapped{map_x(point.x), map_y(point.y)};
            if (has_previous) {
                DrawLineEx(Vector2{map_x(previous.x), map_y(previous.y)}, mapped, 1.8f, line.color);
            }
            previous = point;
            has_previous = true;
        }
    }
}

}  // namespace fogrescue::workbench_ui
