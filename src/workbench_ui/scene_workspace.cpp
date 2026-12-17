#include "scene_workspace.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <nlohmann/json.hpp>
#include <utility>

namespace fogrescue::workbench_ui {
namespace {

using Json = nlohmann::json;

auto layer_name(fogrescue::core::WorldLayer layer) -> char const*
{
    switch (layer) {
        case fogrescue::core::WorldLayer::kPhysical:
            return "physical";
        case fogrescue::core::WorldLayer::kVirtual:
            return "virtual";
        case fogrescue::core::WorldLayer::kCompetition:
            return "competition";
    }
    return "virtual";
}

auto kind_name(fogrescue::core::EntityKind kind) -> char const*
{
    switch (kind) {
        case fogrescue::core::EntityKind::kRoad:
            return "road";
        case fogrescue::core::EntityKind::kBoundary:
            return "boundary";
        case fogrescue::core::EntityKind::kRealObstacle:
            return "real_obstacle";
        case fogrescue::core::EntityKind::kVirtualEntity:
            return "virtual_entity";
        case fogrescue::core::EntityKind::kQrMarker:
            return "qr_marker";
        case fogrescue::core::EntityKind::kSign:
            return "sign";
        case fogrescue::core::EntityKind::kFogZone:
            return "fog_zone";
    }
    return "road";
}

auto shape_name(fogrescue::core::EntityShape shape) -> char const*
{
    switch (shape) {
        case fogrescue::core::EntityShape::kBox:
            return "box";
        case fogrescue::core::EntityShape::kCylinder:
            return "cylinder";
        case fogrescue::core::EntityShape::kPlane:
            return "plane";
        case fogrescue::core::EntityShape::kZone:
            return "zone";
    }
    return "box";
}

auto unique_id(fogrescue::core::SceneDefinition const& scene, std::string const& base)
    -> std::string
{
    if (scene.find_entity(base) == nullptr) {
        return base;
    }
    for (std::size_t index = 2U;; ++index) {
        std::string candidate = base + "_" + std::to_string(index);
        if (scene.find_entity(candidate) == nullptr) {
            return candidate;
        }
    }
}

auto unique_numbered_id(fogrescue::core::SceneDefinition const& scene, std::string const& prefix)
    -> std::string
{
    for (std::size_t index = 1U;; ++index) {
        std::string candidate = prefix + std::to_string(index);
        if (scene.find_entity(candidate) == nullptr) {
            return candidate;
        }
    }
}

auto entity_to_json(SceneEntityInfo const& entity) -> Json
{
    return Json{{"id", entity.id},
                {"kind", entity.kind},
                {"layer", entity.layer},
                {"shape", entity.shape},
                {"label", entity.label},
                {"x_m", entity.x_m},
                {"y_m", entity.y_m},
                {"z_m", entity.z_m},
                {"yaw_rad", entity.yaw_rad},
                {"extent_x_m", entity.extent_x_m},
                {"extent_y_m", entity.extent_y_m},
                {"extent_z_m", entity.extent_z_m},
                {"range_reflectivity", entity.range_reflectivity},
                {"collidable", entity.collidable},
                {"virtual_collidable", entity.virtual_collidable},
                {"visible", entity.visible},
                {"observation_visible", entity.observation_visible},
                {"sensor_visible", entity.sensor_visible}};
}

}  // namespace

SceneWorkspace::SceneWorkspace(SceneWorkspaceConfig config) : config_(std::move(config))
{
    state_.configured = config_.supplied_any_option;
    state_.scene_file = config_.scene_path.filename().string();
    state_.save_file = config_.save_path.string();
    if (config_.supplied_any_option) {
        (void)reload();
    }
}

auto SceneWorkspace::config() const noexcept -> SceneWorkspaceConfig const&
{
    return config_;
}

auto SceneWorkspace::state() const noexcept -> SceneWorkspaceState const&
{
    return state_;
}

auto SceneWorkspace::scene() const noexcept -> fogrescue::core::SceneDefinition const*
{
    return editor_.has_value() ? &editor_->scene() : nullptr;
}

auto SceneWorkspace::selected_entity() const -> SceneEntityInfo const*
{
    if (state_.selected_index >= state_.entities.size()) {
        return nullptr;
    }
    return &state_.entities[state_.selected_index];
}

auto SceneWorkspace::selected_entity_id() const -> std::string
{
    const SceneEntityInfo* entity = selected_entity();
    return entity != nullptr ? entity->id : std::string{};
}

void SceneWorkspace::refresh()
{
    if (!editor_.has_value()) {
        state_.entities.clear();
        state_.scene_id.clear();
        state_.scene_status.clear();
        state_.arena_width_m = 0.0;
        state_.arena_height_m = 0.0;
        state_.dirty = false;
        state_.edit_count = 0;
        state_.validation_ok = true;
        state_.validation_error.clear();
        state_.layout_warnings.clear();
        state_.undo_depth = 0;
        state_.redo_depth = 0;
        return;
    }
    const auto& definition = editor_->scene();
    state_.scene_id = definition.id;
    state_.scene_status = definition.status;
    state_.arena_width_m = definition.arena_width_m;
    state_.arena_height_m = definition.arena_height_m;
    state_.entities.clear();
    state_.entities.reserve(definition.entities.size());
    for (auto const& source : definition.entities) {
        SceneEntityInfo info;
        info.id = source.id;
        info.kind = kind_name(source.kind);
        info.layer = layer_name(source.layer);
        info.shape = shape_name(source.shape);
        info.label = source.label;
        info.x_m = source.placement.position_m.x;
        info.y_m = source.placement.position_m.y;
        info.z_m = source.placement.position_m.z;
        info.yaw_rad = source.placement.yaw_rad;
        info.extent_x_m = source.extent_x_m;
        info.extent_y_m = source.extent_y_m;
        info.extent_z_m = source.extent_z_m;
        info.range_reflectivity = source.range_reflectivity;
        info.collidable = source.collidable;
        info.virtual_collidable = source.virtual_collidable;
        info.visible = source.visible;
        info.observation_visible = source.observation_visible;
        info.sensor_visible = source.sensor_visible;
        state_.entities.push_back(std::move(info));
    }
    if (state_.entities.empty()) {
        state_.selected_index = 0;
    } else if (state_.selected_index >= state_.entities.size()) {
        state_.selected_index = state_.entities.size() - 1U;
    }
    state_.dirty = editor_->dirty();
    state_.edit_count = editor_->edit_count();
    state_.undo_depth = editor_->undo_depth();
    state_.redo_depth = editor_->redo_depth();
    std::string validation_error;
    state_.validation_ok = editor_->validate(&validation_error);
    state_.validation_error = std::move(validation_error);
    state_.layout_warnings = editor_->layout_warnings();
    if (state_.edit_count == 0) {
        saved_once_ = false;
    }
    state_.saved = saved_once_;
}

auto SceneWorkspace::reload() -> bool
{
    state_.error.clear();
    state_.save_error.clear();
    state_.last_edit.clear();
    if (!config_.scene_path.empty()) {
        try {
            editor_ = fogrescue::core::SceneEditor::from_file(config_.scene_path);
            state_.status = "loaded";
            state_.loaded = true;
            state_.selected_index = 0;
            saved_once_ = false;
            state_.saved = false;
            refresh();
            return true;
        } catch (std::exception const& error) {
            state_.error = error.what();
        }
    } else {
        state_.error = "missing scene path";
    }
    editor_.reset();
    state_.status = state_.configured ? "error" : "not_configured";
    state_.loaded = false;
    refresh();
    return false;
}

void SceneWorkspace::select_index(std::size_t index)
{
    if (state_.entities.empty()) {
        state_.selected_index = 0;
        return;
    }
    state_.selected_index = std::min(index, state_.entities.size() - 1U);
}

void SceneWorkspace::select_delta(int delta)
{
    if (state_.entities.empty() || delta == 0) {
        return;
    }
    const auto count = static_cast<long long>(state_.entities.size());
    const auto current = static_cast<long long>(state_.selected_index);
    const long long next = ((current + delta) % count + count) % count;
    state_.selected_index = static_cast<std::size_t>(next);
}

void SceneWorkspace::apply_outcome(std::string edit, bool ok, std::string error)
{
    state_.last_edit = std::move(edit);
    if (!ok) {
        state_.error = std::move(error);
        return;
    }
    state_.error.clear();
    saved_once_ = false;
    state_.saved = false;
    refresh();
}

auto SceneWorkspace::adjust_position(int axis, double delta) -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("position", false, "no scene/entity selected");
        return false;
    }
    fogrescue::core::Vec3 position{entity->x_m, entity->y_m, entity->z_m};
    if (axis == 0) {
        position.x += delta;
    } else if (axis == 1) {
        position.y += delta;
    } else if (axis == 2) {
        position.z += delta;
    } else {
        apply_outcome("position", false, "position axis must be 0, 1 or 2");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_position(entity->id, position, error);
    const char* axis_name = axis == 0 ? "x" : (axis == 1 ? "y" : "z");
    apply_outcome(std::string("position.") + axis_name + (delta >= 0.0 ? "+=" : "-="), ok,
                  std::move(error));
    return ok;
}

auto SceneWorkspace::adjust_yaw(double delta) -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("yaw", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_yaw(entity->id, entity->yaw_rad + delta, error);
    apply_outcome(std::string("yaw") + (delta >= 0.0 ? "+=" : "-="), ok, std::move(error));
    return ok;
}

auto SceneWorkspace::adjust_extent(int axis, double delta) -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("extent", false, "no scene/entity selected");
        return false;
    }
    fogrescue::core::Vec3 extent{entity->extent_x_m, entity->extent_y_m, entity->extent_z_m};
    if (axis == 0) {
        extent.x = std::max(0.01, extent.x + delta);
    } else if (axis == 1) {
        extent.y = std::max(0.01, extent.y + delta);
    } else if (axis == 2) {
        extent.z = std::max(0.01, extent.z + delta);
    } else {
        apply_outcome("extent", false, "extent axis must be 0, 1 or 2");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_extent(entity->id, extent, error);
    const char* axis_name = axis == 0 ? "x" : (axis == 1 ? "y" : "z");
    apply_outcome(std::string("extent.") + axis_name + (delta >= 0.0 ? "+=" : "-="), ok,
                  std::move(error));
    return ok;
}

auto SceneWorkspace::adjust_reflectivity(double delta) -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("reflectivity", false, "no scene/entity selected");
        return false;
    }
    const double value = std::clamp(entity->range_reflectivity + delta, 0.0, 1.0);
    std::string error;
    const bool ok = editor_->set_entity_range_reflectivity(entity->id, value, error);
    apply_outcome(std::string("reflectivity") + (delta >= 0.0 ? "+=" : "-="), ok, std::move(error));
    return ok;
}

auto SceneWorkspace::adjust_arena(int axis, double delta) -> bool
{
    if (!editor_.has_value() || axis < 0 || axis > 1) {
        apply_outcome("arena", false, "no scene selected or invalid arena axis");
        return false;
    }
    double width = state_.arena_width_m;
    double height = state_.arena_height_m;
    if (axis == 0) {
        width = std::max(0.1, width + delta);
    } else {
        height = std::max(0.1, height + delta);
    }
    std::string error;
    const bool ok = editor_->set_arena(width, height, error);
    apply_outcome(
        std::string(axis == 0 ? "arena.width" : "arena.height") + (delta >= 0.0 ? "+=" : "-="), ok,
        std::move(error));
    return ok;
}

auto SceneWorkspace::toggle_visible() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("visible", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_visible(entity->id, !entity->visible, error);
    apply_outcome("visible.toggle", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::toggle_observation_visible() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("observation_visible", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok =
        editor_->set_entity_observation_visible(entity->id, !entity->observation_visible, error);
    apply_outcome("observation_visible.toggle", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::toggle_sensor_visible() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("sensor_visible", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_sensor_visible(entity->id, !entity->sensor_visible, error);
    apply_outcome("sensor_visible.toggle", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::toggle_collidable() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("collidable", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    // Validation rejects enabling physical collision on virtual-layer entities.
    const bool ok = editor_->set_entity_collidable(entity->id, !entity->collidable, error);
    apply_outcome("collidable.toggle", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::toggle_virtual_collidable() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("virtual_collidable", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok =
        editor_->set_entity_virtual_collidable(entity->id, !entity->virtual_collidable, error);
    apply_outcome("virtual_collidable.toggle", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::duplicate_selected() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("duplicate", false, "no scene/entity selected");
        return false;
    }
    const std::string new_id = unique_id(editor_->scene(), entity->id + "_copy");
    std::string error;
    const bool ok =
        editor_->duplicate_entity(entity->id, new_id, fogrescue::core::Vec3{0.1, 0.0, 0.0}, error);
    apply_outcome("duplicate", ok, std::move(error));
    if (ok) {
        for (std::size_t index = 0; index < state_.entities.size(); ++index) {
            if (state_.entities[index].id == new_id) {
                state_.selected_index = index;
                break;
            }
        }
    }
    return ok;
}

auto SceneWorkspace::add_obstacle() -> bool
{
    if (!editor_.has_value()) {
        apply_outcome("add_obstacle", false, "no scene loaded");
        return false;
    }
    const fogrescue::core::SceneDefinition& scene = editor_->scene();
    fogrescue::core::EntityDefinition entity;
    entity.id = unique_numbered_id(scene, "obstacle_added_");
    entity.layer = fogrescue::core::WorldLayer::kPhysical;
    entity.kind = fogrescue::core::EntityKind::kRealObstacle;
    entity.shape = fogrescue::core::EntityShape::kBox;
    entity.placement.position_m =
        fogrescue::core::Vec3{scene.arena_width_m * 0.5, scene.arena_height_m * 0.5, 0.0};
    entity.extent_x_m = 0.4;
    entity.extent_y_m = 0.4;
    entity.extent_z_m = 0.5;
    entity.collidable = true;
    entity.virtual_collidable = true;
    entity.visible = true;
    entity.observation_visible = true;
    entity.sensor_visible = true;
    entity.label = "added_obstacle";
    const std::string added_id = entity.id;
    std::string error;
    const bool ok = editor_->add_entity(std::move(entity), error);
    apply_outcome("add_obstacle", ok, std::move(error));
    if (ok) {
        for (std::size_t index = 0; index < state_.entities.size(); ++index) {
            if (state_.entities[index].id == added_id) {
                state_.selected_index = index;
                break;
            }
        }
    }
    return ok;
}

auto SceneWorkspace::remove_selected() -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("delete", false, "no scene/entity selected");
        return false;
    }
    const std::string entity_id = entity->id;
    std::string error;
    const bool ok = editor_->remove_entity(entity_id, error);
    apply_outcome("delete", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::move_selected_to(double x_m, double y_m) -> bool
{
    const SceneEntityInfo* entity = selected_entity();
    if (!editor_.has_value() || entity == nullptr) {
        apply_outcome("move", false, "no scene/entity selected");
        return false;
    }
    std::string error;
    const bool ok = editor_->set_entity_position(
        entity->id, fogrescue::core::Vec3{x_m, y_m, entity->z_m}, error);
    apply_outcome("move", ok, std::move(error));
    return ok;
}

auto SceneWorkspace::undo() -> bool
{
    if (!editor_.has_value()) {
        apply_outcome("undo", false, "no scene loaded");
        return false;
    }
    if (!editor_->undo()) {
        apply_outcome("undo", false, "nothing to undo");
        return false;
    }
    saved_once_ = false;
    state_.saved = false;
    state_.save_error.clear();
    state_.last_edit = "undo";
    state_.error.clear();
    refresh();
    return true;
}

auto SceneWorkspace::redo() -> bool
{
    if (!editor_.has_value()) {
        apply_outcome("redo", false, "no scene loaded");
        return false;
    }
    if (!editor_->redo()) {
        apply_outcome("redo", false, "nothing to redo");
        return false;
    }
    saved_once_ = false;
    state_.saved = false;
    state_.save_error.clear();
    state_.last_edit = "redo";
    state_.error.clear();
    refresh();
    return true;
}

auto SceneWorkspace::reset_edits() -> bool
{
    if (!editor_.has_value()) {
        apply_outcome("reset", false, "no scene loaded");
        return false;
    }
    editor_->reset();
    saved_once_ = false;
    state_.saved = false;
    state_.save_error.clear();
    state_.last_edit = "reset";
    state_.error.clear();
    refresh();
    return true;
}

auto SceneWorkspace::validate() -> bool
{
    if (!editor_.has_value()) {
        return false;
    }
    refresh();
    return state_.validation_ok;
}

auto SceneWorkspace::save() -> bool
{
    state_.save_error.clear();
    state_.saved = false;
    if (!editor_.has_value()) {
        state_.save_error = "no scene loaded";
        return false;
    }
    if (config_.save_path.empty()) {
        state_.save_error = "no scene save path configured (use --scene-save=<path>)";
        return false;
    }
    std::string error;
    if (!editor_->save_to_file(config_.save_path, error)) {
        state_.save_error = std::move(error);
        return false;
    }
    saved_once_ = true;
    state_.saved = true;
    ++state_.save_count;
    state_.save_file = config_.save_path.string();
    state_.last_edit = "save";
    return true;
}

auto SceneWorkspace::state_json() const -> std::string
{
    Json root = Json::object();
    root["configured"] = state_.configured;
    root["loaded"] = state_.loaded;
    root["status"] = state_.status;
    root["error"] = state_.error;
    root["scene_file"] = state_.scene_file;
    root["save_file"] = state_.save_file;
    root["save_error"] = state_.save_error;
    root["scene_id"] = state_.scene_id;
    root["scene_status"] = state_.scene_status;
    root["arena"] = {{"width_m", state_.arena_width_m}, {"height_m", state_.arena_height_m}};
    root["entity_count"] = state_.entities.size();
    root["selected_index"] = state_.selected_index;
    Json entities = Json::array();
    for (auto const& entity : state_.entities) {
        entities.push_back(entity_to_json(entity));
    }
    root["entities"] = std::move(entities);
    if (const SceneEntityInfo* selected = selected_entity(); selected != nullptr) {
        root["selected_entity"] = entity_to_json(*selected);
    } else {
        root["selected_entity"] = nullptr;
    }
    root["dirty"] = state_.dirty;
    root["edit_count"] = state_.edit_count;
    root["validation_ok"] = state_.validation_ok;
    root["validation_error"] = state_.validation_error;
    root["validation_state"] = state_.validation_ok ? "valid" : "invalid";
    Json layout_warnings = Json::array();
    for (const auto& warning : state_.layout_warnings) {
        layout_warnings.push_back(Json{{"code", warning.code},
                                       {"entity_id", warning.entity_id},
                                       {"other_entity_id", warning.other_entity_id},
                                       {"message", warning.message}});
    }
    root["layout_warning_count"] = state_.layout_warnings.size();
    root["layout_warnings"] = std::move(layout_warnings);
    root["last_edit"] = state_.last_edit;
    root["saved"] = state_.saved;
    root["save_count"] = state_.save_count;
    root["undo_depth"] = state_.undo_depth;
    root["redo_depth"] = state_.redo_depth;
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
