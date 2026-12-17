#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::core {

/// Fingerprint of an external file asset (plugin/model/profile/QR asset/scene).
struct WorkbenchAssetFingerprint
{
    std::string role;
    std::string file;
    std::uint64_t size_bytes = 0;
    std::string sha256;
};

/// Descriptive metadata saved with an experiment log (no personal data).
struct WorkbenchMetadata
{
    std::string scenario_id;
    std::string scenario_json;
    std::string algorithm_id;
    std::string algorithm_version;
    std::string model_id;
    /// Optional JSON objects embedded into the experiment manifest (renderer/
    /// display/capture/optics configuration and active algorithm parameters).
    std::string renderer_config_json = "{}";
    std::string algorithm_config_json = "{}";
    /// Parent experiment lineage for resimulated/derived experiments (FRS-40).
    std::string parent_experiment;
    std::uint64_t parent_generation = 0;
    /// External asset identities (filename, size, SHA-256) for reproducibility.
    std::vector<WorkbenchAssetFingerprint> assets;
};

/// Bounded binary sidecar frame recording configuration for WorkbenchController.
/// When enabled, delivered observation frames are written to an FGFS v3 sidecar
/// file and observation events carry a compact `frame_store` reference instead
/// of inline Base64 pixel payloads. `frame_stride` stores every Nth delivered
/// observation (1 = every frame; >1 reduces disk use for long recordings).
struct WorkbenchFrameStoreConfig
{
    bool enabled = false;
    std::filesystem::path path;
    std::uint64_t max_bytes = 256ULL * 1024ULL * 1024ULL;
    FrameStoreOverflow overflow = FrameStoreOverflow::kDropOldest;
    FrameStoreCompression compression = FrameStoreCompression::kAutoFrsqInter;
    std::uint32_t max_inter_frames = 30U;
    std::uint32_t frame_stride = 1;
    /// Snapshot + bounded background writer/compression queue (FRS-42).
    bool async_writes = true;
    std::size_t queue_capacity = 64U;
    std::uint64_t max_queued_bytes = 256ULL * 1024ULL * 1024ULL;
};

struct WorkbenchConfig
{
    RuntimeConfig runtime{};
    ExperimentRecorderConfig log{};
    /// When true, delivered observation pixel bytes are base64-encoded into the
    /// observation event up to max_recorded_frame_bytes; further frames omit pixels.
    /// Ignored for pixel payloads when `frame_store` is enabled.
    bool record_frame_pixels = false;
    std::size_t max_recorded_frame_bytes = 8U * 1024U * 1024U;
    WorkbenchFrameStoreConfig frame_store{};
    WorkbenchMetadata metadata{};
};

/// Visible telemetry snapshot for workbench display/export (docs/06_WORKBENCH.md).
struct WorkbenchTelemetry
{
    TimeNs sim_time_ns = 0;
    std::uint64_t generation = 0;
    std::uint64_t identity_epoch = 0;
    bool paused = false;
    bool healthy = false;

    std::size_t observation_pending = 0;
    std::uint64_t observation_rejected_full = 0;
    std::uint64_t observation_dropped = 0;
    std::uint64_t observation_stale_rejected = 0;
    std::uint64_t observation_stale_discarded = 0;
    std::uint64_t observation_out_of_order_dropped = 0;

    std::size_t command_pending = 0;
    std::uint64_t command_rejected_full = 0;
    std::uint64_t command_dropped = 0;
    std::uint64_t command_stale_rejected = 0;
    std::uint64_t command_out_of_order_rejected = 0;
    std::uint64_t command_invalid_rejected = 0;
    std::uint64_t history_dropped = 0;

    std::uint64_t submitted_commands = 0;
    std::uint64_t delivered_observations = 0;
    std::uint64_t effective_commands = 0;
    std::uint64_t algorithm_errors = 0;
    std::uint64_t dropped_algorithm_jobs = 0;
    std::uint64_t stale_algorithm_results = 0;

    std::uint64_t recorded_events = 0;
    std::uint64_t dropped_events = 0;
    bool frame_pixels_truncated = false;

    std::optional<DurationNs> latest_frame_age_ns;
    std::optional<DurationNs> latest_observation_latency_ns;
    std::optional<DurationNs> latest_observation_lag_ns;
    std::optional<std::uint64_t> last_algorithm_wall_duration_ns;
    std::optional<TimeNs> last_algorithm_application_time_ns;

    std::string vehicle_model_id;
    std::string vehicle_calibration_status;
    bool vehicle_calibrated = true;
    std::string mission_id;
    std::string mission_status;
    std::uint64_t mission_events_recorded = 0;
    std::uint64_t collision_events_recorded = 0;
    std::uint64_t entity_pair_collision_events_recorded = 0;
    bool target_timing_enabled = false;
    /// Resolved vendor target-chip reference metadata (empty/0 when unspecified).
    std::string target_chip_id;
    std::uint64_t target_chip_max_frequency_hz = 0;
    std::uint64_t target_effective_frequency_hz = 0;
    std::uint64_t target_reference_frequency_hz = 0;
    std::uint64_t target_timing_dropped_jobs = 0;
    std::optional<DurationNs> last_target_service_time_ns;
    std::optional<TimeNs> last_target_completion_time_ns;
    bool last_target_deadline_missed = false;
    std::uint64_t sensor_triggered_algorithm_steps = 0;
    std::uint64_t decision_task_steps = 0;
    std::uint64_t control_task_steps = 0;
    std::uint64_t emergency_task_steps = 0;
    AlgorithmTaskStats observation_task_stats{};
    AlgorithmTaskStats decision_task_stats{};
    AlgorithmTaskStats control_task_stats{};
    AlgorithmTaskStats emergency_task_stats{};
    std::uint64_t control_handoffs = 0;
    std::uint64_t epoch_discarded_results = 0;
    bool frame_store_flush_ok = true;
    std::uint64_t frame_store_committed_frames = 0;
    std::uint64_t frame_store_failed_frames = 0;
    std::uint64_t frame_store_evicted_frames = 0;
    bool resimulation_capable = false;
};

/// Headless W4 workbench controller: run/pause/single-step, parameter-change
/// events, visible telemetry, bounded experiment logging (JSON/CSV) and reset with
/// generation isolation. Composes SimulationRuntime without modifying world state
/// from the workbench layer. The referenced algorithm must outlive the controller.
class WorkbenchController
{
   public:
    WorkbenchController(WorkbenchConfig config, IAlgorithm& algorithm);
    ~WorkbenchController();

    WorkbenchController(WorkbenchController const&) = delete;
    auto operator=(WorkbenchController const&) -> WorkbenchController& = delete;

    auto runtime() noexcept -> SimulationRuntime&;
    auto runtime() const noexcept -> SimulationRuntime const&;
    auto config() const noexcept -> WorkbenchConfig const&;

    void pause() noexcept;
    void resume() noexcept;
    auto is_paused() const noexcept -> bool;

    /// Runs one physics step only while not paused; returns false when paused.
    auto run_step() -> bool;

    /// Advances exactly one physics step even when paused, preserving pause state.
    auto step_once() -> bool;

    /// Runs fixed steps while not paused until the next step exceeds target_ns.
    auto advance_to(TimeNs target_ns) -> std::int64_t;

    /// Starts a new session generation while keeping the experiment event log
    /// (records a session_reset event) and resetting runtime telemetry counters.
    void reset(TimeNs start_ns = 0);

    auto submit_frame(Frame const& frame) -> FrameSubmissionResult;

    /// Records a parameter-change event at current simulation time and optionally
    /// invokes the supplied apply callback (e.g. mutating algorithm parameters).
    void apply_parameter_change(std::string const& name, std::string const& value_json,
                                std::function<void()> apply = {});

    auto telemetry() const -> WorkbenchTelemetry;
    /// Drains the async frame-store queue and refreshes the integrity fields
    /// carried by telemetry() (committed/failed/evicted/flush_ok/resimulatable).
    /// Called by export/save and state snapshots; not intended per UI frame.
    void refresh_frame_store_integrity() const;
    /// Live binary frame sidecar statistics (disabled defaults when not configured).
    auto frame_store_stats() const -> FrameStoreStats;

    auto recorder() noexcept -> ExperimentRecorder&;
    auto recorder() const noexcept -> ExperimentRecorder const&;
    /// Rebuilds and publishes the active manifest (algorithm/model/assets) and
    /// records it against the current generation (FRS-40/FRS-41).
    void update_metadata(WorkbenchMetadata metadata);
    auto metadata() const noexcept -> WorkbenchMetadata const&;
    auto export_json(int indent = 2) const -> std::string;
    auto export_csv() const -> std::string;
    void save_experiment_json(std::filesystem::path const& path, int indent = 2) const;
    void save_experiment_csv(std::filesystem::path const& path) const;

   private:
    void record_observation(TimeNs event_time_ns, DeliveredObservation const& observation);
    void record_debug_output(TimeNs event_time_ns, DebugOutput const& debug);
    void record_timing(TimeNs event_time_ns, AlgorithmTimingRecord const& timing);
    void record_command(TimeNs event_time_ns, AppliedCommand const& command);
    void record_error_event(TimeNs event_time_ns, std::string const& message);
    void record_mission_event(TimeNs event_time_ns, MissionEvent const& event);
    void record_collision_event(TimeNs event_time_ns, EntityCollisionEvent const& event);
    void record_entity_pair_collision_event(TimeNs event_time_ns,
                                            EntityPairCollisionEvent const& event);
    void record_task_event(TimeNs event_time_ns, AlgorithmTaskEvent const& event);
    void record_measurement_delivery(TimeNs event_time_ns, MeasurementDeliveryEvent const& event);
    void sync_frame_store_receipts() const;

    WorkbenchConfig config_;
    // Sidecar store and recorder are declared before runtime so runtime (whose
    // callbacks capture this and write into them) is destroyed first.
    std::unique_ptr<ExperimentFrameStore> frame_store_;
    mutable ExperimentRecorder recorder_;
    SimulationRuntime runtime_;
    /// (observation event sequence, reserved record index) pairs finalized at
    /// export time from background receipts (FRS-57).
    mutable std::vector<std::pair<std::uint64_t, std::uint64_t>> frame_store_refs_;
    std::uint32_t frame_store_offer_index_ = 0;
    std::uint64_t identity_epoch_ = 0;
    mutable bool frame_store_flush_ok_ = true;
    mutable std::uint64_t frame_store_committed_frames_ = 0;
    mutable std::uint64_t frame_store_failed_frames_ = 0;
    mutable std::uint64_t frame_store_evicted_frames_ = 0;
    mutable std::uint64_t frame_store_immediate_failures_ = 0;
    mutable bool resimulation_capable_ = false;
    std::size_t recorded_frame_bytes_ = 0;
    /// (event sequence, pixel bytes) for observations with embedded pixels, used
    /// to reclaim the pixel budget when the ring-buffer evicts old events.
    std::deque<std::pair<std::uint64_t, std::size_t>> recorded_frame_usage_;
    bool frame_pixels_truncated_ = false;
};

}  // namespace fogrescue::core
