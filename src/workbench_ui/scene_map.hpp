#pragma once

#include <utility>

#include "scene_workspace.hpp"

namespace fogrescue::workbench_ui {

/// Pure top-down scene map transform: world XY metres (x right, y up) to
/// screen pixels inside a rectangle, with zoom/pan support. Kept free of
/// raylib so hit-testing and view math can be tested without a GL context.
struct SceneMapTransform
{
    double rect_x = 0.0;
    double rect_y = 0.0;
    double rect_w = 0.0;
    double rect_h = 0.0;
    double arena_width_m = 0.0;
    double arena_height_m = 0.0;
    double zoom = 1.0;
    double center_x_m = 0.0;
    double center_y_m = 0.0;

    /// View fitted to the arena at zoom 1 with the arena centre at rect centre.
    static auto fitted(double rect_x, double rect_y, double rect_w, double rect_h,
                       double arena_width_m, double arena_height_m) -> SceneMapTransform;

    auto scale_px_per_m() const noexcept -> double;
    auto to_screen(double wx, double wy) const noexcept -> std::pair<double, double>;
    auto to_world(double sx, double sy) const noexcept -> std::pair<double, double>;

    /// Pans the view by a screen-pixel delta (drag right moves content right).
    void pan(double dx_px, double dy_px) noexcept;
    /// Zooms around a screen cursor position, keeping the world point under the
    /// cursor fixed (subject to the arena centre clamp).
    void zoom_at(double screen_x, double screen_y, double factor) noexcept;
};

/// True when a world XY point lies inside an entity's 2D footprint (cylinder
/// radius extent_x/2; rotated box extent_x x extent_y for other shapes).
auto scene_entity_contains(SceneEntityInfo const& entity, double wx, double wy) noexcept -> bool;

/// Persistent GUI interaction state for the Scene page map preview (view
/// zoom/centre plus active drag/pan gesture state).
struct SceneMapInteraction
{
    bool initialized = false;
    double arena_width_m = 0.0;
    double arena_height_m = 0.0;
    double zoom = 1.0;
    double center_x_m = 0.0;
    double center_y_m = 0.0;

    bool dragging = false;
    int drag_entity_index = -1;
    double drag_start_screen_x = 0.0;
    double drag_start_screen_y = 0.0;
    double drag_origin_x_m = 0.0;
    double drag_origin_y_m = 0.0;
    double drag_preview_x_m = 0.0;
    double drag_preview_y_m = 0.0;
    bool drag_moved = false;

    bool panning = false;
    double pan_last_screen_x = 0.0;
    double pan_last_screen_y = 0.0;

    /// Clears view and gesture state (next draw re-fits the arena).
    void reset();
    /// Re-fits when not initialized or when arena dimensions changed.
    void ensure(double new_arena_width_m, double new_arena_height_m);
    /// Cancels any active entity drag/pan gesture.
    void clear_gestures();
};

}  // namespace fogrescue::workbench_ui
