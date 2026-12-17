#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/scene.hpp"

namespace fogrescue::core {

/// Non-blocking spatial/layout diagnostic for Scene Workspace validation.
struct SceneLayoutWarning
{
    /// "out_of_arena" | "physical_overlap"
    std::string code;
    std::string entity_id;
    std::string other_entity_id;
    std::string message;
};

/// Phase-1 scene parameter editing (docs/06_WORKBENCH.md): the data file stays
/// authoritative. Edits are applied to an in-memory SceneDefinition, validated
/// by a strict JSON round-trip through load_scene_from_json (same layer/kind/
/// interaction/range consistency rules as loading), and only committed when
/// valid. Saving writes a new validated JSON document via atomic replacement;
/// edits take effect on the next scene load/run, never by silently mutating a
/// live session.
class SceneEditor
{
   public:
    /// Loads a scene from strict JSON/file. Throws SceneLoadError on failure.
    static auto from_json(std::string_view json_text) -> SceneEditor;
    static auto from_file(std::filesystem::path const& path) -> SceneEditor;

    auto scene() const noexcept -> SceneDefinition const&;
    auto source_json() const noexcept -> std::string const&;
    auto to_json(int indent = 2) const -> std::string;
    auto dirty() const noexcept -> bool;
    auto edit_count() const noexcept -> std::size_t;

    auto set_entity_position(std::string_view entity_id, Vec3 position_m, std::string& error)
        -> bool;
    auto set_entity_yaw(std::string_view entity_id, double yaw_rad, std::string& error) -> bool;
    auto set_entity_extent(std::string_view entity_id, Vec3 extent_m, std::string& error) -> bool;
    auto set_entity_label(std::string_view entity_id, std::string label, std::string& error)
        -> bool;
    auto set_entity_visible(std::string_view entity_id, bool visible, std::string& error) -> bool;
    auto set_entity_observation_visible(std::string_view entity_id, bool visible,
                                        std::string& error) -> bool;
    auto set_entity_sensor_visible(std::string_view entity_id, bool visible, std::string& error)
        -> bool;
    auto set_entity_collidable(std::string_view entity_id, bool collidable, std::string& error)
        -> bool;
    auto set_entity_virtual_collidable(std::string_view entity_id, bool virtual_collidable,
                                       std::string& error) -> bool;
    /// Experimental distance-sensor return reflectivity in [0, 1].
    auto set_entity_range_reflectivity(std::string_view entity_id, double reflectivity,
                                       std::string& error) -> bool;
    auto set_arena(double width_m, double height_m, std::string& error) -> bool;

    /// Entity lifecycle edits (Scene Workspace phase 2). All operations are
    /// validated by the same strict JSON round-trip and only commit on success.
    /// Adding rejects empty/duplicate ids; removing rejects unknown ids;
    /// duplicating copies the source entity to a new unique id with an optional
    /// finite world-coordinate offset (metres).
    auto add_entity(EntityDefinition entity, std::string& error) -> bool;
    auto remove_entity(std::string_view entity_id, std::string& error) -> bool;
    auto duplicate_entity(std::string_view entity_id, std::string new_id, Vec3 offset_m,
                          std::string& error) -> bool;

    /// Bounded undo/redo history over committed edits. Successful mutations
    /// push the previous document+edit count; a new edit clears redo. save()/
    /// validate() do not alter history; reset() clears both stacks.
    auto undo() -> bool;
    auto redo() -> bool;
    auto can_undo() const noexcept -> bool;
    auto can_redo() const noexcept -> bool;
    auto undo_depth() const noexcept -> std::size_t;
    auto redo_depth() const noexcept -> std::size_t;

    /// Non-blocking layout diagnostics for the current document (warnings, not
    /// load errors): out-of-arena footprints and overlapping physical obstacles.
    auto layout_warnings() const -> std::vector<SceneLayoutWarning>;

    /// Re-validates the current document by strict round-trip loading.
    auto validate(std::string* error = nullptr) const -> bool;

    /// Restores the originally loaded scene and clears dirty/edit count.
    void reset();

    /// Validates and atomically saves the edited scene JSON to `path`.
    auto save_to_file(std::filesystem::path const& path, std::string& error) const -> bool;

   private:
    SceneEditor(std::string source_json, SceneDefinition scene);

    struct HistoryEntry
    {
        SceneDefinition scene;
        std::size_t edit_count = 0;
    };

    auto commit(SceneDefinition candidate, std::string& error) -> bool;

    static constexpr std::size_t kMaxUndoEntries = 128U;

    std::string source_json_;
    SceneDefinition scene_;
    SceneDefinition original_;
    std::size_t edit_count_ = 0;
    std::vector<HistoryEntry> undo_stack_;
    std::vector<HistoryEntry> redo_stack_;
};

/// Serializes a SceneDefinition to the strict schema v1 JSON document accepted
/// by load_scene_from_json.
auto scene_to_json(SceneDefinition const& scene, int indent = 2) -> std::string;

}  // namespace fogrescue::core
