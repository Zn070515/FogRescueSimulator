#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::workbench_ui {

struct AlgorithmWorkspaceConfig
{
    std::filesystem::path plugin_path;
    bool supplied_any_option = false;
};

struct AlgorithmWorkspaceState
{
    bool configured = false;
    /// "not_configured" | "ready" | "error"
    std::string status = "not_configured";
    std::string error_message;
    std::string reload_error;
    std::string run_error;
    std::string plugin_file;
    std::uint64_t reload_count = 0;
    std::uint64_t attempt_count = 0;
    std::uint64_t success_count = 0;
    /// Background execution telemetry (latest-wins async worker).
    bool async_busy = false;
    std::uint64_t replaced_count = 0;

    bool has_result = false;
    std::uint64_t result_frame_id = 0;
    std::uint64_t result_generation = 0;
    double wall_ms = 0.0;
    bool has_command = false;
    double command_speed_mps = 0.0;
    std::string steering_kind;
    double command_steering_value = 0.0;
    std::vector<std::string> texts;
    std::vector<fogrescue::core::DebugDetection> detections;
};

/// Algorithm inspection workspace: loads an external C ABI v1/v2 algorithm shared
/// library via DynamicAlgorithm (v2 preferred, v1 fallback), supports failure-safe
/// hot reload while paused, runs it on an observation frame and records real command
/// intent/debug output/wall timing. Never fabricates outputs or mutates world state.
class AlgorithmWorkspace
{
   public:
    explicit AlgorithmWorkspace(AlgorithmWorkspaceConfig config);
    ~AlgorithmWorkspace();

    AlgorithmWorkspace(AlgorithmWorkspace const&) = delete;
    auto operator=(AlgorithmWorkspace const&) -> AlgorithmWorkspace& = delete;

    auto config() const noexcept -> AlgorithmWorkspaceConfig const&;
    auto state() const noexcept -> AlgorithmWorkspaceState const&;

    /// Loads the plugin initially or hot-reloads the configured plugin path.
    /// On reload failure the previous plugin remains active and reload_error is recorded.
    auto reload() -> bool;

    /// Runs synchronously on one frame (tests/auto mode helper). Cancels any
    /// pending async job and waits for an in-flight job first.
    auto run_on_frame(fogrescue::core::Frame const& frame) -> bool;

    /// Queues the plugin on the background latest-wins worker. Returns
    /// immediately; results are merged by poll_async() on the UI thread.
    auto submit_frame(fogrescue::core::Frame const& frame) -> bool;

    /// Merges completed background results into state. Returns true when at
    /// least one completed result was applied.
    auto poll_async() -> bool;

    /// Blocks until the background worker has no pending or in-flight job.
    void wait_async_idle();
    auto is_result_stale(bool has_latest, std::uint64_t latest_frame_id,
                         std::uint64_t latest_generation) const noexcept -> bool;

    auto state_json(bool has_latest, std::uint64_t latest_frame_id,
                    std::uint64_t latest_generation) const -> std::string;

   private:
    struct RunResult;
    struct AsyncState;

    void clear_results();
    void sync_async_busy();
    auto compute_run(fogrescue::core::Frame const& frame) const -> RunResult;
    void apply_run_result(RunResult&& result);

    AlgorithmWorkspaceConfig config_;
    AlgorithmWorkspaceState state_;
    std::unique_ptr<fogrescue::core::DynamicAlgorithm> algorithm_;
    std::unique_ptr<AsyncState> async_;
};

}  // namespace fogrescue::workbench_ui
