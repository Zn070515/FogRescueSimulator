#include "fogrescue/core/collision.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "fogrescue/core/geometry.hpp"

namespace fogrescue::core {
namespace {

auto find_state(std::vector<EntityRuntimeState> const& states, std::string const& id)
    -> EntityRuntimeState const*
{
    for (auto const& state : states) {
        if (state.entity_id == id) {
            return &state;
        }
    }
    return nullptr;
}

}  // namespace

CollisionDetector::CollisionDetector(SceneDefinition const& scene, CollisionConfig config)
    : config_(config)
{
    if (!std::isfinite(config_.vehicle_radius_m) || config_.vehicle_radius_m <= 0.0) {
        throw std::invalid_argument("collision vehicle_radius_m must be finite and positive");
    }
    for (auto const& entity : scene.entities) {
        bool physical = false;
        bool virtual_task = false;
        if (entity.layer == WorldLayer::kPhysical && entity.physical_collision()) {
            physical = true;
        } else if (entity.layer == WorldLayer::kVirtual && entity.virtual_task_collision()) {
            virtual_task = true;
        }
        if (!physical && !virtual_task) {
            continue;
        }
        if (!std::isfinite(entity.extent_x_m) || entity.extent_x_m <= 0.0 ||
            !std::isfinite(entity.extent_y_m) || entity.extent_y_m <= 0.0) {
            continue;
        }
        TrackedEntity tracked;
        tracked.definition = entity;
        tracked.static_position_m = entity.placement.position_m;
        tracked.static_yaw_rad = entity.placement.yaw_rad;
        tracked.interaction = physical ? InteractionKind::kPhysical : InteractionKind::kVirtualTask;
        entities_.push_back(std::move(tracked));
    }
}

void CollisionDetector::reset()
{
    for (auto& entity : entities_) {
        entity.was_overlapping = false;
    }
}

auto CollisionDetector::update(TimeNs time_ns, Pose2D const& vehicle_pose,
                               std::vector<EntityRuntimeState> const& physical_entities,
                               std::vector<EntityRuntimeState> const& virtual_entities)
    -> std::vector<EntityCollisionEvent>
{
    return update(time_ns, vehicle_pose, vehicle_pose, physical_entities, virtual_entities,
                  config_.vehicle_radius_m);
}

auto CollisionDetector::update(TimeNs time_ns, Pose2D const& physical_vehicle_pose,
                               Pose2D const& virtual_vehicle_pose,
                               std::vector<EntityRuntimeState> const& physical_entities,
                               std::vector<EntityRuntimeState> const& virtual_entities,
                               double virtual_vehicle_radius_m) -> std::vector<EntityCollisionEvent>
{
    std::vector<EntityCollisionEvent> events;
    if (!config_.enabled) {
        return events;
    }
    const double virtual_radius =
        std::isfinite(virtual_vehicle_radius_m) && virtual_vehicle_radius_m > 0.0
            ? virtual_vehicle_radius_m
            : config_.vehicle_radius_m;
    for (auto& entity : entities_) {
        EntityRuntimeState const* runtime_state =
            entity.definition.layer == WorldLayer::kPhysical
                ? find_state(physical_entities, entity.definition.id)
                : find_state(virtual_entities, entity.definition.id);
        const Vec3 position =
            runtime_state != nullptr ? runtime_state->position_m : entity.static_position_m;
        const double yaw_rad =
            runtime_state != nullptr ? runtime_state->yaw_rad : entity.static_yaw_rad;
        const bool active = runtime_state != nullptr ? runtime_state->active : true;
        if (!active) {
            entity.was_overlapping = false;
            continue;
        }
        const bool physical_layer = entity.definition.layer == WorldLayer::kPhysical;
        const Pose2D& pose = physical_layer ? physical_vehicle_pose : virtual_vehicle_pose;
        const double radius = physical_layer ? config_.vehicle_radius_m : virtual_radius;
        const CircleEntityOverlap overlap =
            circle_vs_entity_xy(entity.definition, position, yaw_rad, pose.x_m, pose.y_m, radius);
        if (overlap.overlapping && !entity.was_overlapping) {
            EntityCollisionEvent event;
            event.time_ns = time_ns;
            event.entity_id = entity.definition.id;
            event.layer = entity.definition.layer;
            event.kind = entity.definition.kind;
            event.interaction = entity.interaction;
            event.penetration_m = overlap.penetration_m;
            event.vehicle_position_m = Vec3{pose.x_m, pose.y_m, 0.0};
            event.entity_position_m = position;
            events.push_back(std::move(event));
        }
        entity.was_overlapping = overlap.overlapping;
    }
    return events;
}

auto CollisionDetector::update(TimeNs time_ns, WorldSnapshot const& snapshot)
    -> std::vector<EntityCollisionEvent>
{
    if (!snapshot) {
        return {};
    }
    return update(time_ns, snapshot->physical.vehicle_pose, snapshot->physical.entity_states,
                  snapshot->virtual_world.entity_states);
}

auto CollisionDetector::config() const noexcept -> CollisionConfig const&
{
    return config_;
}

}  // namespace fogrescue::core
