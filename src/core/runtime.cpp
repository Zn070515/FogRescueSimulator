#include "fogrescue/core/runtime.hpp"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fogrescue::core {
namespace {

constexpr std::size_t kMaxStickyEmergencyJobs = 64U;
constexpr std::array<std::uint32_t, 3> kNormalWeights{1U, 1U, 2U};  // obs, decision, control

auto task_kind_slot(AlgorithmTaskKind kind) noexcept -> std::size_t
{
    switch (kind) {
        case AlgorithmTaskKind::kObservation:
            return 0U;
        case AlgorithmTaskKind::kDecision:
            return 1U;
        case AlgorithmTaskKind::kControl:
            return 2U;
        case AlgorithmTaskKind::kEmergency:
            return 3U;
    }
    return 0U;
}

auto elapsed_ns(std::chrono::steady_clock::time_point start,
                std::chrono::steady_clock::time_point finish) noexcept -> std::uint64_t
{
    const auto duration =
        std::chrono::duration_cast<std::chrono::nanoseconds>(finish - start).count();
    return duration > 0 ? static_cast<std::uint64_t>(duration) : 0U;
}

auto make_exception_result(ObservationBundle const& observation, std::string message)
    -> AlgorithmResult
{
    AlgorithmResult result;
    result.status = AlgorithmStatus::kError;
    if (observation.frame) {
        result.debug = make_debug_output(*observation.frame);
    }
    result.debug.session_generation = observation.session_generation;
    result.debug.texts.push_back(std::move(message));
    return result;
}

template <typename T>
void push_bounded(std::vector<T>& values, T const& value, std::size_t limit,
                  std::uint64_t& dropped_count)
{
    if (limit == 0U) {
        ++dropped_count;
        return;
    }
    if (values.size() >= limit) {
        values.erase(values.begin());
        ++dropped_count;
    }
    values.push_back(value);
}

}  // namespace

/// Background worker for kAsynchronousWorker mode. All algorithm callbacks
/// (on_step) run on this thread; main-thread control callbacks (on_init,
/// on_reset, on_shutdown) run only while the worker is idle (or after join).
struct SimulationRuntime::Worker
{
    struct Job
    {
        ObservationBundle observation;
        TimeNs observation_time_ns = 0;
        TimeNs release_time_ns = 0;
        TimeNs enqueue_time_ns = 0;
        TimeNs deadline_ns = 0;
        std::uint64_t generation = 0;
        std::uint64_t epoch = 0;
    };

    struct Completed
    {
        Job job;
        AlgorithmResult result;
        std::uint64_t wall_duration_ns = 0;
        TimeNs sim_start_time_ns = 0;
        std::uint64_t host_start_ns = 0;
        std::uint64_t host_end_ns = 0;
    };

    struct SubmitOutcome
    {
        bool accepted = true;
        bool replaced = false;
        AlgorithmTaskKind dropped_kind = AlgorithmTaskKind::kObservation;
        std::uint64_t dropped_task_id = 0;
        TimeNs dropped_release_time_ns = 0;
    };

    Worker(IAlgorithm* algorithm, std::array<std::atomic<std::uint64_t>, 4>* started_counts,
           std::atomic<TimeNs>* current_sim_time_ns,
           std::chrono::steady_clock::time_point host_epoch)
        : algorithm_(algorithm),
          started_counts_(started_counts),
          current_sim_time_ns_(current_sim_time_ns),
          host_epoch_(host_epoch),
          thread_(&Worker::run, this)
    {
    }

    ~Worker()
    {
        stop();
    }

    Worker(Worker const&) = delete;
    auto operator=(Worker const&) -> Worker& = delete;
    Worker(Worker&&) = delete;
    auto operator=(Worker&&) -> Worker& = delete;

    /// Queues a job using the same per-kind policies as the target execution
    /// service (FRS-44): separate Observation/Decision/Control latest-wins
    /// slots and a bounded FIFO for Emergency (never replaced by normal work).
    auto submit(Job job) -> SubmitOutcome
    {
        SubmitOutcome outcome;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                outcome.accepted = false;
                outcome.dropped_kind = job.observation.task_kind;
                return outcome;
            }
            if (job.observation.task_kind == AlgorithmTaskKind::kEmergency) {
                if (pending_emergency_.size() >= kMaxStickyEmergencyJobs) {
                    outcome.accepted = false;
                    outcome.dropped_kind = job.observation.task_kind;
                    return outcome;
                }
                pending_emergency_.push_back(std::move(job));
            } else {
                std::optional<Job>* slot = normal_slot(job.observation.task_kind);
                if (slot == nullptr) {
                    slot = &pending_normal_[0];
                }
                if (slot->has_value()) {
                    outcome.replaced = true;
                    outcome.dropped_kind = slot->value().observation.task_kind;
                    outcome.dropped_task_id = slot->value().observation.task_id;
                    outcome.dropped_release_time_ns = slot->value().release_time_ns;
                }
                *slot = std::move(job);
            }
        }
        cv_.notify_one();
        return outcome;
    }

    auto take_completed() -> std::vector<Completed>
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Completed> out;
        out.swap(completed_);
        return out;
    }

    auto clear_completed() -> std::vector<Completed>
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Completed> out;
        out.swap(completed_);
        return out;
    }

    auto discard_pending() -> std::vector<Job>
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Job> dropped;
        for (auto& slot : pending_normal_) {
            if (slot.has_value()) {
                dropped.push_back(std::move(*slot));
                slot.reset();
            }
        }
        for (auto& job : pending_emergency_) {
            dropped.push_back(std::move(job));
        }
        pending_emergency_.clear();
        return dropped;
    }

    /// Drops pending work and blocks until the in-flight algorithm call (if any)
    /// has finished. Used by reset() before invoking on_reset on the main thread.
    void discard_pending_and_wait_idle()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        for (auto& slot : pending_normal_) {
            slot.reset();
        }
        pending_emergency_.clear();
        idle_cv_.wait(lock, [this] { return !busy_; });
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return;
            }
            stop_ = true;
            for (auto& slot : pending_normal_) {
                slot.reset();
            }
            pending_emergency_.clear();
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

   private:
    auto normal_slot(AlgorithmTaskKind kind) noexcept -> std::optional<Job>*
    {
        switch (kind) {
            case AlgorithmTaskKind::kObservation:
                return &pending_normal_[0];
            case AlgorithmTaskKind::kDecision:
                return &pending_normal_[1];
            case AlgorithmTaskKind::kControl:
                return &pending_normal_[2];
            default:
                return nullptr;
        }
    }

    auto has_pending_locked() const noexcept -> bool
    {
        return !pending_emergency_.empty() || pending_normal_[0].has_value() ||
               pending_normal_[1].has_value() || pending_normal_[2].has_value();
    }

    auto take_next_locked() -> std::optional<Job>
    {
        if (!pending_emergency_.empty()) {
            Job job = std::move(pending_emergency_.front());
            pending_emergency_.pop_front();
            return job;
        }
        bool any_credit_for_pending = false;
        for (std::size_t i = 0; i < 3U; ++i) {
            if (pending_normal_[i].has_value() && normal_credits_[i] > 0U) {
                any_credit_for_pending = true;
                break;
            }
        }
        if (!any_credit_for_pending) {
            normal_credits_ = kNormalWeights;
        }
        std::size_t best_index = 3U;
        for (std::size_t i = 0; i < 3U; ++i) {
            std::optional<Job> const& slot = pending_normal_[i];
            if (!slot.has_value() || normal_credits_[i] == 0U) {
                continue;
            }
            if (best_index == 3U) {
                best_index = i;
                continue;
            }
            std::optional<Job> const& best_slot = pending_normal_[best_index];
            if (!best_slot.has_value()) {
                best_index = i;
                continue;
            }
            const Job& candidate = *slot;
            const Job& best = *best_slot;
            const TimeNs candidate_deadline =
                candidate.deadline_ns != 0 ? candidate.deadline_ns : candidate.release_time_ns;
            const TimeNs best_deadline =
                best.deadline_ns != 0 ? best.deadline_ns : best.release_time_ns;
            bool better = false;
            if (candidate_deadline != best_deadline) {
                better = candidate_deadline < best_deadline;
            } else if (candidate.observation.task_kind != best.observation.task_kind) {
                const int candidate_priority =
                    candidate.observation.task_kind == AlgorithmTaskKind::kControl    ? 3
                    : candidate.observation.task_kind == AlgorithmTaskKind::kDecision ? 2
                                                                                      : 1;
                const int best_priority =
                    best.observation.task_kind == AlgorithmTaskKind::kControl    ? 3
                    : best.observation.task_kind == AlgorithmTaskKind::kDecision ? 2
                                                                                 : 1;
                better = candidate_priority > best_priority;
            } else if (candidate.release_time_ns != best.release_time_ns) {
                better = candidate.release_time_ns < best.release_time_ns;
            } else {
                better = candidate.observation.task_id < best.observation.task_id;
            }
            if (better) {
                best_index = i;
            }
        }
        if (best_index == 3U) {
            return std::nullopt;
        }
        std::optional<Job>& chosen = pending_normal_[best_index];
        if (!chosen.has_value()) {
            return std::nullopt;
        }
        Job job = std::move(*chosen);
        chosen.reset();
        --normal_credits_[best_index];
        return job;
    }

    void run()
    {
        while (true) {
            std::optional<Job> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stop_ || has_pending_locked(); });
                if (stop_) {
                    return;
                }
                job = take_next_locked();
                if (!job.has_value()) {
                    return;
                }
                busy_ = true;
            }

            const auto started = std::chrono::steady_clock::now();
            const TimeNs sim_start_time =
                current_sim_time_ns_ != nullptr ? current_sim_time_ns_->load() : 0;
            if (started_counts_ != nullptr) {
                started_counts_->at(task_kind_slot(job->observation.task_kind))
                    .fetch_add(1U, std::memory_order_relaxed);
            }
            AlgorithmResult result;
            try {
                result = algorithm_->on_step(job->observation, job->observation_time_ns);
            } catch (std::exception const& error) {
                result = make_exception_result(job->observation,
                                               std::string("algorithm exception: ") + error.what());
            } catch (...) {
                result = make_exception_result(job->observation, "algorithm exception: unknown");
            }
            const auto finished = std::chrono::steady_clock::now();
            const std::uint64_t wall_duration_ns = elapsed_ns(started, finished);
            const std::uint64_t host_start_ns = elapsed_ns(host_epoch_, started);
            const std::uint64_t host_end_ns = elapsed_ns(host_epoch_, finished);

            {
                std::lock_guard<std::mutex> lock(mutex_);
                busy_ = false;
                if (!stop_) {
                    completed_.push_back(Completed{std::move(*job), std::move(result),
                                                   wall_duration_ns, sim_start_time, host_start_ns,
                                                   host_end_ns});
                }
                idle_cv_.notify_all();
            }
        }
    }

    IAlgorithm* algorithm_ = nullptr;
    std::array<std::atomic<std::uint64_t>, 4>* started_counts_ = nullptr;
    std::atomic<TimeNs>* current_sim_time_ns_ = nullptr;
    std::chrono::steady_clock::time_point host_epoch_ = std::chrono::steady_clock::now();
    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    std::array<std::optional<Job>, 3> pending_normal_;
    std::deque<Job> pending_emergency_;
    std::array<std::uint32_t, 3> normal_credits_{1U, 1U, 2U};
    std::vector<Completed> completed_;
    bool busy_ = false;
    bool stop_ = false;
    std::thread thread_;
};

struct SimulationRuntime::TargetTimingState
{
    struct PendingResult
    {
        ObservationBundle bundle;
        AlgorithmResult result;
        std::uint64_t wall_duration_ns = 0;
        bool stale = false;
        std::uint64_t epoch = 0;
        TimeNs release_time_ns = 0;
        TimeNs enqueue_time_ns = 0;
        TimeNs start_time_ns = 0;
        std::optional<std::uint64_t> host_execution_start_ns;
        std::optional<std::uint64_t> host_execution_end_ns;
    };

    struct ExecutionRequest
    {
        ObservationBundle bundle;
        std::uint64_t epoch = 0;
        TimeNs release_time_ns = 0;
        TimeNs enqueue_time_ns = 0;
        TimeNs deadline_ns = 0;
    };

    struct RunningExecution
    {
        ObservationBundle bundle;
        AlgorithmResult result;
        std::uint64_t wall_duration_ns = 0;
        std::uint64_t epoch = 0;
        TimeNs release_time_ns = 0;
        TimeNs enqueue_time_ns = 0;
        TimeNs start_time_ns = 0;
        std::optional<std::uint64_t> host_execution_start_ns;
        std::optional<std::uint64_t> host_execution_end_ns;
    };

    explicit TargetTimingState(TargetTimingConfig config) : scheduler(config) {}

    TargetTimingScheduler scheduler;
    std::map<std::uint64_t, PendingResult> pending;
    std::map<std::uint64_t, ExecutionRequest> execution_requests;
    std::map<std::uint64_t, RunningExecution> running_executions;
};

SimulationRuntime::SimulationRuntime(RuntimeConfig config, IAlgorithm& algorithm)
    : config_(std::move(config)),
      algorithm_(&algorithm),
      vehicle_(config_.vehicle),
      session_(config_.session)
{
    if (!config_.session.scene) {
        throw std::invalid_argument("SimulationRuntime requires a non-null scene");
    }
    {
        const PhysicalToVirtualTransform& transform = config_.virtual_frame_transform;
        if (!std::isfinite(transform.scale) || !(transform.scale > 0.0) ||
            !std::isfinite(transform.yaw_rad) || !std::isfinite(transform.offset_x_m) ||
            !std::isfinite(transform.offset_y_m)) {
            throw std::invalid_argument("invalid virtual_frame_transform");
        }
    }
    if (config_.multirate.has_value() && config_.multirate->enabled) {
        if (config_.multirate->decision_enabled && config_.multirate->decision_period_ns <= 0) {
            throw std::invalid_argument("multirate decision_period_ns must be positive");
        }
        if (config_.multirate->control_enabled && config_.multirate->control_period_ns <= 0) {
            throw std::invalid_argument("multirate control_period_ns must be positive");
        }
    }
    if (config_.algorithm_epoch_provider) {
        algorithm_epoch_ = config_.algorithm_epoch_provider();
    }
    rebuild_io();
    if (config_.mission.has_value()) {
        mission_engine_ = std::make_unique<MissionEngine>(*config_.session.scene, *config_.mission);
    }
    if (vehicle_ != nullptr) {
        Pose2D pose = session_.current_snapshot()->physical.vehicle_pose;
        vehicle_->on_reset(pose);
        session_.set_vehicle_pose(pose);
    }
    initial_virtual_pose_ = map_physical_pose_to_virtual(
        session_.current_snapshot()->physical.vehicle_pose, config_.virtual_frame_transform);
    has_last_valid_virtual_observed_ = false;
    last_valid_virtual_observed_pose_ = Pose2D{};
    if (config_.entity_dynamics.has_value()) {
        entity_engine_ = std::make_unique<EntityDynamicsEngine>(
            *config_.session.scene, *config_.entity_dynamics, session_.now_ns());
        const Pose2D physical_pose = session_.current_snapshot()->physical.vehicle_pose;
        const Pose2D virtual_pose =
            (config_.virtual_task_pose_source == VirtualTaskPoseSource::kVirtualObservedPose &&
             config_.localization_pose_policy == LocalizationPosePolicy::kInvalidDisplay)
                ? Pose2D{std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::quiet_NaN()}
                : initial_virtual_pose_;
        session_.set_entity_states(
            entity_engine_->update_step(session_.now_ns(), 0, physical_pose, virtual_pose));
    }
    for (auto& counter : async_started_counts_) {
        counter.store(0U, std::memory_order_relaxed);
    }
    task_stats_.fill(AlgorithmTaskStats{});
    current_sim_time_ns_.store(session_.now_ns());
    if (config_.sensors.has_value() && !config_.fixed_sensor_tape_provider) {
        sensor_suite_ =
            std::make_unique<SensorSuite>(*config_.sensors, *config_.session.scene, session_.rng());
        sensor_suite_->reset(session_.now_ns(), session_.current_snapshot()->physical.vehicle_pose);
    }
    if (config_.localization.has_value() && !config_.fixed_localization_tape_provider) {
        localization_pipeline_ =
            std::make_unique<LocalizationPipeline>(*config_.localization, session_.rng());
        localization_pipeline_->reset(session_.now_ns(),
                                      session_.current_snapshot()->physical.vehicle_pose);
    }
    if (config_.localization_fusion.has_value() && config_.localization_fusion->enabled) {
        localization_fusion_ = std::make_unique<LocalizationFusion>(*config_.localization_fusion);
        localization_fusion_->reset(session_.now_ns());
    }
    if (config_.collisions.has_value()) {
        collision_detector_ =
            std::make_unique<CollisionDetector>(*config_.session.scene, *config_.collisions);
    }
    if (config_.target_timing.has_value() && config_.target_timing->enabled) {
        target_timing_ = std::make_unique<TargetTimingState>(*config_.target_timing);
        target_timing_->scheduler.reset(session_.now_ns());
    }
    if (config_.multirate.has_value() && config_.multirate->enabled) {
        if (config_.multirate->decision_enabled) {
            next_decision_ns_ = session_.now_ns() + config_.multirate->decision_period_ns;
        }
        if (config_.multirate->control_enabled) {
            next_control_ns_ = session_.now_ns() + config_.multirate->control_period_ns;
        }
    }

    try {
        const AlgorithmStatus status = algorithm_->on_init();
        if (status != AlgorithmStatus::kOk) {
            init_failed_ = true;
            record_error("algorithm init failed");
        }
    } catch (std::exception const& error) {
        init_failed_ = true;
        record_error(std::string("algorithm init exception: ") + error.what());
    } catch (...) {
        init_failed_ = true;
        record_error("algorithm init exception: unknown");
    }

    if (!init_failed_ && config_.algorithm_mode == AlgorithmExecutionMode::kAsynchronousWorker) {
        worker_ = std::make_unique<Worker>(algorithm_, &async_started_counts_,
                                           &current_sim_time_ns_, host_epoch_);
    }
}

SimulationRuntime::~SimulationRuntime()
{
    if (worker_ != nullptr) {
        worker_->stop();
    }
    if (algorithm_ != nullptr && !shutdown_called_) {
        shutdown_called_ = true;
        try {
            algorithm_->on_shutdown();
        } catch (...) {
            // Destructors must not propagate algorithm exceptions.
        }
    }
}

auto SimulationRuntime::now_ns() const noexcept -> TimeNs
{
    return session_.now_ns();
}

auto SimulationRuntime::generation() const noexcept -> std::uint64_t
{
    return session_.generation();
}

auto SimulationRuntime::is_paused() const noexcept -> bool
{
    return session_.is_paused();
}

void SimulationRuntime::pause() noexcept
{
    session_.pause();
}

void SimulationRuntime::resume() noexcept
{
    session_.resume();
}

auto SimulationRuntime::current_snapshot() const noexcept -> WorldSnapshot
{
    return session_.current_snapshot();
}

auto SimulationRuntime::vehicle_model() const noexcept -> IVehicleModel const*
{
    return vehicle_;
}

auto SimulationRuntime::vehicle_calibrated() const noexcept -> bool
{
    return vehicle_ == nullptr || vehicle_->is_calibrated();
}

auto SimulationRuntime::active_vehicle_command() const noexcept
    -> std::optional<AppliedCommand> const&
{
    return active_vehicle_command_;
}

auto SimulationRuntime::mission_engine() const noexcept -> MissionEngine const*
{
    return mission_engine_.get();
}

auto SimulationRuntime::mission_events_recorded() const noexcept -> std::uint64_t
{
    return session_.current_snapshot()->virtual_world.mission_events_recorded;
}

auto SimulationRuntime::latest_sensor_output() const noexcept -> SensorSuiteOutput const*
{
    return has_sensor_output_ ? &latest_sensor_output_ : nullptr;
}

auto SimulationRuntime::latest_localization() const noexcept -> LocalizationSample const*
{
    return has_localization_ ? &latest_localization_ : nullptr;
}

auto SimulationRuntime::latest_fused_localization() const noexcept -> FusedLocalizationSample const*
{
    return has_fused_localization_ ? &latest_fused_localization_ : nullptr;
}

auto SimulationRuntime::collision_events() const noexcept
    -> std::vector<EntityCollisionEvent> const&
{
    return collision_events_;
}

auto SimulationRuntime::collision_event_count() const noexcept -> std::uint64_t
{
    return total_collision_events_;
}

auto SimulationRuntime::entity_pair_collision_events() const noexcept
    -> std::vector<EntityPairCollisionEvent> const&
{
    return entity_pair_collision_events_;
}

auto SimulationRuntime::entity_pair_collision_event_count() const noexcept -> std::uint64_t
{
    return total_entity_pair_collision_events_;
}

auto SimulationRuntime::target_timing_dropped_jobs() const noexcept -> std::uint64_t
{
    return target_timing_ ? target_timing_->scheduler.dropped_jobs() : 0U;
}

auto SimulationRuntime::is_healthy() const noexcept -> bool
{
    return !init_failed_;
}

auto SimulationRuntime::error_count() const noexcept -> std::size_t
{
    return static_cast<std::size_t>(total_errors_);
}

auto SimulationRuntime::last_error() const -> std::string
{
    return last_error_;
}

auto SimulationRuntime::submit_frame(Frame const& frame) -> FrameSubmissionResult
{
    return observation_pipeline_->submit(frame, session_.generation());
}

auto SimulationRuntime::step_physics() -> bool
{
    if (session_.is_paused()) {
        return false;
    }
    const TimeNs step_start = session_.now_ns();
    const DurationNs step_ns = config_.session.physics_step_ns;
    if (step_start > std::numeric_limits<TimeNs>::max() - step_ns) {
        record_error("simulation time overflow");
        return false;
    }
    sync_algorithm_epoch(step_start);
    current_sim_time_ns_.store(step_start);
    const TimeNs step_target = step_start + step_ns;

    // Transaction: integrate [t, t+dt) with the command effective at t, then
    // commit the resulting world state at t+dt BEFORE processing events due at t+dt.
    // Commands collected at t+dt become active only for the next interval.
    Pose2D next_pose = session_.current_snapshot()->physical.vehicle_pose;
    if (vehicle_ != nullptr) {
        vehicle_->step(step_target, step_ns, active_vehicle_command_, next_pose);
    }

    // Off-board localization measurement is sampled at the new authoritative
    // physical pose before virtual task/entity/collision judgement for this step.
    bool localization_fresh_this_step = false;
    if (config_.fixed_localization_tape_provider) {
        std::optional<LocalizationSample> tape_sample =
            config_.fixed_localization_tape_provider(step_target);
        if (tape_sample.has_value()) {
            if (tape_sample->sample_id == 0U) {
                // A fixed-tape provider may return the same held sample on
                // multiple steps; keep a stable ID for an unchanged sample
                // time instead of treating the held sample as fresh each step.
                const bool held =
                    has_localization_ && latest_localization_sample_id_ != 0U &&
                    tape_sample->sample_time_ns == latest_localization_.sample_time_ns;
                tape_sample->sample_id =
                    held ? latest_localization_sample_id_ : next_measurement_id_++;
            }
            const bool fresh = tape_sample->sample_id != latest_localization_sample_id_;
            latest_localization_ = *tape_sample;
            has_localization_ = true;
            if (fresh) {
                latest_localization_sample_id_ = tape_sample->sample_id;
                localization_fresh_this_step = true;
                MeasurementDeliveryEvent event;
                event.time_ns = tape_sample->sample_time_ns;
                event.generation = session_.generation();
                event.kind = MeasurementKind::kLocalization;
                event.device_id = "localization";
                event.sample_id = tape_sample->sample_id;
                event.localization = *tape_sample;
                emit_measurement_delivery(std::move(event));
            }
        } else {
            has_localization_ = false;
            latest_localization_ = LocalizationSample{};
        }
    } else if (localization_pipeline_ != nullptr) {
        localization_pipeline_->observe(step_target, next_pose);
        auto localization_sample = localization_pipeline_->update(step_target);
        if (localization_sample.has_value()) {
            localization_sample->sample_id = next_measurement_id_++;
            latest_localization_ = *localization_sample;
            latest_localization_sample_id_ = localization_sample->sample_id;
            has_localization_ = true;
            localization_fresh_this_step = true;
            MeasurementDeliveryEvent event;
            event.time_ns = localization_sample->sample_time_ns;
            event.generation = session_.generation();
            event.kind = MeasurementKind::kLocalization;
            event.device_id = "localization";
            event.sample_id = localization_sample->sample_id;
            event.localization = *localization_sample;
            emit_measurement_delivery(std::move(event));
        }
    }

    VirtualPoseContractState virtual_vehicle_pose;
    virtual_vehicle_pose.ground_truth_pose =
        map_physical_pose_to_virtual(next_pose, config_.virtual_frame_transform);
    Pose2D virtual_task_pose = virtual_vehicle_pose.ground_truth_pose;
    bool virtual_task_pose_valid = true;
    bool has_mapped_observed = false;
    if (has_localization_) {
        const Pose2D measured_physical{latest_localization_.x_m, latest_localization_.y_m,
                                       latest_localization_.yaw_rad};
        const Pose2D mapped_observed =
            map_physical_pose_to_virtual(measured_physical, config_.virtual_frame_transform);
        virtual_vehicle_pose.observed_pose = mapped_observed;
        virtual_vehicle_pose.has_observed_pose = true;
        virtual_vehicle_pose.observed_valid = latest_localization_.valid;
        virtual_vehicle_pose.observed_sample_time_ns = latest_localization_.sample_time_ns;
        virtual_vehicle_pose.observed_source_time_ns = latest_localization_.source_time_ns;
        if (latest_localization_.valid) {
            has_last_valid_virtual_observed_ = true;
            last_valid_virtual_observed_pose_ = mapped_observed;
        }
        has_mapped_observed = true;
    }
    if (config_.virtual_task_pose_source == VirtualTaskPoseSource::kVirtualObservedPose) {
        if (has_mapped_observed && virtual_vehicle_pose.observed_valid) {
            virtual_task_pose = virtual_vehicle_pose.observed_pose;
        } else {
            switch (config_.localization_pose_policy) {
                case LocalizationPosePolicy::kGroundTruthFallback:
                    virtual_task_pose = virtual_vehicle_pose.ground_truth_pose;
                    break;
                case LocalizationPosePolicy::kInitialPose:
                    virtual_task_pose = initial_virtual_pose_;
                    break;
                case LocalizationPosePolicy::kHoldLast:
                    virtual_task_pose = has_last_valid_virtual_observed_
                                            ? last_valid_virtual_observed_pose_
                                            : initial_virtual_pose_;
                    break;
                case LocalizationPosePolicy::kInvalidDisplay:
                    virtual_task_pose_valid = false;
                    break;
            }
        }
    }

    EntityStateUpdate entity_update;
    const WorldSnapshot before_snapshot = session_.current_snapshot();
    if (entity_engine_ != nullptr) {
        const Pose2D virtual_entity_pose = virtual_task_pose_valid
                                               ? virtual_task_pose
                                               : Pose2D{std::numeric_limits<double>::quiet_NaN(),
                                                        std::numeric_limits<double>::quiet_NaN(),
                                                        std::numeric_limits<double>::quiet_NaN()};
        entity_update =
            entity_engine_->update_step(step_target, step_ns, next_pose, virtual_entity_pose);
    } else {
        entity_update.physical_entities = before_snapshot->physical.entity_states;
        entity_update.virtual_entities = before_snapshot->virtual_world.entity_states;
    }

    std::vector<EntityCollisionEvent> new_collision_events;
    if (collision_detector_ != nullptr) {
        const double virtual_vehicle_radius =
            config_.collisions.has_value()
                ? config_.collisions->vehicle_radius_m * config_.virtual_frame_transform.scale
                : 0.0;
        if (virtual_task_pose_valid) {
            new_collision_events = collision_detector_->update(
                step_target, next_pose, virtual_task_pose, entity_update.physical_entities,
                entity_update.virtual_entities, virtual_vehicle_radius);
        } else {
            std::vector<EntityRuntimeState> hidden_virtual = entity_update.virtual_entities;
            for (auto& state : hidden_virtual) {
                state.active = false;
            }
            new_collision_events = collision_detector_->update(
                step_target, next_pose, Pose2D{}, entity_update.physical_entities, hidden_virtual,
                virtual_vehicle_radius);
        }
    }
    std::vector<EntityPairCollisionEvent> new_pair_collision_events;
    if (collision_detector_ != nullptr) {
        new_pair_collision_events = collision_detector_->update_entity_pairs(
            step_target, entity_update.physical_entities, entity_update.virtual_entities);
    }
    std::vector<MissionEvent> new_mission_events;
    std::uint64_t mission_count =
        session_.current_snapshot()->virtual_world.mission_events_recorded;
    if (mission_engine_ != nullptr) {
        // FRS-47: always advance the mission engine. Timeout and physical
        // collision rules remain valid when virtual localization is invalid;
        // the engine itself freezes/resets zone rules via virtual_pose_valid.
        new_mission_events = mission_engine_->update(
            step_target, virtual_task_pose_valid ? virtual_task_pose : Pose2D{},
            new_collision_events, virtual_task_pose_valid);
        mission_count = mission_engine_->total_events();
    }
    if (!session_.step_physics_with_state(next_pose, mission_count, entity_update,
                                          virtual_vehicle_pose)) {
        return false;
    }
    current_sim_time_ns_.store(session_.now_ns());
    if (config_.fixed_sensor_tape_provider) {
        latest_sensor_output_ = apply_fixed_sensor_tape(step_target, session_.generation());
        has_sensor_output_ = true;
        sensor_fresh_this_step_ = latest_sensor_output_.imu_fresh ||
                                  latest_sensor_output_.encoder_fresh ||
                                  latest_sensor_output_.range_fresh;
    } else if (sensor_suite_ != nullptr) {
        latest_sensor_output_ = sensor_suite_->update(session_.current_snapshot());
        assign_live_sensor_ids(latest_sensor_output_, session_.now_ns(), session_.generation());
        has_sensor_output_ = true;
        sensor_fresh_this_step_ = latest_sensor_output_.imu_fresh ||
                                  latest_sensor_output_.encoder_fresh ||
                                  latest_sensor_output_.range_fresh;
    } else {
        sensor_fresh_this_step_ = false;
    }
    if (localization_fusion_ != nullptr) {
        std::optional<LocalizationSample> fusion_localization;
        if (localization_fresh_this_step && has_localization_) {
            fusion_localization = latest_localization_;
        }
        std::optional<EncoderSample> fusion_encoder;
        std::optional<ImuSample> fusion_imu;
        if (has_sensor_output_) {
            fusion_encoder = latest_sensor_output_.encoder;
            fusion_imu = latest_sensor_output_.imu;
        }
        latest_fused_localization_ = localization_fusion_->update(
            session_.now_ns(), fusion_localization, fusion_encoder, fusion_imu);
        has_fused_localization_ = true;
    }
    for (auto const& collision : new_collision_events) {
        push_bounded(collision_events_, collision, config_.history.max_collision_events,
                     history_dropped_count_);
        ++total_collision_events_;
        if (callbacks_.on_collision) {
            callbacks_.on_collision(collision);
        }
    }
    for (auto const& pair_event : new_pair_collision_events) {
        push_bounded(entity_pair_collision_events_, pair_event,
                     config_.history.max_collision_events, history_dropped_count_);
        ++total_entity_pair_collision_events_;
        if (callbacks_.on_entity_pair_collision) {
            callbacks_.on_entity_pair_collision(pair_event);
        }
    }
    if (callbacks_.on_mission_event) {
        for (auto const& event : new_mission_events) {
            callbacks_.on_mission_event(event);
        }
    }

    const TimeNs now = session_.now_ns();
    const std::uint64_t generation = session_.generation();
    // Settle target service completions/service-grants due at/before this instant
    // BEFORE new observations/requests arriving at `now` are accepted (FRS-26).
    drain_target_timing(now);
    auto delivered = observation_pipeline_->poll_delivered(now, generation);
    for (auto& observation : delivered) {
        if (config_.history.max_observations == 0U || config_.history.max_observation_bytes == 0U) {
            ++history_dropped_count_;
        } else {
            const std::size_t incoming_bytes = observation.frame.byte_size();
            while (!delivered_observations_.empty() &&
                   (delivered_observations_.size() >= config_.history.max_observations ||
                    observation_history_bytes_ + incoming_bytes >
                        config_.history.max_observation_bytes)) {
                observation_history_bytes_ -= delivered_observations_.front().frame.byte_size();
                delivered_observations_.erase(delivered_observations_.begin());
                ++history_dropped_count_;
            }
            if (incoming_bytes <= config_.history.max_observation_bytes) {
                observation_history_bytes_ += incoming_bytes;
                // fogre-review: allow RA-002: guarded by max_observations/bytes budget
                delivered_observations_.push_back(observation);
            } else {
                ++history_dropped_count_;
            }
        }
        ++total_observations_;
        if (callbacks_.on_observation) {
            callbacks_.on_observation(observation);
        }
        if (init_failed_) {
            continue;
        }

        ObservationBundle bundle;
        bundle.session_generation = generation;
        bundle.frame = observation.frame;
        if (has_sensor_output_) {
            bundle.imu = latest_sensor_output_.imu;
            bundle.encoder = latest_sensor_output_.encoder;
            bundle.range_sensors = latest_sensor_output_.range_sensors;
        }
        if (has_localization_ && config_.expose_localization_to_algorithm) {
            bundle.localization = latest_localization_;
        }
        execute_algorithm_bundle(bundle, now, observation.frame.delivery_time_ns());
    }

    const bool delivered_frame = !delivered.empty();
    if (config_.sensor_triggered_algorithm && !delivered_frame && !init_failed_ &&
        (sensor_suite_ != nullptr || config_.fixed_sensor_tape_provider) &&
        sensor_fresh_this_step_) {
        ++sensor_triggered_algorithm_steps_;
        execute_algorithm_bundle(make_sensor_bundle(generation, AlgorithmTaskKind::kObservation),
                                 now, now);
    }
    dispatch_multirate_tasks(now, generation);

    if (config_.algorithm_mode == AlgorithmExecutionMode::kAsynchronousWorker &&
        worker_ != nullptr) {
        auto completed = worker_->take_completed();
        for (auto& item : completed) {
            const bool stale =
                item.job.generation != generation || item.job.epoch != algorithm_epoch_;
            if (stale) {
                ++stale_algorithm_results_;
            }
            ++task_stats_[task_kind_slot(item.job.observation.task_kind)].computed;
            handle_algorithm_result(item.job.observation, std::move(item.result),
                                    item.wall_duration_ns, now, stale, item.job.epoch,
                                    item.job.release_time_ns, item.job.enqueue_time_ns,
                                    item.sim_start_time_ns, item.host_start_ns, item.host_end_ns);
        }
    }

    drain_target_timing(now);
    auto effective = command_channel_->collect_effective(now);
    for (auto& command : effective) {
        if (vehicle_ != nullptr) {
            active_vehicle_command_ = command;
        }
        push_bounded(effective_commands_, command, config_.history.max_effective_commands,
                     history_dropped_count_);
        ++total_effective_commands_;
        if (callbacks_.on_effective_command) {
            callbacks_.on_effective_command(command);
        }
    }
    return true;
}

auto SimulationRuntime::advance_to(TimeNs target_ns) -> std::int64_t
{
    if (is_paused() || target_ns <= session_.now_ns()) {
        return 0;
    }
    std::int64_t steps = 0;
    const DurationNs step_ns = config_.session.physics_step_ns;
    while (target_ns - session_.now_ns() >= step_ns) {
        if (!step_physics()) {
            break;
        }
        ++steps;
    }
    return steps;
}

void SimulationRuntime::reset(TimeNs start_ns)
{
    if (worker_ != nullptr) {
        // Wait for any in-flight algorithm call before invoking lifecycle callbacks.
        worker_->discard_pending_and_wait_idle();
    }
    if (algorithm_ != nullptr && !shutdown_called_) {
        try {
            algorithm_->on_reset();
        } catch (std::exception const& error) {
            record_error(std::string("algorithm reset exception: ") + error.what());
        } catch (...) {
            record_error("algorithm reset exception: unknown");
        }
    }
    if (worker_ != nullptr) {
        (void)worker_->clear_completed();
    }

    // Release IO objects before resetting session RNG streams so no dangling
    // stream references remain alive during teardown.
    observation_pipeline_.reset();
    command_channel_.reset();
    localization_pipeline_.reset();
    localization_fusion_.reset();
    // Sensor suite holds pointers into the session RNG streams; destroy it before
    // the registry reset invalidates those stream references.
    sensor_suite_.reset();
    session_.reset(start_ns);
    rebuild_io();
    active_vehicle_command_.reset();
    if (mission_engine_ != nullptr) {
        mission_engine_->reset(start_ns);
    }
    if (vehicle_ != nullptr) {
        Pose2D pose = session_.current_snapshot()->physical.vehicle_pose;
        vehicle_->on_reset(pose);
        session_.set_vehicle_pose(pose);
    }
    initial_virtual_pose_ = map_physical_pose_to_virtual(
        session_.current_snapshot()->physical.vehicle_pose, config_.virtual_frame_transform);
    has_last_valid_virtual_observed_ = false;
    last_valid_virtual_observed_pose_ = Pose2D{};
    if (entity_engine_ != nullptr) {
        entity_engine_->reset(start_ns);
        const Pose2D physical_pose = session_.current_snapshot()->physical.vehicle_pose;
        const Pose2D virtual_pose =
            (config_.virtual_task_pose_source == VirtualTaskPoseSource::kVirtualObservedPose &&
             config_.localization_pose_policy == LocalizationPosePolicy::kInvalidDisplay)
                ? Pose2D{std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::quiet_NaN()}
                : initial_virtual_pose_;
        session_.set_entity_states(
            entity_engine_->update_step(start_ns, 0, physical_pose, virtual_pose));
    }
    if (config_.sensors.has_value() && !config_.fixed_sensor_tape_provider) {
        sensor_suite_ =
            std::make_unique<SensorSuite>(*config_.sensors, *config_.session.scene, session_.rng());
        sensor_suite_->reset(start_ns, session_.current_snapshot()->physical.vehicle_pose);
    } else {
        sensor_suite_.reset();
    }
    latest_sensor_output_ = SensorSuiteOutput{};
    has_sensor_output_ = false;
    sensor_fresh_this_step_ = false;
    latest_localization_ = LocalizationSample{};
    has_localization_ = false;
    latest_fused_localization_ = FusedLocalizationSample{};
    has_fused_localization_ = false;
    last_imu_sample_time_.reset();
    last_encoder_sample_time_.reset();
    latest_imu_sample_id_ = 0;
    latest_encoder_sample_id_ = 0;
    latest_localization_sample_id_ = 0;
    range_sample_tracks_.clear();
    if (config_.localization.has_value() && !config_.fixed_localization_tape_provider) {
        localization_pipeline_ =
            std::make_unique<LocalizationPipeline>(*config_.localization, session_.rng());
        localization_pipeline_->reset(session_.now_ns(),
                                      session_.current_snapshot()->physical.vehicle_pose);
    } else {
        localization_pipeline_.reset();
    }
    if (config_.localization_fusion.has_value() && config_.localization_fusion->enabled) {
        localization_fusion_ = std::make_unique<LocalizationFusion>(*config_.localization_fusion);
        localization_fusion_->reset(start_ns);
    } else {
        localization_fusion_.reset();
    }
    current_sim_time_ns_.store(session_.now_ns());
    if (collision_detector_ != nullptr) {
        collision_detector_->reset();
    }
    if (target_timing_ != nullptr) {
        target_timing_->pending.clear();
        target_timing_->execution_requests.clear();
        target_timing_->running_executions.clear();
        target_timing_->scheduler.reset(start_ns);
    }
    if (config_.multirate.has_value() && config_.multirate->enabled) {
        next_decision_ns_ = config_.multirate->decision_enabled
                                ? start_ns + config_.multirate->decision_period_ns
                                : 0;
        next_control_ns_ = config_.multirate->control_enabled
                               ? start_ns + config_.multirate->control_period_ns
                               : 0;
    } else {
        next_decision_ns_ = 0;
        next_control_ns_ = 0;
    }
    emergency_task_pending_ = false;
    emergency_requested_ns_ = 0;
    for (auto& counter : async_started_counts_) {
        counter.store(0U, std::memory_order_relaxed);
    }
    task_stats_.fill(AlgorithmTaskStats{});
    delivered_observations_.clear();
    observation_history_bytes_ = 0;
    collision_events_.clear();
    total_collision_events_ = 0;
    entity_pair_collision_events_.clear();
    total_entity_pair_collision_events_ = 0;
    debug_outputs_.clear();
    effective_commands_.clear();
    algorithm_timings_.clear();
    total_observations_ = 0;
    total_debug_outputs_ = 0;
    total_effective_commands_ = 0;
    total_algorithm_timings_ = 0;
    history_dropped_count_ = 0;
    submitted_command_count_ = 0;
    next_command_sequence_ = 1;
    stale_algorithm_results_ = 0;
    dropped_algorithm_jobs_ = 0;
    algorithm_epoch_ = config_.algorithm_epoch_provider ? config_.algorithm_epoch_provider() : 0U;
    control_handoffs_ = 0;
    epoch_discarded_results_ = 0;
    total_task_events_ = 0;
    sensor_triggered_algorithm_steps_ = 0;
    decision_task_steps_ = 0;
    control_task_steps_ = 0;
    emergency_task_steps_ = 0;
    sensor_fresh_this_step_ = false;
}

auto SimulationRuntime::delivered_observations() const noexcept
    -> std::vector<DeliveredObservation> const&
{
    return delivered_observations_;
}

auto SimulationRuntime::debug_outputs() const noexcept -> std::vector<DebugOutput> const&
{
    return debug_outputs_;
}

auto SimulationRuntime::effective_commands() const noexcept -> std::vector<AppliedCommand> const&
{
    return effective_commands_;
}

auto SimulationRuntime::submitted_command_count() const noexcept -> std::uint64_t
{
    return submitted_command_count_;
}

auto SimulationRuntime::delivered_observation_count() const noexcept -> std::uint64_t
{
    return total_observations_;
}

auto SimulationRuntime::debug_output_count() const noexcept -> std::uint64_t
{
    return total_debug_outputs_;
}

auto SimulationRuntime::effective_command_count() const noexcept -> std::uint64_t
{
    return total_effective_commands_;
}

auto SimulationRuntime::algorithm_timing_count() const noexcept -> std::uint64_t
{
    return total_algorithm_timings_;
}

auto SimulationRuntime::history_dropped_count() const noexcept -> std::uint64_t
{
    return history_dropped_count_;
}

void SimulationRuntime::set_event_callbacks(RuntimeEventCallbacks callbacks)
{
    callbacks_ = std::move(callbacks);
}

auto SimulationRuntime::algorithm_mode() const noexcept -> AlgorithmExecutionMode
{
    return config_.algorithm_mode;
}

auto SimulationRuntime::stale_algorithm_results() const noexcept -> std::uint64_t
{
    return stale_algorithm_results_;
}

auto SimulationRuntime::dropped_algorithm_jobs() const noexcept -> std::uint64_t
{
    return dropped_algorithm_jobs_;
}

auto SimulationRuntime::algorithm_timings() const noexcept
    -> std::vector<AlgorithmTimingRecord> const&
{
    return algorithm_timings_;
}

auto SimulationRuntime::algorithm_epoch() const noexcept -> std::uint64_t
{
    return algorithm_epoch_;
}

auto SimulationRuntime::control_handoffs() const noexcept -> std::uint64_t
{
    return control_handoffs_;
}

auto SimulationRuntime::epoch_discarded_results() const noexcept -> std::uint64_t
{
    return epoch_discarded_results_;
}

auto SimulationRuntime::sensor_triggered_algorithm_steps() const noexcept -> std::uint64_t
{
    return sensor_triggered_algorithm_steps_;
}

auto SimulationRuntime::decision_task_steps() const noexcept -> std::uint64_t
{
    return decision_task_steps_;
}

auto SimulationRuntime::control_task_steps() const noexcept -> std::uint64_t
{
    return control_task_steps_;
}

auto SimulationRuntime::emergency_task_steps() const noexcept -> std::uint64_t
{
    return emergency_task_steps_;
}

auto SimulationRuntime::algorithm_task_stats(AlgorithmTaskKind kind) const noexcept
    -> AlgorithmTaskStats
{
    const std::size_t slot = task_kind_slot(kind);
    AlgorithmTaskStats stats = task_stats_[slot];
    stats.started += async_started_counts_[slot].load(std::memory_order_relaxed);
    return stats;
}

auto SimulationRuntime::task_event_count() const noexcept -> std::uint64_t
{
    return total_task_events_;
}

void SimulationRuntime::emit_task_event(TimeNs time_ns, std::uint64_t task_id,
                                        TimeNs release_time_ns, std::uint64_t generation,
                                        AlgorithmTaskKind task_kind, AlgorithmTaskOutcome outcome)
{
    ++total_task_events_;
    if (!callbacks_.on_task_event) {
        return;
    }
    AlgorithmTaskEvent event;
    event.time_ns = time_ns;
    event.release_time_ns = release_time_ns;
    event.task_id = task_id;
    event.generation = generation;
    event.task_kind = task_kind;
    event.outcome = outcome;
    callbacks_.on_task_event(event);
}

void SimulationRuntime::emit_measurement_delivery(MeasurementDeliveryEvent event)
{
    if (!callbacks_.on_measurement_delivery) {
        return;
    }
    callbacks_.on_measurement_delivery(event);
}

void SimulationRuntime::assign_live_sensor_ids(SensorSuiteOutput& output, TimeNs now_ns,
                                               std::uint64_t generation)
{
    if (output.imu.has_value()) {
        if (!last_imu_sample_time_.has_value() ||
            output.imu->sample_time_ns != *last_imu_sample_time_ || output.imu_fresh) {
            output.imu->sample_id = next_measurement_id_++;
            last_imu_sample_time_ = output.imu->sample_time_ns;
            latest_imu_sample_id_ = output.imu->sample_id;
            MeasurementDeliveryEvent event;
            event.time_ns = output.imu->sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kImu;
            event.device_id = "imu";
            event.sample_id = output.imu->sample_id;
            event.imu = *output.imu;
            emit_measurement_delivery(std::move(event));
        } else {
            output.imu->sample_id = latest_imu_sample_id_;
        }
    }
    if (output.encoder.has_value()) {
        if (!last_encoder_sample_time_.has_value() ||
            output.encoder->sample_time_ns != *last_encoder_sample_time_ || output.encoder_fresh) {
            output.encoder->sample_id = next_measurement_id_++;
            last_encoder_sample_time_ = output.encoder->sample_time_ns;
            latest_encoder_sample_id_ = output.encoder->sample_id;
            MeasurementDeliveryEvent event;
            event.time_ns = output.encoder->sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kEncoder;
            event.device_id = "encoder";
            event.sample_id = output.encoder->sample_id;
            event.encoder = *output.encoder;
            emit_measurement_delivery(std::move(event));
        } else {
            output.encoder->sample_id = latest_encoder_sample_id_;
        }
    }
    for (auto& sample : output.range_sensors) {
        auto iter = range_sample_tracks_.find(sample.sensor_id);
        if (iter == range_sample_tracks_.end() || iter->second.second == 0U ||
            sample.sample_time_ns != iter->second.first) {
            sample.sample_id = next_measurement_id_++;
            range_sample_tracks_[sample.sensor_id] = {sample.sample_time_ns, sample.sample_id};
            MeasurementDeliveryEvent event;
            event.time_ns = sample.sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kRangeSensor;
            event.device_id = sample.sensor_id;
            event.sample_id = sample.sample_id;
            event.range_sensor = sample;
            emit_measurement_delivery(std::move(event));
        } else {
            sample.sample_id = iter->second.second;
        }
    }
    (void)now_ns;
}

auto SimulationRuntime::apply_fixed_sensor_tape(TimeNs now_ns, std::uint64_t generation)
    -> SensorSuiteOutput
{
    SensorSuiteOutput output;
    if (config_.fixed_sensor_tape_provider) {
        output = config_.fixed_sensor_tape_provider(now_ns);
    }
    output.imu_fresh = false;
    output.encoder_fresh = false;
    output.range_fresh = false;
    if (output.imu.has_value()) {
        if (output.imu->sample_id == 0U) {
            const bool held = last_imu_sample_time_.has_value() &&
                              *last_imu_sample_time_ == output.imu->sample_time_ns &&
                              latest_imu_sample_id_ != 0U;
            output.imu->sample_id = held ? latest_imu_sample_id_ : next_measurement_id_++;
        }
        if (output.imu->sample_id != latest_imu_sample_id_) {
            output.imu_fresh = true;
            latest_imu_sample_id_ = output.imu->sample_id;
            last_imu_sample_time_ = output.imu->sample_time_ns;
            MeasurementDeliveryEvent event;
            event.time_ns = output.imu->sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kImu;
            event.device_id = "imu";
            event.sample_id = output.imu->sample_id;
            event.imu = *output.imu;
            emit_measurement_delivery(std::move(event));
        }
    }
    if (output.encoder.has_value()) {
        if (output.encoder->sample_id == 0U) {
            const bool held = last_encoder_sample_time_.has_value() &&
                              *last_encoder_sample_time_ == output.encoder->sample_time_ns &&
                              latest_encoder_sample_id_ != 0U;
            output.encoder->sample_id = held ? latest_encoder_sample_id_ : next_measurement_id_++;
        }
        if (output.encoder->sample_id != latest_encoder_sample_id_) {
            output.encoder_fresh = true;
            latest_encoder_sample_id_ = output.encoder->sample_id;
            last_encoder_sample_time_ = output.encoder->sample_time_ns;
            MeasurementDeliveryEvent event;
            event.time_ns = output.encoder->sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kEncoder;
            event.device_id = "encoder";
            event.sample_id = output.encoder->sample_id;
            event.encoder = *output.encoder;
            emit_measurement_delivery(std::move(event));
        }
    }
    for (auto& sample : output.range_sensors) {
        auto iter = range_sample_tracks_.find(sample.sensor_id);
        if (sample.sample_id == 0U) {
            const bool held = iter != range_sample_tracks_.end() && iter->second.second != 0U &&
                              iter->second.first == sample.sample_time_ns;
            sample.sample_id = held ? iter->second.second : next_measurement_id_++;
        }
        const bool fresh =
            iter == range_sample_tracks_.end() || iter->second.second != sample.sample_id;
        if (fresh) {
            output.range_fresh = true;
            range_sample_tracks_[sample.sensor_id] = {sample.sample_time_ns, sample.sample_id};
            MeasurementDeliveryEvent event;
            event.time_ns = sample.sample_time_ns;
            event.generation = generation;
            event.kind = MeasurementKind::kRangeSensor;
            event.device_id = sample.sensor_id;
            event.sample_id = sample.sample_id;
            event.range_sensor = sample;
            emit_measurement_delivery(std::move(event));
        }
    }
    return output;
}

void SimulationRuntime::request_emergency_task() noexcept
{
    if (!emergency_task_pending_) {
        emergency_requested_ns_ = session_.now_ns();
    }
    emergency_task_pending_ = true;
}

auto SimulationRuntime::observation_pending_count() const noexcept -> std::size_t
{
    return observation_pipeline_ ? observation_pipeline_->pending_count() : 0U;
}

auto SimulationRuntime::observation_rejected_full_count() const noexcept -> std::uint64_t
{
    return observation_pipeline_ ? observation_pipeline_->rejected_full_count() : 0U;
}

auto SimulationRuntime::observation_dropped_count() const noexcept -> std::uint64_t
{
    return observation_pipeline_ ? observation_pipeline_->dropped_count() : 0U;
}

auto SimulationRuntime::observation_stale_rejected_count() const noexcept -> std::uint64_t
{
    return observation_pipeline_ ? observation_pipeline_->stale_rejected_count() : 0U;
}

auto SimulationRuntime::observation_stale_discarded_count() const noexcept -> std::uint64_t
{
    return observation_pipeline_ ? observation_pipeline_->stale_discarded_count() : 0U;
}

auto SimulationRuntime::observation_out_of_order_dropped_count() const noexcept -> std::uint64_t
{
    return observation_pipeline_ ? observation_pipeline_->out_of_order_dropped_count() : 0U;
}

auto SimulationRuntime::command_pending_count() const noexcept -> std::size_t
{
    return command_channel_ ? command_channel_->pending_count() : 0U;
}

auto SimulationRuntime::command_rejected_full_count() const noexcept -> std::uint64_t
{
    return command_channel_ ? command_channel_->rejected_full_count() : 0U;
}

auto SimulationRuntime::command_dropped_count() const noexcept -> std::uint64_t
{
    return command_channel_ ? command_channel_->dropped_count() : 0U;
}

auto SimulationRuntime::command_stale_rejected_count() const noexcept -> std::uint64_t
{
    return command_channel_ ? command_channel_->stale_rejected_count() : 0U;
}

auto SimulationRuntime::command_out_of_order_rejected_count() const noexcept -> std::uint64_t
{
    return command_channel_ ? command_channel_->out_of_order_rejected_count() : 0U;
}

auto SimulationRuntime::command_invalid_rejected_count() const noexcept -> std::uint64_t
{
    return command_channel_ ? command_channel_->invalid_rejected_count() : 0U;
}

void SimulationRuntime::rebuild_io()
{
    observation_pipeline_ = std::make_unique<ObservationPipeline>(
        config_.observation, session_.random_stream("observation_jitter"));
    command_channel_ = std::make_unique<CommandChannel>(
        config_.command, session_.random_stream("command_jitter"),
        session_.random_stream("speed_noise"), session_.random_stream("steering_noise"));
}

void SimulationRuntime::submit_command(AlgorithmCommandIntent const& intent, TimeNs issued_time_ns)
{
    ControlCommandDraft draft;
    draft.speed_mps = intent.speed_mps;
    draft.steering_kind = intent.steering_kind;
    draft.steering_value = intent.steering_value;
    draft.issued_time_ns = issued_time_ns;
    draft.sequence = next_command_sequence_++;
    draft.session_generation = session_.generation();

    const SubmissionResult result = command_channel_->submit(draft, session_.generation());
    if (result == SubmissionResult::kAccepted) {
        ++submitted_command_count_;
    } else if (result == SubmissionResult::kInvalidCommand) {
        record_error("invalid non-finite control command rejected");
    }
}

void SimulationRuntime::record_error(std::string message)
{
    ++total_errors_;
    last_error_ = message;
    push_bounded(errors_, message, config_.history.max_errors, history_dropped_count_);
    if (callbacks_.on_error) {
        callbacks_.on_error(last_error_);
    }
}

void SimulationRuntime::sync_algorithm_epoch(TimeNs now_ns)
{
    if (!config_.algorithm_epoch_provider) {
        return;
    }
    const std::uint64_t observed = config_.algorithm_epoch_provider();
    if (observed == algorithm_epoch_) {
        return;
    }
    algorithm_epoch_ = observed;
    ++control_handoffs_;
    // FRS-46: account for every cleared task instead of silently dropping
    // queued/computed work during an epoch handoff.
    if (worker_ != nullptr) {
        for (auto const& dropped : worker_->discard_pending()) {
            const AlgorithmTaskKind kind = dropped.observation.task_kind;
            ++task_stats_[task_kind_slot(kind)].cancelled;
            emit_task_event(now_ns, dropped.observation.task_id, dropped.release_time_ns,
                            dropped.generation, kind, AlgorithmTaskOutcome::kCancelled);
        }
        for (auto const& cleared : worker_->clear_completed()) {
            const AlgorithmTaskKind kind = cleared.job.observation.task_kind;
            ++task_stats_[task_kind_slot(kind)].computed;
            ++task_stats_[task_kind_slot(kind)].result_dropped;
            emit_task_event(now_ns, cleared.job.observation.task_id, cleared.job.release_time_ns,
                            cleared.job.generation, kind, AlgorithmTaskOutcome::kResultDropped);
        }
    }
    if (target_timing_ != nullptr) {
        for (auto const& entry : target_timing_->execution_requests) {
            auto const& request = entry.second;
            const AlgorithmTaskKind kind = request.bundle.task_kind;
            ++task_stats_[task_kind_slot(kind)].cancelled;
            emit_task_event(now_ns, request.bundle.task_id, request.release_time_ns,
                            request.bundle.session_generation, kind,
                            AlgorithmTaskOutcome::kCancelled);
        }
        for (auto const& entry : target_timing_->running_executions) {
            auto const& running = entry.second;
            const AlgorithmTaskKind kind = running.bundle.task_kind;
            ++task_stats_[task_kind_slot(kind)].result_dropped;
            emit_task_event(now_ns, running.bundle.task_id, running.release_time_ns,
                            running.bundle.session_generation, kind,
                            AlgorithmTaskOutcome::kResultDropped);
        }
        for (auto const& entry : target_timing_->pending) {
            auto const& payload = entry.second;
            const AlgorithmTaskKind kind = payload.bundle.task_kind;
            ++task_stats_[task_kind_slot(kind)].result_dropped;
            emit_task_event(now_ns, payload.bundle.task_id, payload.release_time_ns,
                            payload.bundle.session_generation, kind,
                            AlgorithmTaskOutcome::kResultDropped);
        }
        target_timing_->pending.clear();
        target_timing_->execution_requests.clear();
        target_timing_->running_executions.clear();
        target_timing_->scheduler.reset(now_ns);
    }
    if (command_channel_ != nullptr) {
        command_channel_->discard_pending();
    }
    if (config_.control_handoff == ControlHandoffBehavior::kStop) {
        if (vehicle_ != nullptr) {
            AppliedCommand stop;
            stop.steering_kind = SteeringKind::kFrontWheelRad;
            stop.command_sequence = next_command_sequence_++;
            stop.session_generation = session_.generation();
            stop.issued_time_ns = now_ns;
            stop.target_effective_time_ns = now_ns;
            stop.actual_effective_time_ns = now_ns;
            stop.original_speed_mps = 0.0;
            stop.original_steering_value = 0.0;
            stop.effective_speed_mps = 0.0;
            stop.effective_steering_value = 0.0;
            active_vehicle_command_ = stop;
        } else {
            active_vehicle_command_.reset();
        }
    }
}

auto SimulationRuntime::make_sensor_bundle(std::uint64_t generation, AlgorithmTaskKind kind) const
    -> ObservationBundle
{
    ObservationBundle bundle;
    bundle.session_generation = generation;
    bundle.task_kind = kind;
    if (has_sensor_output_) {
        bundle.imu = latest_sensor_output_.imu;
        bundle.encoder = latest_sensor_output_.encoder;
        bundle.range_sensors = latest_sensor_output_.range_sensors;
    }
    if (has_localization_ && config_.expose_localization_to_algorithm) {
        bundle.localization = latest_localization_;
    }
    return bundle;
}

void SimulationRuntime::dispatch_multirate_tasks(TimeNs now_ns, std::uint64_t generation)
{
    if (!config_.multirate.has_value() || !config_.multirate->enabled || init_failed_) {
        return;
    }
    const MultiRateScheduleConfig& schedule = *config_.multirate;
    if (emergency_task_pending_) {
        emergency_task_pending_ = false;
        const TimeNs release_ns = emergency_requested_ns_;
        if (algorithm_ != nullptr && algorithm_->accepts_task_kind(AlgorithmTaskKind::kEmergency)) {
            ++emergency_task_steps_;
            execute_algorithm_bundle(make_sensor_bundle(generation, AlgorithmTaskKind::kEmergency),
                                     now_ns, release_ns);
        }
    }
    if (schedule.decision_enabled && now_ns >= next_decision_ns_) {
        const TimeNs release_ns = next_decision_ns_;
        while (next_decision_ns_ <= now_ns &&
               next_decision_ns_ <=
                   std::numeric_limits<TimeNs>::max() - schedule.decision_period_ns) {
            next_decision_ns_ += schedule.decision_period_ns;
        }
        if (algorithm_ != nullptr && algorithm_->accepts_task_kind(AlgorithmTaskKind::kDecision)) {
            ++decision_task_steps_;
            execute_algorithm_bundle(make_sensor_bundle(generation, AlgorithmTaskKind::kDecision),
                                     now_ns, release_ns);
        }
    }
    if (schedule.control_enabled && now_ns >= next_control_ns_) {
        const TimeNs release_ns = next_control_ns_;
        while (next_control_ns_ <= now_ns &&
               next_control_ns_ <=
                   std::numeric_limits<TimeNs>::max() - schedule.control_period_ns) {
            next_control_ns_ += schedule.control_period_ns;
        }
        if (algorithm_ != nullptr && algorithm_->accepts_task_kind(AlgorithmTaskKind::kControl)) {
            ++control_task_steps_;
            execute_algorithm_bundle(make_sensor_bundle(generation, AlgorithmTaskKind::kControl),
                                     now_ns, release_ns);
        }
    }
}

void SimulationRuntime::execute_algorithm_bundle(ObservationBundle bundle, TimeNs now_ns,
                                                 TimeNs release_time_ns)
{
    bundle.task_id = next_task_id_++;
    if (bundle.session_generation == 0U) {
        bundle.session_generation = session_.generation();
    }
    if (config_.observation_input_synthesizer) {
        config_.observation_input_synthesizer(bundle, release_time_ns);
    }
    AlgorithmTaskStats& kind_stats = task_stats_[task_kind_slot(bundle.task_kind)];
    ++kind_stats.released;
    const std::uint64_t task_id = bundle.task_id;
    const std::uint64_t task_generation = bundle.session_generation;
    if (target_timing_ != nullptr && config_.target_timing.has_value() &&
        config_.target_timing->mode == TargetTimingMode::kExecutionService) {
        TimeNs deadline_ns = 0;
        if (config_.multirate.has_value() && config_.multirate->enabled) {
            if (bundle.task_kind == AlgorithmTaskKind::kDecision &&
                config_.multirate->decision_enabled &&
                release_time_ns <=
                    std::numeric_limits<TimeNs>::max() - config_.multirate->decision_period_ns) {
                deadline_ns = release_time_ns + config_.multirate->decision_period_ns;
            } else if (bundle.task_kind == AlgorithmTaskKind::kControl &&
                       config_.multirate->control_enabled &&
                       release_time_ns <= std::numeric_limits<TimeNs>::max() -
                                              config_.multirate->control_period_ns) {
                deadline_ns = release_time_ns + config_.multirate->control_period_ns;
            }
        }
        const TargetTimingSubmitResult scheduled =
            target_timing_->scheduler.submit_task(now_ns, bundle.task_kind, deadline_ns);
        if (scheduled.replaced_pending && scheduled.dropped_job_id != 0U) {
            auto it = target_timing_->execution_requests.find(scheduled.dropped_job_id);
            if (it != target_timing_->execution_requests.end()) {
                TargetTimingState::ExecutionRequest const& dropped = it->second;
                AlgorithmTaskStats& dropped_stats =
                    task_stats_[task_kind_slot(dropped.bundle.task_kind)];
                ++dropped_stats.dropped;
                if (scheduled.dropped_deadline_missed) {
                    ++dropped_stats.deadline_missed;
                }
                emit_task_event(now_ns, dropped.bundle.task_id, dropped.release_time_ns,
                                dropped.bundle.session_generation, dropped.bundle.task_kind,
                                AlgorithmTaskOutcome::kDropped);
                target_timing_->execution_requests.erase(it);
            } else {
                ++task_stats_[task_kind_slot(scheduled.dropped_task_kind)].dropped;
            }
        }
        if (!scheduled.accepted) {
            ++kind_stats.dropped;
            emit_task_event(now_ns, task_id, release_time_ns, task_generation, bundle.task_kind,
                            AlgorithmTaskOutcome::kDropped);
            return;
        }
        TargetTimingState::ExecutionRequest request;
        request.bundle = std::move(bundle);
        request.epoch = algorithm_epoch_;
        request.release_time_ns = release_time_ns;
        request.enqueue_time_ns = now_ns;
        request.deadline_ns = deadline_ns;
        target_timing_->execution_requests[scheduled.job_id] = std::move(request);
        if (scheduled.started_immediately) {
            invoke_target_execution_task(scheduled.job_id, scheduled.target_start_ns);
        }
        return;
    }
    if (config_.algorithm_mode == AlgorithmExecutionMode::kAsynchronousWorker &&
        worker_ != nullptr) {
        Worker::Job job;
        job.observation = std::move(bundle);
        job.observation_time_ns = now_ns;
        job.release_time_ns = release_time_ns;
        job.enqueue_time_ns = now_ns;
        job.generation = session_.generation();
        job.epoch = algorithm_epoch_;
        const Worker::SubmitOutcome outcome = worker_->submit(std::move(job));
        if (!outcome.accepted) {
            ++kind_stats.dropped;
            emit_task_event(now_ns, task_id, release_time_ns, task_generation, outcome.dropped_kind,
                            AlgorithmTaskOutcome::kDropped);
        } else if (outcome.replaced) {
            ++dropped_algorithm_jobs_;
            ++task_stats_[task_kind_slot(outcome.dropped_kind)].dropped;
            emit_task_event(now_ns, outcome.dropped_task_id, outcome.dropped_release_time_ns,
                            task_generation, outcome.dropped_kind, AlgorithmTaskOutcome::kDropped);
        }
        return;
    }

    ++kind_stats.started;
    const auto started = std::chrono::steady_clock::now();
    AlgorithmResult result;
    try {
        result = algorithm_->on_step(bundle, now_ns);
    } catch (std::exception const& error) {
        result = make_exception_result(bundle, std::string("algorithm exception: ") + error.what());
    } catch (...) {
        result = make_exception_result(bundle, "algorithm exception: unknown");
    }
    const auto finished = std::chrono::steady_clock::now();
    ++kind_stats.computed;
    handle_algorithm_result(bundle, std::move(result), elapsed_ns(started, finished), now_ns, false,
                            algorithm_epoch_, release_time_ns, now_ns, now_ns,
                            elapsed_ns(host_epoch_, started), elapsed_ns(host_epoch_, finished));
}

void SimulationRuntime::invoke_target_execution_task(std::uint64_t job_id, TimeNs sim_time_ns)
{
    if (target_timing_ == nullptr) {
        return;
    }
    auto request_it = target_timing_->execution_requests.find(job_id);
    if (request_it == target_timing_->execution_requests.end()) {
        return;
    }
    TargetTimingState::ExecutionRequest request = std::move(request_it->second);
    target_timing_->execution_requests.erase(request_it);
    const std::size_t task_slot = task_kind_slot(request.bundle.task_kind);
    ++task_stats_[task_slot].started;

    const auto started = std::chrono::steady_clock::now();
    AlgorithmResult result;
    try {
        result = algorithm_->on_step(request.bundle, sim_time_ns);
    } catch (std::exception const& error) {
        result = make_exception_result(request.bundle,
                                       std::string("algorithm exception: ") + error.what());
    } catch (...) {
        result = make_exception_result(request.bundle, "algorithm exception: unknown");
    }
    const auto finished = std::chrono::steady_clock::now();
    ++task_stats_[task_slot].computed;

    TargetTimingState::RunningExecution running;
    running.bundle = std::move(request.bundle);
    running.result = std::move(result);
    running.wall_duration_ns = elapsed_ns(started, finished);
    running.epoch = request.epoch;
    running.release_time_ns = request.release_time_ns;
    running.enqueue_time_ns = request.enqueue_time_ns;
    running.start_time_ns = sim_time_ns;
    running.host_execution_start_ns = elapsed_ns(host_epoch_, started);
    running.host_execution_end_ns = elapsed_ns(host_epoch_, finished);
    target_timing_->running_executions[job_id] = std::move(running);
}

void SimulationRuntime::process_target_execution(TimeNs now_ns)
{
    if (target_timing_ == nullptr) {
        return;
    }
    while (true) {
        const std::optional<TargetTimingEvent> event =
            target_timing_->scheduler.process_next(now_ns);
        if (!event.has_value()) {
            break;
        }
        if (event->kind == TargetTimingEventKind::kServiceStart) {
            invoke_target_execution_task(event->job_id, event->target_start_ns);
            continue;
        }
        auto it = target_timing_->running_executions.find(event->job_id);
        if (it == target_timing_->running_executions.end()) {
            continue;
        }
        TargetTimingState::RunningExecution running = std::move(it->second);
        target_timing_->running_executions.erase(it);
        bool stale = running.bundle.session_generation != session_.generation();
        if (running.epoch != algorithm_epoch_) {
            ++epoch_discarded_results_;
            stale = true;
        }
        if (stale) {
            ++stale_algorithm_results_;
        }
        const DurationNs service_time =
            config_.target_timing.has_value()
                ? config_.target_timing->service_time_for(running.bundle.task_kind)
                : 0;
        const bool realtime_miss =
            config_.target_timing.has_value() && config_.target_timing->realtime &&
            running.wall_duration_ns > static_cast<std::uint64_t>(service_time);
        const bool deadline_missed = event->deadline_missed || realtime_miss;
        const bool late_dropped =
            deadline_missed && config_.target_timing.has_value() &&
            config_.target_timing->late_result_policy == TargetLateResultPolicy::kDrop;
        const TargetTimingCompletion completion{event->job_id,           event->target_start_ns,
                                                event->target_finish_ns, event->task_kind,
                                                running.release_time_ns, event->deadline_ns,
                                                deadline_missed};
        apply_algorithm_result(running.bundle, std::move(running.result), running.wall_duration_ns,
                               now_ns, stale || late_dropped, completion, deadline_missed,
                               running.release_time_ns, running.enqueue_time_ns,
                               running.start_time_ns, running.host_execution_start_ns,
                               running.host_execution_end_ns);
    }
}

void SimulationRuntime::handle_algorithm_result(
    ObservationBundle const& bundle, AlgorithmResult result, std::uint64_t wall_duration_ns,
    TimeNs result_ready_time_ns, bool stale, std::uint64_t epoch, TimeNs release_time_ns,
    TimeNs enqueue_time_ns, TimeNs start_time_ns,
    std::optional<std::uint64_t> host_execution_start_ns,
    std::optional<std::uint64_t> host_execution_end_ns)
{
    const bool epoch_stale = epoch != algorithm_epoch_;
    if (epoch_stale) {
        ++epoch_discarded_results_;
    }
    const bool effective_stale = stale || epoch_stale;
    if (target_timing_ == nullptr || !config_.target_timing.has_value() ||
        config_.target_timing->mode != TargetTimingMode::kResultLatency) {
        apply_algorithm_result(bundle, std::move(result), wall_duration_ns, result_ready_time_ns,
                               effective_stale, {}, false, release_time_ns, enqueue_time_ns,
                               start_time_ns, host_execution_start_ns, host_execution_end_ns);
        return;
    }
    // Stale/old-epoch results are isolated before they can occupy the target
    // service queue or replace a newer pending result (FRS-32).
    if (effective_stale) {
        apply_algorithm_result(bundle, std::move(result), wall_duration_ns, result_ready_time_ns,
                               true, {}, false, release_time_ns, enqueue_time_ns, start_time_ns,
                               host_execution_start_ns, host_execution_end_ns);
        return;
    }
    const TargetTimingSubmitResult scheduled =
        target_timing_->scheduler.submit(result_ready_time_ns, bundle.task_kind);
    if (scheduled.replaced_pending && scheduled.dropped_job_id != 0U) {
        auto it = target_timing_->pending.find(scheduled.dropped_job_id);
        if (it != target_timing_->pending.end()) {
            TargetTimingState::PendingResult const& dropped = it->second;
            ++task_stats_[task_kind_slot(dropped.bundle.task_kind)].result_dropped;
            emit_task_event(result_ready_time_ns, dropped.bundle.task_id, dropped.release_time_ns,
                            dropped.bundle.session_generation, dropped.bundle.task_kind,
                            AlgorithmTaskOutcome::kResultDropped);
            target_timing_->pending.erase(it);
        } else {
            ++task_stats_[task_kind_slot(scheduled.dropped_task_kind)].result_dropped;
        }
    }
    TargetTimingState::PendingResult payload;
    payload.bundle = bundle;
    payload.result = std::move(result);
    payload.wall_duration_ns = wall_duration_ns;
    payload.stale = false;
    payload.epoch = epoch;
    payload.release_time_ns = release_time_ns;
    payload.enqueue_time_ns = enqueue_time_ns;
    payload.start_time_ns = start_time_ns;
    payload.host_execution_start_ns = host_execution_start_ns;
    payload.host_execution_end_ns = host_execution_end_ns;
    target_timing_->pending[scheduled.job_id] = std::move(payload);
}

void SimulationRuntime::drain_target_timing(TimeNs now_ns)
{
    if (target_timing_ == nullptr) {
        return;
    }
    if (!config_.target_timing.has_value() ||
        config_.target_timing->mode == TargetTimingMode::kExecutionService) {
        process_target_execution(now_ns);
        return;
    }
    const std::vector<TargetTimingCompletion> completions = target_timing_->scheduler.poll(now_ns);
    for (auto const& completion : completions) {
        auto it = target_timing_->pending.find(completion.job_id);
        if (it == target_timing_->pending.end()) {
            continue;
        }
        TargetTimingState::PendingResult payload = std::move(it->second);
        target_timing_->pending.erase(it);
        bool stale = payload.stale;
        if (payload.epoch != algorithm_epoch_) {
            ++epoch_discarded_results_;
            stale = true;
        }
        if (stale) {
            ++stale_algorithm_results_;
        }
        const DurationNs service_time =
            config_.target_timing.has_value()
                ? config_.target_timing->service_time_for(payload.bundle.task_kind)
                : 0;
        const bool realtime_miss =
            config_.target_timing.has_value() && config_.target_timing->realtime &&
            payload.wall_duration_ns > static_cast<std::uint64_t>(service_time);
        const bool deadline_missed = completion.deadline_missed || realtime_miss;
        const bool late_dropped =
            deadline_missed && config_.target_timing.has_value() &&
            config_.target_timing->late_result_policy == TargetLateResultPolicy::kDrop;
        apply_algorithm_result(payload.bundle, std::move(payload.result), payload.wall_duration_ns,
                               now_ns, stale || late_dropped, completion, deadline_missed,
                               payload.release_time_ns, payload.enqueue_time_ns,
                               payload.start_time_ns, payload.host_execution_start_ns,
                               payload.host_execution_end_ns);
    }
}

void SimulationRuntime::apply_algorithm_result(
    ObservationBundle const& bundle, AlgorithmResult result, std::uint64_t wall_duration_ns,
    TimeNs application_time_ns, bool stale, std::optional<TargetTimingCompletion> target_timing,
    bool target_deadline_missed, TimeNs release_time_ns, TimeNs enqueue_time_ns,
    TimeNs start_time_ns, std::optional<std::uint64_t> host_execution_start_ns,
    std::optional<std::uint64_t> host_execution_end_ns)
{
    AlgorithmTaskStats& kind_stats = task_stats_[task_kind_slot(bundle.task_kind)];
    if (stale) {
        ++kind_stats.result_dropped;
    } else {
        ++kind_stats.delivered;
        ++kind_stats.completed;
    }
    if (target_deadline_missed) {
        ++kind_stats.deadline_missed;
    }
    const bool delivery_deadline_missed = target_timing.has_value() &&
                                          target_timing->deadline_ns != 0 &&
                                          application_time_ns > target_timing->deadline_ns;
    if (delivery_deadline_missed) {
        ++kind_stats.delivery_deadline_missed;
    }
    emit_task_event(
        application_time_ns, bundle.task_id, release_time_ns, bundle.session_generation,
        bundle.task_kind,
        stale ? AlgorithmTaskOutcome::kResultDropped : AlgorithmTaskOutcome::kDelivered);
    AlgorithmTimingRecord timing;
    timing.task_id = bundle.task_id;
    timing.task_kind = bundle.task_kind;
    timing.release_time_ns = release_time_ns;
    timing.enqueue_time_ns = enqueue_time_ns;
    timing.start_time_ns = start_time_ns;
    timing.host_execution_start_ns = host_execution_start_ns;
    timing.host_execution_end_ns = host_execution_end_ns;
    timing.imu_sample_id = bundle.imu.has_value() ? bundle.imu->sample_id : 0U;
    timing.encoder_sample_id = bundle.encoder.has_value() ? bundle.encoder->sample_id : 0U;
    timing.localization_sample_id =
        bundle.localization.has_value() ? bundle.localization->sample_id : 0U;
    timing.range_sample_ids.reserve(bundle.range_sensors.size());
    for (const auto& range : bundle.range_sensors) {
        timing.range_sample_ids.push_back(range.sample_id);
    }
    timing.delivery_deadline_missed = delivery_deadline_missed;
    if (bundle.frame) {
        timing.frame_id = bundle.frame->frame_id();
        timing.observation_time_ns = bundle.frame->delivery_time_ns();
    } else {
        timing.observation_time_ns = release_time_ns;
    }
    timing.generation = bundle.session_generation;
    timing.application_time_ns = application_time_ns;
    timing.wall_duration_ns = wall_duration_ns;
    timing.applied = !stale;
    if (target_timing.has_value()) {
        timing.target_start_time_ns = target_timing->target_start_ns;
        timing.target_completion_time_ns = target_timing->target_finish_ns;
        if (config_.target_timing.has_value()) {
            timing.target_service_time_ns =
                config_.target_timing->service_time_for(bundle.task_kind);
        }
        timing.target_deadline_missed = target_deadline_missed;
    }
    push_bounded(algorithm_timings_, timing, config_.history.max_algorithm_timings,
                 history_dropped_count_);
    ++total_algorithm_timings_;
    if (callbacks_.on_algorithm_timing) {
        callbacks_.on_algorithm_timing(timing);
    }

    if (stale) {
        return;
    }

    if (result.debug.session_generation == 0U) {
        result.debug.session_generation = bundle.session_generation;
    }

    auto record_debug = [&](DebugOutput const& debug) {
        push_bounded(debug_outputs_, debug, config_.history.max_debug_outputs,
                     history_dropped_count_);
        ++total_debug_outputs_;
        if (callbacks_.on_debug_output) {
            callbacks_.on_debug_output(debug);
        }
    };

    if (result.status == AlgorithmStatus::kOk) {
        record_debug(result.debug);
        if (result.command) {
            submit_command(*result.command, application_time_ns);
        }
        return;
    }

    std::string error_message = "algorithm returned error status";
    for (auto it = result.debug.texts.rbegin(); it != result.debug.texts.rend(); ++it) {
        if (it->rfind("algorithm exception:", 0) == 0) {
            error_message = *it;
            break;
        }
    }
    record_error(std::move(error_message));
    record_debug(result.debug);
}

}  // namespace fogrescue::core
