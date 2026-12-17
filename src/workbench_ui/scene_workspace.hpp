#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/scene_editor.hpp"

namespace fogrescue::workbench_ui {

struct SceneWorkspaceConfig
{
    std::filesystem::path scene_path;
    /// Optional output path for edited scene JSON (--scene-save=<path>). The
    /// source scene file is never overwritten implicitly.
    std::filesystem::path save_path;
    bool supplied_any_option = false;
};

struct SceneEntityInfo
{
    std::string id;
    std::string kind;
    std::string layer;
    std::string shape;
    std::string label;
    double x_m = 0.0;
    double y_m = 0.0;
    double z_m = 0.0;
    double yaw_rad = 0.0;
    double extent_x_m = 0.0;
    double extent_y_m = 0.0;
    double extent_z_m = 0.0;
    double range_reflectivity = 1.0;
    bool collidable = false;
    bool virtual_collidable = false;
    bool visible = true;
    bool observation_visible = true;
    bool sensor_visible = true;
};

struct SceneWorkspaceState
{
    bool configured = false;
    bool loaded = false;
    /// "not_configured" | "loaded" | "error"
    std::string status = "not_configured";
    std::string error;
    std::string scene_file;
    std::string save_file;
    std::string save_error;
    std::string scene_id;
    std::string scene_status;
    double arena_width_m = 0.0;
    double arena_height_m = 0.0;
    std::vector<SceneEntityInfo> entities;
    std::size_t selected_index = 0;
    bool dirty = false;
    std::size_t edit_count = 0;
    bool validation_ok = true;
    std::string validation_error;
    std::vector<fogrescue::core::SceneLayoutWarning> layout_warnings;
    std::string last_edit;
    bool saved = false;
    std::uint64_t save_count = 0;
    std::size_t undo_depth = 0;
    std::size_t redo_depth = 0;
};

/// Scene editing workspace (docs/06_WORKBENCH.md; phase 1 parameters + phase 2
/// entity lifecycle). Loads the authoritative scene data file, lets the user
/// select an entity and adjust numeric parameters/flags, duplicate/delete
/// entities or add a sample obstacle through validated SceneEditor operations,
/// and saves a new validated JSON document. Edits are offline: they affect the
/// next scene load/run and never mutate a live world session.
class SceneWorkspace
{
   public:
    explicit SceneWorkspace(SceneWorkspaceConfig config);

    auto config() const noexcept -> SceneWorkspaceConfig const&;
    auto state() const noexcept -> SceneWorkspaceState const&;
    auto scene() const noexcept -> fogrescue::core::SceneDefinition const*;

    auto reload() -> bool;
    void select_index(std::size_t index);
    void select_delta(int delta);

    /// Adjusts the selected entity parameter by delta (axis 0=x,1=y,2=z; -1 when no selection).
    auto adjust_position(int axis, double delta) -> bool;
    auto adjust_yaw(double delta) -> bool;
    auto adjust_extent(int axis, double delta) -> bool;
    auto adjust_reflectivity(double delta) -> bool;
    auto adjust_arena(int axis, double delta) -> bool;
    auto toggle_visible() -> bool;
    auto toggle_observation_visible() -> bool;
    auto toggle_sensor_visible() -> bool;
    auto toggle_collidable() -> bool;
    auto toggle_virtual_collidable() -> bool;

    /// Entity lifecycle edits (phase 2): duplicate the selected entity (offset
    /// +0.1 m in x, new unique id, selected), add an uncalibrated sample real
    /// obstacle at the arena centre (new unique id, selected), or delete the
    /// selected entity.
    auto duplicate_selected() -> bool;
    auto add_obstacle() -> bool;
    auto remove_selected() -> bool;
    /// Moves the selected entity to an absolute world XY position as one edit
    /// (used by map drag-release); z is preserved.
    auto move_selected_to(double x_m, double y_m) -> bool;
    /// Undo/redo the last committed edit; save() state is cleared on change.
    auto undo() -> bool;
    auto redo() -> bool;

    auto reset_edits() -> bool;
    auto validate() -> bool;
    auto save() -> bool;

    auto state_json() const -> std::string;

   private:
    struct EditOutcome
    {
        bool ok = false;
        std::string edit;
        std::string error;
    };
    void refresh();
    auto selected_entity() const -> SceneEntityInfo const*;
    auto selected_entity_id() const -> std::string;
    void apply_outcome(std::string edit, bool ok, std::string error);

    SceneWorkspaceConfig config_;
    SceneWorkspaceState state_;
    std::optional<fogrescue::core::SceneEditor> editor_;
    bool saved_once_ = false;
};

}  // namespace fogrescue::workbench_ui
