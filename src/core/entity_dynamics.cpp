#include "fogrescue/core/entity_dynamics.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto finite_vec(Vec3 value) noexcept -> bool
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

auto segment_length(Vec3 const& a, Vec3 const& b) noexcept -> double
{
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

auto wrapped_distance(double distance_m, double length_m) noexcept -> double
{
    double wrapped = std::fmod(distance_m, length_m);
    if (wrapped < 0.0) {
        wrapped += length_m;
    }
    return wrapped;
}

auto path_total_length(EntityPathSpec const& path) -> double
{
    if (path.waypoints.size() < 2U) {
        throw std::invalid_argument("entity path requires at least two waypoints");
    }
    for (auto const& point : path.waypoints) {
        if (!finite_vec(point)) {
            throw std::invalid_argument("entity path waypoints must be finite");
        }
    }
    if (!std::isfinite(path.speed_mps) || path.speed_mps <= 0.0) {
        throw std::invalid_argument("entity path speed must be finite and positive");
    }
    double total = 0.0;
    for (std::size_t i = 1; i < path.waypoints.size(); ++i) {
        total += segment_length(path.waypoints[i - 1U], path.waypoints[i]);
    }
    if (path.mode == EntityPathMode::kLoop) {
        total += segment_length(path.waypoints.back(), path.waypoints.front());
    }
    if (!(total > 0.0)) {
        throw std::invalid_argument("entity path total length must be positive");
    }
    return total;
}

}  // namespace

EntityDynamicsEngine::EntityDynamicsEngine(SceneDefinition const& scene,
                                           EntityDynamicsConfig const& config, TimeNs start_ns)
    : config_(config), start_ns_(start_ns)
{
    std::vector<double> path_lengths;
    path_lengths.reserve(config_.paths.size());
    for (std::size_t i = 0; i < config_.paths.size(); ++i) {
        EntityPathSpec const& path = config_.paths[i];
        if (path.entity_id.empty()) {
            throw std::invalid_argument("entity path entity_id must not be empty");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (config_.paths[j].entity_id == path.entity_id) {
                throw std::invalid_argument("duplicate entity path for '" + path.entity_id + "'");
            }
        }
        path_lengths.push_back(path_total_length(path));
    }
    for (auto const& motion : config_.motions) {
        if (!finite_vec(motion.velocity_mps)) {
            throw std::invalid_argument("entity velocity must be finite");
        }
    }

    for (auto const& entity : scene.entities) {
        TrackedEntity tracked;
        tracked.entity_id = entity.id;
        tracked.initial_position_m = entity.placement.position_m;
        tracked.yaw_rad = entity.placement.yaw_rad;
        tracked.physical = entity.layer == WorldLayer::kPhysical;
        tracked.velocity_mps = Vec3{};
        bool has_motion = false;
        for (auto const& motion : config_.motions) {
            if (motion.entity_id == entity.id) {
                has_motion = true;
                tracked.velocity_mps.x += motion.velocity_mps.x;
                tracked.velocity_mps.y += motion.velocity_mps.y;
                tracked.velocity_mps.z += motion.velocity_mps.z;
            }
        }
        for (std::size_t i = 0; i < config_.paths.size(); ++i) {
            EntityPathSpec const& path = config_.paths[i];
            if (path.entity_id != entity.id) {
                continue;
            }
            if (has_motion) {
                throw std::invalid_argument("entity '" + entity.id +
                                            "' cannot have both motion and path");
            }
            tracked.has_path = true;
            tracked.waypoints = path.waypoints;
            tracked.path_speed_mps = path.speed_mps;
            tracked.path_length_m = path_lengths[i];
            tracked.path_mode = path.mode;
        }
        entities_.push_back(std::move(tracked));
    }
}

void EntityDynamicsEngine::reset(TimeNs start_ns)
{
    start_ns_ = start_ns;
}

auto EntityDynamicsEngine::path_pose(TrackedEntity const& entity, double distance_m)
    -> EntityRuntimeState
{
    EntityRuntimeState state;
    state.entity_id = entity.entity_id;
    state.active = true;

    const auto interpolate_segment = [&](std::size_t start_index, double local_distance,
                                         bool reverse) {
        Vec3 const& a = entity.waypoints[start_index];
        Vec3 const& b = entity.waypoints[start_index + 1U];
        const double length = segment_length(a, b);
        const double fraction = length > 0.0 ? std::clamp(local_distance / length, 0.0, 1.0) : 0.0;
        state.position_m = Vec3{a.x + (b.x - a.x) * fraction, a.y + (b.y - a.y) * fraction,
                                a.z + (b.z - a.z) * fraction};
        double yaw = std::atan2(b.y - a.y, b.x - a.x);
        if (reverse) {
            yaw += kPi;
        }
        while (yaw > kPi) {
            yaw -= 2.0 * kPi;
        }
        while (yaw <= -kPi) {
            yaw += 2.0 * kPi;
        }
        state.yaw_rad = yaw;
    };

    const std::size_t count = entity.waypoints.size();
    if (entity.path_mode == EntityPathMode::kPingPong) {
        const double cycle = 2.0 * entity.path_length_m;
        double d = wrapped_distance(distance_m, cycle);
        bool reverse = false;
        if (d > entity.path_length_m) {
            d = cycle - d;
            reverse = true;
        }
        double accumulated = 0.0;
        for (std::size_t i = 0; i + 1U < count; ++i) {
            const double length = segment_length(entity.waypoints[i], entity.waypoints[i + 1U]);
            if (length <= 0.0) {
                continue;
            }
            if (d <= accumulated + length || i + 2U == count) {
                interpolate_segment(i, d - accumulated, reverse);
                return state;
            }
            accumulated += length;
        }
    } else {
        double d = wrapped_distance(distance_m, entity.path_length_m);
        if (d == entity.path_length_m) {
            d = 0.0;
        }
        double accumulated = 0.0;
        for (std::size_t i = 0; i + 1U < count; ++i) {
            const double length = segment_length(entity.waypoints[i], entity.waypoints[i + 1U]);
            if (length <= 0.0) {
                continue;
            }
            if (d <= accumulated + length) {
                interpolate_segment(i, d - accumulated, false);
                return state;
            }
            accumulated += length;
        }
        // Closing segment from the last waypoint back to the first.
        const double closing = segment_length(entity.waypoints.back(), entity.waypoints.front());
        if (closing > 0.0) {
            const std::size_t closing_start = count - 1U;
            Vec3 const& a = entity.waypoints[closing_start];
            Vec3 const& b = entity.waypoints.front();
            const double fraction = std::clamp((d - accumulated) / closing, 0.0, 1.0);
            state.position_m = Vec3{a.x + (b.x - a.x) * fraction, a.y + (b.y - a.y) * fraction,
                                    a.z + (b.z - a.z) * fraction};
            state.yaw_rad = std::atan2(b.y - a.y, b.x - a.x);
            return state;
        }
    }
    state.position_m = entity.waypoints.front();
    state.yaw_rad = entity.yaw_rad;
    return state;
}

auto EntityDynamicsEngine::update(TimeNs time_ns) const -> EntityStateUpdate
{
    EntityStateUpdate update;
    const double elapsed_s = static_cast<double>(time_ns - start_ns_) / 1.0e9;
    for (auto const& entity : entities_) {
        EntityRuntimeState state;
        if (entity.has_path) {
            const double distance = entity.path_speed_mps * std::max(0.0, elapsed_s);
            state = path_pose(entity, distance);
        } else {
            state.entity_id = entity.entity_id;
            state.position_m =
                Vec3{entity.initial_position_m.x + entity.velocity_mps.x * elapsed_s,
                     entity.initial_position_m.y + entity.velocity_mps.y * elapsed_s,
                     entity.initial_position_m.z + entity.velocity_mps.z * elapsed_s};
            state.yaw_rad = entity.yaw_rad;
            state.active = true;
        }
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
