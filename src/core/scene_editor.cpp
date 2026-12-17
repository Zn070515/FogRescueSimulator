#include "fogrescue/core/scene_editor.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <system_error>
#include <utility>

#include "fogrescue/core/file_replace.hpp"
#include "fogrescue/core/geometry.hpp"

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto layer_name(WorldLayer layer) -> char const*
{
    switch (layer) {
        case WorldLayer::kPhysical:
            return "physical";
        case WorldLayer::kVirtual:
            return "virtual";
        case WorldLayer::kCompetition:
            return "competition";
    }
    return "virtual";
}

auto kind_name(EntityKind kind) -> char const*
{
    switch (kind) {
        case EntityKind::kRoad:
            return "road";
        case EntityKind::kBoundary:
            return "boundary";
        case EntityKind::kRealObstacle:
            return "real_obstacle";
        case EntityKind::kVirtualEntity:
            return "virtual_entity";
        case EntityKind::kQrMarker:
            return "qr_marker";
        case EntityKind::kSign:
            return "sign";
        case EntityKind::kFogZone:
            return "fog_zone";
    }
    return "road";
}

auto shape_name(EntityShape shape) -> char const*
{
    switch (shape) {
        case EntityShape::kBox:
            return "box";
        case EntityShape::kCylinder:
            return "cylinder";
        case EntityShape::kPlane:
            return "plane";
        case EntityShape::kZone:
            return "zone";
    }
    return "box";
}

auto finite_or_error(double value, char const* name, std::string& error) -> bool
{
    if (!std::isfinite(value)) {
        error = std::string(name) + " must be finite";
        return false;
    }
    return true;
}

auto vec3_finite_or_error(Vec3 value, char const* name, std::string& error) -> bool
{
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        error = std::string(name) + " components must be finite";
        return false;
    }
    return true;
}

}  // namespace

auto scene_to_json(SceneDefinition const& scene, int indent) -> std::string
{
    Json root = Json::object();
    root["schema_version"] = scene.schema_version;
    root["id"] = scene.id;
    root["status"] = scene.status;
    root["arena"] = {{"width_m", scene.arena_width_m}, {"height_m", scene.arena_height_m}};
    Json entities = Json::array();
    for (auto const& entity : scene.entities) {
        Json item = Json::object();
        item["id"] = entity.id;
        item["layer"] = layer_name(entity.layer);
        item["kind"] = kind_name(entity.kind);
        item["shape"] = shape_name(entity.shape);
        item["position_m"] = {entity.placement.position_m.x, entity.placement.position_m.y,
                              entity.placement.position_m.z};
        item["yaw_rad"] = entity.placement.yaw_rad;
        item["extent_m"] = {entity.extent_x_m, entity.extent_y_m, entity.extent_z_m};
        item["collidable"] = entity.collidable;
        item["virtual_collidable"] = entity.virtual_collidable;
        item["visible"] = entity.visible;
        item["observation_visible"] = entity.observation_visible;
        item["sensor_visible"] = entity.sensor_visible;
        item["range_reflectivity"] = entity.range_reflectivity;
        item["label"] = entity.label;
        entities.push_back(std::move(item));
    }
    root["entities"] = std::move(entities);
    return indent >= 0 ? root.dump(indent) : root.dump();
}

SceneEditor::SceneEditor(std::string source_json, SceneDefinition scene)
    : source_json_(std::move(source_json)), scene_(std::move(scene)), original_(scene_)
{
}

auto SceneEditor::from_json(std::string_view json_text) -> SceneEditor
{
    SceneDefinition scene = load_scene_from_json(json_text);
    return SceneEditor(std::string(json_text), std::move(scene));
}

auto SceneEditor::from_file(std::filesystem::path const& path) -> SceneEditor
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw SceneLoadError("failed to open scene file: " + path.string());
    }
    std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        throw SceneLoadError("failed to read scene file: " + path.string());
    }
    try {
        return from_json(text);
    } catch (SceneLoadError const& error) {
        throw SceneLoadError(path.string() + ": " + error.what());
    }
}

auto SceneEditor::scene() const noexcept -> SceneDefinition const&
{
    return scene_;
}

auto SceneEditor::source_json() const noexcept -> std::string const&
{
    return source_json_;
}

auto SceneEditor::to_json(int indent) const -> std::string
{
    return scene_to_json(scene_, indent);
}

auto SceneEditor::dirty() const noexcept -> bool
{
    return edit_count_ > 0;
}

auto SceneEditor::edit_count() const noexcept -> std::size_t
{
    return edit_count_;
}

auto SceneEditor::commit(SceneDefinition candidate, std::string& error) -> bool
{
    const std::string candidate_json = scene_to_json(candidate, -1);
    try {
        (void)load_scene_from_json(candidate_json);
    } catch (SceneLoadError const& validation_error) {
        error = validation_error.what();
        return false;
    }
    undo_stack_.push_back(HistoryEntry{scene_, edit_count_});
    if (undo_stack_.size() > kMaxUndoEntries) {
        undo_stack_.erase(undo_stack_.begin());
    }
    redo_stack_.clear();
    scene_ = std::move(candidate);
    ++edit_count_;
    error.clear();
    return true;
}

auto SceneEditor::undo() -> bool
{
    if (undo_stack_.empty()) {
        return false;
    }
    HistoryEntry previous = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    if (redo_stack_.size() >= kMaxUndoEntries) {
        redo_stack_.erase(redo_stack_.begin());
    }
    redo_stack_.push_back(HistoryEntry{std::move(scene_), edit_count_});
    scene_ = std::move(previous.scene);
    edit_count_ = previous.edit_count;
    return true;
}

auto SceneEditor::redo() -> bool
{
    if (redo_stack_.empty()) {
        return false;
    }
    HistoryEntry next = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    if (undo_stack_.size() >= kMaxUndoEntries) {
        undo_stack_.erase(undo_stack_.begin());
    }
    undo_stack_.push_back(HistoryEntry{std::move(scene_), edit_count_});
    scene_ = std::move(next.scene);
    edit_count_ = next.edit_count;
    return true;
}

auto SceneEditor::can_undo() const noexcept -> bool
{
    return !undo_stack_.empty();
}

auto SceneEditor::can_redo() const noexcept -> bool
{
    return !redo_stack_.empty();
}

auto SceneEditor::undo_depth() const noexcept -> std::size_t
{
    return undo_stack_.size();
}

auto SceneEditor::redo_depth() const noexcept -> std::size_t
{
    return redo_stack_.size();
}

auto SceneEditor::validate(std::string* error) const -> bool
{
    try {
        (void)load_scene_from_json(scene_to_json(scene_, -1));
        return true;
    } catch (SceneLoadError const& validation_error) {
        if (error != nullptr) {
            *error = validation_error.what();
        }
        return false;
    }
}

auto SceneEditor::add_entity(EntityDefinition entity, std::string& error) -> bool
{
    if (entity.id.empty()) {
        error = "$.entities: entity id must not be empty";
        return false;
    }
    if (scene_.find_entity(entity.id) != nullptr) {
        error = "$.entities: duplicate entity id '" + entity.id + "'";
        return false;
    }
    SceneDefinition candidate = scene_;
    candidate.entities.push_back(std::move(entity));
    return commit(std::move(candidate), error);
}

auto SceneEditor::remove_entity(std::string_view entity_id, std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool removed = false;
    for (auto it = candidate.entities.begin(); it != candidate.entities.end(); ++it) {
        if (it->id == entity_id) {
            candidate.entities.erase(it);
            removed = true;
            break;
        }
    }
    if (!removed) {
        error = "$.entities: unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::duplicate_entity(std::string_view entity_id, std::string new_id, Vec3 offset_m,
                                   std::string& error) -> bool
{
    if (new_id.empty()) {
        error = "$.entities: duplicate entity id must not be empty";
        return false;
    }
    if (!vec3_finite_or_error(offset_m, "duplicate offset", error)) {
        return false;
    }
    const EntityDefinition* source = scene_.find_entity(entity_id);
    if (source == nullptr) {
        error = "$.entities: unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    if (scene_.find_entity(new_id) != nullptr) {
        error = "$.entities: duplicate entity id '" + new_id + "'";
        return false;
    }
    EntityDefinition copy = *source;
    copy.id = std::move(new_id);
    copy.placement.position_m.x += offset_m.x;
    copy.placement.position_m.y += offset_m.y;
    copy.placement.position_m.z += offset_m.z;
    SceneDefinition candidate = scene_;
    candidate.entities.push_back(std::move(copy));
    return commit(std::move(candidate), error);
}

auto SceneEditor::layout_warnings() const -> std::vector<SceneLayoutWarning>
{
    std::vector<SceneLayoutWarning> warnings;
    constexpr double kTolerance = 1e-9;
    for (const auto& entity : scene_.entities) {
        const Vec3& pos = entity.placement.position_m;
        double half_x = 0.0;
        double half_y = 0.0;
        if (entity.shape == EntityShape::kCylinder) {
            half_x = entity.extent_x_m * 0.5;
            half_y = entity.extent_x_m * 0.5;
        } else {
            const double c = std::fabs(std::cos(entity.placement.yaw_rad));
            const double s = std::fabs(std::sin(entity.placement.yaw_rad));
            half_x = c * entity.extent_x_m * 0.5 + s * entity.extent_y_m * 0.5;
            half_y = s * entity.extent_x_m * 0.5 + c * entity.extent_y_m * 0.5;
        }
        const double min_x = pos.x - half_x;
        const double max_x = pos.x + half_x;
        const double min_y = pos.y - half_y;
        const double max_y = pos.y + half_y;
        if (min_x < -kTolerance || min_y < -kTolerance ||
            max_x > scene_.arena_width_m + kTolerance ||
            max_y > scene_.arena_height_m + kTolerance) {
            SceneLayoutWarning warning;
            warning.code = "out_of_arena";
            warning.entity_id = entity.id;
            warning.message = "entity '" + entity.id + "' footprint extends outside arena";
            warnings.push_back(std::move(warning));
        }
    }
    for (std::size_t i = 0; i < scene_.entities.size(); ++i) {
        const auto& a = scene_.entities[i];
        if (a.layer != WorldLayer::kPhysical || !a.collidable) {
            continue;
        }
        for (std::size_t j = i + 1; j < scene_.entities.size(); ++j) {
            const auto& b = scene_.entities[j];
            if (b.layer != WorldLayer::kPhysical || !b.collidable) {
                continue;
            }
            const auto overlap =
                entity_vs_entity_xy(a, a.placement.position_m, a.placement.yaw_rad, b,
                                    b.placement.position_m, b.placement.yaw_rad);
            if (!overlap.overlapping) {
                continue;
            }
            SceneLayoutWarning warning;
            warning.code = "physical_overlap";
            warning.entity_id = a.id;
            warning.other_entity_id = b.id;
            warning.message = "physical obstacles '" + a.id + "' and '" + b.id + "' overlap";
            warnings.push_back(std::move(warning));
        }
    }
    return warnings;
}

void SceneEditor::reset()
{
    scene_ = original_;
    edit_count_ = 0;
    undo_stack_.clear();
    redo_stack_.clear();
}

auto SceneEditor::save_to_file(std::filesystem::path const& path, std::string& error) const -> bool
{
    error.clear();
    if (!validate(&error)) {
        return false;
    }
    const std::string text = scene_to_json(scene_, 2) + "\n";
    const std::filesystem::path parent =
        path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path();
    std::error_code fs_error;
    std::filesystem::create_directories(parent, fs_error);
    if (fs_error) {
        error = "failed to create scene output directory: " + fs_error.message();
        return false;
    }
    const std::filesystem::path temp_path = path.string() + ".tmp";
    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "failed to open scene temp file: " + temp_path.string();
            return false;
        }
        out << text;
        out.flush();
        if (!out) {
            error = "failed to write scene temp file: " + temp_path.string();
            out.close();
            std::filesystem::remove(temp_path, fs_error);
            return false;
        }
    }
    if (!replace_file_safely(temp_path, path, fs_error)) {
        error = "failed to replace scene file: " + fs_error.message();
        std::filesystem::remove(temp_path, fs_error);
        return false;
    }
    return true;
}

auto SceneEditor::set_entity_position(std::string_view entity_id, Vec3 position_m,
                                      std::string& error) -> bool
{
    if (!vec3_finite_or_error(position_m, "position_m", error)) {
        return false;
    }
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.placement.position_m = position_m;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_yaw(std::string_view entity_id, double yaw_rad, std::string& error)
    -> bool
{
    if (!finite_or_error(yaw_rad, "yaw_rad", error)) {
        return false;
    }
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.placement.yaw_rad = yaw_rad;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_extent(std::string_view entity_id, Vec3 extent_m, std::string& error)
    -> bool
{
    if (!vec3_finite_or_error(extent_m, "extent_m", error)) {
        return false;
    }
    if (!(extent_m.x > 0.0) || !(extent_m.y > 0.0) || !(extent_m.z > 0.0)) {
        error = "extent_m components must be positive";
        return false;
    }
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.extent_x_m = extent_m.x;
            entity.extent_y_m = extent_m.y;
            entity.extent_z_m = extent_m.z;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_label(std::string_view entity_id, std::string label,
                                   std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.label = std::move(label);
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_visible(std::string_view entity_id, bool visible, std::string& error)
    -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.visible = visible;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_observation_visible(std::string_view entity_id, bool visible,
                                                 std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.observation_visible = visible;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_sensor_visible(std::string_view entity_id, bool visible,
                                            std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.sensor_visible = visible;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_collidable(std::string_view entity_id, bool collidable,
                                        std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.collidable = collidable;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_virtual_collidable(std::string_view entity_id, bool virtual_collidable,
                                                std::string& error) -> bool
{
    SceneDefinition candidate = scene_;
    bool found = false;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            entity.virtual_collidable = virtual_collidable;
            found = true;
            break;
        }
    }
    if (!found) {
        error = "unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_entity_range_reflectivity(std::string_view entity_id, double reflectivity,
                                                std::string& error) -> bool
{
    if (!finite_or_error(reflectivity, "range_reflectivity", error)) {
        return false;
    }
    if (reflectivity < 0.0 || reflectivity > 1.0) {
        error = "range_reflectivity must be in [0, 1]";
        return false;
    }
    SceneDefinition candidate = scene_;
    EntityDefinition* target = nullptr;
    for (auto& entity : candidate.entities) {
        if (entity.id == entity_id) {
            target = &entity;
            break;
        }
    }
    if (target == nullptr) {
        error = "$.entities: unknown entity '" + std::string(entity_id) + "'";
        return false;
    }
    target->range_reflectivity = reflectivity;
    return commit(std::move(candidate), error);
}

auto SceneEditor::set_arena(double width_m, double height_m, std::string& error) -> bool
{
    if (!finite_or_error(width_m, "arena.width_m", error) ||
        !finite_or_error(height_m, "arena.height_m", error)) {
        return false;
    }
    if (!(width_m > 0.0) || !(height_m > 0.0)) {
        error = "arena dimensions must be positive";
        return false;
    }
    SceneDefinition candidate = scene_;
    candidate.arena_width_m = width_m;
    candidate.arena_height_m = height_m;
    return commit(std::move(candidate), error);
}

}  // namespace fogrescue::core
