#include "fogrescue/core/entity_dynamics.hpp"

#include <algorithm>
#include <cmath>

namespace fogrescue::core {
namespace {

auto finite_vec(Vec3 value) noexcept -> bool
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

}  // namespace

EntityDynamicsEngine::EntityDynamicsEngine(SceneDefinition const& scene,
                                           EntityDynamicsConfig const& config, TimeNs start_ns)
    : config_(config), start_ns_(start_ns)
{
    for (auto const& entity : scene.entities) {
        TrackedEntity tracked;
        tracked.entity_id = entity.id;
        tracked.initial_position_m = entity.placement.position_m;
        tracked.yaw_rad = entity.placement.yaw_rad;
        tracked.physical = entity.layer == WorldLayer::kPhysical;
        tracked.velocity_mps = Vec3{};
        for (auto const& motion : config_.motions) {
            if (motion.entity_id == entity.id) {
                if (!finite_vec(motion.velocity_mps)) {
                    throw std::invalid_argument("entity velocity must be finite");
                }
                tracked.velocity_mps.x += motion.velocity_mps.x;
                tracked.velocity_mps.y += motion.velocity_mps.y;
                tracked.velocity_mps.z += motion.velocity_mps.z;
            }
        }
        entities_.push_back(std::move(tracked));
    }
}

void EntityDynamicsEngine::reset(TimeNs start_ns)
{
    start_ns_ = start_ns;
}

auto EntityDynamicsEngine::update(TimeNs time_ns) const -> EntityStateUpdate
{
    EntityStateUpdate update;
    const double elapsed_s = static_cast<double>(time_ns - start_ns_) / 1.0e9;
    for (auto const& entity : entities_) {
        EntityRuntimeState state;
        state.entity_id = entity.entity_id;
        state.position_m = Vec3{entity.initial_position_m.x + entity.velocity_mps.x * elapsed_s,
                                entity.initial_position_m.y + entity.velocity_mps.y * elapsed_s,
                                entity.initial_position_m.z + entity.velocity_mps.z * elapsed_s};
        state.yaw_rad = entity.yaw_rad;
        state.active = true;
        if (entity.physical) {
            update.physical_entities.push_back(std::move(state));
        } else {
            update.virtual_entities.push_back(std::move(state));
        }
    }
    return update;
}

auto EntityDynamicsEngine::config() const noexcept -> EntityDynamicsConfig const&
{
    return config_;
}

}  // namespace fogrescue::core
