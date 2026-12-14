// Render view visibility rules: developer/referee views never feed algorithms.
#include <cstring>

#include "check.hpp"
#include "fogrescue/core/render_model.hpp"

using fogrescue::core::entity_visible_in_view;
using fogrescue::core::EntityDefinition;
using fogrescue::core::view_allows_debug_overlay;
using fogrescue::core::view_applies_fog_optics;
using fogrescue::core::view_is_algorithm_input;
using fogrescue::core::view_kind_name;
using fogrescue::core::ViewKind;

int main()
{
    EntityDefinition visible_observed;
    visible_observed.visible = true;
    visible_observed.observation_visible = true;

    EntityDefinition visible_hidden;
    visible_hidden.visible = true;
    visible_hidden.observation_visible = false;

    EntityDefinition invisible;
    invisible.visible = false;
    invisible.observation_visible = true;

    FOGRE_CHECK(std::strcmp(view_kind_name(ViewKind::kDeveloper), "developer") == 0);
    FOGRE_CHECK(std::strcmp(view_kind_name(ViewKind::kReferee), "referee") == 0);
    FOGRE_CHECK(std::strcmp(view_kind_name(ViewKind::kCompetitionDisplay), "competition_display") ==
                0);
    FOGRE_CHECK(std::strcmp(view_kind_name(ViewKind::kVehicleCamera), "vehicle_camera") == 0);

    FOGRE_CHECK(entity_visible_in_view(visible_observed, ViewKind::kDeveloper));
    FOGRE_CHECK(entity_visible_in_view(visible_observed, ViewKind::kReferee));
    FOGRE_CHECK(entity_visible_in_view(visible_observed, ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(entity_visible_in_view(visible_observed, ViewKind::kVehicleCamera));

    FOGRE_CHECK(entity_visible_in_view(visible_hidden, ViewKind::kDeveloper));
    FOGRE_CHECK(entity_visible_in_view(visible_hidden, ViewKind::kReferee));
    FOGRE_CHECK(!entity_visible_in_view(visible_hidden, ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(!entity_visible_in_view(visible_hidden, ViewKind::kVehicleCamera));

    FOGRE_CHECK(!entity_visible_in_view(invisible, ViewKind::kDeveloper));
    FOGRE_CHECK(!entity_visible_in_view(invisible, ViewKind::kReferee));
    FOGRE_CHECK(!entity_visible_in_view(invisible, ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(!entity_visible_in_view(invisible, ViewKind::kVehicleCamera));

    FOGRE_CHECK(view_allows_debug_overlay(ViewKind::kDeveloper));
    FOGRE_CHECK(!view_allows_debug_overlay(ViewKind::kReferee));
    FOGRE_CHECK(!view_allows_debug_overlay(ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(!view_allows_debug_overlay(ViewKind::kVehicleCamera));

    FOGRE_CHECK(!view_applies_fog_optics(ViewKind::kDeveloper));
    FOGRE_CHECK(!view_applies_fog_optics(ViewKind::kReferee));
    FOGRE_CHECK(view_applies_fog_optics(ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(view_applies_fog_optics(ViewKind::kVehicleCamera));

    FOGRE_CHECK(!view_is_algorithm_input(ViewKind::kDeveloper));
    FOGRE_CHECK(!view_is_algorithm_input(ViewKind::kReferee));
    FOGRE_CHECK(view_is_algorithm_input(ViewKind::kCompetitionDisplay));
    FOGRE_CHECK(view_is_algorithm_input(ViewKind::kVehicleCamera));

    return fogrescue::test::summary("test_render_model");
}
