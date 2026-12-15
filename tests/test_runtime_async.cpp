// W2/W3 async algorithm execution: non-blocking worker, latest-wins pending
// slot, generation-safe reset, pause isolation and timing records.
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/runtime.hpp"

using fogrescue::core::AlgorithmCommandIntent;
using fogrescue::core::AlgorithmExecutionMode;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;
using fogrescue::core::TimeNs;

namespace {

struct BlockingAsyncAlgorithm : IAlgorithm
{
    std::mutex mutex;
    std::condition_variable cv;
    bool release_steps = false;
    int init_count = 0;
    int started = 0;
    int completed = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    std::vector<std::uint64_t> processed_frame_ids;

    auto on_init() -> AlgorithmStatus override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++init_count;
        return AlgorithmStatus::kOk;
    }

    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        const std::uint64_t frame_id = observation.frame ? observation.frame->frame_id() : 0U;
        {
            std::unique_lock<std::mutex> lock(mutex);
            ++started;
            cv.notify_all();
            cv.wait(lock, [this] { return release_steps; });
        }
        AlgorithmResult result;
        if (observation.frame) {
            result.debug = fogrescue::core::make_debug_output(*observation.frame);
        }
        char text[64] = {};
        std::snprintf(text, sizeof(text), "async frame=%llu",
                      static_cast<unsigned long long>(frame_id));
        result.debug.texts.push_back(text);

        AlgorithmCommandIntent command;
        command.speed_mps = static_cast<double>(frame_id) * 0.1;
        command.steering_kind = SteeringKind::kFrontWheelRad;
        command.steering_value = static_cast<double>(frame_id) * 0.01;
        result.command = command;

        {
            std::lock_guard<std::mutex> lock(mutex);
            processed_frame_ids.push_back(frame_id);
            ++completed;
            cv.notify_all();
        }
        return result;
    }

    void on_reset() override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++reset_count;
    }

    void on_shutdown() override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++shutdown_count;
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(mutex);
        release_steps = true;
        cv.notify_all();
    }

    bool wait_started(int target)
    {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(2), [&] { return started >= target; });
    }

    bool wait_completed(int target)
    {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, std::chrono::seconds(2), [&] { return completed >= target; });
    }
};

Frame make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture)
{
    return Frame(1, frame_id, generation, capture, capture, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kGray8, std::vector<std::uint8_t>{1, 2, 3, 4});
}

RuntimeConfig async_config(std::shared_ptr<SceneDefinition> const& scene)
{
    RuntimeConfig config;
    config.session.scene = scene;
    config.observation.base_delay_ns = 0;
    config.command.base_delay_ns = 0;
    config.algorithm_mode = AlgorithmExecutionMode::kAsynchronousWorker;
    return config;
}

}  // namespace

int main()
{
    auto scene = std::make_shared<SceneDefinition>();

    // Non-blocking worker, latest-wins pending replacement and timing records.
    {
        BlockingAsyncAlgorithm algorithm;
        {
            SimulationRuntime runtime(async_config(scene), algorithm);
            FOGRE_CHECK(runtime.algorithm_mode() == AlgorithmExecutionMode::kAsynchronousWorker);
            FOGRE_CHECK(algorithm.init_count == 1);
            FOGRE_CHECK(runtime.is_healthy());

            FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());  // 2.5 ms: frame 1 delivered to worker
            FOGRE_CHECK(algorithm.wait_started(1));
            FOGRE_CHECK(runtime.now_ns() == 2'500'000);

            // Main simulation keeps advancing while the algorithm is blocked.
            FOGRE_CHECK(runtime.step_physics());  // 5 ms
            FOGRE_CHECK(runtime.step_physics());  // 7.5 ms
            FOGRE_CHECK(runtime.debug_outputs().empty());
            FOGRE_CHECK(runtime.effective_commands().empty());
            FOGRE_CHECK(runtime.algorithm_timings().empty());

            // Frames 2 and 3 are delivered while worker is busy; frame 2 is dropped by latest-wins.
            FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, runtime.now_ns())) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());  // 10 ms: frame 2 pending
            FOGRE_CHECK(runtime.submit_frame(make_frame(3, 1, runtime.now_ns())) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());  // 12.5 ms: frame 3 replaces pending frame 2
            FOGRE_CHECK(runtime.dropped_algorithm_jobs() == 1);

            algorithm.release();
            FOGRE_CHECK(algorithm.wait_completed(2));
            for (int i = 0; i < 100 && runtime.effective_commands().size() < 2; ++i) {
                FOGRE_CHECK(runtime.step_physics());
            }

            FOGRE_CHECK(runtime.debug_outputs().size() == 2);
            FOGRE_CHECK(runtime.effective_commands().size() == 2);
            if (runtime.effective_commands().size() == 2) {
                FOGRE_CHECK_NEAR(runtime.effective_commands()[0].original_speed_mps, 0.1, 1e-9);
                FOGRE_CHECK_NEAR(runtime.effective_commands()[1].original_speed_mps, 0.3, 1e-9);
                FOGRE_CHECK(runtime.effective_commands()[1].steering_kind ==
                            SteeringKind::kFrontWheelRad);
                FOGRE_CHECK(runtime.effective_commands()[1].session_generation == 1);
            }
            FOGRE_CHECK(algorithm.processed_frame_ids.size() == 2);
            if (algorithm.processed_frame_ids.size() == 2) {
                FOGRE_CHECK(algorithm.processed_frame_ids[0] == 1);
                FOGRE_CHECK(algorithm.processed_frame_ids[1] == 3);
            }
            FOGRE_CHECK(runtime.algorithm_timings().size() == 2);
            if (runtime.algorithm_timings().size() == 2) {
                FOGRE_CHECK(runtime.algorithm_timings()[0].frame_id == 1);
                FOGRE_CHECK(runtime.algorithm_timings()[0].observation_time_ns == 2'500'000);
                FOGRE_CHECK(runtime.algorithm_timings()[0].applied);
                FOGRE_CHECK(runtime.algorithm_timings()[1].frame_id == 3);
                FOGRE_CHECK(runtime.algorithm_timings()[1].applied);
                FOGRE_CHECK(runtime.algorithm_timings()[1].observation_time_ns == 12'500'000);
            }
            FOGRE_CHECK(runtime.error_count() == 0);
        }
        FOGRE_CHECK(algorithm.shutdown_count == 1);
    }

    // reset() waits for an in-flight worker call, discards its result, clears logs
    // and lets new-generation frames run on the same worker.
    {
        BlockingAsyncAlgorithm algorithm;
        {
            SimulationRuntime runtime(async_config(scene), algorithm);
            FOGRE_CHECK(runtime.submit_frame(make_frame(10, 1, 0)) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(algorithm.wait_started(1));

            std::thread reset_thread([&] { runtime.reset(1000); });
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            algorithm.release();
            reset_thread.join();

            FOGRE_CHECK(runtime.generation() == 2);
            FOGRE_CHECK(runtime.now_ns() == 1000);
            FOGRE_CHECK(algorithm.reset_count == 1);
            FOGRE_CHECK(runtime.delivered_observations().empty());
            FOGRE_CHECK(runtime.debug_outputs().empty());
            FOGRE_CHECK(runtime.effective_commands().empty());
            FOGRE_CHECK(runtime.algorithm_timings().empty());
            FOGRE_CHECK(runtime.dropped_algorithm_jobs() == 0);
            FOGRE_CHECK(runtime.stale_algorithm_results() == 0);

            FOGRE_CHECK(runtime.submit_frame(make_frame(11, 2, runtime.now_ns())) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(algorithm.wait_completed(2));
            for (int i = 0; i < 100 && runtime.effective_commands().empty(); ++i) {
                FOGRE_CHECK(runtime.step_physics());
            }
            FOGRE_CHECK(runtime.effective_commands().size() == 1);
            if (runtime.effective_commands().size() == 1) {
                FOGRE_CHECK(runtime.effective_commands()[0].session_generation == 2);
                FOGRE_CHECK_NEAR(runtime.effective_commands()[0].original_speed_mps, 1.1, 1e-9);
            }
            FOGRE_CHECK(runtime.debug_outputs().size() == 1);
        }
        FOGRE_CHECK(algorithm.shutdown_count == 1);
    }

    // Results completing while paused remain isolated until resume.
    {
        BlockingAsyncAlgorithm algorithm;
        SimulationRuntime runtime(async_config(scene), algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(20, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.wait_started(1));
        runtime.pause();
        algorithm.release();
        FOGRE_CHECK(algorithm.wait_completed(1));
        FOGRE_CHECK(!runtime.step_physics());
        FOGRE_CHECK(runtime.debug_outputs().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        runtime.resume();
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.debug_outputs().size() == 1);
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
    }

    // FRS-44: ordinary async worker isolates Observation/Decision/Control slots
    // and keeps Emergency queued even while a normal task occupies the worker.
    {
        struct MultiKindGateAlgorithm : IAlgorithm
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool entered = false;
            bool released = false;
            bool held_once = false;
            std::vector<std::pair<fogrescue::core::AlgorithmTaskKind, std::uint64_t>> calls;

            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
            {
                const std::uint64_t frame_id =
                    observation.frame ? observation.frame->frame_id() : 0U;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    calls.emplace_back(observation.task_kind, frame_id);
                    cv.notify_all();
                    if (!held_once) {
                        held_once = true;
                        entered = true;
                        cv.notify_all();
                        cv.wait(lock, [this] { return released; });
                    }
                }
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(fogrescue::core::AlgorithmTaskKind) const noexcept
                -> bool override
            {
                return true;
            }
            void release()
            {
                std::lock_guard<std::mutex> lock(mutex);
                released = true;
                cv.notify_all();
            }
            bool wait_entered()
            {
                std::unique_lock<std::mutex> lock(mutex);
                return cv.wait_for(lock, std::chrono::seconds(2), [&] { return entered; });
            }
            bool wait_calls(std::size_t target)
            {
                std::unique_lock<std::mutex> lock(mutex);
                return cv.wait_for(lock, std::chrono::seconds(2),
                                   [&] { return calls.size() >= target; });
            }
        };
        RuntimeConfig config = async_config(scene);
        config.session.physics_step_ns = 100'000;  // 0.1ms steps keep t=20ms far away
        config.observation.base_delay_ns = 0;
        config.observation.max_jitter_ns = 0;
        config.command.base_delay_ns = 0;
        config.command.max_jitter_ns = 0;
        fogrescue::core::MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 10'000'000;
        schedule.control_enabled = true;
        schedule.control_period_ns = 10'000'000;
        config.multirate = schedule;
        MultiKindGateAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // frame 1 starts & blocks
        FOGRE_CHECK(algorithm.wait_entered());
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, runtime.now_ns())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // frame 2 pending observation
        while (runtime.now_ns() < 10'000'000) {
            FOGRE_CHECK(runtime.step_physics());
        }
        // At t=10ms both decision and control were released while worker busy.
        runtime.request_emergency_task();
        FOGRE_CHECK(runtime.submit_frame(make_frame(3, 1, runtime.now_ns())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // frame 3 replaces frame 2; emergency queued
        // Emergency is queued without overwriting or being overwritten by normal slots.
        FOGRE_CHECK(runtime.dropped_algorithm_jobs() == 1);
        algorithm.release();
        FOGRE_CHECK(algorithm.wait_calls(5));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        FOGRE_CHECK(runtime.step_physics());
        std::vector<std::uint64_t> observation_frames;
        int decision_calls = 0;
        int control_calls = 0;
        int emergency_calls = 0;
        {
            std::lock_guard<std::mutex> lock(algorithm.mutex);
            for (const auto& [kind, frame_id] : algorithm.calls) {
                if (kind == fogrescue::core::AlgorithmTaskKind::kObservation) {
                    observation_frames.push_back(frame_id);
                } else if (kind == fogrescue::core::AlgorithmTaskKind::kDecision) {
                    ++decision_calls;
                } else if (kind == fogrescue::core::AlgorithmTaskKind::kControl) {
                    ++control_calls;
                } else if (kind == fogrescue::core::AlgorithmTaskKind::kEmergency) {
                    ++emergency_calls;
                }
            }
        }
        FOGRE_CHECK(observation_frames.size() == 2U);
        if (observation_frames.size() == 2U) {
            FOGRE_CHECK(observation_frames[0] == 1U);
            FOGRE_CHECK(observation_frames[1] == 3U);
        }
        FOGRE_CHECK(decision_calls == 1);
        FOGRE_CHECK(control_calls == 1);
        FOGRE_CHECK(emergency_calls == 1);
        const auto observation_stats =
            runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(observation_stats.released == 3U);
        FOGRE_CHECK(observation_stats.started == 2U);
        FOGRE_CHECK(observation_stats.computed == 2U);
        FOGRE_CHECK(observation_stats.delivered == 2U);
        FOGRE_CHECK(observation_stats.dropped == 1U);
        const auto decision_stats =
            runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kDecision);
        const auto control_stats =
            runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kControl);
        const auto emergency_stats =
            runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kEmergency);
        FOGRE_CHECK(decision_stats.dropped == 0U);
        FOGRE_CHECK(decision_stats.delivered == 1U);
        FOGRE_CHECK(control_stats.dropped == 0U);
        FOGRE_CHECK(control_stats.delivered == 1U);
        FOGRE_CHECK(emergency_stats.released == 1U);
        FOGRE_CHECK(emergency_stats.started == 1U);
        FOGRE_CHECK(emergency_stats.delivered == 1U);
        FOGRE_CHECK(emergency_stats.dropped == 0U);
    }

    // FRS-46: epoch handoff records explicit cancellation/result-drop events and
    // keeps unique task IDs traceable through lifecycle callbacks.
    {
        struct EpochGateAlgorithm : IAlgorithm
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool entered = false;
            bool released = false;
            int started = 0;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const&, TimeNs) -> AlgorithmResult override
            {
                std::unique_lock<std::mutex> lock(mutex);
                ++started;
                cv.notify_all();
                if (started == 1) {
                    entered = true;
                    cv.notify_all();
                    cv.wait(lock, [this] { return released; });
                }
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            void release()
            {
                std::lock_guard<std::mutex> lock(mutex);
                released = true;
                cv.notify_all();
            }
            bool wait_entered()
            {
                std::unique_lock<std::mutex> lock(mutex);
                return cv.wait_for(lock, std::chrono::seconds(2), [&] { return entered; });
            }
            bool wait_started(int target)
            {
                std::unique_lock<std::mutex> lock(mutex);
                return cv.wait_for(lock, std::chrono::seconds(2),
                                   [&] { return started >= target; });
            }
        };
        std::uint64_t epoch = 0;
        RuntimeConfig config = async_config(scene);
        config.observation.base_delay_ns = 0;
        config.observation.max_jitter_ns = 0;
        config.algorithm_epoch_provider = [&] { return epoch; };
        EpochGateAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        std::vector<fogrescue::core::AlgorithmTaskEvent> task_events;
        fogrescue::core::RuntimeEventCallbacks callbacks;
        callbacks.on_task_event = [&](fogrescue::core::AlgorithmTaskEvent const& event) {
            task_events.push_back(event);
        };
        runtime.set_event_callbacks(std::move(callbacks));
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.wait_entered());
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, runtime.now_ns())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // frame 2 pending in worker queue
        epoch = 1;
        FOGRE_CHECK(runtime.step_physics());  // epoch handoff cancels pending work
        algorithm.release();
        FOGRE_CHECK(algorithm.wait_started(1));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kObservation)
                       .result_dropped == 0U &&
               std::chrono::steady_clock::now() < deadline) {
            FOGRE_CHECK(runtime.step_physics());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto stats =
            runtime.algorithm_task_stats(fogrescue::core::AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(stats.released == 2U);
        FOGRE_CHECK(stats.cancelled >= 1U);
        FOGRE_CHECK(stats.computed >= 1U);
        FOGRE_CHECK(stats.result_dropped >= 1U);
        FOGRE_CHECK(stats.delivered == 0U);
        bool saw_cancelled = false;
        bool saw_result_dropped = false;
        std::uint64_t cancelled_id = 0U;
        std::uint64_t dropped_id = 0U;
        for (const auto& event : task_events) {
            FOGRE_CHECK(event.task_id != 0U);
            if (event.outcome == fogrescue::core::AlgorithmTaskOutcome::kCancelled) {
                saw_cancelled = true;
                cancelled_id = event.task_id;
            } else if (event.outcome == fogrescue::core::AlgorithmTaskOutcome::kResultDropped) {
                saw_result_dropped = true;
                dropped_id = event.task_id;
            }
        }
        FOGRE_CHECK(saw_cancelled);
        FOGRE_CHECK(saw_result_dropped);
        FOGRE_CHECK(cancelled_id != 0U && dropped_id != 0U && cancelled_id != dropped_id);
        FOGRE_CHECK(runtime.task_event_count() == task_events.size());
    }

    // FRS-60: separate simulation release/enqueue/start times from host
    // monotonic execution timestamps for queued async work.
    {
        BlockingAsyncAlgorithm algorithm;
        SimulationRuntime runtime(async_config(scene), algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // now 2.5 ms: frame1 starts
        FOGRE_CHECK(algorithm.wait_started(1));
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, runtime.now_ns())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // now 5 ms: frame2 queued
        FOGRE_CHECK(runtime.step_physics());  // now 7.5 ms
        FOGRE_CHECK(runtime.step_physics());  // now 10 ms
        algorithm.release();
        FOGRE_CHECK(algorithm.wait_completed(2));
        for (int i = 0; i < 100 && runtime.algorithm_timings().size() < 2U; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.algorithm_timings().size() == 2U);
        const auto& timing = runtime.algorithm_timings()[1];
        FOGRE_CHECK(timing.task_id != 0U);
        FOGRE_CHECK(timing.enqueue_time_ns > 0);
        FOGRE_CHECK(timing.start_time_ns > timing.enqueue_time_ns);
        FOGRE_CHECK(timing.start_time_ns >= 10'000'000);
        FOGRE_CHECK(timing.start_time_ns <= timing.application_time_ns);
        FOGRE_CHECK(timing.host_execution_start_ns.has_value());
        FOGRE_CHECK(timing.host_execution_end_ns.has_value());
        if (timing.host_execution_start_ns.has_value() &&
            timing.host_execution_end_ns.has_value()) {
            FOGRE_CHECK(*timing.host_execution_end_ns >= *timing.host_execution_start_ns);
            const std::uint64_t host_duration =
                *timing.host_execution_end_ns - *timing.host_execution_start_ns;
            FOGRE_CHECK(host_duration + 1000U >= timing.wall_duration_ns);
            FOGRE_CHECK(timing.wall_duration_ns + 1000U >= host_duration);
        }
    }

    return fogrescue::test::summary("test_runtime_async");
}
