#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>

#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/scene.hpp"

namespace fogrescue::core {

/// Experimental homogeneous fog-zone optics. Every field is an uncalibrated
/// engineering assumption until real fog measurements are available.
struct FogOpticalConfig
{
    double density_per_m = 0.8;
    std::array<std::uint8_t, 3> fog_color_rgb{220, 230, 240};
    double fully_obscured_transmittance = 0.05;
    double max_path_m = 50.0;
    /// Optional per-fog-zone density overrides keyed by entity id.
    std::map<std::string, double, std::less<>> zone_density_overrides{};
};

struct FogAttenuation
{
    double optical_path_m = 0.0;
    double optical_depth = 0.0;
    double transmittance = 1.0;
    bool obscured = false;
};

/// Geometric path length (metres) of the segment origin->target inside an
/// axis-aligned box, clipped to the segment. Returns 0 for misses, degenerate
/// segments or non-finite inputs.
auto fog_ray_box_path_length(Vec3 origin_m, Vec3 target_m, Vec3 box_min_m, Vec3 box_max_m) noexcept
    -> double;

/// Total geometric path length (metres) of the segment origin->target through all
/// kFogZone entities (oriented boxes), without applying density or max-path
/// limits. Throws std::invalid_argument for non-finite endpoints.
auto fog_zone_path_length(Vec3 origin_m, Vec3 target_m, SceneDefinition const& scene) -> double;

/// Accumulates fog-zone optical depth along the segment from origin to target.
/// Fog zones are treated as oriented boxes: rays are transformed into each
/// zone's local frame using its placement yaw_rad (z-up rotation) before slab
/// intersection. Throws std::invalid_argument for non-finite inputs or invalid
/// configuration.
auto compute_fog_attenuation(Vec3 origin_m, Vec3 target_m, SceneDefinition const& scene,
                             FogOpticalConfig const& config) -> FogAttenuation;

/// Blends an entity colour toward the fog colour using transmittance in [0, 1].
auto apply_fog_to_color(std::array<std::uint8_t, 3> color, double transmittance,
                        std::array<std::uint8_t, 3> fog_color) noexcept
    -> std::array<std::uint8_t, 3>;

}  // namespace fogrescue::core
