#pragma once

#include <cstdint>

#include "fogrescue/core/scene.hpp"

namespace fogrescue::core {

/// Four views required by docs/03_WORLD.md. Each view has an explicit visibility
/// policy; developer/referee images are never accepted as algorithm input.
enum class ViewKind : std::uint8_t {
    kDeveloper = 1,
    kReferee = 2,
    kCompetitionDisplay = 3,
    kVehicleCamera = 4,
};

/// Returns a stable lowercase name for logging/serialization.
auto view_kind_name(ViewKind view) noexcept -> char const*;

/// Whether an entity may be rendered in the given view.
/// - Developer: any scene entity marked `visible` (debug ground truth allowed).
/// - Referee: any scene entity marked `visible` (no debug overlays).
/// - Competition display / vehicle camera: entity must be visible to the vehicle
///   camera (`visible && observation_visible`, i.e. `vehicle_camera_visible()`).
auto entity_visible_in_view(EntityDefinition const& entity, ViewKind view) noexcept -> bool;

/// True only for the developer view; overlays must never enter algorithm frames.
auto view_allows_debug_overlay(ViewKind view) noexcept -> bool;

/// True for optical observation views that apply experimental fog attenuation.
auto view_applies_fog_optics(ViewKind view) noexcept -> bool;

/// True when the view represents content that may feed the competition algorithm.
/// Developer and referee views are always false.
auto view_is_algorithm_input(ViewKind view) noexcept -> bool;

}  // namespace fogrescue::core
