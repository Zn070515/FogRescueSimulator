// Core scene parameter editing (docs/06_WORKBENCH.md phase 1): strict load,
// validated edits with consistency rejection, JSON round-trip and atomic save.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

#include "check.hpp"
#include "fogrescue/core/file_replace.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/scene_editor.hpp"

using fogrescue::core::EntityKind;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::load_scene_from_json;
using fogrescue::core::scene_to_json;
using fogrescue::core::SceneEditor;
using fogrescue::core::SceneLoadError;
using fogrescue::core::Vec3;
using fogrescue::core::WorldLayer;

namespace {

template <typename Exception, typename Fn>
bool throws_as(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (Exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    const std::filesystem::path demo =
        std::filesystem::path(FOGRE_SOURCE_DIR) / "config" / "scenes" / "demo_fog_rescue.json";
    SceneEditor editor = SceneEditor::from_file(demo);
    FOGRE_CHECK(editor.scene().id == "demo_fog_rescue");
    FOGRE_CHECK(!editor.dirty());
    FOGRE_CHECK(editor.edit_count() == 0U);
    FOGRE_CHECK(!editor.source_json().empty());
    FOGRE_CHECK(editor.validate());

    // Serialization round-trips through the strict loader without loss.
    {
        const auto scene = editor.scene();
        const std::string json = scene_to_json(scene);
        const auto reloaded = load_scene_from_json(json);
        FOGRE_CHECK(reloaded.id == scene.id);
        FOGRE_CHECK(reloaded.entities.size() == scene.entities.size());
        for (std::size_t i = 0; i < scene.entities.size(); ++i) {
            FOGRE_CHECK(reloaded.entities[i].id == scene.entities[i].id);
            FOGRE_CHECK(reloaded.entities[i].layer == scene.entities[i].layer);
            FOGRE_CHECK(reloaded.entities[i].kind == scene.entities[i].kind);
            FOGRE_CHECK(reloaded.entities[i].shape == scene.entities[i].shape);
            FOGRE_CHECK_NEAR(reloaded.entities[i].placement.position_m.x,
                             scene.entities[i].placement.position_m.x, 1e-12);
            FOGRE_CHECK_NEAR(reloaded.entities[i].placement.yaw_rad,
                             scene.entities[i].placement.yaw_rad, 1e-12);
            FOGRE_CHECK_NEAR(reloaded.entities[i].extent_x_m, scene.entities[i].extent_x_m, 1e-12);
            FOGRE_CHECK(reloaded.entities[i].collidable == scene.entities[i].collidable);
            FOGRE_CHECK(reloaded.entities[i].virtual_collidable ==
                        scene.entities[i].virtual_collidable);
            FOGRE_CHECK(reloaded.entities[i].visible == scene.entities[i].visible);
            FOGRE_CHECK(reloaded.entities[i].observation_visible ==
                        scene.entities[i].observation_visible);
            FOGRE_CHECK(reloaded.entities[i].sensor_visible == scene.entities[i].sensor_visible);
            FOGRE_CHECK_NEAR(reloaded.entities[i].range_reflectivity,
                             scene.entities[i].range_reflectivity, 1e-12);
            FOGRE_CHECK(reloaded.entities[i].label == scene.entities[i].label);
        }
    }

    // Strict loader still rejects malformed documents.
    {
        FOGRE_CHECK(throws_as<SceneLoadError>([] { (void)SceneEditor::from_json("{}"); }));
        FOGRE_CHECK(throws_as<SceneLoadError>(
            [] { (void)SceneEditor::from_file("missing_scene_file.json"); }));
    }

    // Valid position/yaw/extent edits commit, bump counters and keep validation.
    std::string error;
    FOGRE_CHECK(editor.set_entity_position("obstacle_barrel_1", Vec3{2.4, 1.5, 0.0}, error));
    FOGRE_CHECK(error.empty());
    FOGRE_CHECK(editor.dirty());
    FOGRE_CHECK(editor.edit_count() == 1U);
    {
        const auto* entity = editor.scene().find_entity("obstacle_barrel_1");
        FOGRE_CHECK(entity != nullptr);
        if (entity != nullptr) {
            FOGRE_CHECK_NEAR(entity->placement.position_m.x, 2.4, 1e-12);
        }
    }
    FOGRE_CHECK(editor.set_entity_yaw("obstacle_barrel_1", 0.5, error));
    FOGRE_CHECK(editor.set_entity_extent("obstacle_barrel_1", Vec3{0.5, 0.6, 0.7}, error));
    FOGRE_CHECK(editor.set_entity_label("obstacle_barrel_1", "barrel_moved", error));
    FOGRE_CHECK(editor.set_entity_visible("obstacle_barrel_1", false, error));
    FOGRE_CHECK(editor.set_entity_observation_visible("obstacle_barrel_1", false, error));
    FOGRE_CHECK(editor.set_entity_sensor_visible("obstacle_barrel_1", false, error));
    FOGRE_CHECK(editor.set_entity_collidable("obstacle_barrel_1", false, error));
    FOGRE_CHECK(editor.set_entity_virtual_collidable("obstacle_barrel_1", false, error));
    FOGRE_CHECK(editor.set_arena(3.5, 2.6, error));
    FOGRE_CHECK(editor.edit_count() == 10U);
    {
        const auto* entity = editor.scene().find_entity("obstacle_barrel_1");
        FOGRE_CHECK(entity != nullptr);
        if (entity != nullptr) {
            FOGRE_CHECK_NEAR(entity->placement.yaw_rad, 0.5, 1e-12);
            FOGRE_CHECK_NEAR(entity->extent_y_m, 0.6, 1e-12);
            FOGRE_CHECK(entity->label == "barrel_moved");
            FOGRE_CHECK(!entity->visible);
            FOGRE_CHECK(!entity->observation_visible);
            FOGRE_CHECK(!entity->sensor_visible);
            FOGRE_CHECK(!entity->collidable);
            FOGRE_CHECK(!entity->virtual_collidable);
        }
        FOGRE_CHECK_NEAR(editor.scene().arena_width_m, 3.5, 1e-12);
        FOGRE_CHECK_NEAR(editor.scene().arena_height_m, 2.6, 1e-12);
    }

    // Invalid edits fail with explicit errors and leave the document unchanged.
    {
        const std::size_t before = editor.edit_count();
        FOGRE_CHECK(!editor.set_entity_position(
            "obstacle_barrel_1", Vec3{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0}, error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(!editor.set_entity_position("no_such_entity", Vec3{0.0, 0.0, 0.0}, error));
        FOGRE_CHECK(error.find("unknown entity") != std::string::npos);
        FOGRE_CHECK(!editor.set_entity_yaw("no_such_entity", 0.1, error));
        FOGRE_CHECK(error.find("unknown entity") != std::string::npos);
        FOGRE_CHECK(!editor.set_entity_yaw("obstacle_barrel_1",
                                           std::numeric_limits<double>::infinity(), error));
        FOGRE_CHECK(!editor.set_entity_extent("obstacle_barrel_1", Vec3{0.0, 1.0, 1.0}, error));
        FOGRE_CHECK(!editor.set_entity_extent("obstacle_barrel_1", Vec3{1.0, -1.0, 1.0}, error));
        FOGRE_CHECK(!editor.set_entity_extent("no_such_entity", Vec3{1.0, 1.0, 1.0}, error));
        FOGRE_CHECK(
            !editor.set_entity_extent("obstacle_barrel_1", Vec3{std::nan(""), 1.0, 1.0}, error));
        FOGRE_CHECK(!editor.set_entity_label("no_such_entity", "x", error));
        // QR markers require a non-empty label (strict loader consistency).
        FOGRE_CHECK(!editor.set_entity_label("qr_sign_1", "", error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(!editor.set_entity_visible("no_such_entity", true, error));
        FOGRE_CHECK(!editor.set_entity_observation_visible("no_such_entity", true, error));
        FOGRE_CHECK(!editor.set_entity_sensor_visible("no_such_entity", true, error));
        FOGRE_CHECK(!editor.set_entity_collidable("no_such_entity", true, error));
        // Virtual-layer entities cannot enable physical collision.
        FOGRE_CHECK(!editor.set_entity_collidable("pedestrian_1", true, error));
        FOGRE_CHECK(error.find("collidable") != std::string::npos);
        FOGRE_CHECK(!editor.set_entity_virtual_collidable("no_such_entity", true, error));
        FOGRE_CHECK(!editor.set_arena(0.0, 2.4, error));
        FOGRE_CHECK(!editor.set_arena(3.2, -2.4, error));
        FOGRE_CHECK(!editor.set_arena(std::nan(""), 2.4, error));
        FOGRE_CHECK(editor.edit_count() == before);
        const auto* qr = editor.scene().find_entity("qr_sign_1");
        FOGRE_CHECK(qr != nullptr && qr->label == "ES1-142-B-P4");
        FOGRE_CHECK(editor.validate());
    }

    // Reset restores the original document and clears dirty state.
    {
        SceneEditor resetting = editor;
        FOGRE_CHECK(resetting.dirty());
        resetting.reset();
        FOGRE_CHECK(!resetting.dirty());
        FOGRE_CHECK(resetting.edit_count() == 0U);
        const auto* entity = resetting.scene().find_entity("obstacle_barrel_1");
        FOGRE_CHECK(entity != nullptr);
        if (entity != nullptr) {
            FOGRE_CHECK_NEAR(entity->placement.position_m.x, 2.35, 1e-12);
            FOGRE_CHECK(entity->visible);
            FOGRE_CHECK(entity->collidable);
        }
        FOGRE_CHECK_NEAR(resetting.scene().arena_width_m, 3.2, 1e-12);
    }

    // Atomic save writes a strictly loadable scene JSON and does not touch the source.
    {
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_scene_editor_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);
        const auto out_path = temp_dir / "edited_scene.json";
        FOGRE_CHECK(editor.save_to_file(out_path, error));
        FOGRE_CHECK(error.empty());
        const auto loaded = load_scene_from_file(out_path.string());
        FOGRE_CHECK(loaded.id == "demo_fog_rescue");
        FOGRE_CHECK_NEAR(loaded.arena_width_m, 3.5, 1e-12);
        const auto* barrel = loaded.find_entity("obstacle_barrel_1");
        FOGRE_CHECK(barrel != nullptr);
        if (barrel != nullptr) {
            FOGRE_CHECK_NEAR(barrel->placement.position_m.x, 2.4, 1e-12);
            FOGRE_CHECK(barrel->label == "barrel_moved");
        }
        // Overwriting an existing saved file succeeds atomically with no temp residue.
        FOGRE_CHECK(editor.set_entity_yaw("obstacle_barrel_1", -0.25, error));
        FOGRE_CHECK(editor.save_to_file(out_path, error));
        const auto overwritten = load_scene_from_file(out_path.string());
        const auto* barrel2 = overwritten.find_entity("obstacle_barrel_1");
        FOGRE_CHECK(barrel2 != nullptr);
        if (barrel2 != nullptr) {
            FOGRE_CHECK_NEAR(barrel2->placement.yaw_rad, -0.25, 1e-12);
        }
        FOGRE_CHECK(!std::filesystem::exists(out_path.string() + ".tmp"));

        // Failure paths report explicit errors.
        const auto blocker = temp_dir / "blocker_file";
        {
            std::ofstream block(blocker);
            block << "x";
        }
        FOGRE_CHECK(!editor.save_to_file(blocker / "scene.json", error));
        FOGRE_CHECK(!error.empty());
        const auto dir_target = temp_dir / "target_dir";
        std::filesystem::create_directories(dir_target);
        FOGRE_CHECK(!editor.save_to_file(dir_target, error));
        FOGRE_CHECK(!error.empty());

        // The authoritative source scene file was not modified.
        const auto original = load_scene_from_file(demo.string());
        FOGRE_CHECK_NEAR(original.arena_width_m, 3.2, 1e-12);
        FOGRE_CHECK(original.find_entity("obstacle_barrel_1") != nullptr);
        if (original.find_entity("obstacle_barrel_1") != nullptr) {
            FOGRE_CHECK(original.find_entity("obstacle_barrel_1")->label == "barrel");
        }
        std::filesystem::remove_all(temp_dir, ignored);
    }

    // Arena-only edit and from_json entry point.
    {
        SceneEditor copy = SceneEditor::from_json(editor.source_json());
        FOGRE_CHECK(!copy.dirty());
        FOGRE_CHECK(copy.set_arena(4.0, 3.0, error));
        FOGRE_CHECK_NEAR(copy.scene().arena_width_m, 4.0, 1e-12);
        FOGRE_CHECK_NEAR(copy.scene().arena_height_m, 3.0, 1e-12);
        const auto* pedestrian = copy.scene().find_entity("pedestrian_1");
        FOGRE_CHECK(pedestrian != nullptr);
        if (pedestrian != nullptr) {
            FOGRE_CHECK(pedestrian->kind == EntityKind::kVirtualEntity);
            FOGRE_CHECK(pedestrian->layer == WorldLayer::kVirtual);
        }
    }

    // Entity lifecycle edits (phase 2): add, duplicate with offset, remove,
    // strict validation failures and reset.
    {
        SceneEditor lifecycle = SceneEditor::from_file(demo);
        const std::size_t original_count = lifecycle.scene().entities.size();
        fogrescue::core::EntityDefinition added;
        added.id = "obstacle_added_test";
        added.layer = WorldLayer::kPhysical;
        added.kind = EntityKind::kRealObstacle;
        added.shape = fogrescue::core::EntityShape::kBox;
        added.placement.position_m = Vec3{1.0, 1.0, 0.0};
        added.extent_x_m = 0.4;
        added.extent_y_m = 0.4;
        added.extent_z_m = 0.5;
        added.collidable = true;
        added.virtual_collidable = true;
        added.visible = true;
        added.observation_visible = true;
        added.sensor_visible = true;
        added.label = "added_obstacle";
        FOGRE_CHECK(lifecycle.add_entity(added, error));
        FOGRE_CHECK(error.empty());
        FOGRE_CHECK(lifecycle.scene().entities.size() == original_count + 1U);
        FOGRE_CHECK(lifecycle.edit_count() == 1U);
        FOGRE_CHECK(lifecycle.scene().find_entity("obstacle_added_test") != nullptr);

        FOGRE_CHECK(lifecycle.duplicate_entity("obstacle_added_test", "obstacle_added_copy",
                                               Vec3{0.1, -0.2, 0.0}, error));
        FOGRE_CHECK(error.empty());
        FOGRE_CHECK(lifecycle.scene().entities.size() == original_count + 2U);
        FOGRE_CHECK(lifecycle.edit_count() == 2U);
        const auto* copy = lifecycle.scene().find_entity("obstacle_added_copy");
        FOGRE_CHECK(copy != nullptr);
        if (copy != nullptr) {
            FOGRE_CHECK_NEAR(copy->placement.position_m.x, 1.1, 1e-12);
            FOGRE_CHECK_NEAR(copy->placement.position_m.y, 0.8, 1e-12);
            FOGRE_CHECK(copy->label == "added_obstacle");
            FOGRE_CHECK(copy->kind == EntityKind::kRealObstacle);
            FOGRE_CHECK(copy->collidable);
            FOGRE_CHECK(copy->virtual_collidable);
        }

        const std::size_t before_failures = lifecycle.edit_count();
        FOGRE_CHECK(!lifecycle.add_entity(added, error));
        FOGRE_CHECK(error.find("duplicate entity id") != std::string::npos);
        fogrescue::core::EntityDefinition empty_id = added;
        empty_id.id.clear();
        FOGRE_CHECK(!lifecycle.add_entity(empty_id, error));
        FOGRE_CHECK(error.find("must not be empty") != std::string::npos);
        fogrescue::core::EntityDefinition bad_road = added;
        bad_road.id = "bad_road";
        bad_road.kind = EntityKind::kRoad;
        FOGRE_CHECK(!lifecycle.add_entity(bad_road, error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(lifecycle.scene().find_entity("bad_road") == nullptr);
        fogrescue::core::EntityDefinition bad_qr = added;
        bad_qr.id = "bad_qr";
        bad_qr.layer = WorldLayer::kVirtual;
        bad_qr.kind = EntityKind::kQrMarker;
        bad_qr.collidable = false;
        bad_qr.label.clear();
        FOGRE_CHECK(!lifecycle.add_entity(bad_qr, error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(!lifecycle.duplicate_entity("missing_source", "new_id", Vec3{}, error));
        FOGRE_CHECK(error.find("unknown entity") != std::string::npos);
        FOGRE_CHECK(!lifecycle.duplicate_entity("obstacle_added_test", "obstacle_added_test",
                                                Vec3{}, error));
        FOGRE_CHECK(error.find("duplicate entity id") != std::string::npos);
        FOGRE_CHECK(!lifecycle.duplicate_entity("obstacle_added_test", "", Vec3{}, error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(!lifecycle.duplicate_entity("obstacle_added_test", "nan_offset",
                                                Vec3{std::nan(""), 0.0, 0.0}, error));
        FOGRE_CHECK(error.find("finite") != std::string::npos);
        FOGRE_CHECK(!lifecycle.remove_entity("missing_entity", error));
        FOGRE_CHECK(error.find("unknown entity") != std::string::npos);
        FOGRE_CHECK(lifecycle.edit_count() == before_failures);
        FOGRE_CHECK(lifecycle.scene().entities.size() == original_count + 2U);

        FOGRE_CHECK(lifecycle.remove_entity("obstacle_added_test", error));
        FOGRE_CHECK(error.empty());
        FOGRE_CHECK(lifecycle.scene().find_entity("obstacle_added_test") == nullptr);
        FOGRE_CHECK(lifecycle.scene().entities.size() == original_count + 1U);
        FOGRE_CHECK(lifecycle.scene().find_entity("obstacle_added_copy") != nullptr);
        FOGRE_CHECK(lifecycle.validate());
        FOGRE_CHECK(lifecycle.edit_count() == before_failures + 1U);

        lifecycle.reset();
        FOGRE_CHECK(!lifecycle.dirty());
        FOGRE_CHECK(lifecycle.edit_count() == 0U);
        FOGRE_CHECK(lifecycle.scene().entities.size() == original_count);
        FOGRE_CHECK(lifecycle.scene().find_entity("obstacle_added_copy") == nullptr);
        FOGRE_CHECK(lifecycle.scene().find_entity("obstacle_added_test") == nullptr);
    }

    // Bounded undo/redo history across parameter and entity lifecycle edits.
    {
        SceneEditor history = SceneEditor::from_file(demo);
        FOGRE_CHECK(!history.can_undo());
        FOGRE_CHECK(!history.can_redo());
        FOGRE_CHECK(history.undo_depth() == 0U);
        FOGRE_CHECK(!history.undo());
        FOGRE_CHECK(!history.redo());
        const std::size_t original_count = history.scene().entities.size();
        FOGRE_CHECK(history.set_entity_position("obstacle_barrel_1", Vec3{2.5, 1.4, 0.0}, error));
        fogrescue::core::EntityDefinition added;
        added.id = "history_added";
        added.layer = WorldLayer::kPhysical;
        added.kind = EntityKind::kRealObstacle;
        added.shape = fogrescue::core::EntityShape::kBox;
        added.placement.position_m = Vec3{1.0, 1.0, 0.0};
        added.extent_x_m = 0.4;
        added.extent_y_m = 0.4;
        added.extent_z_m = 0.5;
        added.collidable = true;
        FOGRE_CHECK(history.add_entity(added, error));
        FOGRE_CHECK(
            history.duplicate_entity("history_added", "history_copy", Vec3{0.1, 0.0, 0.0}, error));
        FOGRE_CHECK(history.remove_entity("history_added", error));
        FOGRE_CHECK(history.edit_count() == 4U);
        FOGRE_CHECK(history.undo_depth() == 4U);
        FOGRE_CHECK(history.redo_depth() == 0U);
        FOGRE_CHECK(history.scene().entities.size() == original_count + 1U);
        FOGRE_CHECK(history.scene().find_entity("history_added") == nullptr);
        FOGRE_CHECK(history.scene().find_entity("history_copy") != nullptr);

        FOGRE_CHECK(history.undo());
        FOGRE_CHECK(history.edit_count() == 3U);
        FOGRE_CHECK(history.scene().find_entity("history_added") != nullptr);
        FOGRE_CHECK(history.can_redo());
        FOGRE_CHECK(history.redo_depth() == 1U);
        FOGRE_CHECK(history.undo());
        FOGRE_CHECK(history.scene().find_entity("history_copy") == nullptr);
        FOGRE_CHECK(history.scene().find_entity("history_added") != nullptr);
        FOGRE_CHECK(history.edit_count() == 2U);
        FOGRE_CHECK(history.undo());
        FOGRE_CHECK(history.scene().find_entity("history_added") == nullptr);
        FOGRE_CHECK(history.edit_count() == 1U);
        const auto* barrel = history.scene().find_entity("obstacle_barrel_1");
        FOGRE_CHECK(barrel != nullptr);
        if (barrel != nullptr) {
            FOGRE_CHECK_NEAR(barrel->placement.position_m.x, 2.5, 1e-12);
        }
        FOGRE_CHECK(history.undo());
        FOGRE_CHECK(history.edit_count() == 0U);
        FOGRE_CHECK(!history.dirty());
        FOGRE_CHECK(!history.can_undo());
        FOGRE_CHECK(history.undo_depth() == 0U);
        FOGRE_CHECK(history.redo_depth() == 4U);
        FOGRE_CHECK(!history.undo());
        FOGRE_CHECK(history.redo());
        FOGRE_CHECK(history.edit_count() == 1U);
        FOGRE_CHECK(history.dirty());
        // A new edit after undo clears the redo stack.
        FOGRE_CHECK(history.set_arena(4.0, 3.0, error));
        FOGRE_CHECK(!history.can_redo());
        FOGRE_CHECK(history.redo_depth() == 0U);
        FOGRE_CHECK(history.edit_count() == 2U);
        // Reset clears both stacks and restores the original document.
        history.reset();
        FOGRE_CHECK(!history.can_undo());
        FOGRE_CHECK(!history.can_redo());
        FOGRE_CHECK(history.scene().entities.size() == original_count);
        FOGRE_CHECK(history.validate());
    }

    // Range reflectivity editing and non-blocking layout diagnostics.
    {
        SceneEditor layout = SceneEditor::from_file(demo);
        FOGRE_CHECK(layout.layout_warnings().empty());
        FOGRE_CHECK(layout.set_entity_range_reflectivity("obstacle_barrel_1", 0.35, error));
        const auto* barrel = layout.scene().find_entity("obstacle_barrel_1");
        FOGRE_CHECK(barrel != nullptr);
        if (barrel != nullptr) {
            FOGRE_CHECK_NEAR(barrel->range_reflectivity, 0.35, 1e-12);
        }
        FOGRE_CHECK(layout.validate());
        FOGRE_CHECK(layout.to_json().find("\"range_reflectivity\": 0.35") != std::string::npos);
        const std::size_t before = layout.edit_count();
        FOGRE_CHECK(!layout.set_entity_range_reflectivity("obstacle_barrel_1", -0.1, error));
        FOGRE_CHECK(!error.empty());
        FOGRE_CHECK(!layout.set_entity_range_reflectivity("obstacle_barrel_1", 1.1, error));
        FOGRE_CHECK(!layout.set_entity_range_reflectivity(
            "obstacle_barrel_1", std::numeric_limits<double>::quiet_NaN(), error));
        FOGRE_CHECK(!layout.set_entity_range_reflectivity("missing_entity", 0.5, error));
        FOGRE_CHECK(error.find("unknown entity") != std::string::npos);
        FOGRE_CHECK(layout.edit_count() == before);

        // Out-of-arena footprint warning (barrel radius 0.2 at x=3.1 > arena 3.2).
        FOGRE_CHECK(layout.set_entity_position("obstacle_barrel_1", Vec3{3.1, 1.5, 0.0}, error));
        auto warnings = layout.layout_warnings();
        FOGRE_CHECK(warnings.size() == 1U);
        if (warnings.size() == 1U) {
            FOGRE_CHECK(warnings[0].code == "out_of_arena");
            FOGRE_CHECK(warnings[0].entity_id == "obstacle_barrel_1");
            FOGRE_CHECK(warnings[0].message.find("obstacle_barrel_1") != std::string::npos);
        }
        FOGRE_CHECK(layout.undo());
        FOGRE_CHECK(layout.layout_warnings().empty());

        // Overlapping physical collidable obstacles warn without blocking edits.
        fogrescue::core::EntityDefinition extra;
        extra.id = "overlap_barrel";
        extra.layer = WorldLayer::kPhysical;
        extra.kind = EntityKind::kRealObstacle;
        extra.shape = fogrescue::core::EntityShape::kBox;
        extra.placement.position_m = Vec3{2.35, 1.55, 0.0};
        extra.extent_x_m = 0.4;
        extra.extent_y_m = 0.4;
        extra.extent_z_m = 0.5;
        extra.collidable = true;
        FOGRE_CHECK(layout.add_entity(extra, error));
        warnings = layout.layout_warnings();
        FOGRE_CHECK(warnings.size() == 1U);
        if (warnings.size() == 1U) {
            FOGRE_CHECK(warnings[0].code == "physical_overlap");
            FOGRE_CHECK(warnings[0].entity_id == "obstacle_barrel_1");
            FOGRE_CHECK(warnings[0].other_entity_id == "overlap_barrel");
        }
        FOGRE_CHECK(layout.validate());
        layout.reset();
        FOGRE_CHECK(layout.layout_warnings().empty());
    }

    return fogrescue::test::summary("test_scene_editor");
}
