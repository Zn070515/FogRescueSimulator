#include "fogrescue/core/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fogrescue::core {
namespace {

struct LocalPoint
{
    double x = 0.0;
    double y = 0.0;
};

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto to_local(double world_x, double world_y, Vec3 const& position_m, double yaw_rad) noexcept
    -> LocalPoint
{
    const double dx = world_x - position_m.x;
    const double dy = world_y - position_m.y;
    const double c = std::cos(yaw_rad);
    const double s = std::sin(yaw_rad);
    return LocalPoint{c * dx + s * dy, -s * dx + c * dy};
}

auto to_local_dir(double world_x, double world_y, double yaw_rad) noexcept -> LocalPoint
{
    const double c = std::cos(yaw_rad);
    const double s = std::sin(yaw_rad);
    return LocalPoint{c * world_x + s * world_y, -s * world_x + c * world_y};
}

auto vertical_contains(Vec3 const& position_m, EntityDefinition const& entity, double z) noexcept
    -> bool
{
    if (entity.extent_z_m <= 0.0) {
        return false;
    }
    return z >= position_m.z && z <= position_m.z + entity.extent_z_m;
}

auto ray_box_hit(LocalPoint const& origin, LocalPoint const& dir, double half_x, double half_y,
                 double max_range_m) noexcept -> std::optional<double>
{
    if (!(half_x > 0.0) || !(half_y > 0.0)) {
        return std::nullopt;
    }
    constexpr double kEpsilon = 1e-12;
    double t_min = 0.0;
    double t_max = max_range_m;
    const double origins[2U] = {origin.x, origin.y};
    const double directions[2U] = {dir.x, dir.y};
    const double halves[2U] = {half_x, half_y};
    for (int axis = 0; axis < 2; ++axis) {
        if (std::fabs(directions[axis]) < kEpsilon) {
            if (origins[axis] < -halves[axis] || origins[axis] > halves[axis]) {
                return std::nullopt;
            }
            continue;
        }
        double t1 = (-halves[axis] - origins[axis]) / directions[axis];
        double t2 = (halves[axis] - origins[axis]) / directions[axis];
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        t_min = std::max(t_min, t1);
        t_max = std::min(t_max, t2);
        if (t_min > t_max) {
            return std::nullopt;
        }
    }
    if (t_min < 0.0 || t_min > max_range_m) {
        return std::nullopt;
    }
    return t_min;
}

auto ray_cylinder_hit(LocalPoint const& origin, LocalPoint const& dir, double radius,
                      double max_range_m) noexcept -> std::optional<double>
{
    if (!(radius > 0.0)) {
        return std::nullopt;
    }
    const double a = dir.x * dir.x + dir.y * dir.y;
    if (!(a > 0.0)) {
        return std::nullopt;
    }
    const double b = origin.x * dir.x + origin.y * dir.y;
    const double c = origin.x * origin.x + origin.y * origin.y - radius * radius;
    if (c <= 0.0) {
        return 0.0;  // origin inside cylinder footprint
    }
    const double discriminant = b * b - a * c;
    if (discriminant < 0.0) {
        return std::nullopt;
    }
    const double t = (-b - std::sqrt(discriminant)) / a;
    if (t < 0.0 || t > max_range_m) {
        return std::nullopt;
    }
    return t;
}

}  // namespace

auto ray_entity_hit_distance(EntityDefinition const& entity, Vec3 const& position_m, double yaw_rad,
                             double origin_x, double origin_y, double origin_z, double dir_x,
                             double dir_y, double max_range_m) -> std::optional<double>
{
    if (!finite(position_m.x) || !finite(position_m.y) || !finite(position_m.z) ||
        !finite(yaw_rad) || !finite(origin_x) || !finite(origin_y) || !finite(origin_z) ||
        !finite(dir_x) || !finite(dir_y) || !finite(max_range_m) || max_range_m < 0.0) {
        return std::nullopt;
    }
    if (entity.shape == EntityShape::kPlane && entity.extent_z_m <= 0.0) {
        return std::nullopt;
    }
    if (!vertical_contains(position_m, entity, origin_z)) {
        return std::nullopt;
    }
    const LocalPoint origin = to_local(origin_x, origin_y, position_m, yaw_rad);
    const LocalPoint dir = to_local_dir(dir_x, dir_y, yaw_rad);
    if (entity.shape == EntityShape::kCylinder) {
        return ray_cylinder_hit(origin, dir, entity.extent_x_m * 0.5, max_range_m);
    }
    return ray_box_hit(origin, dir, entity.extent_x_m * 0.5, entity.extent_y_m * 0.5, max_range_m);
}

auto circle_vs_entity_xy(EntityDefinition const& entity, Vec3 const& position_m, double yaw_rad,
                         double circle_x, double circle_y, double circle_radius)
    -> CircleEntityOverlap
{
    CircleEntityOverlap result;
    if (!finite(position_m.x) || !finite(position_m.y) || !finite(yaw_rad) || !finite(circle_x) ||
        !finite(circle_y) || !finite(circle_radius) || !(circle_radius > 0.0)) {
        return result;
    }
    if (entity.shape == EntityShape::kCylinder) {
        const double radius = entity.extent_x_m * 0.5;
        if (!(radius > 0.0)) {
            return result;
        }
        const double dx = circle_x - position_m.x;
        const double dy = circle_y - position_m.y;
        const double distance = std::sqrt(dx * dx + dy * dy);
        const double threshold = circle_radius + radius;
        if (distance < threshold) {
            result.overlapping = true;
            result.penetration_m = threshold - distance;
        }
        return result;
    }
    const double half_x = entity.extent_x_m * 0.5;
    const double half_y = entity.extent_y_m * 0.5;
    if (!(half_x > 0.0) || !(half_y > 0.0)) {
        return result;
    }
    const LocalPoint local = to_local(circle_x, circle_y, position_m, yaw_rad);
    const double closest_x = std::clamp(local.x, -half_x, half_x);
    const double closest_y = std::clamp(local.y, -half_y, half_y);
    const double dx = local.x - closest_x;
    const double dy = local.y - closest_y;
    const bool inside = dx == 0.0 && dy == 0.0;
    if (inside) {
        const double edge_distance =
            std::min(half_x - std::fabs(local.x), half_y - std::fabs(local.y));
        const double penetration = circle_radius + edge_distance;
        if (penetration > 0.0) {
            result.overlapping = true;
            result.penetration_m = penetration;
        }
        return result;
    }
    const double distance = std::sqrt(dx * dx + dy * dy);
    if (distance < circle_radius) {
        result.overlapping = true;
        result.penetration_m = circle_radius - distance;
    }
    return result;
}

}  // namespace fogrescue::core
