// Experimental target-compute timing scheduler: serial server, latest-wins
// pending, deterministic simulation-time delay, realtime deadline miss recording
// and reset isolation.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/target_timing.hpp"

using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::AlgorithmTaskKind;
using fogrescue::core::CommandNoiseConfig;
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
using fogrescue::core::TargetTimingConfig;
using fogrescue::core::TargetTimingEventKind;
using fogrescue::core::TargetTimingMode;
using fogrescue::core::TargetTimingScheduler;
using fogrescue::core::TimeNs;

namespace {

auto make_frame(std::uint64_t frame_id, std::uint64_t generation) -> Frame
{
    return Frame(1, frame_id, generation, 0, 0, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kGray8, std::vector<std::uint8_t>{1, 2, 3, 4});
}

auto make_scene() -> std::shared_ptr<SceneDefinition>
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "target_timing_test";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 3.0;
    return scene;
}

auto base_runtime_config(std::shared_ptr<SceneDefinition> const& scene) -> RuntimeConfig
{
    RuntimeConfig config;
    config.session.scene = scene;
    config.session.physics_step_ns = 10'000'000;
    config.observation.base_delay_ns = 0;
    config.observation.max_jitter_ns = 0;
    config.command.base_delay_ns = 0;
    config.command.max_jitter_ns = 0;
    config.command.noise = CommandNoiseConfig{0.0, 0.0};
    return config;
}

class FrameIdAlgorithm : public IAlgorithm
{
   public:
    int calls = 0;
    std::vector<std::uint64_t> called_frames;
    std::chrono::milliseconds sleep_time{0};

    auto on_init() -> AlgorithmStatus override
    {
        return AlgorithmStatus::kOk;
    }
    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        ++calls;
        if (sleep_time.count() > 0) {
            std::this_thread::sleep_for(sleep_time);
        }
        AlgorithmResult result;
        result.status = AlgorithmStatus::kOk;
        if (observation.frame.has_value()) {
            called_frames.push_back(observation.frame->frame_id());
            result.debug = fogrescue::core::make_debug_output(*observation.frame);
            fogrescue::core::AlgorithmCommandIntent command;
            command.speed_mps = static_cast<double>(observation.frame->frame_id()) * 0.1;
            command.steering_kind = SteeringKind::kFrontWheelRad;
            command.steering_value = 0.0;
            result.command = command;
        }
        return result;
    }
    auto on_reset() -> void override {}
    auto on_shutdown() -> void override {}
};

}  // namespace

int main()
{
    // Scheduler: serial service, latest-wins pending replacement and idle gaps.
    {
        TargetTimingConfig config;
        config.enabled = true;
        config.service_time_ns = 20;
        config.mode = TargetTimingMode::kResultLatency;
        TargetTimingScheduler scheduler(config);
        const auto first = scheduler.submit(0);
        FOGRE_CHECK(first.job_id == 1);
        FOGRE_CHECK(first.target_start_ns == 0);
        FOGRE_CHECK(first.target_finish_ns == 20);
        FOGRE_CHECK(!first.replaced_pending);
        FOGRE_CHECK(scheduler.busy());

        const auto second = scheduler.submit(5);
        FOGRE_CHECK(second.job_id == 2);
        FOGRE_CHECK(!second.replaced_pending);
        FOGRE_CHECK(second.target_start_ns == 20);
        FOGRE_CHECK(second.target_finish_ns == 40);
        FOGRE_CHECK(scheduler.pending_job_id().has_value());
        FOGRE_CHECK(scheduler.pending_job_id().value() == 2);

        const auto third = scheduler.submit(10);
        FOGRE_CHECK(third.job_id == 3);
        FOGRE_CHECK(third.replaced_pending);
        FOGRE_CHECK(third.dropped_job_id == 2);
        FOGRE_CHECK(third.target_start_ns == 20);
        FOGRE_CHECK(third.target_finish_ns == 40);
        FOGRE_CHECK(scheduler.dropped_jobs() == 1);

        FOGRE_CHECK(scheduler.poll(19).empty());
        auto completions = scheduler.poll(20);
        FOGRE_CHECK(completions.size() == 1);
        if (completions.size() == 1) {
            FOGRE_CHECK(completions[0].job_id == 1);
            FOGRE_CHECK(completions[0].target_start_ns == 0);
            FOGRE_CHECK(completions[0].target_finish_ns == 20);
        }
        FOGRE_CHECK(scheduler.busy());
        FOGRE_CHECK(!scheduler.pending_job_id().has_value());
        FOGRE_CHECK(scheduler.poll(39).empty());
        completions = scheduler.poll(40);
        FOGRE_CHECK(completions.size() == 1);
        if (completions.size() == 1) {
            FOGRE_CHECK(completions[0].job_id == 3);
            FOGRE_CHECK(completions[0].target_start_ns == 20);
            FOGRE_CHECK(completions[0].target_finish_ns == 40);
        }
        FOGRE_CHECK(!scheduler.busy());

        // Arrival after previous finish (but before poll) starts at arrival.
        TargetTimingScheduler gap(config);
        (void)gap.submit(0);  // finish 20
        const auto late = gap.submit(30);
        FOGRE_CHECK(late.target_start_ns == 30);
        FOGRE_CHECK(late.target_finish_ns == 50);
        completions = gap.poll(30);
        FOGRE_CHECK(completions.size() == 1);
        if (completions.size() == 1) {
            FOGRE_CHECK(completions[0].job_id == 1);
        }
        completions = gap.poll(50);
        FOGRE_CHECK(completions.size() == 1);
        if (completions.size() == 1) {
            FOGRE_CHECK(completions[0].job_id == 2);
            FOGRE_CHECK(completions[0].target_start_ns == 30);
            FOGRE_CHECK(completions[0].target_finish_ns == 50);
        }

        // Reset clears state and counters.
        scheduler.reset(0);
        FOGRE_CHECK(!scheduler.busy());
        FOGRE_CHECK(!scheduler.pending_job_id().has_value());
        FOGRE_CHECK(scheduler.dropped_jobs() == 0);
        const auto after_reset = scheduler.submit(100);
        FOGRE_CHECK(after_reset.job_id == 1);
        FOGRE_CHECK(after_reset.target_start_ns == 100);
    }

    // Scheduler validation / disabled / overflow behaviour.
    {
        TargetTimingConfig bad;
        bad.enabled = true;
        bad.service_time_ns = 0;
        bool threw = false;
        try {
            TargetTimingScheduler scheduler(bad);
            (void)scheduler;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);

        TargetTimingConfig disabled;
        TargetTimingScheduler off(disabled);
        FOGRE_CHECK(!off.busy());
        FOGRE_CHECK(off.poll(100).empty());
        threw = false;
        try {
            (void)off.submit(0);
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);

        TargetTimingConfig overflow_config;
        overflow_config.enabled = true;
        overflow_config.service_time_ns = 100;
        overflow_config.mode = TargetTimingMode::kResultLatency;
        TargetTimingScheduler overflow(overflow_config);
        threw = false;
        try {
            (void)overflow.submit(std::numeric_limits<TimeNs>::max() - 10);
        } catch (std::overflow_error const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
    }

    // Runtime integration: deterministic target service delay, latest-wins drop
    // of pending result, and command application only at target completion step.
    {
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 25'000'000;
        target.realtime = false;
        target.mode = TargetTimingMode::kResultLatency;
        config.target_timing = target;
        FrameIdAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        for (std::uint64_t i = 1; i <= 3; ++i) {
            FOGRE_CHECK(runtime.submit_frame(make_frame(i, runtime.generation())) ==
                        FrameSubmissionResult::kAccepted);
        }
        FOGRE_CHECK(runtime.step_physics());  // now 10ms: 3 results scheduled
        FOGRE_CHECK(algorithm.calls == 3);
        FOGRE_CHECK(runtime.algorithm_timings().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.target_timing_dropped_jobs() == 1U);
        {
            const auto stats = runtime.algorithm_task_stats(AlgorithmTaskKind::kObservation);
            FOGRE_CHECK(stats.released == 3U);
            FOGRE_CHECK(stats.started == 3U);
            FOGRE_CHECK(stats.computed == 3U);
            FOGRE_CHECK(stats.delivered == 0U);
            FOGRE_CHECK(stats.completed == 0U);
            FOGRE_CHECK(stats.dropped == 0U);
            FOGRE_CHECK(stats.result_dropped == 1U);
        }
        FOGRE_CHECK(runtime.step_physics());  // 20ms
        FOGRE_CHECK(runtime.step_physics());  // 30ms
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // 40ms: job1 (finish 35ms) applied
        FOGRE_CHECK(runtime.algorithm_timings().size() == 1U);
        FOGRE_CHECK(runtime.effective_commands().size() == 1U);
        if (!runtime.algorithm_timings().empty()) {
            const auto& timing = runtime.algorithm_timings()[0];
            FOGRE_CHECK(timing.applied);
            FOGRE_CHECK(timing.frame_id == 1U);
            FOGRE_CHECK(timing.application_time_ns == 40'000'000);
            FOGRE_CHECK(timing.target_start_time_ns.value() == 10'000'000);
            FOGRE_CHECK(timing.target_completion_time_ns.value() == 35'000'000);
            FOGRE_CHECK(timing.target_service_time_ns.value() == 25'000'000);
            FOGRE_CHECK(!timing.target_deadline_missed);
        }
        if (!runtime.effective_commands().empty()) {
            FOGRE_CHECK_NEAR(runtime.effective_commands()[0].original_speed_mps, 0.1, 1e-12);
        }
        FOGRE_CHECK(runtime.step_physics());  // 50ms
        FOGRE_CHECK(runtime.step_physics());  // 60ms: job3 (start 35, finish 60) applied
        FOGRE_CHECK(runtime.algorithm_timings().size() == 2U);
        FOGRE_CHECK(runtime.effective_commands().size() == 2U);
        if (runtime.algorithm_timings().size() == 2U) {
            const auto& timing = runtime.algorithm_timings()[1];
            FOGRE_CHECK(timing.frame_id == 3U);
            FOGRE_CHECK(timing.application_time_ns == 60'000'000);
            FOGRE_CHECK(timing.target_start_time_ns.value() == 35'000'000);
            FOGRE_CHECK(timing.target_completion_time_ns.value() == 60'000'000);
        }
        if (runtime.effective_commands().size() == 2U) {
            FOGRE_CHECK_NEAR(runtime.effective_commands()[1].original_speed_mps, 0.3, 1e-12);
        }
        {
            const auto stats = runtime.algorithm_task_stats(AlgorithmTaskKind::kObservation);
            FOGRE_CHECK(stats.computed == 3U);
            FOGRE_CHECK(stats.delivered == 2U);
            FOGRE_CHECK(stats.completed == 2U);
            FOGRE_CHECK(stats.dropped == 0U);
            FOGRE_CHECK(stats.result_dropped == 1U);
            if (runtime.algorithm_timings().size() == 2U) {
                const auto& first = runtime.algorithm_timings()[0];
                const auto& second = runtime.algorithm_timings()[1];
                FOGRE_CHECK(first.task_id != 0U);
                FOGRE_CHECK(second.task_id != 0U);
                FOGRE_CHECK(first.task_id != second.task_id);
            }
        }

        // Reset drops pending results and restores scheduler/counters.
        runtime.reset(0);
        FOGRE_CHECK(runtime.algorithm_timings().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.target_timing_dropped_jobs() == 0U);
        FOGRE_CHECK(runtime.submit_frame(make_frame(4, runtime.generation())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // 10ms compute, finish 35ms
        FOGRE_CHECK(runtime.step_physics());  // 20ms
        FOGRE_CHECK(runtime.step_physics());  // 30ms
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // 40ms apply frame 4
        FOGRE_CHECK(runtime.effective_commands().size() == 1U);
        if (!runtime.effective_commands().empty()) {
            FOGRE_CHECK_NEAR(runtime.effective_commands()[0].original_speed_mps, 0.4, 1e-12);
        }
    }

    // Realtime deadline miss: wall duration above target service time is
    // recorded, while result is still never delivered before it exists.
    {
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 1;
        target.realtime = true;
        target.mode = TargetTimingMode::kResultLatency;
        config.target_timing = target;
        FrameIdAlgorithm algorithm;
        algorithm.sleep_time = std::chrono::milliseconds(1);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, runtime.generation())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // 10ms compute; finish 10ms+1ns
        FOGRE_CHECK(runtime.algorithm_timings().empty());
        FOGRE_CHECK(runtime.step_physics());  // 20ms -> applied
        FOGRE_CHECK(runtime.algorithm_timings().size() == 1U);
        if (!runtime.algorithm_timings().empty()) {
            const auto& timing = runtime.algorithm_timings()[0];
            FOGRE_CHECK(timing.applied);
            FOGRE_CHECK(timing.target_deadline_missed);
            FOGRE_CHECK(timing.application_time_ns == 20'000'000);
        }
    }

    // FRS-26: a later arrival must not replace a pending job that already became
    // eligible to start when the previous job finished earlier.
    {
        TargetTimingConfig config;
        config.enabled = true;
        config.service_time_ns = 20;
        config.mode = TargetTimingMode::kResultLatency;
        TargetTimingScheduler scheduler(config);
        const auto a = scheduler.submit(0);  // start 0, finish 20
        const auto b = scheduler.submit(5);  // pending, should start at 20
        FOGRE_CHECK(a.job_id == 1);
        FOGRE_CHECK(b.job_id == 2);
        const auto c = scheduler.submit(25);  // A already finished at 20; B starts 20
        FOGRE_CHECK(c.job_id == 3);
        FOGRE_CHECK(!c.replaced_pending);
        FOGRE_CHECK(scheduler.dropped_jobs() == 0U);
        FOGRE_CHECK(scheduler.pending_job_id().has_value());
        if (scheduler.pending_job_id().has_value()) {
            FOGRE_CHECK(scheduler.pending_job_id().value() == 3U);
        }
        auto completions = scheduler.poll(25);
        FOGRE_CHECK(completions.size() == 1U);
        if (completions.size() == 1U) {
            FOGRE_CHECK(completions[0].job_id == 1U);
        }
        completions = scheduler.poll(40);
        FOGRE_CHECK(completions.size() == 1U);
        if (completions.size() == 1U) {
            FOGRE_CHECK(completions[0].job_id == 2U);
            FOGRE_CHECK(completions[0].target_start_ns == 20);
            FOGRE_CHECK(completions[0].target_finish_ns == 40);
        }
        completions = scheduler.poll(60);
        FOGRE_CHECK(completions.size() == 1U);
        if (completions.size() == 1U) {
            FOGRE_CHECK(completions[0].job_id == 3U);
            FOGRE_CHECK(completions[0].target_start_ns == 40);
            FOGRE_CHECK(completions[0].target_finish_ns == 60);
        }
    }

    // FRS-25: execution-service emulation calls a stateful algorithm only when
    // the target service grants CPU; dropped pending observations never call it.
    {
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 25'000'000;
        target.mode = TargetTimingMode::kExecutionService;
        config.target_timing = target;
        FrameIdAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        for (std::uint64_t i = 1; i <= 3; ++i) {
            FOGRE_CHECK(runtime.submit_frame(make_frame(i, runtime.generation())) ==
                        FrameSubmissionResult::kAccepted);
        }
        FOGRE_CHECK(runtime.step_physics());  // 10ms: frame1 starts; frame3 replaces frame2
        FOGRE_CHECK(algorithm.calls == 1);
        FOGRE_CHECK(algorithm.called_frames.size() == 1U);
        if (algorithm.called_frames.size() == 1U) {
            FOGRE_CHECK(algorithm.called_frames[0] == 1U);
        }
        FOGRE_CHECK(runtime.target_timing_dropped_jobs() == 1U);
        FOGRE_CHECK(runtime.algorithm_timings().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // 20ms
        FOGRE_CHECK(runtime.step_physics());  // 30ms
        FOGRE_CHECK(algorithm.calls == 1);
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // 40ms: frame1 completion (35ms), frame3 starts35
        FOGRE_CHECK(algorithm.calls == 2);
        FOGRE_CHECK(algorithm.called_frames.size() == 2U);
        if (algorithm.called_frames.size() == 2U) {
            FOGRE_CHECK(algorithm.called_frames[0] == 1U);
            FOGRE_CHECK(algorithm.called_frames[1] == 3U);
        }
        FOGRE_CHECK(runtime.algorithm_timings().size() == 1U);
        FOGRE_CHECK(runtime.effective_commands().size() == 1U);
        if (!runtime.algorithm_timings().empty()) {
            const auto& timing = runtime.algorithm_timings()[0];
            FOGRE_CHECK(timing.applied);
            FOGRE_CHECK(timing.frame_id == 1U);
            FOGRE_CHECK(timing.application_time_ns == 40'000'000);
            FOGRE_CHECK(timing.target_start_time_ns.value() == 10'000'000);
            FOGRE_CHECK(timing.target_completion_time_ns.value() == 35'000'000);
        }
        if (!runtime.effective_commands().empty()) {
            FOGRE_CHECK_NEAR(runtime.effective_commands()[0].original_speed_mps, 0.1, 1e-12);
        }
        FOGRE_CHECK(runtime.step_physics());  // 50ms
        FOGRE_CHECK(runtime.step_physics());  // 60ms: frame3 completion
        FOGRE_CHECK(runtime.algorithm_timings().size() == 2U);
        FOGRE_CHECK(runtime.effective_commands().size() == 2U);
        if (runtime.algorithm_timings().size() == 2U) {
            const auto& timing = runtime.algorithm_timings()[1];
            FOGRE_CHECK(timing.applied);
            FOGRE_CHECK(timing.frame_id == 3U);
            FOGRE_CHECK(timing.target_start_time_ns.value() == 35'000'000);
            FOGRE_CHECK(timing.target_completion_time_ns.value() == 60'000'000);
        }
        if (runtime.effective_commands().size() == 2U) {
            FOGRE_CHECK_NEAR(runtime.effective_commands()[1].original_speed_mps, 0.3, 1e-12);
        }
        FOGRE_CHECK(algorithm.calls == 2);
    }

    // FRS-32: a stale old-epoch async result is discarded before it can occupy
    // the result-latency target service queue or replace pending work.
    {
        struct GatedAlgorithm : IAlgorithm
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool entered = false;
            bool release = false;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
            {
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    entered = true;
                    cv.notify_all();
                    cv.wait(lock, [this] { return release; });
                }
                AlgorithmResult result;
                if (observation.frame.has_value()) {
                    result.debug = fogrescue::core::make_debug_output(*observation.frame);
                }
                fogrescue::core::AlgorithmCommandIntent command;
                command.speed_mps = 1.0;
                result.command = command;
                return result;
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        };
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        config.algorithm_mode = fogrescue::core::AlgorithmExecutionMode::kAsynchronousWorker;
        std::uint64_t epoch = 0;
        config.algorithm_epoch_provider = [&]() { return epoch; };
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 20'000'000;
        target.mode = TargetTimingMode::kResultLatency;
        config.target_timing = target;
        GatedAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, runtime.generation())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // 10ms: async job dispatched and blocked
        {
            std::unique_lock<std::mutex> lock(algorithm.mutex);
            algorithm.cv.wait(lock, [&] { return algorithm.entered; });
        }
        epoch = 1;
        FOGRE_CHECK(runtime.step_physics());  // 20ms: epoch handoff clears queues
        {
            std::lock_guard<std::mutex> lock(algorithm.mutex);
            algorithm.release = true;
        }
        algorithm.cv.notify_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        for (int i = 0; i < 6; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.algorithm_timings().size() == 1U);
        if (!runtime.algorithm_timings().empty()) {
            FOGRE_CHECK(!runtime.algorithm_timings()[0].applied);
            FOGRE_CHECK(!runtime.algorithm_timings()[0].target_start_time_ns.has_value());
        }
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.target_timing_dropped_jobs() == 0U);
    }

    // FRS-35: per-kind scheduling policies - separate Decision/Control slots,
    // sticky Emergency, deadlines and weighted fair credits.
    {
        TargetTimingConfig config;
        config.enabled = true;
        config.service_time_ns = 20;
        config.mode = TargetTimingMode::kExecutionService;
        TargetTimingScheduler scheduler(config);
        const auto first = scheduler.submit_task(0, AlgorithmTaskKind::kEmergency);
        FOGRE_CHECK(first.started_immediately);
        FOGRE_CHECK(first.task_kind == AlgorithmTaskKind::kEmergency);
        const auto decision = scheduler.submit_task(1, AlgorithmTaskKind::kDecision, 100);
        const auto control = scheduler.submit_task(2, AlgorithmTaskKind::kControl, 50);
        const auto second_emergency = scheduler.submit_task(3, AlgorithmTaskKind::kEmergency);
        FOGRE_CHECK(!decision.replaced_pending);
        FOGRE_CHECK(!control.replaced_pending);
        FOGRE_CHECK(!second_emergency.replaced_pending);
        FOGRE_CHECK(scheduler.dropped_jobs() == 0U);

        auto event = scheduler.process_next(20);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kCompletion);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kEmergency);
            FOGRE_CHECK(!event->deadline_missed);
        }
        // Emergency is sticky and selected before pending Decision/Control.
        event = scheduler.process_next(20);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kServiceStart);
            FOGRE_CHECK(event->job_id == second_emergency.job_id);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kEmergency);
            FOGRE_CHECK(event->target_start_ns == 20);
            FOGRE_CHECK(event->target_finish_ns == 40);
        }
        event = scheduler.process_next(40);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kCompletion);
        event = scheduler.process_next(40);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kServiceStart);
            FOGRE_CHECK(event->job_id == control.job_id);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kControl);
            FOGRE_CHECK(event->target_start_ns == 40);
            FOGRE_CHECK(event->target_finish_ns == 60);
        }
        event = scheduler.process_next(60);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kCompletion);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kControl);
            FOGRE_CHECK(event->deadline_missed);  // finish 60 > deadline 50
        }
        event = scheduler.process_next(60);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kServiceStart);
            FOGRE_CHECK(event->job_id == decision.job_id);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kDecision);
            FOGRE_CHECK(!event->deadline_missed);  // finish 80 <= deadline 100
        }
        event = scheduler.process_next(80);
        FOGRE_CHECK(event.has_value());
        if (event.has_value()) {
            FOGRE_CHECK(event->kind == TargetTimingEventKind::kCompletion);
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kDecision);
            FOGRE_CHECK(!event->deadline_missed);
        }

        // Observation latest-wins only replaces the Observation slot; Decision
        // and Control remain queued and all kinds eventually receive service.
        TargetTimingScheduler mixed(config);
        const auto obs1 = mixed.submit_task(0, AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(obs1.started_immediately);
        (void)mixed.submit_task(1, AlgorithmTaskKind::kDecision, 200);
        (void)mixed.submit_task(1, AlgorithmTaskKind::kControl, 100);
        const auto obs2 = mixed.submit_task(2, AlgorithmTaskKind::kObservation);
        const auto obs3 = mixed.submit_task(3, AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(!obs2.replaced_pending);
        FOGRE_CHECK(obs3.replaced_pending);
        FOGRE_CHECK(obs3.dropped_job_id == obs2.job_id);
        FOGRE_CHECK(obs3.dropped_task_kind == AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(mixed.dropped_jobs() == 1U);
        std::vector<AlgorithmTaskKind> served;
        for (TimeNs now = 0; now <= 200; now += 10) {
            while (const auto next = mixed.process_next(now)) {
                if (next->kind == TargetTimingEventKind::kServiceStart) {
                    served.push_back(next->task_kind);
                }
            }
        }
        auto served_kind = [&](AlgorithmTaskKind kind) {
            return std::find(served.begin(), served.end(), kind) != served.end();
        };
        FOGRE_CHECK(served_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(served_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(served_kind(AlgorithmTaskKind::kControl));
    }

    // FRS-36: runtime separates released/started/completed/dropped/deadline-missed
    // for each task kind and records task kind + release/start timestamps.
    {
        struct TaskStatsAlgorithm : IAlgorithm
        {
            std::vector<std::pair<AlgorithmTaskKind, TimeNs>> calls;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
                -> AlgorithmResult override
            {
                calls.emplace_back(observation.task_kind, sim_time_ns);
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool override
            {
                return kind == AlgorithmTaskKind::kObservation ||
                       kind == AlgorithmTaskKind::kDecision ||
                       kind == AlgorithmTaskKind::kControl || kind == AlgorithmTaskKind::kEmergency;
            }
        };
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        config.session.physics_step_ns = 5'000'000;
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 25'000'000;
        target.mode = TargetTimingMode::kExecutionService;
        config.target_timing = target;
        fogrescue::core::MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 20'000'000;
        schedule.control_enabled = true;
        schedule.control_period_ns = 5'000'000;
        config.multirate = schedule;
        TaskStatsAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
        for (int step = 0; step < 40; ++step) {
            if (step == 3) {
                runtime.request_emergency_task();
            }
            FOGRE_CHECK(runtime.step_physics());
        }
        auto count_calls = [&](AlgorithmTaskKind kind) {
            std::size_t count = 0U;
            for (const auto& call : algorithm.calls) {
                if (call.first == kind) {
                    ++count;
                }
            }
            return count;
        };
        for (AlgorithmTaskKind kind : {AlgorithmTaskKind::kDecision, AlgorithmTaskKind::kControl}) {
            const auto stats = runtime.algorithm_task_stats(kind);
            FOGRE_CHECK(stats.released > 0U);
            FOGRE_CHECK(stats.started > 0U);
            FOGRE_CHECK(stats.completed > 0U);
            FOGRE_CHECK(stats.dropped > 0U);
            FOGRE_CHECK(stats.deadline_missed > 0U);
            FOGRE_CHECK(stats.started <= stats.released);
            FOGRE_CHECK(stats.completed <= stats.started);
            FOGRE_CHECK(stats.started + stats.dropped <= stats.released);
            FOGRE_CHECK(count_calls(kind) == stats.started);
        }
        const auto emergency_stats = runtime.algorithm_task_stats(AlgorithmTaskKind::kEmergency);
        FOGRE_CHECK(emergency_stats.released == 1U);
        FOGRE_CHECK(emergency_stats.started == 1U);
        FOGRE_CHECK(emergency_stats.completed == 1U);
        FOGRE_CHECK(emergency_stats.dropped == 0U);
        FOGRE_CHECK(count_calls(AlgorithmTaskKind::kEmergency) == 1U);

        bool saw_decision_timing = false;
        bool saw_control_timing = false;
        bool saw_emergency_timing = false;
        for (const auto& timing : runtime.algorithm_timings()) {
            FOGRE_CHECK(timing.release_time_ns <= timing.start_time_ns);
            FOGRE_CHECK(timing.start_time_ns <= timing.application_time_ns);
            FOGRE_CHECK(timing.observation_time_ns == timing.release_time_ns);
            if (timing.target_start_time_ns.has_value()) {
                FOGRE_CHECK(timing.start_time_ns == *timing.target_start_time_ns);
            }
            if (timing.task_kind == AlgorithmTaskKind::kDecision) {
                saw_decision_timing = true;
            } else if (timing.task_kind == AlgorithmTaskKind::kControl) {
                saw_control_timing = true;
            } else if (timing.task_kind == AlgorithmTaskKind::kEmergency) {
                saw_emergency_timing = true;
                FOGRE_CHECK(timing.release_time_ns == 15'000'000);
                FOGRE_CHECK(timing.start_time_ns == 30'000'000);
                FOGRE_CHECK(timing.application_time_ns == 55'000'000);
                FOGRE_CHECK(timing.target_start_time_ns.has_value() &&
                            *timing.target_start_time_ns == 30'000'000);
            }
        }
        FOGRE_CHECK(saw_decision_timing);
        FOGRE_CHECK(saw_control_timing);
        FOGRE_CHECK(saw_emergency_timing);

        runtime.reset(0);
        for (AlgorithmTaskKind kind :
             {AlgorithmTaskKind::kObservation, AlgorithmTaskKind::kDecision,
              AlgorithmTaskKind::kControl, AlgorithmTaskKind::kEmergency}) {
            const auto stats = runtime.algorithm_task_stats(kind);
            FOGRE_CHECK(stats.released == 0U);
            FOGRE_CHECK(stats.started == 0U);
            FOGRE_CHECK(stats.completed == 0U);
            FOGRE_CHECK(stats.dropped == 0U);
            FOGRE_CHECK(stats.deadline_missed == 0U);
        }
    }

    // FRS-45: per-task-kind service times and late-result drop policy.
    {
        TargetTimingConfig config;
        config.enabled = true;
        config.service_time_ns = 20;
        config.observation_service_time_ns = 10;
        config.decision_service_time_ns = 30;
        config.control_service_time_ns = 5;
        config.emergency_service_time_ns = 15;
        config.mode = TargetTimingMode::kExecutionService;
        TargetTimingScheduler scheduler(config);
        const auto emergency = scheduler.submit_task(0, AlgorithmTaskKind::kEmergency);
        FOGRE_CHECK(emergency.started_immediately);
        FOGRE_CHECK(emergency.target_finish_ns == 15);
        const auto decision = scheduler.submit_task(1, AlgorithmTaskKind::kDecision, 100);
        const auto control = scheduler.submit_task(2, AlgorithmTaskKind::kControl, 50);
        const auto observation = scheduler.submit_task(3, AlgorithmTaskKind::kObservation);
        FOGRE_CHECK(decision.target_start_ns == 15 && decision.target_finish_ns == 45);
        FOGRE_CHECK(control.target_start_ns == 15 && control.target_finish_ns == 20);
        FOGRE_CHECK(observation.target_start_ns == 15 && observation.target_finish_ns == 25);
        auto event = scheduler.process_next(15);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kCompletion);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kEmergency);
            FOGRE_CHECK(event->target_finish_ns == 15);
        }
        event = scheduler.process_next(15);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kServiceStart);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kObservation);
            FOGRE_CHECK(event->target_start_ns == 15);
            FOGRE_CHECK(event->target_finish_ns == 25);
        }
        event = scheduler.process_next(25);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kCompletion);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kObservation);
        }
        event = scheduler.process_next(25);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kServiceStart);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kControl);
            FOGRE_CHECK(event->target_start_ns == 25);
            FOGRE_CHECK(event->target_finish_ns == 30);
        }
        event = scheduler.process_next(30);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kCompletion);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kControl);
        }
        event = scheduler.process_next(30);
        FOGRE_CHECK(event.has_value() && event->kind == TargetTimingEventKind::kServiceStart);
        if (event.has_value()) {
            FOGRE_CHECK(event->task_kind == AlgorithmTaskKind::kDecision);
            FOGRE_CHECK(event->target_start_ns == 30);
            FOGRE_CHECK(event->target_finish_ns == 60);
        }
        FOGRE_CHECK(config.service_time_for(AlgorithmTaskKind::kEmergency) == 15);
        FOGRE_CHECK(config.service_time_for(AlgorithmTaskKind::kObservation) == 10);
    }

    // FRS-45 late-result drop policy + runtime per-kind service time.
    {
        struct DecisionAlgorithm : IAlgorithm
        {
            int calls = 0;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const&, TimeNs) -> AlgorithmResult override
            {
                ++calls;
                AlgorithmResult result;
                fogrescue::core::AlgorithmCommandIntent command;
                command.speed_mps = 0.5;
                result.command = command;
                return result;
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool override
            {
                return kind == AlgorithmTaskKind::kDecision;
            }
        };
        auto scene = make_scene();
        RuntimeConfig config = base_runtime_config(scene);
        config.session.physics_step_ns = 5'000'000;
        TargetTimingConfig target;
        target.enabled = true;
        target.service_time_ns = 5'000'000;
        target.decision_service_time_ns = 25'000'000;
        target.mode = TargetTimingMode::kExecutionService;
        target.late_result_policy = fogrescue::core::TargetLateResultPolicy::kDrop;
        config.target_timing = target;
        fogrescue::core::MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 20'000'000;
        config.multirate = schedule;
        DecisionAlgorithm algorithm;
        std::vector<fogrescue::core::AlgorithmTaskEvent> task_events;
        SimulationRuntime runtime(config, algorithm);
        fogrescue::core::RuntimeEventCallbacks callbacks;
        callbacks.on_task_event = [&](fogrescue::core::AlgorithmTaskEvent const& event) {
            task_events.push_back(event);
        };
        runtime.set_event_callbacks(std::move(callbacks));
        for (int step = 0; step < 20; ++step) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(algorithm.calls >= 2);
        const auto stats = runtime.algorithm_task_stats(AlgorithmTaskKind::kDecision);
        FOGRE_CHECK(stats.released >= 2U);
        FOGRE_CHECK(stats.computed >= 2U);
        FOGRE_CHECK(stats.delivered == 0U);
        FOGRE_CHECK(stats.completed == 0U);
        FOGRE_CHECK(stats.result_dropped > 0U);
        FOGRE_CHECK(stats.deadline_missed > 0U);
        FOGRE_CHECK(stats.delivery_deadline_missed > 0U);
        FOGRE_CHECK(runtime.effective_commands().empty());
        bool saw_result_dropped_event = false;
        for (const auto& event : task_events) {
            FOGRE_CHECK(event.task_id != 0U);
            if (event.task_kind == AlgorithmTaskKind::kDecision &&
                event.outcome == fogrescue::core::AlgorithmTaskOutcome::kResultDropped) {
                saw_result_dropped_event = true;
            }
        }
        FOGRE_CHECK(saw_result_dropped_event);
        FOGRE_CHECK(runtime.task_event_count() == task_events.size());
        for (const auto& timing : runtime.algorithm_timings()) {
            FOGRE_CHECK(timing.task_kind == AlgorithmTaskKind::kDecision);
            FOGRE_CHECK(!timing.applied);
            FOGRE_CHECK(timing.target_deadline_missed);
            FOGRE_CHECK(timing.delivery_deadline_missed);
            FOGRE_CHECK(timing.target_service_time_ns.has_value() &&
                        *timing.target_service_time_ns == 25'000'000);
        }
    }

    // Loongson 2K0300/2K0301 target chip profile validation and single-core
    // CPU-frequency scaling of explicitly configured service times.
    {
        // Reference 1 GHz -> effective 500 MHz doubles configured service times.
        TargetTimingConfig config;
        config.enabled = true;
        config.service_time_ns = 1'000'000;
        config.observation_service_time_ns = 500'000;
        config.target_chip = "loongson_2k0301";
        config.reference_frequency_hz = 1'000'000'000ULL;
        config.effective_frequency_hz = 500'000'000ULL;
        TargetTimingScheduler scheduler(config);
        const auto& resolved = scheduler.config();
        FOGRE_CHECK(resolved.service_time_ns == 2'000'000);
        FOGRE_CHECK(resolved.observation_service_time_ns == 1'000'000);
        FOGRE_CHECK(resolved.decision_service_time_ns == 0);
        FOGRE_CHECK(resolved.control_service_time_ns == 0);
        FOGRE_CHECK(resolved.emergency_service_time_ns == 0);
        FOGRE_CHECK(resolved.effective_frequency_hz == 500'000'000ULL);
        FOGRE_CHECK(resolved.reference_frequency_hz == 1'000'000'000ULL);
        FOGRE_CHECK(resolved.service_time_for(AlgorithmTaskKind::kObservation) == 1'000'000);
        FOGRE_CHECK(resolved.service_time_for(AlgorithmTaskKind::kDecision) == 2'000'000);
        FOGRE_CHECK(resolved.service_time_for(AlgorithmTaskKind::kControl) == 2'000'000);
        FOGRE_CHECK(resolved.service_time_for(AlgorithmTaskKind::kEmergency) == 2'000'000);
        // Scheduling uses the scaled service time: 1 ms observation job at t=0.
        scheduler.reset(0);
        const auto submitted = scheduler.submit_task(0, AlgorithmTaskKind::kObservation, 0);
        FOGRE_CHECK(submitted.accepted);
        FOGRE_CHECK(submitted.target_finish_ns == 1'000'000);
        FOGRE_CHECK(submitted.started_immediately);

        // Default frequencies resolve to the chip profile's 1 GHz maximum.
        TargetTimingConfig defaults;
        defaults.enabled = true;
        defaults.service_time_ns = 2'000'000;
        defaults.target_chip = "loongson_2k0300";
        TargetTimingScheduler default_scheduler(defaults);
        FOGRE_CHECK(default_scheduler.config().service_time_ns == 2'000'000);
        FOGRE_CHECK(default_scheduler.config().effective_frequency_hz == 1'000'000'000ULL);
        FOGRE_CHECK(default_scheduler.config().reference_frequency_hz == 1'000'000'000ULL);

        // Service time measured at a faster 2 GHz clock runs on the 1 GHz target
        // at half speed: 500 us -> 1 ms.
        TargetTimingConfig fast;
        fast.enabled = true;
        fast.service_time_ns = 500'000;
        fast.target_chip = "loongson_2k0301";
        fast.reference_frequency_hz = 2'000'000'000ULL;
        fast.effective_frequency_hz = 1'000'000'000ULL;
        TargetTimingScheduler fast_scheduler(fast);
        FOGRE_CHECK(fast_scheduler.config().service_time_ns == 1'000'000);

        // Unknown chip and over-max frequency are rejected.
        TargetTimingConfig unknown = defaults;
        unknown.target_chip = "loongson_2k3000";
        bool threw = false;
        try {
            TargetTimingScheduler bad(unknown);
            (void)bad;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
        TargetTimingConfig overclock = defaults;
        overclock.effective_frequency_hz = 2'000'000'000ULL;
        threw = false;
        try {
            TargetTimingScheduler bad(overclock);
            (void)bad;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
        TargetTimingConfig orphan_freq = defaults;
        orphan_freq.target_chip.clear();
        orphan_freq.effective_frequency_hz = 500'000'000ULL;
        threw = false;
        try {
            TargetTimingScheduler bad(orphan_freq);
            (void)bad;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
        // Legacy configs without chip fields remain unchanged.
        TargetTimingConfig legacy;
        legacy.enabled = true;
        legacy.service_time_ns = 3'000'000;
        TargetTimingScheduler legacy_scheduler(legacy);
        FOGRE_CHECK(legacy_scheduler.config().service_time_ns == 3'000'000);
        FOGRE_CHECK(legacy_scheduler.config().target_chip.empty());
        FOGRE_CHECK(legacy_scheduler.config().effective_frequency_hz == 0U);
    }

    return fogrescue::test::summary("test_target_timing");
}
