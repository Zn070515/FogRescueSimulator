// Experimental fog optical path model tests.
#include <cmath>
#include <limits>
#include <stdexcept>

#include "check.hpp"
#include "fogrescue/core/fog.hpp"

using fogrescue::core::apply_fog_to_color;
using fogrescue::core::compute_fog_attenuation;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::fog_ray_box_path_length;
using fogrescue::core::fog_zone_path_length;
using fogrescue::core::FogOpticalConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::Vec3;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

EntityDefinition make_fog_zone(std::string id, Vec3 position, Vec3 extent)
{
    EntityDefinition zone;
    zone.id = std::move(id);
    zone.kind = EntityKind::kFogZone;
    zone.placement.position_m = position;
    zone.extent_x_m = extent.x;
    zone.extent_y_m = extent.y;
    zone.extent_z_m = extent.z;
    return zone;
}

}  // namespace

int main()
{
    // Ray-box geometry: unit box [0,2]^3.
    FOGRE_CHECK_NEAR(
        fog_ray_box_path_length(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, Vec3{0, 0, 0}, Vec3{2, 2, 2}), 2.0,
        1e-12);
    FOGRE_CHECK_NEAR(
        fog_ray_box_path_length(Vec3{1, 1, 1}, Vec3{3, 1, 1}, Vec3{0, 0, 0}, Vec3{2, 2, 2}), 1.0,
        1e-12);
    FOGRE_CHECK_NEAR(
        fog_ray_box_path_length(Vec3{-1, 3, 1}, Vec3{3, 3, 1}, Vec3{0, 0, 0}, Vec3{2, 2, 2}), 0.0,
        1e-12);
    FOGRE_CHECK_NEAR(
        fog_ray_box_path_length(Vec3{-1, 1, 1}, Vec3{-0.5, 1, 1}, Vec3{0, 0, 0}, Vec3{2, 2, 2}),
        0.0, 1e-12);
    FOGRE_CHECK_NEAR(
        fog_ray_box_path_length(Vec3{1, 1, 1}, Vec3{1, 1, 1}, Vec3{0, 0, 0}, Vec3{2, 2, 2}), 0.0,
        1e-12);
    FOGRE_CHECK_NEAR(fog_ray_box_path_length(Vec3{std::numeric_limits<double>::quiet_NaN(), 0, 0},
                                             Vec3{1, 0, 0}, Vec3{0, 0, 0}, Vec3{1, 1, 1}),
                     0.0, 0.0);

    // Pure geometric path through all fog zones (without density limits).
    SceneDefinition empty_scene;
    FOGRE_CHECK_NEAR(fog_zone_path_length(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, empty_scene), 0.0, 1e-12);
    {
        SceneDefinition geometric_scene;
        geometric_scene.entities.push_back(make_fog_zone("zone_a", Vec3{1, 1, 0}, Vec3{2, 2, 2}));
        geometric_scene.entities.push_back(make_fog_zone("zone_b", Vec3{1, 1, 0}, Vec3{1, 2, 2}));
        FOGRE_CHECK_NEAR(fog_zone_path_length(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, geometric_scene), 3.0,
                         1e-12);
        FOGRE_CHECK(throws_invalid_argument([&] {
            (void)fog_zone_path_length(Vec3{std::numeric_limits<double>::quiet_NaN(), 0, 0},
                                       Vec3{1, 0, 0}, empty_scene);
        }));
    }

    // No fog zones: transmittance is identity.
    FogOpticalConfig config;
    config.density_per_m = 0.5;
    const auto clear = compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, empty_scene, config);
    FOGRE_CHECK_NEAR(clear.optical_path_m, 0.0, 1e-12);
    FOGRE_CHECK_NEAR(clear.transmittance, 1.0, 1e-12);
    FOGRE_CHECK(!clear.obscured);

    // One fog zone between camera and target.
    SceneDefinition scene;
    scene.entities.push_back(make_fog_zone("zone_a", Vec3{1, 1, 0}, Vec3{2, 2, 2}));
    const auto foggy = compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config);
    FOGRE_CHECK_NEAR(foggy.optical_path_m, 2.0, 1e-12);
    FOGRE_CHECK_NEAR(foggy.optical_depth, 1.0, 1e-12);
    FOGRE_CHECK_NEAR(foggy.transmittance, std::exp(-1.0), 1e-12);

    config.fully_obscured_transmittance = 0.5;
    FOGRE_CHECK(compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config).obscured);

    config.fully_obscured_transmittance = 0.1;
    FOGRE_CHECK(!compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config).obscured);

    // max_path_m clamps the integrated path.
    config.max_path_m = 1.0;
    const auto clamped = compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config);
    FOGRE_CHECK_NEAR(clamped.optical_path_m, 1.0, 1e-12);
    FOGRE_CHECK_NEAR(clamped.transmittance, std::exp(-0.5), 1e-12);

    // Two overlapping fog zones accumulate optical path.
    config.max_path_m = 50.0;
    scene.entities.push_back(make_fog_zone("zone_b", Vec3{1, 1, 0}, Vec3{1, 2, 2}));
    const auto overlapping = compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config);
    FOGRE_CHECK_NEAR(overlapping.optical_path_m, 3.0, 1e-12);

    // Per-zone density override.
    config.zone_density_overrides["zone_b"] = 0.0;
    const auto overridden = compute_fog_attenuation(Vec3{-1, 1, 1}, Vec3{3, 1, 1}, scene, config);
    FOGRE_CHECK_NEAR(overridden.optical_path_m, 3.0, 1e-12);
    FOGRE_CHECK_NEAR(overridden.optical_depth, 1.0, 1e-12);

    // Rotated fog zone: a 2m x 0.2m box rotated 90 degrees around Z spans 2m
    // along world Y and 0.2m along world X. Rays must follow the rotation.
    {
        SceneDefinition rotated_scene;
        auto zone = make_fog_zone("rotated_zone", Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 0.2, 1.0});
        zone.placement.yaw_rad = 3.14159265358979323846 * 0.5;
        rotated_scene.entities.push_back(zone);
        const auto along_x = compute_fog_attenuation(Vec3{-1.0, 1.0, 0.5}, Vec3{3.0, 1.0, 0.5},
                                                     rotated_scene, config);
        FOGRE_CHECK_NEAR(along_x.optical_path_m, 0.2, 1e-12);
        const auto along_y = compute_fog_attenuation(Vec3{1.0, -1.0, 0.5}, Vec3{1.0, 3.0, 0.5},
                                                     rotated_scene, config);
        FOGRE_CHECK_NEAR(along_y.optical_path_m, 2.0, 1e-12);
        FOGRE_CHECK(along_y.optical_depth > along_x.optical_depth);
    }

    // Colour blending endpoints and rounding.
    const auto original = apply_fog_to_color({10, 20, 30}, 1.0, {200, 210, 220});
    FOGRE_CHECK(original[0] == 10U && original[1] == 20U && original[2] == 30U);
    const auto hidden = apply_fog_to_color({10, 20, 30}, 0.0, {200, 210, 220});
    FOGRE_CHECK(hidden[0] == 200U && hidden[1] == 210U && hidden[2] == 220U);
    const auto half = apply_fog_to_color({0, 100, 255}, 0.5, {200, 0, 0});
    FOGRE_CHECK(half[0] == 100U && half[1] == 50U && half[2] == 128U);
    const auto clamped_t = apply_fog_to_color({10, 20, 30}, 5.0, {200, 210, 220});
    FOGRE_CHECK(clamped_t[0] == 10U && clamped_t[1] == 20U && clamped_t[2] == 30U);

    // Invalid configuration / endpoints are rejected.
    FOGRE_CHECK(throws_invalid_argument([] {
        SceneDefinition s;
        FogOpticalConfig c;
        c.density_per_m = -1.0;
        (void)compute_fog_attenuation(Vec3{}, Vec3{1, 0, 0}, s, c);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        SceneDefinition s;
        FogOpticalConfig c;
        c.fully_obscured_transmittance = 1.5;
        (void)compute_fog_attenuation(Vec3{}, Vec3{1, 0, 0}, s, c);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        SceneDefinition s;
        FogOpticalConfig c;
        c.max_path_m = std::numeric_limits<double>::infinity();
        (void)compute_fog_attenuation(Vec3{}, Vec3{1, 0, 0}, s, c);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        SceneDefinition s;
        FogOpticalConfig c;
        (void)compute_fog_attenuation(Vec3{std::numeric_limits<double>::quiet_NaN(), 0, 0},
                                      Vec3{1, 0, 0}, s, c);
    }));

    return fogrescue::test::summary("test_fog");
}
