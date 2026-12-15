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
    void toggle_playing();
    void pause();
    /// Advances the playback cursor by wall-clock simulation time when playing.
    void advance_playback(fogrescue::core::DurationNs wall_delta_ns);

    auto generation_events() const noexcept -> std::vector<fogrescue::core::ExperimentEvent> const&;
    auto state_json() const -> std::string;

   private:
    void rebuild_generation(bool preserve_time);
    void update_cursor_state();
    void update_frame_preview();
    void load_frame_store_sidecar();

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
};

}  // namespace fogrescue::workbench_ui
