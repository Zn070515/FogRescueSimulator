// W2/W3 runtime loop: frame -> delayed observation -> algorithm -> command
// provenance -> effective command, with generation/reset and exception isolation.
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/runtime.hpp"

using fogrescue::core::AlgorithmCommandIntent;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::CommandNoiseConfig;
using fogrescue::core::DebugOutput;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::make_debug_output;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;
using fogrescue::core::TimeNs;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

Frame make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture)
{
    return Frame(1, frame_id, generation, capture, capture, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kGray8, std::vector<std::uint8_t>{0, 1, 2, 3});
}

struct StepCall
{
    std::uint64_t frame_id = 0;
    std::uint64_t generation = 0;
    TimeNs capture_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    TimeNs sim_time_ns = 0;
};

struct RecordingAlgorithm : IAlgorithm
{
    std::vector<StepCall> calls;
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    std::string scene_id;
    bool fail_init = false;
    bool throw_init = false;
    int throw_remaining = 0;
    bool emit_command = true;
    double speed_cmd = 1.0;
    double steering_cmd = 0.25;
    SteeringKind steering_kind = SteeringKind::kFrontWheelRad;

    auto on_init(SceneDefinition const& scene) -> AlgorithmStatus override
    {
        ++init_count;
        scene_id = scene.id;
        if (throw_init) {
            throw std::runtime_error("init boom");
        }
        return fail_init ? AlgorithmStatus::kError : AlgorithmStatus::kOk;
    }

    auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult override
    {
        if (throw_remaining > 0) {
            --throw_remaining;
            throw std::runtime_error("step boom");
        }
        StepCall call;
        call.sim_time_ns = sim_time_ns;
        call.generation = observation.session_generation;
        if (observation.frame) {
            call.frame_id = observation.frame->frame_id();
            call.capture_time_ns = observation.frame->capture_time_ns();
            call.delivery_time_ns = observation.frame->delivery_time_ns();
        }
        calls.push_back(call);

        AlgorithmResult result;
        if (observation.frame) {
            result.debug = make_debug_output(*observation.frame);
            result.debug.texts.push_back("det:qr");
        }
        if (emit_command) {
            AlgorithmCommandIntent intent;
            intent.speed_mps = speed_cmd;
            intent.steering_kind = steering_kind;
            intent.steering_value = steering_cmd;
            result.command = intent;
        }
        return result;
    }

    auto on_reset() -> void override
    {
        ++reset_count;
        calls.clear();
    }

    auto on_shutdown() -> void override
    {
        ++shutdown_count;
    }
};

RuntimeConfig make_config(std::shared_ptr<SceneDefinition> const& scene, std::uint64_t seed)
{
    RuntimeConfig config;
    config.session.master_seed = seed;
    config.session.scene = scene;
    return config;
}

}  // namespace

int main()
{
    const std::string demo_path =
        std::string(FOGRE_SOURCE_DIR) + "/config/scenes/demo_fog_rescue.json";
    auto scene = std::make_shared<SceneDefinition>(load_scene_from_file(demo_path));

    // Runtime requires a non-null scene.
    FOGRE_CHECK(throws_invalid_argument([] {
        RuntimeConfig config;
        RecordingAlgorithm algorithm;
        SimulationRuntime runtime(config, algorithm);
    }));

    // Lifecycle: init on construction, shutdown on destruction.
    {
        RecordingAlgorithm algorithm;
        {
            RuntimeConfig config = make_config(scene, 42);
            SimulationRuntime runtime(config, algorithm);
            FOGRE_CHECK(algorithm.init_count == 1);
            FOGRE_CHECK(algorithm.scene_id == "demo_fog_rescue");
            FOGRE_CHECK(runtime.is_healthy());
            FOGRE_CHECK(runtime.error_count() == 0);
            FOGRE_CHECK(runtime.generation() == 1);
            FOGRE_CHECK(runtime.now_ns() == 0);
            FOGRE_CHECK(!runtime.is_paused());
            FOGRE_CHECK(algorithm.shutdown_count == 0);
        }
        FOGRE_CHECK(algorithm.shutdown_count == 1);
    }

    // init failure and exception isolation at init.
    {
        RecordingAlgorithm algorithm;
        algorithm.fail_init = true;
        RuntimeConfig config = make_config(scene, 1);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(!runtime.is_healthy());
        FOGRE_CHECK(runtime.error_count() == 1);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.now_ns() == 2'500'000);
    }
    {
        RecordingAlgorithm algorithm;
        algorithm.throw_init = true;
        RuntimeConfig config = make_config(scene, 1);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(!runtime.is_healthy());
        FOGRE_CHECK(runtime.error_count() == 1);
        FOGRE_CHECK(runtime.last_error().find("init boom") != std::string::npos);
    }

    // Full loop: 40 ms observation delay + 20 ms command delay, zero noise.
    {
        RecordingAlgorithm algorithm;
        RuntimeConfig config = make_config(scene, 42);
        config.observation.base_delay_ns = 40'000'000;
        config.command.base_delay_ns = 20'000'000;
        config.command.noise = CommandNoiseConfig{0.0, 0.0};
        SimulationRuntime runtime(config, algorithm);

        FOGRE_CHECK(runtime.submit_frame(make_frame(7, 1, 0)) == FrameSubmissionResult::kAccepted);
        for (int i = 0; i < 15; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.now_ns() == 37'500'000);
        FOGRE_CHECK(algorithm.calls.empty());
        FOGRE_CHECK(runtime.delivered_observations().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());

        FOGRE_CHECK(runtime.step_physics());  // 40 ms
        FOGRE_CHECK(runtime.now_ns() == 40'000'000);
        FOGRE_CHECK(algorithm.calls.size() == 1);
        if (algorithm.calls.size() == 1) {
            FOGRE_CHECK(algorithm.calls[0].frame_id == 7);
            FOGRE_CHECK(algorithm.calls[0].generation == 1);
            FOGRE_CHECK(algorithm.calls[0].capture_time_ns == 0);
            FOGRE_CHECK(algorithm.calls[0].delivery_time_ns == 40'000'000);
            FOGRE_CHECK(algorithm.calls[0].sim_time_ns == 40'000'000);
        }
        FOGRE_CHECK(runtime.delivered_observations().size() == 1);
        if (!runtime.delivered_observations().empty()) {
            const auto& delivered = runtime.delivered_observations()[0];
            FOGRE_CHECK(delivered.frame_id == 7);
            FOGRE_CHECK(delivered.target_delivery_time_ns == 40'000'000);
            FOGRE_CHECK(delivered.actual_delivery_time_ns == 40'000'000);
            FOGRE_CHECK(delivered.frame.delivery_time_ns() == 40'000'000);
        }
        FOGRE_CHECK(runtime.submitted_command_count() == 1);
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.debug_outputs().size() == 1);
        if (runtime.debug_outputs().size() == 1) {
            FOGRE_CHECK(runtime.debug_outputs()[0].source_frame_id == 7);
            FOGRE_CHECK(runtime.debug_outputs()[0].session_generation == 1);
            FOGRE_CHECK(runtime.debug_outputs()[0].texts.size() == 1);
            FOGRE_CHECK(runtime.debug_outputs()[0].texts[0] == "det:qr");
        }

        for (int i = 0; i < 7; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.now_ns() == 57'500'000);
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // 60 ms
        FOGRE_CHECK(runtime.now_ns() == 60'000'000);
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        if (runtime.effective_commands().size() == 1) {
            const auto& cmd = runtime.effective_commands()[0];
            FOGRE_CHECK(cmd.command_sequence == 1);
            FOGRE_CHECK(cmd.session_generation == 1);
            FOGRE_CHECK(cmd.steering_kind == SteeringKind::kFrontWheelRad);
            FOGRE_CHECK(cmd.issued_time_ns == 40'000'000);
            FOGRE_CHECK(cmd.target_effective_time_ns == 60'000'000);
            FOGRE_CHECK(cmd.actual_effective_time_ns == 60'000'000);
            FOGRE_CHECK(cmd.original_speed_mps == 1.0);
            FOGRE_CHECK(cmd.original_steering_value == 0.25);
            FOGRE_CHECK(cmd.speed_noise_delta_mps == 0.0);
            FOGRE_CHECK(cmd.steering_noise_delta == 0.0);
            FOGRE_CHECK(cmd.effective_speed_mps == 1.0);
            FOGRE_CHECK(cmd.effective_steering_value == 0.25);
        }
        FOGRE_CHECK(runtime.error_count() == 0);
    }

    // Noise/steering provenance and reset determinism (same seeds reproduce delta).
    {
        RecordingAlgorithm algorithm;
        algorithm.steering_kind = SteeringKind::kYawRateRadPerS;
        RuntimeConfig config = make_config(scene, 777);
        config.observation.base_delay_ns = 0;
        config.command.base_delay_ns = 0;
        config.command.noise = CommandNoiseConfig{0.05, 0.008726646};
        SimulationRuntime runtime(config, algorithm);

        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        double first_speed_delta = 0.0;
        double first_steer_delta = 0.0;
        if (runtime.effective_commands().size() == 1) {
            const auto& cmd = runtime.effective_commands()[0];
            FOGRE_CHECK(cmd.steering_kind == SteeringKind::kYawRateRadPerS);
            FOGRE_CHECK(cmd.target_effective_time_ns == 2'500'000);
            FOGRE_CHECK(cmd.actual_effective_time_ns == 2'500'000);
            FOGRE_CHECK(cmd.speed_noise_delta_mps != 0.0);
            FOGRE_CHECK(cmd.effective_speed_mps ==
                        cmd.original_speed_mps + cmd.speed_noise_delta_mps);
            FOGRE_CHECK(cmd.effective_steering_value ==
                        cmd.original_steering_value + cmd.steering_noise_delta);
            first_speed_delta = cmd.speed_noise_delta_mps;
            first_steer_delta = cmd.steering_noise_delta;
        }

        runtime.reset(1000);
        FOGRE_CHECK(runtime.generation() == 2);
        FOGRE_CHECK(runtime.now_ns() == 1000);
        FOGRE_CHECK(algorithm.reset_count == 1);
        FOGRE_CHECK(algorithm.calls.empty());
        FOGRE_CHECK(runtime.delivered_observations().empty());
        FOGRE_CHECK(runtime.debug_outputs().empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.submitted_command_count() == 0);

        // Old-generation frame is rejected; the new generation reproduces the noise stream.
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, 1000)) ==
                    FrameSubmissionResult::kStaleGeneration);
        FOGRE_CHECK(runtime.submit_frame(make_frame(3, 2, 1000)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.calls.size() == 1);
        if (algorithm.calls.size() == 1) {
            FOGRE_CHECK(algorithm.calls[0].frame_id == 3);
            FOGRE_CHECK(algorithm.calls[0].generation == 2);
        }
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        if (runtime.effective_commands().size() == 1) {
            const auto& cmd = runtime.effective_commands()[0];
            FOGRE_CHECK(cmd.session_generation == 2);
            FOGRE_CHECK(cmd.command_sequence == 1);
            FOGRE_CHECK(cmd.speed_noise_delta_mps == first_speed_delta);
            FOGRE_CHECK(cmd.steering_noise_delta == first_steer_delta);
        }
    }

    // Algorithm exception is caught, records an error and does not kill later steps.
    {
        RecordingAlgorithm algorithm;
        algorithm.throw_remaining = 1;
        RuntimeConfig config = make_config(scene, 5);
        config.observation.base_delay_ns = 0;
        config.command.base_delay_ns = 0;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        bool threw = false;
        try {
            FOGRE_CHECK(runtime.step_physics());
        } catch (...) {
            threw = true;
        }
        FOGRE_CHECK(!threw);
        FOGRE_CHECK(runtime.error_count() == 1);
        FOGRE_CHECK(runtime.last_error().find("step boom") != std::string::npos);
        FOGRE_CHECK(algorithm.calls.empty());
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.delivered_observations().size() == 1);
        FOGRE_CHECK(runtime.debug_outputs().size() == 1);
        if (!runtime.debug_outputs().empty()) {
            FOGRE_CHECK(!runtime.debug_outputs()[0].texts.empty());
        }

        const TimeNs capture = runtime.now_ns();
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, capture)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.calls.size() == 1);
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        FOGRE_CHECK(runtime.error_count() == 1);
    }

    // Pause/resume and advance_to.
    {
        RecordingAlgorithm algorithm;
        RuntimeConfig config = make_config(scene, 9);
        SimulationRuntime runtime(config, algorithm);
        runtime.pause();
        FOGRE_CHECK(runtime.is_paused());
        FOGRE_CHECK(!runtime.step_physics());
        FOGRE_CHECK(runtime.now_ns() == 0);
        runtime.resume();
        FOGRE_CHECK(runtime.advance_to(5'000'000) == 2);
        FOGRE_CHECK(runtime.now_ns() == 5'000'000);
        FOGRE_CHECK(runtime.advance_to(5'000'000) == 0);
    }

    return fogrescue::test::summary("test_runtime");
}
