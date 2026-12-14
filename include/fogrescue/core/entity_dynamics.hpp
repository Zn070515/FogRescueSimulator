#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Experimental constant-velocity motion spec for one scene entity. This is a
/// deterministic scripted motion model, not a pedestrian/vehicle behavior model.
struct EntityMotionSpec
{
    std::string entity_id;
    Vec3 velocity_mps{};
};

struct EntityDynamicsConfig
{
    std::vector<EntityMotionSpec> motions;
};

/// Maintains runtime entity states (initialized from the static scene, then
/// advanced by configured constant-velocity motion) for commit into snapshots.
class EntityDynamicsEngine
{
   public:
    EntityDynamicsEngine(SceneDefinition const& scene, EntityDynamicsConfig const& config,
                         TimeNs start_ns = 0);

    void reset(TimeNs start_ns = 0);

    /// Computes entity runtime states at `time_ns` (deterministic).
    auto update(TimeNs time_ns) const -> EntityStateUpdate;

    auto config() const noexcept -> EntityDynamicsConfig const&;

   private:
    struct TrackedEntity
    {
        std::string entity_id;
        Vec3 initial_position_m{};
        double yaw_rad = 0.0;
        Vec3 velocity_mps{};
        bool physical = false;
    };

    EntityDynamicsConfig config_;
    std::vector<TrackedEntity> entities_;
    TimeNs start_ns_ = 0;
};

}  // namespace fogrescue::core
