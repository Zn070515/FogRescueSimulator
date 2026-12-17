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
    /// Experimental opt-in edge-triggered entity-entity overlap events between
    /// same-layer collidable entities where at least one entity has moved from
    /// its static placement. No physics response is applied.
    bool detect_entity_pairs = false;
};

/// Experimental objective entity-entity overlap event (e.g. two physical
/// obstacles/actors overlapping). Records the onset only; does not apply
/// physical collision response or official rules/penalties.
struct EntityPairCollisionEvent
{
    TimeNs time_ns = 0;
    std::string entity_a_id;
    std::string entity_b_id;
    WorldLayer layer = WorldLayer::kPhysical;
    EntityKind kind_a = EntityKind::kRealObstacle;
    EntityKind kind_b = EntityKind::kRealObstacle;
    InteractionKind interaction = InteractionKind::kPhysical;
    double penetration_m = 0.0;
    Vec3 entity_a_position_m{};
    Vec3 entity_b_position_m{};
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

    /// Edge-triggered entity-entity overlaps (requires config.detect_entity_pairs).
    /// Same-layer physical-collidable pairs produce physical events; same-layer
    /// virtual-collidable pairs produce virtual task events. Pairs where neither
    /// entity has moved from its static placement are ignored (static scene
    /// authoring overlaps are not collision events). Deterministic entity-order
    /// pair enumeration.
    auto update_entity_pairs(TimeNs time_ns,
                             std::vector<EntityRuntimeState> const& physical_entities,
                             std::vector<EntityRuntimeState> const& virtual_entities)
        -> std::vector<EntityPairCollisionEvent>;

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
    std::vector<std::uint8_t> pair_was_overlapping_;
};

}  // namespace fogrescue::core
