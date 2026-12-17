#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/collision.hpp"
#include "fogrescue/core/command_channel.hpp"
#include "fogrescue/core/entity_dynamics.hpp"
#include "fogrescue/core/localization.hpp"
#include "fogrescue/core/localization_fusion.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/observation_pipeline.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/sensors.hpp"
#include "fogrescue/core/session.hpp"
#include "fogrescue/core/target_timing.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

enum class AlgorithmStatus : std::uint8_t {
    kOk = 0,
    kError = 1,
};

/// Command intent returned by an algorithm; the runtime fills timestamps,
/// sequence numbers and session generation before command-channel delivery.
struct AlgorithmCommandIntent
{
    double speed_mps = 0.0;
    SteeringKind steering_kind = SteeringKind::kFrontWheelRad;
    double steering_value = 0.0;
};

enum class AlgorithmExecutionMode : std::uint8_t {
    kDeterministicSynchronous = 1,
    kAsynchronousWorker = 2,
};

struct AlgorithmResult
{
    AlgorithmStatus status = AlgorithmStatus::kOk;
    std::optional<AlgorithmCommandIntent> command;
    DebugOutput debug;
};

/// Recorded algorithm execution timing (PC wall time vs simulation time).
struct AlgorithmTimingRecord
{
    /// Unique runtime task identifier (FRS-46); shared by lifecycle events/logs.
    std::uint64_t task_id = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t generation = 0;
    TimeNs observation_time_ns = 0;
    TimeNs application_time_ns = 0;
    std::uint64_t wall_duration_ns = 0;
    bool applied = false;
    /// Task kind and explicit release/start timestamps (FRS-36). For frame tasks
    /// observation_time_ns remains the frame delivery time; for sensor/periodic
    /// tasks it equals release_time_ns instead of the application time.
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    TimeNs release_time_ns = 0;
    /// Simulation-clock time when the task entered its execution queue/path.
    TimeNs enqueue_time_ns = 0;
    /// Simulation-clock time when execution actually started (FRS-60).
    TimeNs start_time_ns = 0;
    /// Host monotonic-clock offsets relative to runtime construction.
    std::optional<std::uint64_t> host_execution_start_ns;
    std::optional<std::uint64_t> host_execution_end_ns;
    /// Observation Tape measurement IDs actually attached to this task.
    std::uint64_t imu_sample_id = 0;
    std::uint64_t encoder_sample_id = 0;
    std::uint64_t localization_sample_id = 0;
    std::vector<std::uint64_t> range_sample_ids;
    /// Present when target timing is enabled (experimental chip service model).
    std::optional<TimeNs> target_start_time_ns;
    std::optional<TimeNs> target_completion_time_ns;
    std::optional<DurationNs> target_service_time_ns;
    bool target_deadline_missed = false;
    /// True when the result was applied after its simulation deadline (separate
    /// from compute/target service deadline misses).
    bool delivery_deadline_missed = false;
};

/// Per-task-kind scheduling/execution counters (FRS-36/FRS-46).
/// Lifecycle separation:
/// - released: task request created
/// - started: algorithm invocation began
/// - computed: algorithm invocation finished (including discarded results)
/// - delivered: result delivered/applied to the world
/// - completed: backward-compatible alias of delivered
/// - dropped: queued before execution (slot replacement / emergency queue full)
/// - cancelled: queued work cancelled on epoch handoff
/// - result_dropped: computed result discarded without delivery
/// - deadline_missed: target deadline or realtime budget missed
struct AlgorithmTaskStats
{
    std::uint64_t released = 0;
    std::uint64_t started = 0;
    std::uint64_t computed = 0;
    std::uint64_t delivered = 0;
    std::uint64_t completed = 0;
    std::uint64_t dropped = 0;
    std::uint64_t cancelled = 0;
    std::uint64_t result_dropped = 0;
    std::uint64_t deadline_missed = 0;
    std::uint64_t delivery_deadline_missed = 0;
};

/// Terminal/observable task lifecycle outcome emitted by the runtime.
enum class AlgorithmTaskOutcome : std::uint8_t {
    kDropped = 1,
    kCancelled = 2,
    kResultDropped = 3,
    kDelivered = 4,
};

struct AlgorithmTaskEvent
{
    TimeNs time_ns = 0;
    TimeNs release_time_ns = 0;
    std::uint64_t task_id = 0;
    std::uint64_t generation = 0;
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    AlgorithmTaskOutcome outcome = AlgorithmTaskOutcome::kDelivered;
};

/// Independent device-delivery event recorded on the Observation Tape (FRS-54).
enum class MeasurementKind : std::uint8_t {
    kImu = 1,
    kEncoder = 2,
    kRangeSensor = 3,
    kLocalization = 4,
};

struct MeasurementDeliveryEvent
{
    TimeNs time_ns = 0;
    std::uint64_t generation = 0;
    MeasurementKind kind = MeasurementKind::kImu;
    std::string device_id;
    std::uint64_t sample_id = 0;
    std::optional<ImuSample> imu;
    std::optional<EncoderSample> encoder;
    std::optional<RangeSensorSample> range_sensor;
    std::optional<LocalizationSample> localization;
};

/// In-process algorithm lifecycle (docs/05_INTEGRATION.md).
/// Algorithms receive only observations and simulation time; initialization does
/// not expose the scene definition or any world ground truth. Algorithm-specific
/// configuration belongs to the implementation itself (e.g. constructor/config file).
/// Implementations must not rely on exceptions crossing the runtime boundary;
/// SimulationRuntime catches any exception from these callbacks and records it.
class IAlgorithm
{
   public:
    virtual ~IAlgorithm() = default;
    virtual auto on_init() -> AlgorithmStatus = 0;
    virtual auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult = 0;
    virtual auto on_reset() -> void = 0;
    virtual auto on_shutdown() -> void = 0;
    /// Whether this algorithm opts into receiving scheduled task kinds. Default
    /// preserves legacy behavior: only kObservation (camera / sensor-triggered).
    virtual auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool
    {
        return kind == AlgorithmTaskKind::kObservation;
    }
};

/// Bounded runtime history capacities (0 disables retaining that history).
/// Total counters and optional event callbacks still observe every event, so
/// streaming workbench/logging consumers do not depend on unbounded retention.
struct RuntimeHistoryConfig
{
    std::size_t max_observations = 512;
    /// Byte budget for retained raw observation frames (shared pixel buffers).
    /// Defaults to 256 MiB; 0 disables retaining raw observation history.
    std::size_t max_observation_bytes = 256U * 1024U * 1024U;
    std::size_t max_debug_outputs = 1024;
    std::size_t max_algorithm_timings = 2048;
    std::size_t max_effective_commands = 2048;
    std::size_t max_collision_events = 2048;
    std::size_t max_errors = 256;
};

/// Optional synchronous event callbacks for streaming consumers (e.g. workbench).
/// Callbacks are invoked as events are committed and must not throw.
struct RuntimeEventCallbacks
{
    std::function<void(DeliveredObservation const&)> on_observation;
    std::function<void(DebugOutput const&)> on_debug_output;
    std::function<void(AlgorithmTimingRecord const&)> on_algorithm_timing;
    std::function<void(AppliedCommand const&)> on_effective_command;
    std::function<void(std::string const&)> on_error;
    std::function<void(MissionEvent const&)> on_mission_event;
    std::function<void(EntityCollisionEvent const&)> on_collision;
    std::function<void(EntityPairCollisionEvent const&)> on_entity_pair_collision;
    std::function<void(AlgorithmTaskEvent const&)> on_task_event;
    std::function<void(MeasurementDeliveryEvent const&)> on_measurement_delivery;
};

enum class ControlHandoffBehavior : std::uint8_t {
    /// On controller epoch change, discard pending old commands and apply an
    /// explicit zero-speed/zero-steering command (never implicitly inherit the
    /// previous controller's motion output).
    kStop = 1,
    /// On controller epoch change, discard pending old commands but keep the
    /// currently active command (explicit experimental hold/sample-and-hold).
    kHold = 2,
};

/// Which vehicle pose drives virtual-layer collision/task judgement. Official
/// competition rules are not yet confirmed, so this is explicitly configurable.
enum class VirtualTaskPoseSource : std::uint8_t {
    /// Virtual Ground Truth = physical truth mapped through virtual_frame_transform.
    kVirtualGroundTruth = 1,
    /// Virtual Observed Pose = off-board localization measurement mapped through
    /// virtual_frame_transform (hold last valid / initial virtual pose if invalid).
    kVirtualObservedPose = 2,
};

/// Optional independent fixed-period decision/control task schedule (FRS-28).
/// Old algorithms that do not override IAlgorithm::accepts_task_kind() are never
/// called for these extra task kinds, preserving legacy pure-vision semantics.
struct MultiRateScheduleConfig
{
    bool enabled = false;
    bool decision_enabled = false;
    DurationNs decision_period_ns = 20'000'000;  // engineering default 50 Hz
    bool control_enabled = false;
    DurationNs control_period_ns = 2'500'000;  // engineering default 400 Hz
};

struct RuntimeConfig
{
    SessionConfig session{};
    ObservationPipelineConfig observation{};
    CommandChannelConfig command{};
    AlgorithmExecutionMode algorithm_mode = AlgorithmExecutionMode::kDeterministicSynchronous;
    /// Optional vehicle/pose adapter. Must outlive the runtime; nullptr keeps the
    /// default origin pose unchanged. TestPoseProvider/TestVehicleStub report
    /// is_calibrated() == false and must not be treated as real vehicle dynamics.
    IVehicleModel* vehicle = nullptr;
    /// Optional versioned experimental mission rules driven by the authoritative
    /// world update transaction (events recorded in VirtualState).
    std::optional<MissionDefinition> mission;
    /// Optional scripted dynamic entity motion committed into snapshots.
    std::optional<EntityDynamicsConfig> entity_dynamics;
    /// Optional experimental sensor simulation attached to ObservationBundle.
    std::optional<SensorSuiteConfig> sensors;
    /// Optional independent off-board localization chain attached to
    /// ObservationBundle; measurement state never writes back to WorldState.
    std::optional<LocalizationConfig> localization;
    /// Optional experimental off-board localization fusion (delayed-localization
    /// complementary correction + encoder/IMU dead reckoning). Purely a
    /// measurement-state estimator; never writes back to WorldState and is not
    /// exposed through ObservationBundle.
    std::optional<LocalizationFusionConfig> localization_fusion;
    /// Fallback policy when virtual_task_pose_source == kVirtualObservedPose and
    /// no valid localization sample exists (matches renderer pose policy; never
    /// silently falls back to virtual ground truth unless kGroundTruthFallback).
    LocalizationPosePolicy localization_pose_policy = LocalizationPosePolicy::kHoldLast;
    /// Optional experimental vehicle/entity collision event detection.
    std::optional<CollisionConfig> collisions;
    /// Optional experimental target-compute timing service model.
    std::optional<TargetTimingConfig> target_timing;
    /// When true, a due sensor sample may trigger an algorithm step with no
    /// camera frame (multi-rate contract; visual delivery is not the only clock).
    bool sensor_triggered_algorithm = false;
    /// Off-board localization coordinates are not assumed available to on-board
    /// competition algorithms unless rules/config explicitly allow it.
    bool expose_localization_to_algorithm = false;
    /// Optional controller epoch source (e.g. AlgorithmSlot switch count). When
    /// the value changes, stale results/queued commands from the previous epoch
    /// are discarded and the configured control handoff behavior is applied.
    std::function<std::uint64_t()> algorithm_epoch_provider;
    ControlHandoffBehavior control_handoff = ControlHandoffBehavior::kStop;
    /// Explicit PhysicalFrame -> VirtualFrame mapping for the world pose contract
    /// (virtual ground truth, observed pose and virtual task/collision frame).
    PhysicalToVirtualTransform virtual_frame_transform{};
    /// Pose used for virtual-layer collision/task judgement; physical collisions
    /// always use Physical Ground Truth.
    VirtualTaskPoseSource virtual_task_pose_source = VirtualTaskPoseSource::kVirtualGroundTruth;
    /// Optional independent multi-rate decision/control scheduling.
    std::optional<MultiRateScheduleConfig> multirate;
    /// Optional fixed-input observation synthesizer (FRS-39): after the runtime
    /// builds an ObservationBundle, this hook may replace sensor/localization
    /// fields with recorded snapshots instead of values synthesized from the
    /// moving vehicle state. Used by fixed-input resimulation only.
    std::function<void(ObservationBundle&, TimeNs release_time_ns)> observation_input_synthesizer;
    /// Observation Tape replay providers (FRS-54): when set, use recorded
    /// device-delivery state at simulation time instead of synthesizing from
    /// the changing vehicle trajectory. Freshness follows measurement IDs.
    std::function<SensorSuiteOutput(TimeNs now_ns)> fixed_sensor_tape_provider;
    std::function<std::optional<LocalizationSample>(TimeNs now_ns)>
        fixed_localization_tape_provider;
    RuntimeHistoryConfig history{};
};

/// Wires the fixed-step session clock, observation delivery pipeline,
/// algorithm lifecycle, command perturbation channel and immutable snapshots.
/// The referenced algorithm object must outlive the SimulationRuntime.
///
/// Execution modes:
/// - kDeterministicSynchronous (default): the algorithm runs inside step_physics()
///   for reproducible experiments; blocking algorithm work pauses simulation.
/// - kAsynchronousWorker: the algorithm runs on a background worker thread;
///   queued work uses the same per-task-kind policies as the target execution
///   service (Observation/Decision/Control separate latest-wins slots and a
///   bounded sticky Emergency FIFO), stale-generation/epoch results are
///   discarded, and wall-clock duration is recorded separately from sim time.
class SimulationRuntime
{
   public:
    SimulationRuntime(RuntimeConfig config, IAlgorithm& algorithm);
    ~SimulationRuntime();

    SimulationRuntime(SimulationRuntime const&) = delete;
    auto operator=(SimulationRuntime const&) -> SimulationRuntime& = delete;

    auto now_ns() const noexcept -> TimeNs;
    auto generation() const noexcept -> std::uint64_t;
    auto is_paused() const noexcept -> bool;
    void pause() noexcept;
    void resume() noexcept;
    auto current_snapshot() const noexcept -> WorldSnapshot;

    /// Optional vehicle adapter accessors (W6 boundary; test stubs are uncalibrated).
    auto vehicle_model() const noexcept -> IVehicleModel const*;
    auto vehicle_calibrated() const noexcept -> bool;
    auto active_vehicle_command() const noexcept -> std::optional<AppliedCommand> const&;
    auto mission_engine() const noexcept -> MissionEngine const*;
    auto mission_events_recorded() const noexcept -> std::uint64_t;
    /// Latest synthetic sensor samples produced for the current step (nullptr
    /// when no sensor suite is configured).
    auto latest_sensor_output() const noexcept -> SensorSuiteOutput const*;

    /// Latest off-board localization measurement (nullptr before first sample or
    /// when localization is not configured/reset).
    auto latest_localization() const noexcept -> LocalizationSample const*;
    /// Latest experimental fused localization estimate (nullptr when fusion is
    /// not configured/reset).
    auto latest_fused_localization() const noexcept -> FusedLocalizationSample const*;

    /// Bounded history and monotonic total of objective collision events.
    auto collision_events() const noexcept -> std::vector<EntityCollisionEvent> const&;
    auto collision_event_count() const noexcept -> std::uint64_t;
    /// Bounded history and monotonic total of entity-entity overlap events
    /// (requires experimental CollisionConfig::detect_entity_pairs).
    auto entity_pair_collision_events() const noexcept
        -> std::vector<EntityPairCollisionEvent> const&;
    auto entity_pair_collision_event_count() const noexcept -> std::uint64_t;

    /// Number of pending target-timing results superseded by latest-wins.
    auto target_timing_dropped_jobs() const noexcept -> std::uint64_t;

    auto is_healthy() const noexcept -> bool;
    auto error_count() const noexcept -> std::size_t;
    auto last_error() const -> std::string;

    /// Submits a rendered Frame (capture_time_ns drives observation delay/jitter).
    auto submit_frame(Frame const& frame) -> FrameSubmissionResult;

    /// Adapts one fixed physics step: advance time, deliver due observations to
    /// the algorithm, then collect effective delayed/noisy commands.
    auto step_physics() -> bool;

    /// Executes whole physics steps with next step timestamp <= target_ns.
    auto advance_to(TimeNs target_ns) -> std::int64_t;

    /// Starts a new session generation: resets algorithm, clock, scheduler, RNG,
    /// pipelines and all runtime logs.
    void reset(TimeNs start_ns = 0);

    auto delivered_observations() const noexcept -> std::vector<DeliveredObservation> const&;
    auto debug_outputs() const noexcept -> std::vector<DebugOutput> const&;
    auto effective_commands() const noexcept -> std::vector<AppliedCommand> const&;

    /// Monotonic totals (unaffected by bounded history eviction) and history drops.
    auto delivered_observation_count() const noexcept -> std::uint64_t;
    auto debug_output_count() const noexcept -> std::uint64_t;
    auto effective_command_count() const noexcept -> std::uint64_t;
    auto algorithm_timing_count() const noexcept -> std::uint64_t;
    auto history_dropped_count() const noexcept -> std::uint64_t;

    /// Registers streaming callbacks (main thread, before stepping).
    void set_event_callbacks(RuntimeEventCallbacks callbacks);
    auto submitted_command_count() const noexcept -> std::uint64_t;
    auto algorithm_mode() const noexcept -> AlgorithmExecutionMode;
    auto stale_algorithm_results() const noexcept -> std::uint64_t;
    auto dropped_algorithm_jobs() const noexcept -> std::uint64_t;
    auto algorithm_timings() const noexcept -> std::vector<AlgorithmTimingRecord> const&;

    /// Controller epoch / control-ownership telemetry.
    auto algorithm_epoch() const noexcept -> std::uint64_t;
    auto control_handoffs() const noexcept -> std::uint64_t;
    auto epoch_discarded_results() const noexcept -> std::uint64_t;
    /// Number of algorithm steps triggered by sensor samples without a frame.
    auto sensor_triggered_algorithm_steps() const noexcept -> std::uint64_t;
    /// Multi-rate task dispatch (released/triggered) counters; see
    /// algorithm_task_stats() for precise lifecycle counters.
    auto decision_task_steps() const noexcept -> std::uint64_t;
    auto control_task_steps() const noexcept -> std::uint64_t;
    auto emergency_task_steps() const noexcept -> std::uint64_t;
    /// Precise per-task-kind scheduling/execution counters (FRS-36/FRS-46).
    auto algorithm_task_stats(AlgorithmTaskKind kind) const noexcept -> AlgorithmTaskStats;
    /// Monotonic count of emitted task lifecycle events.
    auto task_event_count() const noexcept -> std::uint64_t;
    /// Request one emergency task dispatch on the next physics step.
    void request_emergency_task() noexcept;

    /// Observation pipeline queue/counter telemetry (workbench W4).
    auto observation_pending_count() const noexcept -> std::size_t;
    auto observation_rejected_full_count() const noexcept -> std::uint64_t;
    auto observation_dropped_count() const noexcept -> std::uint64_t;
    auto observation_stale_rejected_count() const noexcept -> std::uint64_t;
    auto observation_stale_discarded_count() const noexcept -> std::uint64_t;
    auto observation_out_of_order_dropped_count() const noexcept -> std::uint64_t;

    /// Command channel queue/counter telemetry (workbench W4).
    auto command_pending_count() const noexcept -> std::size_t;
    auto command_rejected_full_count() const noexcept -> std::uint64_t;
    auto command_dropped_count() const noexcept -> std::uint64_t;
    auto command_stale_rejected_count() const noexcept -> std::uint64_t;
    auto command_out_of_order_rejected_count() const noexcept -> std::uint64_t;
    auto command_invalid_rejected_count() const noexcept -> std::uint64_t;

   private:
    struct Worker;
    struct TargetTimingState;

    void rebuild_io();
    void submit_command(AlgorithmCommandIntent const& intent, TimeNs issued_time_ns);
    void record_error(std::string message);
    void sync_algorithm_epoch(TimeNs now_ns);
    void emit_task_event(TimeNs time_ns, std::uint64_t task_id, TimeNs release_time_ns,
                         std::uint64_t generation, AlgorithmTaskKind task_kind,
                         AlgorithmTaskOutcome outcome);
    void emit_measurement_delivery(MeasurementDeliveryEvent event);
    void assign_live_sensor_ids(SensorSuiteOutput& output, TimeNs now_ns, std::uint64_t generation);
    auto apply_fixed_sensor_tape(TimeNs now_ns, std::uint64_t generation) -> SensorSuiteOutput;
    void execute_algorithm_bundle(ObservationBundle bundle, TimeNs now_ns, TimeNs release_time_ns);
    auto make_sensor_bundle(std::uint64_t generation, AlgorithmTaskKind kind) const
        -> ObservationBundle;
    void dispatch_multirate_tasks(TimeNs now_ns, std::uint64_t generation);
    void invoke_target_execution_task(std::uint64_t job_id, TimeNs sim_time_ns);
    void process_target_execution(TimeNs now_ns);
    void handle_algorithm_result(ObservationBundle const& bundle, AlgorithmResult result,
                                 std::uint64_t wall_duration_ns, TimeNs result_ready_time_ns,
                                 bool stale, std::uint64_t epoch, TimeNs release_time_ns,
                                 TimeNs enqueue_time_ns, TimeNs start_time_ns,
                                 std::optional<std::uint64_t> host_execution_start_ns = {},
                                 std::optional<std::uint64_t> host_execution_end_ns = {});
    void drain_target_timing(TimeNs now_ns);
    void apply_algorithm_result(ObservationBundle const& bundle, AlgorithmResult result,
                                std::uint64_t wall_duration_ns, TimeNs application_time_ns,
                                bool stale,
                                std::optional<TargetTimingCompletion> target_timing = {},
                                bool target_deadline_missed = false, TimeNs release_time_ns = 0,
                                TimeNs enqueue_time_ns = 0, TimeNs start_time_ns = 0,
                                std::optional<std::uint64_t> host_execution_start_ns = {},
                                std::optional<std::uint64_t> host_execution_end_ns = {});

    RuntimeConfig config_;
    IAlgorithm* algorithm_ = nullptr;
    IVehicleModel* vehicle_ = nullptr;
    std::optional<AppliedCommand> active_vehicle_command_;
    std::unique_ptr<MissionEngine> mission_engine_;
    std::unique_ptr<EntityDynamicsEngine> entity_engine_;
    std::unique_ptr<SensorSuite> sensor_suite_;
    SensorSuiteOutput latest_sensor_output_;
    bool has_sensor_output_ = false;
    bool sensor_fresh_this_step_ = false;
    std::unique_ptr<LocalizationPipeline> localization_pipeline_;
    LocalizationSample latest_localization_;
    bool has_localization_ = false;
    std::unique_ptr<LocalizationFusion> localization_fusion_;
    FusedLocalizationSample latest_fused_localization_;
    bool has_fused_localization_ = false;
    bool has_last_valid_virtual_observed_ = false;
    Pose2D last_valid_virtual_observed_pose_{};
    Pose2D initial_virtual_pose_{};
    std::unique_ptr<CollisionDetector> collision_detector_;
    std::vector<EntityCollisionEvent> collision_events_;
    std::uint64_t total_collision_events_ = 0;
    std::vector<EntityPairCollisionEvent> entity_pair_collision_events_;
    std::uint64_t total_entity_pair_collision_events_ = 0;
    std::unique_ptr<TargetTimingState> target_timing_;
    SimulationSession session_;
    std::unique_ptr<ObservationPipeline> observation_pipeline_;
    std::unique_ptr<CommandChannel> command_channel_;
    std::array<std::atomic<std::uint64_t>, 4> async_started_counts_{};
    std::array<AlgorithmTaskStats, 4> task_stats_{};
    std::unique_ptr<Worker> worker_;
    std::vector<DeliveredObservation> delivered_observations_;
    std::size_t observation_history_bytes_ = 0;
    std::vector<DebugOutput> debug_outputs_;
    std::vector<AppliedCommand> effective_commands_;
    std::vector<AlgorithmTimingRecord> algorithm_timings_;
    std::vector<std::string> errors_;
    RuntimeEventCallbacks callbacks_;
    std::uint64_t total_observations_ = 0;
    std::uint64_t total_debug_outputs_ = 0;
    std::uint64_t total_effective_commands_ = 0;
    std::uint64_t total_algorithm_timings_ = 0;
    std::uint64_t total_errors_ = 0;
    std::uint64_t history_dropped_count_ = 0;
    std::uint64_t total_task_events_ = 0;
    std::uint64_t next_task_id_ = 1;
    std::uint64_t next_measurement_id_ = 1;
    std::optional<TimeNs> last_imu_sample_time_;
    std::optional<TimeNs> last_encoder_sample_time_;
    std::uint64_t latest_imu_sample_id_ = 0;
    std::uint64_t latest_encoder_sample_id_ = 0;
    std::uint64_t latest_localization_sample_id_ = 0;
    std::map<std::string, std::pair<TimeNs, std::uint64_t>> range_sample_tracks_;
    std::chrono::steady_clock::time_point host_epoch_ = std::chrono::steady_clock::now();
    std::atomic<TimeNs> current_sim_time_ns_{0};
    std::string last_error_;
    std::uint64_t submitted_command_count_ = 0;
    std::uint64_t next_command_sequence_ = 1;
    std::uint64_t stale_algorithm_results_ = 0;
    std::uint64_t dropped_algorithm_jobs_ = 0;
    std::uint64_t algorithm_epoch_ = 0;
    std::uint64_t control_handoffs_ = 0;
    std::uint64_t epoch_discarded_results_ = 0;
    std::uint64_t sensor_triggered_algorithm_steps_ = 0;
    std::uint64_t decision_task_steps_ = 0;
    std::uint64_t control_task_steps_ = 0;
    std::uint64_t emergency_task_steps_ = 0;
    TimeNs next_decision_ns_ = 0;
    TimeNs next_control_ns_ = 0;
    TimeNs emergency_requested_ns_ = 0;
    bool emergency_task_pending_ = false;
    bool init_failed_ = false;
    bool shutdown_called_ = false;
};

}  // namespace fogrescue::core
