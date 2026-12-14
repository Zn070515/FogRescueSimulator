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

    return fogrescue::test::summary("test_runtime_async");
}
