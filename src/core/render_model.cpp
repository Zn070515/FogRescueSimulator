#include "fogrescue/core/render_model.hpp"

namespace fogrescue::core {

auto view_kind_name(ViewKind view) noexcept -> char const*
{
    switch (view) {
        case ViewKind::kDeveloper:
            return "developer";
        case ViewKind::kReferee:
            return "referee";
        case ViewKind::kCompetitionDisplay:
            return "competition_display";
        case ViewKind::kVehicleCamera:
            return "vehicle_camera";
    }
    return "unknown";
}

auto entity_visible_in_view(EntityDefinition const& entity, ViewKind view) noexcept -> bool
{
    if (!entity.visible) {
        return false;
    }
    switch (view) {
        case ViewKind::kDeveloper:
        case ViewKind::kReferee:
            return true;
        case ViewKind::kCompetitionDisplay:
        case ViewKind::kVehicleCamera:
            return entity.observation_visible;
    }
    return false;
}

auto view_allows_debug_overlay(ViewKind view) noexcept -> bool
{
    return view == ViewKind::kDeveloper;
}

auto view_applies_fog_optics(ViewKind view) noexcept -> bool
{
    return view == ViewKind::kCompetitionDisplay || view == ViewKind::kVehicleCamera;
}

auto view_is_algorithm_input(ViewKind view) noexcept -> bool
{
    return view == ViewKind::kCompetitionDisplay || view == ViewKind::kVehicleCamera;
}

}  // namespace fogrescue::core
