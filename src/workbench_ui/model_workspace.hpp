#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/algorithms/onnx_model_algorithm.hpp"
#include "fogrescue/algorithms/tflite_model_algorithm.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::workbench_ui {

enum class ModelBackend : std::uint8_t {
    kNone = 0,
    kOnnx = 1,
    kTflite = 2,
};

struct ModelWorkspaceConfig
{
    ModelBackend backend = ModelBackend::kNone;
    /// Requested backend text when supplied by CLI; used to report unsupported
    /// backend names as ERROR state instead of failing argument parsing.
    std::string backend_text;
    std::filesystem::path profile_path;
    std::filesystem::path model_path;
    std::filesystem::path runtime_library_path;
    /// True when any model-related CLI option was supplied; distinguishes
    /// NOT CONFIGURED from incomplete/error configuration.
    bool supplied_any_option = false;
};

struct ModelPreviewImage
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;
};

struct ModelWorkspaceState
{
    bool configured = false;
    /// "not_configured" | "ready" | "error"
    std::string status = "not_configured";
    std::string error_message;
    std::string run_error;
    std::string backend_name = "none";
    std::string profile_file;
    std::string model_file;
    std::string runtime_file;
    std::string runtime_version;

    fogrescue::core::ModelProfile profile{};
    bool has_profile = false;
    std::vector<std::string> tensor_info_lines;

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
    std::vector<std::string> texts;
    std::vector<fogrescue::core::DebugDetection> detections;
    bool has_probabilities = false;
    /// Label/probability pairs in profile label order or sorted descending
    /// (always real values from the last successful classification run).
    std::vector<std::pair<std::string, double>> probabilities;

    ModelPreviewImage preview;
    std::string preview_note;
};

/// Model inspection workspace: loads an existing model/profile with the real
/// ONNX Runtime or LiteRT backend, runs inference synchronously on requested
/// observation frames and records real results/timing. Never fabricates
/// outputs and never modifies simulation state.
class ModelWorkspace
{
   public:
    explicit ModelWorkspace(ModelWorkspaceConfig config);
    ~ModelWorkspace();

    ModelWorkspace(ModelWorkspace const&) = delete;
    auto operator=(ModelWorkspace const&) -> ModelWorkspace& = delete;

    auto config() const noexcept -> ModelWorkspaceConfig const&;
    auto state() const noexcept -> ModelWorkspaceState const&;

    /// Loads/reloads profile and backend from config. All failures are captured
    /// as ERROR state with an error message; previous success results are cleared.
    void reload();

    /// Runs real inference synchronously on one frame (tests/auto mode helper).
    /// Cancels any pending async job and waits for an in-flight job first.
    /// Returns true on successful inference.
    auto run_on_frame(fogrescue::core::Frame const& frame) -> bool;

    /// Queues real inference on the background latest-wins worker. Returns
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

    void clear_backend();
    void clear_results();
    void sync_async_busy();
    auto compute_run(fogrescue::core::Frame const& frame) const -> RunResult;
    void apply_run_result(RunResult&& result);
    auto build_preview(fogrescue::core::Frame const& frame,
                       fogrescue::core::ModelProfile const& profile, ModelPreviewImage& out) const
        -> std::string;

    ModelWorkspaceConfig config_;
    ModelWorkspaceState state_;
    std::unique_ptr<fogrescue::algorithms::OnnxModelAlgorithm> onnx_;
    std::unique_ptr<fogrescue::algorithms::TfliteModelAlgorithm> tflite_;
    std::unique_ptr<AsyncState> async_;
};

auto model_backend_name(ModelBackend backend) noexcept -> char const*;

}  // namespace fogrescue::workbench_ui
