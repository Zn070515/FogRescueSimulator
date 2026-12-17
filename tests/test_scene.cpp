// W2 scene loading: versioned JSON schema validation and dual-world entity separation.
#include <memory>
#include <string>

#include "check.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/session.hpp"

using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::load_scene_from_json;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SceneLoadError;
using fogrescue::core::SessionConfig;
using fogrescue::core::SimulationSession;
using fogrescue::core::WorldLayer;

namespace {

bool throws_scene_error(std::string const& text)
{
    try {
        (void)load_scene_from_json(text);
        return false;
    } catch (SceneLoadError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

const char* kValidScene = R"json({
  "schema_version": 1,
  "id": "unit_scene",
  "status": "experimental_not_official",
  "arena": { "width_m": 3.2, "height_m": 2.4 },
  "entities": [
    {
      "id": "barrel_1",
      "layer": "physical",
      "kind": "real_obstacle",
      "shape": "cylinder",
      "position_m": [4.3, 0.35, 0.02],
      "yaw_rad": 0.5,
      "extent_m": [0.5, 0.5, 0.55],
      "collidable": true,
      "visible": true,
      "observation_visible": true,
      "label": "real_barrel"
    },
    {
      "id": "pedestrian_1",
      "layer": "virtual",
      "kind": "virtual_entity",
      "shape": "box",
      "position_m": [5.2, -0.3, 0.0],
      "extent_m": [0.3, 0.3, 0.6]
    },
    {
      "id": "qr_sign_1",
      "layer": "virtual",
      "kind": "qr_marker",
      "shape": "box",
      "position_m": [3.4, 0.05, 0.3],
      "extent_m": [0.05, 0.55, 0.55],
      "label": "ES1-142-B-P4"
    }
  ]
})json";

}  // namespace

int main()
{
    SceneDefinition scene = load_scene_from_json(kValidScene);
    FOGRE_CHECK(scene.schema_version == 1);
    FOGRE_CHECK(scene.id == "unit_scene");
    FOGRE_CHECK(scene.status == "experimental_not_official");
    FOGRE_CHECK_NEAR(scene.arena_width_m, 3.2, 1e-12);
    FOGRE_CHECK_NEAR(scene.arena_height_m, 2.4, 1e-12);
    FOGRE_CHECK(scene.entities.size() == 3);

    const auto* barrel = scene.find_entity("barrel_1");
    FOGRE_CHECK(barrel != nullptr);
    if (barrel != nullptr) {
        FOGRE_CHECK(barrel->layer == WorldLayer::kPhysical);
        FOGRE_CHECK(barrel->kind == EntityKind::kRealObstacle);
        FOGRE_CHECK(barrel->shape == EntityShape::kCylinder);
        FOGRE_CHECK_NEAR(barrel->placement.position_m.x, 4.3, 1e-12);
        FOGRE_CHECK_NEAR(barrel->placement.position_m.y, 0.35, 1e-12);
        FOGRE_CHECK_NEAR(barrel->placement.position_m.z, 0.02, 1e-12);
        FOGRE_CHECK_NEAR(barrel->placement.yaw_rad, 0.5, 1e-12);
        FOGRE_CHECK_NEAR(barrel->extent_x_m, 0.5, 1e-12);
        FOGRE_CHECK_NEAR(barrel->extent_y_m, 0.5, 1e-12);
        FOGRE_CHECK_NEAR(barrel->extent_z_m, 0.55, 1e-12);
        FOGRE_CHECK(barrel->collidable);
        FOGRE_CHECK(barrel->physical_collision());
        FOGRE_CHECK(barrel->virtual_task_collision());
        FOGRE_CHECK(barrel->visible);
        FOGRE_CHECK(barrel->observation_visible);
        FOGRE_CHECK(barrel->sensor_visible);
        FOGRE_CHECK(barrel->distance_sensor_visible());
        FOGRE_CHECK_NEAR(barrel->range_reflectivity, 1.0, 1e-12);
        FOGRE_CHECK(barrel->label == "real_barrel");
    }

    // Defaults for omitted optional fields.
    const auto* pedestrian = scene.find_entity("pedestrian_1");
    FOGRE_CHECK(pedestrian != nullptr);
    if (pedestrian != nullptr) {
        FOGRE_CHECK(pedestrian->layer == WorldLayer::kVirtual);
        FOGRE_CHECK(pedestrian->kind == EntityKind::kVirtualEntity);
        FOGRE_CHECK_NEAR(pedestrian->placement.yaw_rad, 0.0, 1e-12);
        FOGRE_CHECK(!pedestrian->collidable);
        FOGRE_CHECK(!pedestrian->physical_collision());
        FOGRE_CHECK(pedestrian->virtual_collidable);
        FOGRE_CHECK(pedestrian->virtual_task_collision());
        FOGRE_CHECK(pedestrian->visible);
        FOGRE_CHECK(pedestrian->observation_visible);
        FOGRE_CHECK(pedestrian->vehicle_camera_visible());
        FOGRE_CHECK(!pedestrian->sensor_visible);
        FOGRE_CHECK(!pedestrian->distance_sensor_visible());
        FOGRE_CHECK(pedestrian->label.empty());
    }

    // Optional experimental range reflectivity in [0, 1]; omitted defaults to 1.
    {
        const SceneDefinition reflected = load_scene_from_json(R"json({
          "schema_version": 1, "id": "reflect", "status": "experimental",
          "arena": {"width_m": 2.0, "height_m": 2.0},
          "entities": [
            {"id": "matte", "layer": "physical", "kind": "real_obstacle",
             "shape": "cylinder", "position_m": [1.0, 1.0, 0.0],
             "extent_m": [0.4, 0.4, 0.5], "range_reflectivity": 0.25},
            {"id": "default", "layer": "physical", "kind": "real_obstacle",
             "shape": "box", "position_m": [0.5, 0.5, 0.0], "extent_m": [0.2, 0.2, 0.3]}
          ]
        })json");
        const auto* matte = reflected.find_entity("matte");
        FOGRE_CHECK(matte != nullptr);
        if (matte != nullptr) {
            FOGRE_CHECK_NEAR(matte->range_reflectivity, 0.25, 1e-12);
        }
        const auto* default_entity = reflected.find_entity("default");
        FOGRE_CHECK(default_entity != nullptr);
        if (default_entity != nullptr) {
            FOGRE_CHECK_NEAR(default_entity->range_reflectivity, 1.0, 1e-12);
        }
    }
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "real_obstacle",
          "shape": "cylinder", "position_m": [0.5,0.5,0], "extent_m": [0.2,0.2,0.2],
          "range_reflectivity": 1.5}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "real_obstacle",
          "shape": "cylinder", "position_m": [0.5,0.5,0], "extent_m": [0.2,0.2,0.2],
          "range_reflectivity": -0.1}]})"));

    // Dual-world separation.
    const auto physical = scene.entities_in_layer(WorldLayer::kPhysical);
    FOGRE_CHECK(physical.size() == 1);
    const auto virtual_layer = scene.entities_in_layer(WorldLayer::kVirtual);
    FOGRE_CHECK(virtual_layer.size() == 2);
    const auto competition_layer = scene.entities_in_layer(WorldLayer::kCompetition);
    FOGRE_CHECK(competition_layer.empty());
    FOGRE_CHECK(scene.find_entity("missing") == nullptr);

    // Duplicate / invalid documents are rejected with SceneLoadError.
    FOGRE_CHECK(throws_scene_error("{ not json"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 2, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1}, "entities": []})"));
    // Must not narrow a wrapped integer down to schema version 1.
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 4294967297, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1}, "entities": []})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": -4294967295, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1}, "entities": []})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 0, "height_m": 1}, "entities": []})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1}, "entities": [], "extra": 1})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "real_obstacle",
          "shape": "cylinder", "position_m": [0,0,0], "extent_m": [1,1,1], "unknown": true}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "road",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1]},
          {"id": "a", "layer": "virtual", "kind": "virtual_entity",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "unknown", "kind": "road",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "road",
          "shape": "box", "position_m": [0,0], "extent_m": [1,1,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "physical", "kind": "road",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,0,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "a", "layer": "virtual", "kind": "real_obstacle",
          "shape": "cylinder", "position_m": [0,0,0], "extent_m": [1,1,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"layer": "physical", "kind": "road",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1]}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "p", "layer": "virtual", "kind": "virtual_entity",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1],
          "collidable": true}]})"));
    FOGRE_CHECK(throws_scene_error(R"({"schema_version": 1, "id": "x", "status": "s",
        "arena": {"width_m": 1, "height_m": 1},
        "entities": [{"id": "q", "layer": "physical", "kind": "qr_marker",
          "shape": "box", "position_m": [0,0,0], "extent_m": [1,1,1], "label": "x"}]})"));

    // The shipped demonstration scene loads and contains both worlds.
    const std::string demo_path =
        std::string(FOGRE_SOURCE_DIR) + "/config/scenes/demo_fog_rescue.json";
    SceneDefinition demo = load_scene_from_file(demo_path);
    FOGRE_CHECK(demo.id == "demo_fog_rescue");
    FOGRE_CHECK(demo.arena_width_m == 3.2);
    FOGRE_CHECK(demo.arena_height_m == 2.4);
    FOGRE_CHECK(!demo.entities_in_layer(WorldLayer::kPhysical).empty());
    FOGRE_CHECK(!demo.entities_in_layer(WorldLayer::kVirtual).empty());
    const auto* qr = demo.find_entity("qr_sign_1");
    FOGRE_CHECK(qr != nullptr);
    if (qr != nullptr) {
        FOGRE_CHECK(qr->kind == EntityKind::kQrMarker);
        FOGRE_CHECK(qr->layer == WorldLayer::kVirtual);
        FOGRE_CHECK(qr->label == "ES1-142-B-P4");
        FOGRE_CHECK(qr->virtual_task_collision());
        FOGRE_CHECK(!qr->physical_collision());
        FOGRE_CHECK(!qr->distance_sensor_visible());
    }
    const auto* road = demo.find_entity("road_main");
    FOGRE_CHECK(road != nullptr);
    if (road != nullptr) {
        FOGRE_CHECK(road->layer == WorldLayer::kVirtual);
        FOGRE_CHECK(!road->physical_collision());
        FOGRE_CHECK(!road->virtual_collidable);
        FOGRE_CHECK(!road->distance_sensor_visible());
        FOGRE_CHECK(road->vehicle_camera_visible());
    }
    const auto* obstacle = demo.find_entity("obstacle_barrel_1");
    FOGRE_CHECK(obstacle != nullptr);
    if (obstacle != nullptr) {
        FOGRE_CHECK(obstacle->layer == WorldLayer::kPhysical);
        FOGRE_CHECK(obstacle->kind == EntityKind::kRealObstacle);
        FOGRE_CHECK(obstacle->physical_collision());
        FOGRE_CHECK(obstacle->virtual_task_collision());
        FOGRE_CHECK(obstacle->distance_sensor_visible());
    }

    // Scene binding in world snapshots survives steps and reset.
    {
        auto shared_scene = std::make_shared<SceneDefinition>(demo);
        SessionConfig config;
        config.master_seed = 7;
        config.scene = shared_scene;
        SimulationSession session(config);
        FOGRE_CHECK(session.current_snapshot()->scene == shared_scene);
        FOGRE_CHECK(session.step_physics());
        FOGRE_CHECK(session.current_snapshot()->scene == shared_scene);
        session.reset();
        FOGRE_CHECK(session.current_snapshot()->scene == shared_scene);
    }

    bool missing_file = false;
    try {
        (void)load_scene_from_file("nonexistent_scene_file.json");
    } catch (SceneLoadError const&) {
        missing_file = true;
    }
    FOGRE_CHECK(missing_file);

    return fogrescue::test::summary("test_scene");
}
