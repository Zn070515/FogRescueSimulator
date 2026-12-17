#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/camera.hpp"

namespace fogrescue::core {

/// Error raised for malformed or schema-invalid scene definitions.
class SceneLoadError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

/// World ownership of a scene entity (docs/03_WORLD.md).
enum class WorldLayer : std::uint8_t {
    kPhysical = 1,
    kVirtual = 2,
    kCompetition = 3,
};

enum class EntityKind : std::uint8_t {
    kRoad = 1,
    kBoundary = 2,
    kRealObstacle = 3,
    kVirtualEntity = 4,
    kQrMarker = 5,
    kSign = 6,
    kFogZone = 7,
};

enum class EntityShape : std::uint8_t {
    kBox = 1,
    kCylinder = 2,
    kPlane = 3,
    kZone = 4,
};

struct Placement
{
    Vec3 position_m{};  // bottom-center reference point in world coordinates (Z up)
    double yaw_rad = 0.0;
};

struct EntityDefinition
{
    std::string id;
    WorldLayer layer = WorldLayer::kPhysical;
    EntityKind kind = EntityKind::kRoad;
    EntityShape shape = EntityShape::kBox;
    Placement placement{};
    double extent_x_m = 0.0;
    double extent_y_m = 0.0;
    double extent_z_m = 0.0;
    /// Physical-world collision participation (real obstacles only; virtual layer
    /// entities must keep this false).
    bool collidable = false;
    /// Whether the entity participates in virtual task rules/collisions (e.g.
    /// virtual pedestrian, virtual signs, fog zone, out-of-bounds boundary).
    bool virtual_collidable = false;
    /// Developer view visibility.
    bool visible = true;
    /// Competition display/vehicle camera observation visibility.
    bool observation_visible = true;
    /// Distance-sensor (radar/ToF) detection eligibility. Virtual road/signs/
    /// pedestrians are false by default; real obstacles are true by default.
    bool sensor_visible = true;
    /// Experimental distance-sensor return reflectivity coefficient in [0, 1]
    /// (docs/04: reflection): per-entity detection return probability. 1.0
    /// (default) preserves legacy behaviour; 0.0 is never returned. Uncalibrated.
    double range_reflectivity = 1.0;
    std::string label;  // QR payload, sign type, task tag, etc.

    auto physical_collision() const noexcept -> bool
    {
        return collidable;
    }
    auto virtual_task_collision() const noexcept -> bool
    {
        return virtual_collidable;
    }
    auto vehicle_camera_visible() const noexcept -> bool
    {
        return observation_visible;
    }
    auto distance_sensor_visible() const noexcept -> bool
    {
        return sensor_visible;
    }
};

/// Static authoritative scene definition loaded from versioned JSON.
struct SceneDefinition
{
    int schema_version = 0;
    std::string id;
    std::string status;
    double arena_width_m = 0.0;
    double arena_height_m = 0.0;
    std::vector<EntityDefinition> entities;

    /// Entities owned by one layer, in declaration order.
    /// Returned pointers are valid until `entities` is modified.
    auto entities_in_layer(WorldLayer layer) const -> std::vector<EntityDefinition const*>;

    /// Returns the entity with the given id, or nullptr when absent.
    /// Returned pointer is valid until `entities` is modified.
    auto find_entity(std::string_view entity_id) const noexcept -> EntityDefinition const*;
};

/// Parses and validates a scene JSON document. Throws SceneLoadError with the
/// offending field path for syntax errors, missing/unknown fields, wrong types,
/// duplicate ids, non-positive extents, unsupported enum values or layer conflicts.
auto load_scene_from_json(std::string_view json_text) -> SceneDefinition;

/// Loads a scene JSON file from disk. Throws SceneLoadError when the file cannot
/// be opened/read or fails validation.
auto load_scene_from_file(std::string const& path) -> SceneDefinition;

}  // namespace fogrescue::core
