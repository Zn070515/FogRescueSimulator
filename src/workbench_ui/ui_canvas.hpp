#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "fogrescue/core/observation.hpp"
#include "raylib.h"

namespace fogrescue::workbench_ui {

inline constexpr Color kColorBackground{16, 18, 24, 255};
inline constexpr Color kColorPanel{26, 30, 38, 255};
inline constexpr Color kColorPanelAlt{32, 37, 47, 255};
inline constexpr Color kColorBorder{62, 71, 86, 255};
inline constexpr Color kColorText{228, 233, 241, 255};
inline constexpr Color kColorMuted{150, 161, 178, 255};
inline constexpr Color kColorAccent{84, 160, 255, 255};
inline constexpr Color kColorGreen{76, 200, 132, 255};
inline constexpr Color kColorYellow{240, 200, 80, 255};
inline constexpr Color kColorRed{236, 92, 96, 255};
inline constexpr Color kColorPurple{184, 128, 244, 255};
inline constexpr Color kColorOrange{244, 154, 74, 255};

struct RectF
{
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    auto right() const noexcept -> float
    {
        return x + w;
    }
    auto bottom() const noexcept -> float
    {
        return y + h;
    }
    auto contains(Vector2 point) const noexcept -> bool
    {
        return point.x >= x && point.x <= x + w && point.y >= y && point.y <= y + h;
    }
};

/// Optional custom ASCII font wrapper. Falls back to raylib's default font.
class FontHandle
{
   public:
    FontHandle() = default;
    ~FontHandle();
    FontHandle(FontHandle const&) = delete;
    auto operator=(FontHandle const&) -> FontHandle& = delete;

    /// Loads ASCII glyphs from a local font file. Returns false and keeps the
    /// default font when loading fails.
    auto load(std::string const& path, int base_size = 32) -> bool;
    void unload();
    auto get() const noexcept -> Font;
    auto is_custom() const noexcept -> bool;

   private:
    Font font_{};
    bool custom_ = false;
};

auto text_width(Font font, std::string const& text, float size, float spacing = 1.0f) -> float;
void draw_text(Font font, std::string const& text, float x, float y, float size, Color color,
               float spacing = 1.0f);
void draw_text_centered(Font font, std::string const& text, RectF rect, float size, Color color);

/// Draws a panel frame with optional title and returns the inner content rect.
auto draw_panel(Font font, RectF rect, std::string const& title) -> RectF;

/// Immediate-mode button. Returns true when clicked and interactive/enabled.
auto draw_button(Font font, RectF rect, std::string const& label, bool active = false,
                 bool enabled = true, bool interactive = true, Color accent = kColorAccent) -> bool;

/// Cached RGB8 GPU texture used by UI view/observation panels.
class TextureSlot
{
   public:
    TextureSlot() = default;
    ~TextureSlot();
    TextureSlot(TextureSlot const&) = delete;
    auto operator=(TextureSlot const&) -> TextureSlot& = delete;

    void clear();
    void update(int width, int height, std::uint8_t const* rgb8, bool point_filter = false);
    auto valid() const noexcept -> bool
    {
        return texture_.id != 0U && width_ > 0 && height_ > 0;
    }
    auto texture() const noexcept -> Texture2D
    {
        return texture_;
    }
    auto width() const noexcept -> int
    {
        return width_;
    }
    auto height() const noexcept -> int
    {
        return height_;
    }

   private:
    Texture2D texture_{};
    int width_ = 0;
    int height_ = 0;
};

struct ImagePlacement
{
    RectF image_rect{};
    float scale = 0.0f;
    bool valid = false;
};

/// Draws a texture fitted (aspect preserved) inside dest and returns the actual
/// image rectangle for coordinate overlays.
auto draw_image_fit(Texture2D texture, int tex_width, int tex_height, RectF dest, Color background)
    -> ImagePlacement;

/// Draws algorithm DebugOutput detections mapped from frame pixels to the
/// displayed image rectangle.
void draw_detections(Font font, ImagePlacement const& placement, int frame_width, int frame_height,
                     std::vector<core::DebugDetection> const& detections, float font_size = 14.0f);

struct PlotPoint
{
    double x = 0.0;
    double y = 0.0;
};

struct PlotSeries
{
    std::string label;
    std::vector<PlotPoint> points;
    Color color = kColorAccent;
};

/// Simple deterministic line plot with units, grid, labels and legend.
void draw_plot(Font font, RectF rect, std::string const& title, std::string const& x_label,
               std::string const& y_label, std::vector<PlotSeries> const& series,
               float font_size = 12.0f);

}  // namespace fogrescue::workbench_ui
