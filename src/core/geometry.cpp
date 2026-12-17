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

struct Footprint
{
    bool circle = false;
    double center_x = 0.0;
    double center_y = 0.0;
    double radius = 0.0;
    double half_x = 0.0;
    double half_y = 0.0;
    double axis_x_x = 1.0;
    double axis_x_y = 0.0;
    double axis_y_x = 0.0;
    double axis_y_y = 1.0;
};

auto make_footprint(EntityDefinition const& entity, Vec3 const& position_m, double yaw_rad)
    -> Footprint
{
    Footprint fp;
    fp.center_x = position_m.x;
    fp.center_y = position_m.y;
    if (entity.shape == EntityShape::kCylinder) {
        fp.circle = true;
        fp.radius = entity.extent_x_m * 0.5;
        return fp;
    }
    fp.half_x = entity.extent_x_m * 0.5;
    fp.half_y = entity.extent_y_m * 0.5;
    const double c = std::cos(yaw_rad);
    const double s = std::sin(yaw_rad);
    fp.axis_x_x = c;
    fp.axis_x_y = s;
    fp.axis_y_x = -s;
    fp.axis_y_y = c;
    return fp;
}

auto circle_vs_box_overlap(double cx, double cy, double radius, Footprint const& box) noexcept
    -> EntityEntityOverlap
{
    EntityEntityOverlap result;
    const double dx = cx - box.center_x;
    const double dy = cy - box.center_y;
    const double local_x = box.axis_x_x * dx + box.axis_x_y * dy;
    const double local_y = box.axis_y_x * dx + box.axis_y_y * dy;
    const double clamped_x = std::clamp(local_x, -box.half_x, box.half_x);
    const double clamped_y = std::clamp(local_y, -box.half_y, box.half_y);
    const double ddx = local_x - clamped_x;
    const double ddy = local_y - clamped_y;
    if (ddx == 0.0 && ddy == 0.0) {
        const double edge =
            std::min(box.half_x - std::fabs(local_x), box.half_y - std::fabs(local_y));
        const double penetration = radius + edge;
        if (penetration > 0.0) {
            result.overlapping = true;
            result.penetration_m = penetration;
        }
        return result;
    }
    const double distance = std::sqrt(ddx * ddx + ddy * ddy);
    if (distance < radius) {
        result.overlapping = true;
        result.penetration_m = radius - distance;
    }
    return result;
}

auto box_vs_box_overlap(Footprint const& a, Footprint const& b) noexcept -> EntityEntityOverlap
{
    EntityEntityOverlap result;
    const double center_dx = b.center_x - a.center_x;
    const double center_dy = b.center_y - a.center_y;
    const double axes[4][2] = {{a.axis_x_x, a.axis_x_y},
                               {a.axis_y_x, a.axis_y_y},
                               {b.axis_x_x, b.axis_x_y},
                               {b.axis_y_x, b.axis_y_y}};
    double min_overlap = std::numeric_limits<double>::infinity();
    for (const auto& axis : axes) {
        const double distance = std::fabs(center_dx * axis[0] + center_dy * axis[1]);
        const double radius_a = a.half_x * std::fabs(a.axis_x_x * axis[0] + a.axis_x_y * axis[1]) +
                                a.half_y * std::fabs(a.axis_y_x * axis[0] + a.axis_y_y * axis[1]);
        const double radius_b = b.half_x * std::fabs(b.axis_x_x * axis[0] + b.axis_x_y * axis[1]) +
                                b.half_y * std::fabs(b.axis_y_x * axis[0] + b.axis_y_y * axis[1]);
        const double overlap = radius_a + radius_b - distance;
        if (!(overlap > 0.0)) {
            return result;
        }
        min_overlap = std::min(min_overlap, overlap);
    }
    if (std::isfinite(min_overlap) && min_overlap > 0.0) {
        result.overlapping = true;
        result.penetration_m = min_overlap;
    }
    return result;
}

}  // namespace

auto entity_vs_entity_xy(EntityDefinition const& a, Vec3 const& position_a_m, double yaw_a,
                         EntityDefinition const& b, Vec3 const& position_b_m, double yaw_b)
    -> EntityEntityOverlap
{
    EntityEntityOverlap result;
    if (!finite(position_a_m.x) || !finite(position_a_m.y) || !finite(position_a_m.z) ||
        !finite(position_b_m.x) || !finite(position_b_m.y) || !finite(position_b_m.z) ||
        !finite(yaw_a) || !finite(yaw_b)) {
        return result;
    }
    if (!(a.extent_z_m > 0.0) || !(b.extent_z_m > 0.0)) {
        return result;
    }
    const double a_bottom = position_a_m.z;
    const double a_top = position_a_m.z + a.extent_z_m;
    const double b_bottom = position_b_m.z;
    const double b_top = position_b_m.z + b.extent_z_m;
    if (!(a_bottom < b_top && b_bottom < a_top)) {
        return result;
    }
    const Footprint fa = make_footprint(a, position_a_m, yaw_a);
    const Footprint fb = make_footprint(b, position_b_m, yaw_b);
    if (!(fa.circle ? fa.radius > 0.0 : fa.half_x > 0.0 && fa.half_y > 0.0) ||
        !(fb.circle ? fb.radius > 0.0 : fb.half_x > 0.0 && fb.half_y > 0.0)) {
        return result;
    }
    if (fa.circle && fb.circle) {
        const double dx = fa.center_x - fb.center_x;
        const double dy = fa.center_y - fb.center_y;
        const double distance = std::sqrt(dx * dx + dy * dy);
        const double threshold = fa.radius + fb.radius;
        if (distance < threshold) {
            result.overlapping = true;
            result.penetration_m = threshold - distance;
        }
        return result;
    }
    if (fa.circle) {
        return circle_vs_box_overlap(fa.center_x, fa.center_y, fa.radius, fb);
    }
    if (fb.circle) {
        return circle_vs_box_overlap(fb.center_x, fb.center_y, fb.radius, fa);
    }
    return box_vs_box_overlap(fa, fb);
}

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
