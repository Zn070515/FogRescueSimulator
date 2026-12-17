#include "scene_map.hpp"

#include <algorithm>
#include <cmath>

namespace fogrescue::workbench_ui {
namespace {

constexpr double kMinZoom = 0.5;
constexpr double kMaxZoom = 8.0;

auto finite_positive(double value) noexcept -> bool
{
    return std::isfinite(value) && value > 0.0;
}

}  // namespace

auto SceneMapTransform::fitted(double rx, double ry, double rw, double rh, double arena_width_m_in,
                               double arena_height_m_in) -> SceneMapTransform
{
    SceneMapTransform transform;
    transform.rect_x = rx;
    transform.rect_y = ry;
    transform.rect_w = std::max(0.0, rw);
    transform.rect_h = std::max(0.0, rh);
    transform.arena_width_m = std::max(0.0, arena_width_m_in);
    transform.arena_height_m = std::max(0.0, arena_height_m_in);
    transform.zoom = 1.0;
    transform.center_x_m = transform.arena_width_m * 0.5;
    transform.center_y_m = transform.arena_height_m * 0.5;
    return transform;
}

auto SceneMapTransform::scale_px_per_m() const noexcept -> double
{
    if (!finite_positive(arena_width_m) || !finite_positive(arena_height_m) ||
        !finite_positive(rect_w) || !finite_positive(rect_h)) {
        return 0.0;
    }
    const double base = std::min(rect_w / arena_width_m, rect_h / arena_height_m);
    return base * std::clamp(zoom, kMinZoom, kMaxZoom);
}

auto SceneMapTransform::to_screen(double wx, double wy) const noexcept -> std::pair<double, double>
{
    const double scale = scale_px_per_m();
    const double cx = rect_x + rect_w * 0.5;
    const double cy = rect_y + rect_h * 0.5;
    return {cx + (wx - center_x_m) * scale, cy - (wy - center_y_m) * scale};
}

auto SceneMapTransform::to_world(double sx, double sy) const noexcept -> std::pair<double, double>
{
    const double scale = scale_px_per_m();
    if (!(scale > 0.0)) {
        return {center_x_m, center_y_m};
    }
    const double cx = rect_x + rect_w * 0.5;
    const double cy = rect_y + rect_h * 0.5;
    return {center_x_m + (sx - cx) / scale, center_y_m - (sy - cy) / scale};
}

void SceneMapTransform::pan(double dx_px, double dy_px) noexcept
{
    const double scale = scale_px_per_m();
    if (!(scale > 0.0)) {
        return;
    }
    center_x_m -= dx_px / scale;
    center_y_m += dy_px / scale;
    center_x_m = std::clamp(center_x_m, 0.0, arena_width_m);
    center_y_m = std::clamp(center_y_m, 0.0, arena_height_m);
}

void SceneMapTransform::zoom_at(double screen_x, double screen_y, double factor) noexcept
{
    if (!std::isfinite(factor) || !(factor > 0.0) || !(scale_px_per_m() > 0.0)) {
        return;
    }
    const auto [world_x, world_y] = to_world(screen_x, screen_y);
    zoom = std::clamp(zoom * factor, kMinZoom, kMaxZoom);
    const double scale = scale_px_per_m();
    const double cx = rect_x + rect_w * 0.5;
    const double cy = rect_y + rect_h * 0.5;
    center_x_m = world_x - (screen_x - cx) / scale;
    center_y_m = world_y + (screen_y - cy) / scale;
    center_x_m = std::clamp(center_x_m, 0.0, arena_width_m);
    center_y_m = std::clamp(center_y_m, 0.0, arena_height_m);
}

auto scene_entity_contains(SceneEntityInfo const& entity, double wx, double wy) noexcept -> bool
{
    const double dx = wx - entity.x_m;
    const double dy = wy - entity.y_m;
    if (entity.shape == "cylinder") {
        const double radius = entity.extent_x_m * 0.5;
        return dx * dx + dy * dy <= radius * radius;
    }
    const double cos_yaw = std::cos(entity.yaw_rad);
    const double sin_yaw = std::sin(entity.yaw_rad);
    const double local_x = cos_yaw * dx + sin_yaw * dy;
    const double local_y = -sin_yaw * dx + cos_yaw * dy;
    return std::fabs(local_x) <= entity.extent_x_m * 0.5 &&
           std::fabs(local_y) <= entity.extent_y_m * 0.5;
}

void SceneMapInteraction::reset()
{
    initialized = false;
    arena_width_m = 0.0;
    arena_height_m = 0.0;
    zoom = 1.0;
    center_x_m = 0.0;
    center_y_m = 0.0;
    clear_gestures();
}

void SceneMapInteraction::ensure(double new_arena_width_m, double new_arena_height_m)
{
    if (initialized && arena_width_m == new_arena_width_m && arena_height_m == new_arena_height_m) {
        return;
    }
    initialized = true;
    arena_width_m = new_arena_width_m;
    arena_height_m = new_arena_height_m;
    zoom = 1.0;
    center_x_m = new_arena_width_m * 0.5;
    center_y_m = new_arena_height_m * 0.5;
    clear_gestures();
}

void SceneMapInteraction::clear_gestures()
{
    dragging = false;
    drag_entity_index = -1;
    drag_moved = false;
    panning = false;
}

}  // namespace fogrescue::workbench_ui
