#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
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

enum class ResimulationMode : std::uint8_t {
    /// Counterfactual replay with all recorded observation inputs fixed:
    /// recorded frames + recorded sensor/localization snapshots (FRS-39).
    kFixedInput = 1,
    /// Closed-loop branch: observations (visual via supplied generator plus
    /// runtime-synthesized sensors/localization) are regenerated from the new
    /// vehicle trajectory; recorded pixels are not replayed.
    kClosedLoop = 2,
};

struct ResimulationOptions
{
    std::filesystem::path experiment_path;
    /// 0 selects the latest (highest) session generation in the log.
    std::uint64_t generation = 0;
    ResimulationMode mode = ResimulationMode::kFixedInput;
};

/// Recorded sensor/localization inputs delivered with an observation (FRS-39).
struct ResimulationObservationInputs
{
    TimeNs time_ns = 0;
    std::optional<SensorSuiteOutput> sensor_output;
    std::optional<LocalizationSample> localization;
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
    /// Fixed-input sensor/localization snapshots keyed by frame_id, plus the
    /// chronological timeline used for non-frame periodic/sensor tasks.
    std::map<std::uint64_t, ResimulationObservationInputs> observation_inputs;
    std::vector<ResimulationObservationInputs> observation_input_timeline;
    /// Independent Observation Tape device-delivery events (FRS-54).
    std::vector<MeasurementDeliveryEvent> observation_tape;
    /// Capture times for closed-loop regeneration (derived from recorded
    /// observation/frame-submit timestamps).
    std::vector<TimeNs> closed_loop_capture_times_ns;
    ResimulationMode mode = ResimulationMode::kFixedInput;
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
    ResimulationMode mode = ResimulationMode::kFixedInput;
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

/// Closed-loop observation generator: called on the capture schedule with the
/// new authoritative snapshot to synthesize a new visual observation. Core
/// resimulation has no renderer; callers (e.g. renderer-enabled tools/tests)
/// supply the generator explicitly.
using ClosedLoopFrameProvider = std::function<std::optional<Frame>(
    TimeNs now_ns, WorldSnapshot const& snapshot, std::uint64_t frame_id, std::uint64_t generation,
    ObservationSource source)>;

/// Push-style closed-loop observation source (FRS-56): called once per physics
/// step with the new authoritative snapshot (and initially at start) and
/// returns zero or more generated frames (e.g. RenderObservationSource::advance).
/// The source owns its own causal snapshot/display history.
using ClosedLoopStepProvider = std::function<std::vector<Frame>(
    TimeNs now_ns, WorldSnapshot const& snapshot, std::uint64_t generation)>;

/// Explicit algorithm/model asset descriptor for a replacement or re-executed
/// algorithm (FRS-40 residual). Assets describe the algorithm actually used,
/// not the original experiment's algorithm identity.
struct ResimulationAlgorithmIdentity
{
    std::string algorithm_id;
    std::string algorithm_version;
    std::string model_id = "none";
    std::string algorithm_config_json = "{}";
    std::vector<WorkbenchAssetFingerprint> assets;
    /// True for explicit identity descriptors: erase the original experiment's
    /// algorithm/model assets and append `assets`. The convenience overload
    /// without an asset descriptor sets this to false so the original manifest
    /// model_id and asset fingerprints are preserved (it cannot re-fingerprint
    /// replacement files).
    bool replace_assets = true;
};

/// Re-executes the plan with the supplied algorithm (the caller decides which
/// algorithm/config is used, enabling "same algorithm" reproduction or
/// "replace algorithm on the same experiment" counterfactual branches) and
/// compares normalized deterministic events against the original generation.
/// Only deterministic synchronous runtime behavior is compared; wall-clock
/// timing fields and realtime deadline misses are excluded. In closed-loop mode
/// the supplied frame provider regenerates visual observations from the new
/// world state and original-event comparison is reported as unavailable.
auto run_resimulation(ResimulationPlan const& plan, IAlgorithm& algorithm,
                      std::string const& algorithm_id = {},
                      ResimulationStepObserver const& observer = {},
                      ClosedLoopFrameProvider const& closed_loop_provider = {},
                      ClosedLoopStepProvider const& closed_loop_step_provider = {})
    -> ResimulationResult;

auto run_resimulation(ResimulationPlan const& plan, IAlgorithm& algorithm,
                      ResimulationAlgorithmIdentity const& identity,
                      ResimulationStepObserver const& observer = {},
                      ClosedLoopFrameProvider const& closed_loop_provider = {},
                      ClosedLoopStepProvider const& closed_loop_step_provider = {})
    -> ResimulationResult;

}  // namespace fogrescue::core
