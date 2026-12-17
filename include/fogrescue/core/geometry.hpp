#pragma once

#include <optional>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Result of a 2D circle-versus-entity footprint overlap query.
struct CircleEntityOverlap
{
    bool overlapping = false;
    double penetration_m = 0.0;
};

/// Result of an entity-versus-entity footprint overlap query (2D footprint AND
/// overlapping vertical spans). Penetration is the estimated overlap depth in
/// metres (minimum separating-axis overlap for boxes).
struct EntityEntityOverlap
{
    bool overlapping = false;
    double penetration_m = 0.0;
};

/// Shared authoritative entity geometry queries used by both collision detection
/// and distance sensors so long boxes, rotated boxes and vertical extents are
/// not approximated by a single bounding circle.
///
/// Entity placement follows the scene convention: `position_m` is the
/// bottom-center reference point (Z up), and yaw rotates the local X/Y footprint.
/// `kCylinder` uses extent_x_m as diameter; `kBox`/`kZone`/`kPlane` use the
/// oriented rectangle extent_x_m x extent_y_m. Vertical span is
/// [position_m.z, position_m.z + extent_z_m].

/// Returns the ray hit distance for a horizontal (+Z constant) ray starting at
/// (origin_x, origin_y, origin_z) in unit direction (dir_x, dir_y), or nullopt
/// when the ray misses the entity volume within [0, max_range_m].
auto ray_entity_hit_distance(EntityDefinition const& entity, Vec3 const& position_m, double yaw_rad,
                             double origin_x, double origin_y, double origin_z, double dir_x,
                             double dir_y, double max_range_m) -> std::optional<double>;

/// Returns overlap between a circle (vehicle envelope) and an entity's 2D
/// footprint. Penetration is the overlap depth in metres.
auto circle_vs_entity_xy(EntityDefinition const& entity, Vec3 const& position_m, double yaw_rad,
                         double circle_x, double circle_y, double circle_radius)
    -> CircleEntityOverlap;

/// Returns overlap between two entity volumes: cylinders use extent_x_m as
/// diameter; boxes/zones/planes use oriented rectangles extent_x_m x extent_y_m;
/// vertical spans [position.z, position.z + extent_z_m] must also overlap.
/// Touching (zero penetration) is not overlapping. Experimental/uncalibrated
/// geometry shared by entity-entity collision detection.
auto entity_vs_entity_xy(EntityDefinition const& a, Vec3 const& position_a_m, double yaw_a,
                         EntityDefinition const& b, Vec3 const& position_b_m, double yaw_b)
    -> EntityEntityOverlap;

}  // namespace fogrescue::core
