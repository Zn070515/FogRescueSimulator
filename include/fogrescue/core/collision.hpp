#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

enum class InteractionKind : std::uint8_t {
    /// Real/physical obstacle contact candidate (experimental objective event).
    kPhysical = 1,
    /// Virtual task interaction (e.g. virtual pedestrian); does not block vehicle motion.
    kVirtualTask = 2,
};

/// Experimental objective collision/contact event. Records an overlap onset;
/// does not apply dynamics response or official scoring/penalties.
struct EntityCollisionEvent
{
    TimeNs time_ns = 0;
    std::string entity_id;
    WorldLayer layer = WorldLayer::kPhysical;
    EntityKind kind = EntityKind::kRealObstacle;
    InteractionKind interaction = InteractionKind::kPhysical;
    double penetration_m = 0.0;
    Vec3 vehicle_position_m{};
    Vec3 entity_position_m{};
};

/// Experimental/UNCALIBRATED vehicle collision envelope. Circle approximation
/// and vehicle radius are engineering assumptions, not measured vehicle geometry.
/// Entity shapes are queried with their real 2D footprint (oriented box /
/// cylinder) through the shared geometry query service.
struct CollisionConfig
{
    bool enabled = false;
    double vehicle_radius_m = 0.15;
};

/// Detects edge-triggered vehicle/entity overlap events from authoritative
/// runtime entity states and scene interaction attributes. Physical collidable
/// entities produce physical events; virtual_collidable virtual entities
/// produce virtual task events (they are never treated as blocking walls).
class CollisionDetector
{
   public:
    CollisionDetector(SceneDefinition const& scene, CollisionConfig config);

    void reset();

    auto update(TimeNs time_ns, Pose2D const& vehicle_pose,
                std::vector<EntityRuntimeState> const& physical_entities,
                std::vector<EntityRuntimeState> const& virtual_entities)
        -> std::vector<EntityCollisionEvent>;

    /// Explicit pose contract overload: physical entities are tested against the
    /// Physical Ground Truth pose while virtual task entities use the
    /// VirtualFrame task pose (Virtual Ground Truth or Virtual Observed Pose).
    auto update(TimeNs time_ns, Pose2D const& physical_vehicle_pose,
                Pose2D const& virtual_vehicle_pose,
                std::vector<EntityRuntimeState> const& physical_entities,
                std::vector<EntityRuntimeState> const& virtual_entities,
                double virtual_vehicle_radius_m) -> std::vector<EntityCollisionEvent>;

    auto update(TimeNs time_ns, WorldSnapshot const& snapshot) -> std::vector<EntityCollisionEvent>;

    auto config() const noexcept -> CollisionConfig const&;

   private:
    struct TrackedEntity
    {
        EntityDefinition definition;
        Vec3 static_position_m{};
        double static_yaw_rad = 0.0;
        InteractionKind interaction = InteractionKind::kPhysical;
        bool was_overlapping = false;
    };

    CollisionConfig config_;
    std::vector<TrackedEntity> entities_;
};

}  // namespace fogrescue::core
