#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/collision.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

class MissionError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

enum class MissionRuleType : std::uint8_t {
    kEnterZone = 1,
    kExitZone = 2,
    kStayInZone = 3,
    kTimeout = 4,
    kCollision = 5,
    /// Undirected world-plane line-segment crossing (docs/03_WORLD.md).
    kCrossLine = 6,
};

/// Zone observation recovery semantics after localization re-acquisition
/// (FRS-61). Unknown -> Inside is conservative by default because official
/// rules are unconfirmed; experiments may opt into treating recovery as a new
/// observation/entry trigger.
enum class MissionRecoveryPolicy : std::uint8_t {
    kSuppress = 1,
    kTrigger = 2,
};

/// Versioned experimental mission rule (docs/03_WORLD.md). Not official scoring.
struct MissionRule
{
    std::string id;
    MissionRuleType type = MissionRuleType::kEnterZone;
    std::string zone_entity_id;
    /// Target entity id for collision rules.
    std::string target_entity_id;
    /// World-plane segment endpoints for cross_line rules (metres, XY plane).
    /// JSON schema: `"line_start_m": [x, y]`, `"line_end_m": [x, y]`.
    double line_start_x_m = 0.0;
    double line_start_y_m = 0.0;
    double line_end_x_m = 0.0;
    double line_end_y_m = 0.0;
    DurationNs duration_ns = 0;
    std::string event_label;
    bool repeat = false;
    /// Semantics for zone transitions observed immediately after an invalid
    /// localization interval (Unknown state): suppress or trigger enter rules.
    MissionRecoveryPolicy recovery_policy = MissionRecoveryPolicy::kSuppress;
};

struct MissionDefinition
{
    int schema_version = 1;
    std::string id;
    std::string status;
    std::vector<MissionRule> rules;
};

struct MissionEvent
{
    TimeNs time_ns = 0;
    std::string rule_id;
    MissionRuleType type = MissionRuleType::kEnterZone;
    std::string event_label;
    std::string zone_entity_id;
    std::string target_entity_id;
};

/// Parses and validates a mission JSON schema v1 document. When scene is
/// non-null, referenced zone entities are validated against that scene.
auto load_mission_from_json(std::string_view json_text, SceneDefinition const* scene = nullptr)
    -> MissionDefinition;
auto load_mission_from_file(std::filesystem::path const& path,
                            SceneDefinition const* scene = nullptr) -> MissionDefinition;

struct MissionZoneGeometry
{
    double center_x_m = 0.0;
    double center_y_m = 0.0;
    double half_x_m = 0.0;
    double half_y_m = 0.0;
    double yaw_rad = 0.0;
};

/// Experimental event-rule engine evaluated against an external pose input.
/// Emits objective enter/exit/stay/timeout events; does not perform official scoring.
class MissionEngine
{
   public:
    explicit MissionEngine(SceneDefinition const& scene, MissionDefinition definition,
                           std::size_t max_retained_events = 4096);

    void reset(TimeNs start_ns = 0);

    /// Evaluates all rules at the given simulation time and pose; collision rules
    /// consume the objective collision events produced for this step. When
    /// `virtual_pose_valid` is false (e.g. Invalid Display localization policy),
    /// zone rules freeze and reset their zone continuity/stay timers, while
    /// timeout rules and collision rules (including physical collisions) still
    /// advance (FRS-47).
    auto update(TimeNs now_ns, Pose2D const& pose,
                std::vector<EntityCollisionEvent> const& collisions = {},
                bool virtual_pose_valid = true) -> std::vector<MissionEvent>;

    auto events() const noexcept -> std::vector<MissionEvent> const&;
    auto total_events() const noexcept -> std::uint64_t;
    auto dropped_events() const noexcept -> std::uint64_t;
    auto definition() const noexcept -> MissionDefinition const&;

   private:
    struct RuleState
    {
        bool prev_inside = false;
        /// Zone/cross-line observation validity: false while virtual pose is
        /// unavailable (Unknown), cleared by recovery semantics.
        bool prev_known = true;
        bool inside = false;
        std::optional<TimeNs> inside_since;
        bool completed = false;
        TimeNs next_timeout_ns = 0;
        /// Cross-line continuity: last valid pose (XY) and last unambiguous
        /// side of the rule segment (-1/+1). Poses exactly on the line keep the
        /// previous side until a clearly opposite side is observed.
        bool line_has_pose = false;
        bool line_has_side = false;
        int line_side = 0;
        double line_last_x_m = 0.0;
        double line_last_y_m = 0.0;
    };
    struct CompiledRule
    {
        MissionRule rule;
        std::optional<MissionZoneGeometry> zone;
        RuleState state;
    };

    std::vector<CompiledRule> rules_;
    std::vector<MissionEvent> events_;
    MissionDefinition definition_;
    std::size_t max_retained_events_ = 4096;
    std::uint64_t total_events_ = 0;
    std::uint64_t dropped_events_ = 0;
    TimeNs start_ns_ = 0;
};

}  // namespace fogrescue::core
