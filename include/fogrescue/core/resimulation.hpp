#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/workbench.hpp"

namespace fogrescue::core {

class ResimulationError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

struct ResimulationOptions
{
    std::filesystem::path experiment_path;
    /// 0 selects the latest (highest) session generation in the log.
    std::uint64_t generation = 0;
};

/// One recorded frame input to inject into the fresh deterministic runtime.
/// Pixels come from the FGFS sidecar (`from_frame_store`) or legacy inline
/// Base64 observations; no synthetic pixel substitution is performed.
struct ResimulationFrameInput
{
    TimeNs submit_time_ns = 0;
    std::uint64_t frame_id = 0;
    TimeNs capture_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    int width = 0;
    int height = 0;
    PixelFormat pixel_format = PixelFormat::kRgb8;
    std::uint32_t channels = 0;
    std::uint32_t stride = 0;
    ObservationSource source = ObservationSource::kScreenCapture;
    bool from_frame_store = false;
    std::uint64_t store_record_index = 0;
    std::vector<std::uint8_t> inline_pixels;
};

/// Reconstructed, validated plan for re-executing a recorded deterministic
/// synchronous experiment with a fresh algorithm. The plan owns no scene
/// ground-truth shortcut for the algorithm; frames are injected exactly as
/// recorded observation inputs.
struct ResimulationPlan
{
    std::filesystem::path log_path;
    std::uint64_t original_generation = 0;
    TimeNs start_time_ns = 0;
    TimeNs end_time_ns = 0;

    /// Runtime/log/metadata configuration reconstructed from the Manifest.
    /// `runtime.vehicle` is intentionally null here; run_resimulation binds a
    /// TestVehicleStub when `vehicle_initial_pose` is present.
    WorkbenchConfig workbench_config{};
    std::optional<Pose2D> vehicle_initial_pose{};
    std::string vehicle_model_id;
    double vehicle_test_speed_scale = 1.0;
    std::optional<ExperimentalKinematicVehicleConfig> kinematic_vehicle_config{};

    std::filesystem::path frame_store_path;
    std::shared_ptr<FrameStoreReader> frame_store;
    std::string frame_store_error;

    std::vector<ResimulationFrameInput> frames;
    /// Selected generation events in chronological (sim_time, sequence) order.
    std::vector<ExperimentEvent> original_events;
    /// Trailing pending frame submissions (accepted but never observed before
    /// the recording ended) have no recorded pixels and are not replayed; their
    /// frame_submit events are excluded from baseline comparison.
    std::vector<std::uint64_t> skipped_pending_frame_ids;
    std::vector<std::string> warnings;
};

struct ResimulationDiffEntry
{
    std::size_t index = 0;
    bool has_original = false;
    bool has_generated = false;
    std::string original_json;
    std::string generated_json;
    std::string reason;
};

struct ResimulationResult
{
    bool ok = false;
    std::string error;
    bool matches_original = false;
    std::uint64_t original_generation = 0;
    std::uint64_t generated_generation = 0;
    std::size_t frames_submitted = 0;
    std::size_t frames_skipped_pending = 0;
    std::uint64_t original_event_count = 0;
    std::uint64_t generated_event_count = 0;
    std::uint64_t matched_events = 0;
    std::uint64_t mismatched_events = 0;
    std::vector<ResimulationDiffEntry> first_mismatches;
    std::vector<std::string> warnings;
    std::string generated_experiment_json;
    std::string comparison_json;
    WorkbenchTelemetry telemetry{};
};

/// Loads and validates an experiment log + Manifest + frame sidecar into a
/// re-execution plan. Throws ResimulationError with a contextual message for
/// malformed/incomplete logs, unsupported asynchronous/target modes, mid-run
/// algorithm switching/parameter changes, missing frame pixels, or other
/// unreconstructable inputs.
auto load_resimulation_plan(ResimulationOptions const& options) -> ResimulationPlan;

/// Optional observer invoked at the initial simulation state and after every
/// physics step during re-simulation with (simulation_time_ns, immutable snapshot).
/// Snapshots are shared immutable WorldState objects; callers must not mutate
/// world state through them.
using ResimulationStepObserver = std::function<void(TimeNs, WorldSnapshot const&)>;

/// Re-executes the plan with the supplied algorithm (the caller decides which
/// algorithm/config is used, enabling "same algorithm" reproduction or
/// "replace algorithm on the same experiment" counterfactual branches) and
/// compares normalized deterministic events against the original generation.
/// Only deterministic synchronous runtime behavior is compared; wall-clock
/// timing fields and realtime deadline misses are excluded.
auto run_resimulation(ResimulationPlan const& plan, IAlgorithm& algorithm,
                      std::string const& algorithm_id = {},
                      ResimulationStepObserver const& observer = {}) -> ResimulationResult;

}  // namespace fogrescue::core
