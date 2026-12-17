#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::workbench_ui {

struct ReplayWorkspaceConfig
{
    std::filesystem::path log_path;
    /// True when a replay path was requested (missing file becomes ERROR);
    /// false leaves the workspace in NOT CONFIGURED state.
    bool supplied_any_option = false;
    /// Playback speed multiplier in [0.25, 8.0] (offline wall-clock replay).
    double playback_rate = 1.0;
    /// Optional event kind filter ("" = all kinds) and case-insensitive
    /// substring search over event kind/payload for replay inspection.
    std::string event_kind_filter;
    std::string event_search;
};

struct ReplayFramePreview
{
    int width = 0;
    int height = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t generation = 0;
    std::uint64_t capture_time_ns = 0;
    std::vector<std::uint8_t> rgb;  // RGB8
    bool from_frame_store = false;
    std::string note;
};

struct ReplayWorkspaceState
{
    bool configured = false;
    bool loaded = false;
    /// "not_configured" | "loaded" | "error"
    std::string status = "not_configured";
    std::string log_file;
    std::string error;

    std::uint64_t total_events = 0;
    std::uint64_t dropped_events = 0;
    std::uint64_t load_serial = 0;
    std::vector<std::uint64_t> generations;
    std::size_t generation_index = 0;
    std::uint64_t selected_generation = 0;

    fogrescue::core::TimeNs start_time_ns = 0;
    fogrescue::core::TimeNs end_time_ns = 0;
    fogrescue::core::TimeNs cursor_time_ns = 0;
    bool playing = false;
    double playback_rate = 1.0;
    std::string event_kind_filter;
    std::string event_search;
    /// Events matching the active kind filter/search in the selected generation.
    std::size_t matching_event_count = 0;
    /// Distinct event kinds present in the selected generation (encounter order).
    std::vector<std::string> event_kinds;
    /// Observation events with recorded/referenced frame pixels in the selected
    /// generation, and the 1-based ordinal of the latest one at/before cursor
    /// (0 when the cursor is before the first recorded frame).
    std::size_t recorded_frame_events = 0;
    std::size_t frame_step_index = 0;

    std::size_t event_count_in_generation = 0;
    std::size_t cursor_event_count = 0;
    std::size_t selected_event_index = 0;
    bool has_selected_event = false;
    std::string selected_event_kind;
    fogrescue::core::TimeNs selected_event_time_ns = 0;
    std::uint64_t selected_event_generation = 0;
    std::uint64_t selected_event_sequence = 0;
    std::string selected_event_payload_json;

    std::vector<std::string> metadata_lines;
    ReplayFramePreview frame;
    std::uint64_t frames_with_pixels = 0;

    /// Binary FGFS sidecar status (separate from log load success/error).
    std::string frame_store_file;
    bool frame_store_loaded = false;
    std::uint64_t frame_store_records = 0;
    std::string frame_store_error;
};

/// Offline experiment replay/inspection workspace. Loads a recorded experiment
/// JSON via the strict core loader, selects a session generation, scrubs by
/// simulation time/event or plays back, and resolves the latest recorded frame
/// pixels (when recording was enabled) without touching any live world state.
class ReplayWorkspace
{
   public:
    explicit ReplayWorkspace(ReplayWorkspaceConfig config);

    auto config() const noexcept -> ReplayWorkspaceConfig const&;
    auto state() const noexcept -> ReplayWorkspaceState const&;

    /// Loads/refreshes the configured experiment JSON file.
    auto reload() -> bool;

    void select_generation(std::size_t index);
    void cycle_generation();
    void set_cursor_time(fogrescue::core::TimeNs time_ns);
    void seek_relative(fogrescue::core::DurationNs delta_ns);
    void seek_start();
    void seek_end();
    /// Moves the cursor to the previous/next distinct event timestamp.
    void step_event(int direction);
    /// Moves the cursor to the previous/next observation event with recorded
    /// frame pixels (frame-by-frame stepping through recorded evidence).
    void step_frame(int direction);
    /// Moves the cursor to the previous/next distinct timestamp matching the
    /// active event kind filter/search.
    void step_matching_event(int direction);
    /// Sets the offline playback speed multiplier; throws std::invalid_argument
    /// when rate is non-finite or outside [0.25, 8.0].
    void set_playback_rate(double rate);
    /// Sets the event kind filter ("" = all) and case-insensitive payload/kind
    /// substring search ("" = no search). Does not move the cursor.
    void set_event_filter(std::string kind_filter, std::string search_text);
    /// Cycles the kind filter through: all -> each kind present -> all.
    void cycle_event_kind_filter();
    void toggle_playing();
    void pause();
    /// Advances the playback cursor by wall-clock time * playback_rate when playing.
    void advance_playback(fogrescue::core::DurationNs wall_delta_ns);

    auto generation_events() const noexcept -> std::vector<fogrescue::core::ExperimentEvent> const&;
    auto state_json() const -> std::string;

   private:
    void rebuild_generation(bool preserve_time);
    void rebuild_event_filter();
    void update_cursor_state();
    void update_frame_preview();
    void load_frame_store_sidecar();
    auto event_matches_filter(fogrescue::core::ExperimentEvent const& event) const -> bool;

    ReplayWorkspaceConfig config_;
    ReplayWorkspaceState state_;
    fogrescue::core::ExperimentLog log_;
    std::vector<fogrescue::core::ExperimentEvent> generation_events_;
    std::unique_ptr<fogrescue::core::FrameStoreReader> frame_store_reader_;
    std::uint64_t cached_frame_id_ = 0;
    std::uint64_t cached_generation_ = 0;
    std::int64_t cached_record_index_ = -1;
    bool cached_from_store_ = false;
    bool has_cached_frame_ = false;
    std::vector<fogrescue::core::TimeNs> event_times_;
    std::vector<fogrescue::core::TimeNs> matching_event_times_;
    std::vector<fogrescue::core::TimeNs> recorded_frame_times_;
};

}  // namespace fogrescue::workbench_ui
