// Versioned experimental configuration pack validation: every shipped scene and
// model profile parses strictly, and each experimental mission compiles against
// its matching scene. All scenes remain explicitly experimental_not_official.
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/scene.hpp"

using fogrescue::core::EntityKind;
using fogrescue::core::load_mission_from_file;
using fogrescue::core::load_model_profile_from_file;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::MissionEngine;
using fogrescue::core::SceneDefinition;

namespace {

const std::filesystem::path kSourceDir = FOGRE_SOURCE_DIR;

auto has_kind(SceneDefinition const& scene, EntityKind kind) -> bool
{
    for (auto const& entity : scene.entities) {
        if (entity.kind == kind) {
            return true;
        }
    }
    return false;
}

auto count_kind(SceneDefinition const& scene, EntityKind kind) -> std::size_t
{
    std::size_t count = 0;
    for (auto const& entity : scene.entities) {
        if (entity.kind == kind) {
            ++count;
        }
    }
    return count;
}

}  // namespace

int main()
{
    const auto scenes_dir = kSourceDir / "config" / "scenes";
    const auto missions_dir = kSourceDir / "config" / "missions";
    const auto models_dir = kSourceDir / "config" / "models";

    // Every shipped scene JSON must load strictly through the schema v1 parser.
    std::vector<std::filesystem::path> scene_files;
    for (auto const& entry : std::filesystem::directory_iterator(scenes_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            scene_files.push_back(entry.path());
        }
    }
    FOGRE_CHECK(scene_files.size() >= 3U);
    for (auto const& path : scene_files) {
        const SceneDefinition scene = load_scene_from_file(path.string());
        FOGRE_CHECK(!scene.id.empty());
        FOGRE_CHECK(scene.status == "experimental_not_official");
        FOGRE_CHECK(!scene.entities.empty());
        FOGRE_CHECK(has_kind(scene, EntityKind::kRoad));
        FOGRE_CHECK(has_kind(scene, EntityKind::kFogZone));
        FOGRE_CHECK(has_kind(scene, EntityKind::kQrMarker));
    }

    struct SceneMissionPair
    {
        std::string scene_file;
        std::string mission_file;
        std::string scene_id;
    };
    const std::vector<SceneMissionPair> pairs = {
        {"demo_fog_rescue.json", "demo_fog_rescue_experimental.json", "demo_fog_rescue"},
        {"exp_intersection_signs.json", "exp_intersection_signs_experimental.json",
         "exp_intersection_signs"},
        {"exp_fog_corridor.json", "exp_fog_corridor_experimental.json", "exp_fog_corridor"},
    };
    for (auto const& pair : pairs) {
        const SceneDefinition scene = load_scene_from_file((scenes_dir / pair.scene_file).string());
        FOGRE_CHECK(scene.id == pair.scene_id);
        FOGRE_CHECK(has_kind(scene, EntityKind::kRealObstacle));
        FOGRE_CHECK(has_kind(scene, EntityKind::kVirtualEntity));
        if (pair.scene_id != "demo_fog_rescue") {
            FOGRE_CHECK(has_kind(scene, EntityKind::kSign));
            FOGRE_CHECK(count_kind(scene, EntityKind::kSign) >= 2U);
            FOGRE_CHECK(count_kind(scene, EntityKind::kRoad) >= 2U);
            FOGRE_CHECK(count_kind(scene, EntityKind::kFogZone) >= 1U);
            FOGRE_CHECK(count_kind(scene, EntityKind::kVirtualEntity) >= 2U);
        }
        if (pair.scene_id == "exp_intersection_signs") {
            FOGRE_CHECK(count_kind(scene, EntityKind::kRoad) >= 4U);
            FOGRE_CHECK(count_kind(scene, EntityKind::kSign) >= 3U);
        }
        if (pair.scene_id == "exp_fog_corridor") {
            FOGRE_CHECK(count_kind(scene, EntityKind::kFogZone) >= 2U);
        }

        const auto mission =
            load_mission_from_file((missions_dir / pair.mission_file).string(), &scene);
        FOGRE_CHECK(!mission.id.empty());
        FOGRE_CHECK(mission.status == "experimental_not_official");
        FOGRE_CHECK(mission.rules.size() >= 5U);
        // Constructing the engine validates compiled zones/collision targets.
        MissionEngine engine(scene, mission);
        (void)engine;
    }

    // Every shipped ModelProfile JSON must parse through the strict profile loader.
    std::size_t profile_count = 0;
    for (auto const& entry : std::filesystem::directory_iterator(models_dir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        const auto profile = load_model_profile_from_file(entry.path().string());
        FOGRE_CHECK(!profile.id.empty());
        ++profile_count;
    }
    FOGRE_CHECK(profile_count >= 3U);

    return fogrescue::test::summary("test_config_pack");
}
