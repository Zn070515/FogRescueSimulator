// Experimental target-compute timing scheduler: serial server, latest-wins
// pending, deterministic simulation-time delay, realtime deadline miss recording
// and reset isolation.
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

    return fogrescue::test::summary("test_target_timing");
}
