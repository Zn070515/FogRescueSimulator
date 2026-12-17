#include "fogrescue/core/scene.hpp"

#include <cmath>
#include <fstream>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto error_at(std::string const& path, std::string const& message) -> SceneLoadError
{
    return SceneLoadError(path + ": " + message);
}

auto require_object(Json const& value, std::string const& path) -> Json const&
{
    if (!value.is_object()) {
        throw error_at(path, "expected object");
    }
    return value;
}

void require_allowed_keys(Json const& object, std::initializer_list<char const*> allowed,
                          std::string const& path)
{
    require_object(object, path);
    for (auto const& item : object.items()) {
        bool ok = false;
        for (char const* key : allowed) {
            if (item.key() == key) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            throw error_at(path, "unknown field '" + item.key() + "'");
        }
    }
}

auto require_field(Json const& object, char const* key, std::string const& path) -> Json const&
{
    require_object(object, path);
    auto const it = object.find(key);
    if (it == object.end()) {
        throw error_at(path, std::string("missing field '") + key + "'");
    }
    return *it;
}

auto require_string(Json const& object, char const* key, std::string const& path, bool non_empty)
    -> std::string
{
    auto const& value = require_field(object, key, path);
    if (!value.is_string()) {
        throw error_at(path + "." + key, "expected string");
    }
    std::string text = value.get<std::string>();
    if (non_empty && text.empty()) {
        throw error_at(path + "." + key, "must not be empty");
    }
    return text;
}

auto require_number(Json const& value, std::string const& path) -> double
{
    if (!value.is_number()) {
        throw error_at(path, "expected number");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        throw error_at(path, "must be finite");
    }
    return number;
}

auto require_positive(Json const& value, std::string const& path) -> double
{
    const double number = require_number(value, path);
    if (!(number > 0.0)) {
        throw error_at(path, "must be positive");
    }
    return number;
}

auto parse_vec3(Json const& object, char const* key, std::string const& path) -> Vec3
{
    auto const& value = require_field(object, key, path);
    const std::string field_path = path + "." + key;
    if (!value.is_array() || value.size() != 3) {
        throw error_at(field_path, "expected array of 3 numbers");
    }
    Vec3 result;
    result.x = require_number(value[0], field_path + "[0]");
    result.y = require_number(value[1], field_path + "[1]");
    result.z = require_number(value[2], field_path + "[2]");
    return result;
}

auto parse_optional_bool(Json const& object, char const* key, std::string const& path,
                         bool default_value) -> bool
{
    if (!object.contains(key)) {
        return default_value;
    }
    auto const& value = object.at(key);
    if (!value.is_boolean()) {
        throw error_at(path + "." + key, "expected boolean");
    }
    return value.get<bool>();
}

auto parse_layer(std::string const& text, std::string const& path) -> WorldLayer
{
    if (text == "physical") {
        return WorldLayer::kPhysical;
    }
    if (text == "virtual") {
        return WorldLayer::kVirtual;
    }
    if (text == "competition") {
        return WorldLayer::kCompetition;
    }
    throw error_at(path, "unsupported layer '" + text + "'");
}

auto parse_kind(std::string const& text, std::string const& path) -> EntityKind
{
    if (text == "road") {
        return EntityKind::kRoad;
    }
    if (text == "boundary") {
        return EntityKind::kBoundary;
    }
    if (text == "real_obstacle") {
        return EntityKind::kRealObstacle;
    }
    if (text == "virtual_entity") {
        return EntityKind::kVirtualEntity;
    }
    if (text == "qr_marker") {
        return EntityKind::kQrMarker;
    }
    if (text == "sign") {
        return EntityKind::kSign;
    }
    if (text == "fog_zone") {
        return EntityKind::kFogZone;
    }
    throw error_at(path, "unsupported kind '" + text + "'");
}

auto parse_shape(std::string const& text, std::string const& path) -> EntityShape
{
    if (text == "box") {
        return EntityShape::kBox;
    }
    if (text == "cylinder") {
        return EntityShape::kCylinder;
    }
    if (text == "plane") {
        return EntityShape::kPlane;
    }
    if (text == "zone") {
        return EntityShape::kZone;
    }
    throw error_at(path, "unsupported shape '" + text + "'");
}

auto parse_entity(Json const& value, std::string const& path) -> EntityDefinition
{
    require_allowed_keys(value,
                         {"id", "layer", "kind", "shape", "position_m", "yaw_rad", "extent_m",
                          "collidable", "virtual_collidable", "visible", "observation_visible",
                          "sensor_visible", "range_reflectivity", "label"},
                         path);

    EntityDefinition entity;
    entity.id = require_string(value, "id", path, true);
    entity.layer = parse_layer(require_string(value, "layer", path, true), path + ".layer");
    entity.kind = parse_kind(require_string(value, "kind", path, true), path + ".kind");
    entity.shape = parse_shape(require_string(value, "shape", path, true), path + ".shape");
    entity.placement.position_m = parse_vec3(value, "position_m", path);

    if (value.contains("yaw_rad")) {
        entity.placement.yaw_rad = require_number(value.at("yaw_rad"), path + ".yaw_rad");
    }

    auto const& extent = require_field(value, "extent_m", path);
    const std::string extent_path = path + ".extent_m";
    if (!extent.is_array() || extent.size() != 3) {
        throw error_at(extent_path, "expected array of 3 positive numbers");
    }
    entity.extent_x_m = require_positive(extent[0], extent_path + "[0]");
    entity.extent_y_m = require_positive(extent[1], extent_path + "[1]");
    entity.extent_z_m = require_positive(extent[2], extent_path + "[2]");

    entity.collidable = parse_optional_bool(value, "collidable", path, false);
    const bool default_virtual_collidable =
        entity.layer == WorldLayer::kVirtual || entity.kind == EntityKind::kRealObstacle;
    entity.virtual_collidable =
        parse_optional_bool(value, "virtual_collidable", path, default_virtual_collidable);
    entity.visible = parse_optional_bool(value, "visible", path, true);
    entity.observation_visible = parse_optional_bool(value, "observation_visible", path, true);
    entity.sensor_visible =
        parse_optional_bool(value, "sensor_visible", path, entity.layer == WorldLayer::kPhysical);

    if (value.contains("range_reflectivity")) {
        entity.range_reflectivity =
            require_number(value.at("range_reflectivity"), path + ".range_reflectivity");
        if (entity.range_reflectivity < 0.0 || entity.range_reflectivity > 1.0) {
            throw error_at(path + ".range_reflectivity", "must be in [0, 1]");
        }
    }

    if (value.contains("label")) {
        auto const& label = value.at("label");
        if (!label.is_string()) {
            throw error_at(path + ".label", "expected string");
        }
        entity.label = label.get<std::string>();
    }

    // Dual-world ownership consistency (docs/03_WORLD.md): the course surface,
    // boundaries, QR/sign boards, virtual pedestrians and fog are generated by
    // the virtual competition world; only real obstacles belong to the physical world.
    if (entity.kind == EntityKind::kRealObstacle && entity.layer != WorldLayer::kPhysical) {
        throw error_at(path, "real_obstacle must use layer 'physical'");
    }
    if (entity.kind == EntityKind::kRoad && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "road must use layer 'virtual' (virtual competition world)");
    }
    if (entity.kind == EntityKind::kBoundary && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "boundary must use layer 'virtual' (virtual competition world)");
    }
    if (entity.kind == EntityKind::kVirtualEntity && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "virtual_entity must use layer 'virtual'");
    }
    if (entity.kind == EntityKind::kFogZone && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "fog_zone must use layer 'virtual'");
    }
    if (entity.kind == EntityKind::kQrMarker && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "qr_marker must use layer 'virtual' (virtual competition world)");
    }
    if (entity.kind == EntityKind::kSign && entity.layer != WorldLayer::kVirtual) {
        throw error_at(path, "sign must use layer 'virtual' (virtual competition world)");
    }
    if (entity.kind == EntityKind::kQrMarker && entity.label.empty()) {
        throw error_at(path + ".label", "qr_marker requires a non-empty label");
    }
    if (entity.collidable && entity.layer != WorldLayer::kPhysical) {
        throw error_at(path + ".collidable",
                       "physical collision is only allowed for layer 'physical' entities");
    }
    return entity;
}

}  // namespace

auto SceneDefinition::entities_in_layer(WorldLayer layer) const
    -> std::vector<EntityDefinition const*>
{
    std::vector<EntityDefinition const*> result;
    for (auto const& entity : entities) {
        if (entity.layer == layer) {
            result.push_back(&entity);
        }
    }
    return result;
}

auto SceneDefinition::find_entity(std::string_view entity_id) const noexcept
    -> EntityDefinition const*
{
    for (auto const& entity : entities) {
        if (entity.id == entity_id) {
            return &entity;
        }
    }
    return nullptr;
}

auto load_scene_from_json(std::string_view json_text) -> SceneDefinition
{
    Json root;
    try {
        root = Json::parse(json_text.begin(), json_text.end());
    } catch (Json::exception const& error) {
        throw SceneLoadError(std::string("scene JSON parse error: ") + error.what());
    }

    const std::string root_path = "$";
    require_allowed_keys(root, {"schema_version", "id", "status", "arena", "entities"}, root_path);

    auto const& schema_version = require_field(root, "schema_version", root_path);
    if (!schema_version.is_number_integer()) {
        throw error_at("$.schema_version", "expected integer");
    }
    bool version_is_one = false;
    if (schema_version.is_number_unsigned()) {
        version_is_one = schema_version.get<std::uint64_t>() == 1U;
    } else {
        version_is_one = schema_version.get<std::int64_t>() == 1;
    }
    if (!version_is_one) {
        throw error_at("$.schema_version", "unsupported schema_version (expected 1)");
    }

    SceneDefinition scene;
    scene.schema_version = 1;
    scene.id = require_string(root, "id", root_path, true);
    scene.status = require_string(root, "status", root_path, true);

    auto const& arena = require_field(root, "arena", root_path);
    require_allowed_keys(arena, {"width_m", "height_m"}, "$.arena");
    scene.arena_width_m =
        require_positive(require_field(arena, "width_m", "$.arena"), "$.arena.width_m");
    scene.arena_height_m =
        require_positive(require_field(arena, "height_m", "$.arena"), "$.arena.height_m");

    auto const& entities = require_field(root, "entities", root_path);
    if (!entities.is_array()) {
        throw error_at("$.entities", "expected array");
    }
    std::unordered_set<std::string> ids;
    for (std::size_t i = 0; i < entities.size(); ++i) {
        const std::string entity_path = "$.entities[" + std::to_string(i) + "]";
        EntityDefinition entity = parse_entity(entities[i], entity_path);
        if (!ids.insert(entity.id).second) {
            throw error_at(entity_path + ".id", "duplicate entity id '" + entity.id + "'");
        }
        scene.entities.push_back(std::move(entity));
    }
    return scene;
}

auto load_scene_from_file(std::string const& path) -> SceneDefinition
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw SceneLoadError("failed to open scene file: " + path);
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        throw SceneLoadError("failed to read scene file: " + path);
    }
    try {
        return load_scene_from_json(buffer.str());
    } catch (SceneLoadError const& error) {
        throw SceneLoadError(path + ": " + error.what());
    }
}

}  // namespace fogrescue::core
