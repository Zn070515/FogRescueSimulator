#include "fogrescue/core/fog.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace fogrescue::core {
namespace {

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto finite_vec(Vec3 value) noexcept -> bool
{
    return finite(value.x) && finite(value.y) && finite(value.z);
}

void validate_config(FogOpticalConfig const& config)
{
    if (!finite(config.density_per_m) || config.density_per_m < 0.0) {
        throw std::invalid_argument("fog density_per_m must be finite and non-negative");
    }
    if (!finite(config.fully_obscured_transmittance) || config.fully_obscured_transmittance < 0.0 ||
        config.fully_obscured_transmittance > 1.0) {
        throw std::invalid_argument("fog fully_obscured_transmittance must be in [0, 1]");
    }
    if (!finite(config.max_path_m) || config.max_path_m < 0.0) {
        throw std::invalid_argument("fog max_path_m must be finite and non-negative");
    }
    for (auto const& item : config.zone_density_overrides) {
        if (!finite(item.second) || item.second < 0.0) {
            throw std::invalid_argument(
                "fog zone density override must be finite and non-negative");
        }
    }
}

auto fog_density_for(EntityDefinition const& entity, FogOpticalConfig const& config) -> double
{
    auto const it = config.zone_density_overrides.find(entity.id);
    if (it != config.zone_density_overrides.end()) {
        return it->second;
    }
    return config.density_per_m;
}

auto clamp_channel(double value) noexcept -> std::uint8_t
{
    if (!std::isfinite(value) || value <= 0.0) {
        return 0U;
    }
    if (value >= 255.0) {
        return 255U;
    }
    return static_cast<std::uint8_t>(std::lround(value));
}

}  // namespace

auto fog_ray_box_path_length(Vec3 origin_m, Vec3 target_m, Vec3 box_min_m, Vec3 box_max_m) noexcept
    -> double
{
    if (!finite_vec(origin_m) || !finite_vec(target_m) || !finite_vec(box_min_m) ||
        !finite_vec(box_max_m)) {
        return 0.0;
    }
    const double min_x = std::min(box_min_m.x, box_max_m.x);
    const double min_y = std::min(box_min_m.y, box_max_m.y);
    const double min_z = std::min(box_min_m.z, box_max_m.z);
    const double max_x = std::max(box_min_m.x, box_max_m.x);
    const double max_y = std::max(box_min_m.y, box_max_m.y);
    const double max_z = std::max(box_min_m.z, box_max_m.z);

    const double dir_x = target_m.x - origin_m.x;
    const double dir_y = target_m.y - origin_m.y;
    const double dir_z = target_m.z - origin_m.z;
    const double segment_length = std::sqrt(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z);
    if (!(segment_length > 0.0)) {
        return 0.0;
    }

    double t_enter = 0.0;
    double t_exit = 1.0;

    auto clip_axis = [&](double origin, double direction, double box_min, double box_max) -> bool {
        if (std::fabs(direction) < 1e-15) {
            return origin >= box_min && origin <= box_max;
        }
        const double inv = 1.0 / direction;
        double t0 = (box_min - origin) * inv;
        double t1 = (box_max - origin) * inv;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        t_enter = std::max(t_enter, t0);
        t_exit = std::min(t_exit, t1);
        return t_enter <= t_exit;
    };

    if (!clip_axis(origin_m.x, dir_x, min_x, max_x)) {
        return 0.0;
    }
    if (!clip_axis(origin_m.y, dir_y, min_y, max_y)) {
        return 0.0;
    }
    if (!clip_axis(origin_m.z, dir_z, min_z, max_z)) {
        return 0.0;
    }
    if (t_exit <= t_enter) {
        return 0.0;
    }
    const double path = (t_exit - t_enter) * segment_length;
    return finite(path) && path > 0.0 ? path : 0.0;
}

auto fog_zone_path_length(Vec3 origin_m, Vec3 target_m, SceneDefinition const& scene) -> double
{
    if (!finite_vec(origin_m) || !finite_vec(target_m)) {
        throw std::invalid_argument("fog ray endpoints must be finite");
    }
    double total_path = 0.0;
    for (auto const& entity : scene.entities) {
        if (entity.kind != EntityKind::kFogZone) {
            continue;
        }
        const Vec3& position = entity.placement.position_m;
        const double yaw = entity.placement.yaw_rad;
        const double cos_yaw = std::cos(yaw);
        const double sin_yaw = std::sin(yaw);
        const auto to_local = [&](Vec3 point) -> Vec3 {
            const double dx = point.x - position.x;
            const double dy = point.y - position.y;
            return Vec3{dx * cos_yaw + dy * sin_yaw, -dx * sin_yaw + dy * cos_yaw,
                        point.z - position.z};
        };
        const Vec3 local_origin = to_local(origin_m);
        const Vec3 local_target = to_local(target_m);
        const Vec3 box_min{-entity.extent_x_m * 0.5, -entity.extent_y_m * 0.5, 0.0};
        const Vec3 box_max{entity.extent_x_m * 0.5, entity.extent_y_m * 0.5, entity.extent_z_m};
        const double segment =
            fog_ray_box_path_length(local_origin, local_target, box_min, box_max);
        if (segment > 0.0) {
            total_path += segment;
        }
    }
    return total_path;
}

auto compute_fog_attenuation(Vec3 origin_m, Vec3 target_m, SceneDefinition const& scene,
                             FogOpticalConfig const& config) -> FogAttenuation
{
    validate_config(config);
    if (!finite_vec(origin_m) || !finite_vec(target_m)) {
        throw std::invalid_argument("fog ray endpoints must be finite");
    }
    FogAttenuation result;
    for (auto const& entity : scene.entities) {
        if (entity.kind != EntityKind::kFogZone) {
            continue;
        }
        const Vec3& position = entity.placement.position_m;
        const double yaw = entity.placement.yaw_rad;
        const double cos_yaw = std::cos(yaw);
        const double sin_yaw = std::sin(yaw);
        // Transform ray endpoints into the fog zone's yaw-rotated local frame.
        const auto to_local = [&](Vec3 point) -> Vec3 {
            const double dx = point.x - position.x;
            const double dy = point.y - position.y;
            return Vec3{dx * cos_yaw + dy * sin_yaw, -dx * sin_yaw + dy * cos_yaw,
                        point.z - position.z};
        };
        const Vec3 local_origin = to_local(origin_m);
        const Vec3 local_target = to_local(target_m);
        const Vec3 box_min{-entity.extent_x_m * 0.5, -entity.extent_y_m * 0.5, 0.0};
        const Vec3 box_max{entity.extent_x_m * 0.5, entity.extent_y_m * 0.5, entity.extent_z_m};
        const double segment =
            fog_ray_box_path_length(local_origin, local_target, box_min, box_max);
        if (!(segment > 0.0)) {
            continue;
        }
        const double remaining = config.max_path_m - result.optical_path_m;
        if (!(remaining > 0.0)) {
            break;
        }
        const double clipped = std::min(segment, remaining);
        result.optical_path_m += clipped;
        result.optical_depth += clipped * fog_density_for(entity, config);
    }
    result.transmittance = std::exp(-result.optical_depth);
    result.obscured = result.transmittance < config.fully_obscured_transmittance;
    return result;
}

auto apply_fog_to_color(std::array<std::uint8_t, 3> color, double transmittance,
                        std::array<std::uint8_t, 3> fog_color) noexcept
    -> std::array<std::uint8_t, 3>
{
    const double t = std::isfinite(transmittance) ? std::clamp(transmittance, 0.0, 1.0) : 0.0;
    std::array<std::uint8_t, 3> blended{};
    for (std::size_t index = 0; index < 3U; ++index) {
        const double value = static_cast<double>(color[index]) * t +
                             static_cast<double>(fog_color[index]) * (1.0 - t);
        blended[index] = clamp_channel(value);
    }
    return blended;
}

}  // namespace fogrescue::core
