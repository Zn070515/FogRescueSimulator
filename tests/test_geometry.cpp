// Shared entity geometry queries: oriented boxes, cylinders, vertical extents
// and collision/sensor consistency (no bounding-circle over-approximation).
#include <cmath>
#include <memory>
#include <string>

#include "check.hpp"
#include "fogrescue/core/collision.hpp"
#include "fogrescue/core/geometry.hpp"

using fogrescue::core::circle_vs_entity_xy;
using fogrescue::core::CollisionConfig;
using fogrescue::core::CollisionDetector;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::Pose2D;
using fogrescue::core::ray_entity_hit_distance;
using fogrescue::core::SceneDefinition;
using fogrescue::core::Vec3;
using fogrescue::core::WorldLayer;

namespace {

EntityDefinition make_entity(EntityShape shape, Vec3 position, Vec3 extent, double yaw = 0.0)
{
    EntityDefinition entity;
    entity.id = "e";
    entity.layer = WorldLayer::kVirtual;
    entity.kind = EntityKind::kBoundary;
    entity.shape = shape;
    entity.placement.position_m = position;
    entity.placement.yaw_rad = yaw;
    entity.extent_x_m = extent.x;
    entity.extent_y_m = extent.y;
    entity.extent_z_m = extent.z;
    entity.virtual_collidable = true;
    return entity;
}

}  // namespace

int main()
{
    // Long thin boundary (2.8m x 0.05m) must not become a 1.4m-radius circle.
    {
        EntityDefinition boundary =
            make_entity(EntityShape::kBox, Vec3{1.6, 0.6, 0.0}, Vec3{2.8, 0.05, 0.03});
        const auto center_overlap =
            circle_vs_entity_xy(boundary, boundary.placement.position_m, 0.0, 1.6, 1.2, 0.15);
        FOGRE_CHECK(!center_overlap.overlapping);
        const auto near_overlap =
            circle_vs_entity_xy(boundary, boundary.placement.position_m, 0.0, 1.6, 0.7, 0.15);
        FOGRE_CHECK(near_overlap.overlapping);
        FOGRE_CHECK_NEAR(near_overlap.penetration_m, 0.075, 1e-9);
    }

    // Ray vs boxes and cylinders in XY, including rotation and sensor height.
    {
        EntityDefinition box =
            make_entity(EntityShape::kBox, Vec3{2.0, 0.6, 0.0}, Vec3{2.8, 0.1, 0.5});
        auto hit = ray_entity_hit_distance(box, box.placement.position_m, 0.0, 0.0, 0.6, 0.25, 1.0,
                                           0.0, 5.0);
        FOGRE_CHECK(hit.has_value());
        if (hit.has_value()) {
            FOGRE_CHECK_NEAR(*hit, 0.6, 1e-9);
        }
        // Ray parallel to the boundary at road center misses.
        FOGRE_CHECK(!ray_entity_hit_distance(box, box.placement.position_m, 0.0, 0.0, 1.2, 0.25,
                                             1.0, 0.0, 5.0)
                         .has_value());
        // Above the obstacle's vertical extent misses; inside hits.
        FOGRE_CHECK(!ray_entity_hit_distance(box, box.placement.position_m, 0.0, 0.0, 0.6, 0.6, 1.0,
                                             0.0, 5.0)
                         .has_value());
        FOGRE_CHECK(ray_entity_hit_distance(box, box.placement.position_m, 0.0, 0.0, 0.6, 0.1, 1.0,
                                            0.0, 5.0)
                        .has_value());
        // Rotated 90 degrees swaps the long/short axes in world coordinates.
        EntityDefinition rotated = make_entity(EntityShape::kBox, Vec3{2.0, 1.2, 0.0},
                                               Vec3{1.0, 0.1, 0.5}, std::acos(-1.0) * 0.5);
        auto rotated_hit =
            ray_entity_hit_distance(rotated, rotated.placement.position_m,
                                    rotated.placement.yaw_rad, 0.0, 1.2, 0.25, 1.0, 0.0, 5.0);
        FOGRE_CHECK(rotated_hit.has_value());
        if (rotated_hit.has_value()) {
            FOGRE_CHECK_NEAR(*rotated_hit, 1.95, 1e-9);
        }

        EntityDefinition cylinder =
            make_entity(EntityShape::kCylinder, Vec3{2.0, 1.0, 0.0}, Vec3{0.4, 0.4, 0.5});
        auto cyl_hit = ray_entity_hit_distance(cylinder, cylinder.placement.position_m, 0.0, 0.0,
                                               1.0, 0.25, 1.0, 0.0, 5.0);
        FOGRE_CHECK(cyl_hit.has_value());
        if (cyl_hit.has_value()) {
            FOGRE_CHECK_NEAR(*cyl_hit, 1.8, 1e-9);
        }
        FOGRE_CHECK(!ray_entity_hit_distance(cylinder, cylinder.placement.position_m, 0.0, 0.0, 1.0,
                                             0.6, 1.0, 0.0, 5.0)
                         .has_value());
        // Beyond max range misses.
        FOGRE_CHECK(!ray_entity_hit_distance(cylinder, cylinder.placement.position_m, 0.0, 0.0, 1.0,
                                             0.25, 1.0, 0.0, 1.0)
                         .has_value());
    }

    // Collision detector uses the same geometry: road-center vehicle is free of
    // boundary false positives while a genuine overlap still triggers.
    {
        auto scene = std::make_shared<SceneDefinition>();
        scene->schema_version = 1;
        scene->id = "geometry_scene";
        scene->status = "experimental";
        EntityDefinition boundary =
            make_entity(EntityShape::kBox, Vec3{1.6, 0.6, 0.0}, Vec3{2.8, 0.05, 0.03});
        boundary.id = "boundary_right";
        scene->entities.push_back(boundary);
        CollisionConfig config;
        config.enabled = true;
        config.vehicle_radius_m = 0.15;
        CollisionDetector detector(*scene, config);
        std::vector<fogrescue::core::EntityRuntimeState> none;
        FOGRE_CHECK(detector.update(0, Pose2D{1.6, 1.2, 0.0}, none, none).empty());
        auto events = detector.update(10, Pose2D{1.6, 0.7, 0.0}, none, none);
        FOGRE_CHECK(events.size() == 1U);
        if (events.size() == 1U) {
            FOGRE_CHECK(events[0].entity_id == "boundary_right");
            FOGRE_CHECK_NEAR(events[0].penetration_m, 0.075, 1e-9);
        }
    }

    // Explicit PhysicalFrame -> VirtualFrame mapping (identity default).
    {
        const auto identity =
            fogrescue::core::map_physical_pose_to_virtual(Pose2D{1.0, 2.0, 0.25}, {});
        FOGRE_CHECK_NEAR(identity.x_m, 1.0, 1e-12);
        FOGRE_CHECK_NEAR(identity.y_m, 2.0, 1e-12);
        FOGRE_CHECK_NEAR(identity.yaw_rad, 0.25, 1e-12);
        fogrescue::core::PhysicalToVirtualTransform transform;
        transform.scale = 2.0;
        transform.yaw_rad = std::acos(-1.0) * 0.5;
        transform.offset_x_m = 1.0;
        transform.offset_y_m = -0.5;
        const auto mapped =
            fogrescue::core::map_physical_pose_to_virtual(Pose2D{1.0, 0.0, 0.1}, transform);
        FOGRE_CHECK_NEAR(mapped.x_m, 1.0, 1e-9);
        FOGRE_CHECK_NEAR(mapped.y_m, 1.5, 1e-9);
        FOGRE_CHECK_NEAR(mapped.yaw_rad, 0.1 + std::acos(-1.0) * 0.5, 1e-12);
    }

    return fogrescue::test::summary("test_geometry");
}
