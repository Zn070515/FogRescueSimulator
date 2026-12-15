#include "fogrescue/core/collision.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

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
        const double radius = std::max(entity.extent_x_m, entity.extent_y_m) * 0.5;
        if (!(radius > 0.0) || !std::isfinite(radius)) {
            continue;
        }
        TrackedEntity tracked;
        tracked.entity_id = entity.id;
        tracked.layer = entity.layer;
        tracked.kind = entity.kind;
        tracked.static_position_m = entity.placement.position_m;
        tracked.radius_m = radius;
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
    std::vector<EntityCollisionEvent> events;
    if (!config_.enabled) {
        return events;
    }
    for (auto& entity : entities_) {
        EntityRuntimeState const* runtime_state =
            entity.layer == WorldLayer::kPhysical ? find_state(physical_entities, entity.entity_id)
                                                  : find_state(virtual_entities, entity.entity_id);
        const Vec3 position =
            runtime_state != nullptr ? runtime_state->position_m : entity.static_position_m;
        const bool active = runtime_state != nullptr ? runtime_state->active : true;
        if (!active) {
            entity.was_overlapping = false;
            continue;
        }
        const double dx = position.x - vehicle_pose.x_m;
        const double dy = position.y - vehicle_pose.y_m;
        const double distance = std::sqrt(dx * dx + dy * dy);
        const double threshold = config_.vehicle_radius_m + entity.radius_m;
        const bool overlapping = distance < threshold;
        if (overlapping && !entity.was_overlapping) {
            EntityCollisionEvent event;
            event.time_ns = time_ns;
            event.entity_id = entity.entity_id;
            event.layer = entity.layer;
            event.kind = entity.kind;
            event.interaction = entity.interaction;
            event.penetration_m = threshold - distance;
            event.vehicle_position_m = Vec3{vehicle_pose.x_m, vehicle_pose.y_m, 0.0};
            event.entity_position_m = position;
            events.push_back(std::move(event));
        }
        entity.was_overlapping = overlapping;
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
