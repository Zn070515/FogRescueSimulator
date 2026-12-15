#include "fogrescue/core/runtime.hpp"

#include <chrono>
#include <condition_variable>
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
        std::uint64_t generation = 0;
        std::uint64_t epoch = 0;
    };

    struct Completed
    {
        Job job;
        AlgorithmResult result;
        std::uint64_t wall_duration_ns = 0;
    };

    explicit Worker(IAlgorithm* algorithm) : algorithm_(algorithm), thread_(&Worker::run, this) {}

    ~Worker()
    {
        stop();
    }

    Worker(Worker const&) = delete;
    auto operator=(Worker const&) -> Worker& = delete;
    Worker(Worker&&) = delete;
    auto operator=(Worker&&) -> Worker& = delete;

    /// Stores a job in the single pending slot (latest-wins).
    /// Returns true when an older pending job was replaced/dropped.
    auto submit(Job job) -> bool
    {
        bool replaced = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return false;
            }
            replaced = pending_.has_value();
            pending_ = std::move(job);
        }
        cv_.notify_one();
        return replaced;
    }

    auto take_completed() -> std::vector<Completed>
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Completed> out;
        out.swap(completed_);
        return out;
    }

    void clear_completed()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        completed_.clear();
    }

    void discard_pending()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_.reset();
    }

    /// Drops pending work and blocks until the in-flight algorithm call (if any)
    /// has finished. Used by reset() before invoking on_reset on the main thread.
    void discard_pending_and_wait_idle()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        pending_.reset();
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
            pending_.reset();
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

   private:
    void run()
    {
        while (true) {
            std::optional<Job> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stop_ || pending_.has_value(); });
                if (stop_ || !pending_.has_value()) {
                    return;
                }
                job = std::move(pending_.value());
                pending_.reset();
                busy_ = true;
            }

            const auto started = std::chrono::steady_clock::now();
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

            {
                std::lock_guard<std::mutex> lock(mutex_);
                busy_ = false;
                if (!stop_) {
                    completed_.push_back(
                        Completed{std::move(*job), std::move(result), wall_duration_ns});
                }
                idle_cv_.notify_all();
            }
        }
    }

    IAlgorithm* algorithm_ = nullptr;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    std::optional<Job> pending_;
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
    };

    explicit TargetTimingState(TargetTimingConfig config) : scheduler(config) {}

    TargetTimingScheduler scheduler;
    std::map<std::uint64_t, PendingResult> pending;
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
    if (config_.algorithm_epoch_provider) {
        algorithm_epoch_ = config_.algorithm_epoch_provider();
    }
    rebuild_io();
    if (config_.mission.has_value()) {
        mission_engine_ = std::make_unique<MissionEngine>(*config_.session.scene, *config_.mission);
    }
    if (config_.entity_dynamics.has_value()) {
        entity_engine_ = std::make_unique<EntityDynamicsEngine>(
            *config_.session.scene, *config_.entity_dynamics, session_.now_ns());
        session_.set_entity_states(entity_engine_->update(session_.now_ns()));
    }
    if (config_.sensors.has_value()) {
        sensor_suite_ =
            std::make_unique<SensorSuite>(*config_.sensors, *config_.session.scene, session_.rng());
        sensor_suite_->reset(session_.now_ns());
    }
    if (vehicle_ != nullptr) {
        Pose2D pose = session_.current_snapshot()->physical.vehicle_pose;
        vehicle_->on_reset(pose);
        session_.set_vehicle_pose(pose);
    }
    if (config_.localization.has_value()) {
        localization_pipeline_ =
            std::make_unique<LocalizationPipeline>(*config_.localization, session_.rng());
        localization_pipeline_->reset(session_.now_ns(),
                                      session_.current_snapshot()->physical.vehicle_pose);
    }
    if (config_.collisions.has_value()) {
        collision_detector_ =
            std::make_unique<CollisionDetector>(*config_.session.scene, *config_.collisions);
    }
    if (config_.target_timing.has_value() && config_.target_timing->enabled) {
        target_timing_ = std::make_unique<TargetTimingState>(*config_.target_timing);
        target_timing_->scheduler.reset(session_.now_ns());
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
        worker_ = std::make_unique<Worker>(algorithm_);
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

auto SimulationRuntime::collision_events() const noexcept
    -> std::vector<EntityCollisionEvent> const&
{
    return collision_events_;
}

auto SimulationRuntime::collision_event_count() const noexcept -> std::uint64_t
{
    return total_collision_events_;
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
    const TimeNs step_target = step_start + step_ns;

    // Transaction: integrate [t, t+dt) with the command effective at t, then
    // commit the resulting world state at t+dt BEFORE processing events due at t+dt.
    // Commands collected at t+dt become active only for the next interval.
    Pose2D next_pose = session_.current_snapshot()->physical.vehicle_pose;
    if (vehicle_ != nullptr) {
        vehicle_->step(step_target, step_ns, active_vehicle_command_, next_pose);
    }
    EntityStateUpdate entity_update;
    const WorldSnapshot before_snapshot = session_.current_snapshot();
    if (entity_engine_ != nullptr) {
        entity_update = entity_engine_->update(step_target);
    } else {
        entity_update.physical_entities = before_snapshot->physical.entity_states;
        entity_update.virtual_entities = before_snapshot->virtual_world.entity_states;
    }
    std::vector<EntityCollisionEvent> new_collision_events;
    if (collision_detector_ != nullptr) {
        new_collision_events =
            collision_detector_->update(step_target, next_pose, entity_update.physical_entities,
                                        entity_update.virtual_entities);
    }
    std::vector<MissionEvent> new_mission_events;
    std::uint64_t mission_count =
        session_.current_snapshot()->virtual_world.mission_events_recorded;
    if (mission_engine_ != nullptr) {
        new_mission_events = mission_engine_->update(step_target, next_pose, new_collision_events);
        mission_count = mission_engine_->total_events();
    }
    if (vehicle_ != nullptr || mission_engine_ != nullptr || entity_engine_ != nullptr) {
        if (!session_.step_physics_with_state(next_pose, mission_count, entity_update)) {
            return false;
        }
    } else if (!session_.step_physics()) {
        return false;
    }
    if (sensor_suite_ != nullptr) {
        latest_sensor_output_ = sensor_suite_->update(session_.current_snapshot());
        has_sensor_output_ = true;
        sensor_fresh_this_step_ = latest_sensor_output_.imu_fresh ||
                                  latest_sensor_output_.encoder_fresh ||
                                  latest_sensor_output_.range_fresh;
    } else {
        sensor_fresh_this_step_ = false;
    }
    if (localization_pipeline_ != nullptr) {
        const WorldSnapshot snapshot = session_.current_snapshot();
        const TimeNs sample_time = snapshot->simulation_time_ns;
        localization_pipeline_->observe(sample_time, snapshot->physical.vehicle_pose);
        auto localization_sample = localization_pipeline_->update(sample_time);
        if (localization_sample.has_value()) {
            latest_localization_ = *localization_sample;
            has_localization_ = true;
        }
    }
    for (auto const& collision : new_collision_events) {
        push_bounded(collision_events_, collision, config_.history.max_collision_events,
                     history_dropped_count_);
        ++total_collision_events_;
        if (callbacks_.on_collision) {
            callbacks_.on_collision(collision);
        }
    }
    if (callbacks_.on_mission_event) {
        for (auto const& event : new_mission_events) {
            callbacks_.on_mission_event(event);
        }
    }

    const TimeNs now = session_.now_ns();
    const std::uint64_t generation = session_.generation();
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
        execute_algorithm_bundle(bundle, now);
    }

    const bool delivered_frame = !delivered.empty();
    if (config_.sensor_triggered_algorithm && !delivered_frame && !init_failed_ &&
        sensor_suite_ != nullptr && sensor_fresh_this_step_) {
        ObservationBundle bundle;
        bundle.session_generation = generation;
        if (has_sensor_output_) {
            bundle.imu = latest_sensor_output_.imu;
            bundle.encoder = latest_sensor_output_.encoder;
            bundle.range_sensors = latest_sensor_output_.range_sensors;
        }
        if (has_localization_ && config_.expose_localization_to_algorithm) {
            bundle.localization = latest_localization_;
        }
        ++sensor_triggered_algorithm_steps_;
        execute_algorithm_bundle(bundle, now);
    }

    if (config_.algorithm_mode == AlgorithmExecutionMode::kAsynchronousWorker &&
        worker_ != nullptr) {
        auto completed = worker_->take_completed();
        for (auto& item : completed) {
            bool stale = item.job.generation != generation;
            if (item.job.epoch != algorithm_epoch_) {
                ++epoch_discarded_results_;
                stale = true;
            }
            if (stale) {
                ++stale_algorithm_results_;
            }
            handle_algorithm_result(item.job.observation, std::move(item.result),
                                    item.wall_duration_ns, now, stale, item.job.epoch);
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
        worker_->clear_completed();
    }

    // Release IO objects before resetting session RNG streams so no dangling
    // stream references remain alive during teardown.
    observation_pipeline_.reset();
    command_channel_.reset();
    localization_pipeline_.reset();
    // Sensor suite holds pointers into the session RNG streams; destroy it before
    // the registry reset invalidates those stream references.
    sensor_suite_.reset();
    session_.reset(start_ns);
    rebuild_io();
    active_vehicle_command_.reset();
    if (mission_engine_ != nullptr) {
        mission_engine_->reset(start_ns);
    }
    if (entity_engine_ != nullptr) {
        entity_engine_->reset(start_ns);
        session_.set_entity_states(entity_engine_->update(start_ns));
    }
    if (config_.sensors.has_value()) {
        sensor_suite_ =
            std::make_unique<SensorSuite>(*config_.sensors, *config_.session.scene, session_.rng());
        sensor_suite_->reset(start_ns);
    } else {
        sensor_suite_.reset();
    }
    latest_sensor_output_ = SensorSuiteOutput{};
    has_sensor_output_ = false;
    latest_localization_ = LocalizationSample{};
    has_localization_ = false;
    if (vehicle_ != nullptr) {
        Pose2D pose = session_.current_snapshot()->physical.vehicle_pose;
        vehicle_->on_reset(pose);
        session_.set_vehicle_pose(pose);
    }
    if (config_.localization.has_value()) {
        localization_pipeline_ =
            std::make_unique<LocalizationPipeline>(*config_.localization, session_.rng());
        localization_pipeline_->reset(session_.now_ns(),
                                      session_.current_snapshot()->physical.vehicle_pose);
    }
    if (collision_detector_ != nullptr) {
        collision_detector_->reset();
    }
    if (target_timing_ != nullptr) {
        target_timing_->pending.clear();
        target_timing_->scheduler.reset(start_ns);
    }
    delivered_observations_.clear();
    observation_history_bytes_ = 0;
    collision_events_.clear();
    total_collision_events_ = 0;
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
    sensor_triggered_algorithm_steps_ = 0;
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
    if (worker_ != nullptr) {
        worker_->discard_pending();
        worker_->clear_completed();
    }
    if (target_timing_ != nullptr) {
        target_timing_->pending.clear();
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

void SimulationRuntime::execute_algorithm_bundle(ObservationBundle const& bundle, TimeNs now_ns)
{
    if (config_.algorithm_mode == AlgorithmExecutionMode::kAsynchronousWorker &&
        worker_ != nullptr) {
        Worker::Job job;
        job.observation = bundle;
        job.observation_time_ns = now_ns;
        job.generation = session_.generation();
        job.epoch = algorithm_epoch_;
        if (worker_->submit(std::move(job))) {
            ++dropped_algorithm_jobs_;
        }
        return;
    }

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
    handle_algorithm_result(bundle, std::move(result), elapsed_ns(started, finished), now_ns, false,
                            algorithm_epoch_);
}

void SimulationRuntime::handle_algorithm_result(ObservationBundle const& bundle,
                                                AlgorithmResult result,
                                                std::uint64_t wall_duration_ns,
                                                TimeNs result_ready_time_ns, bool stale,
                                                std::uint64_t epoch)
{
    if (target_timing_ == nullptr) {
        apply_algorithm_result(bundle, std::move(result), wall_duration_ns, result_ready_time_ns,
                               stale);
        return;
    }
    const TargetTimingSubmitResult scheduled =
        target_timing_->scheduler.submit(result_ready_time_ns);
    if (scheduled.replaced_pending && scheduled.dropped_job_id != 0U) {
        target_timing_->pending.erase(scheduled.dropped_job_id);
    }
    TargetTimingState::PendingResult payload;
    payload.bundle = bundle;
    payload.result = std::move(result);
    payload.wall_duration_ns = wall_duration_ns;
    payload.stale = stale;
    payload.epoch = epoch;
    target_timing_->pending[scheduled.job_id] = std::move(payload);
}

void SimulationRuntime::drain_target_timing(TimeNs now_ns)
{
    if (target_timing_ == nullptr) {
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
        const bool deadline_missed =
            config_.target_timing.has_value() && config_.target_timing->realtime &&
            payload.wall_duration_ns >
                static_cast<std::uint64_t>(config_.target_timing->service_time_ns);
        apply_algorithm_result(payload.bundle, std::move(payload.result), payload.wall_duration_ns,
                               now_ns, stale, completion, deadline_missed);
    }
}

void SimulationRuntime::apply_algorithm_result(ObservationBundle const& bundle,
                                               AlgorithmResult result,
                                               std::uint64_t wall_duration_ns,
                                               TimeNs application_time_ns, bool stale,
                                               std::optional<TargetTimingCompletion> target_timing,
                                               bool target_deadline_missed)
{
    AlgorithmTimingRecord timing;
    if (bundle.frame) {
        timing.frame_id = bundle.frame->frame_id();
        timing.observation_time_ns = bundle.frame->delivery_time_ns();
    } else {
        timing.observation_time_ns = application_time_ns;
    }
    timing.generation = bundle.session_generation;
    timing.application_time_ns = application_time_ns;
    timing.wall_duration_ns = wall_duration_ns;
    timing.applied = !stale;
    if (target_timing.has_value()) {
        timing.target_start_time_ns = target_timing->target_start_ns;
        timing.target_completion_time_ns = target_timing->target_finish_ns;
        if (config_.target_timing.has_value()) {
            timing.target_service_time_ns = config_.target_timing->service_time_ns;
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
