// W3 external algorithm loading: C ABI shared-library plugin loading, runtime
// integration, atomic hot reload and failure-safe fallback.
#include <atomic>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"

using fogrescue::core::AlgorithmStatus;
using fogrescue::core::AlgorithmTaskKind;
using fogrescue::core::DynamicAlgorithm;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::MultiRateScheduleConfig;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;

namespace {

const std::filesystem::path kPluginAPath = FOGRE_PLUGIN_A_PATH;
const std::filesystem::path kPluginBPath = FOGRE_PLUGIN_B_PATH;
const std::filesystem::path kPluginBadAbiPath = FOGRE_PLUGIN_BAD_ABI_PATH;
const std::filesystem::path kPluginNoEntryPath = FOGRE_PLUGIN_NOENTRY_PATH;
const std::filesystem::path kPluginV2Path = FOGRE_PLUGIN_V2_PATH;
const std::filesystem::path kPluginV3Path = FOGRE_PLUGIN_V3_PATH;

template <typename Fn>
bool throws_exception(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

Frame make_frame(std::uint64_t frame_id, std::uint64_t generation, std::int64_t capture)
{
    return Frame(1, frame_id, generation, capture, capture, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kRgb8, std::vector<std::uint8_t>(12, 3));
}

bool contains_text(std::vector<fogrescue::core::DebugOutput> const& outputs,
                   std::string const& text)
{
    for (auto const& output : outputs) {
        for (auto const& line : output.texts) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

int main()
{
    // Invalid libraries fail cleanly at load time.
    FOGRE_CHECK(throws_exception(
        [] { DynamicAlgorithm bad(std::filesystem::path("nonexistent_algorithm_library")); }));
    FOGRE_CHECK(throws_exception([] { DynamicAlgorithm bad(kPluginNoEntryPath); }));
    FOGRE_CHECK(throws_exception([] { DynamicAlgorithm bad(kPluginBadAbiPath); }));

    // Standalone lifecycle: load A, init, reload to B (initialized candidate), errors keep B.
    {
        DynamicAlgorithm algorithm(kPluginAPath);
        FOGRE_CHECK(algorithm.library_path() == kPluginAPath);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);

        ObservationBundle bundle;
        bundle.session_generation = 2;
        auto result_a = algorithm.on_step(bundle, 123);
        FOGRE_CHECK(result_a.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result_a.command.has_value());
        if (result_a.command) {
            FOGRE_CHECK(result_a.command->speed_mps == 0.4);
            FOGRE_CHECK(result_a.command->steering_kind == SteeringKind::kFrontWheelRad);
            FOGRE_CHECK(result_a.command->steering_value == 0.1);
        }
        FOGRE_CHECK(result_a.debug.texts.size() == 1);
        if (result_a.debug.texts.size() == 1) {
            FOGRE_CHECK(result_a.debug.texts[0].find("plugin_a step=1 gen=2") != std::string::npos);
        }

        FOGRE_CHECK(algorithm.reload(kPluginBPath));
        FOGRE_CHECK(algorithm.library_path() == kPluginBPath);
        auto result_b = algorithm.on_step(bundle, 456);
        FOGRE_CHECK(result_b.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result_b.command.has_value());
        if (result_b.command) {
            FOGRE_CHECK(result_b.command->speed_mps == 0.8);
            FOGRE_CHECK(result_b.command->steering_kind == SteeringKind::kYawRateRadPerS);
            FOGRE_CHECK(result_b.command->steering_value == -0.2);
        }
        FOGRE_CHECK(result_b.debug.texts.size() == 1);
        if (result_b.debug.texts.size() == 1) {
            FOGRE_CHECK(result_b.debug.texts[0].find("plugin_b step=1 gen=2") != std::string::npos);
        }

        // Failed reload leaves plugin B active.
        FOGRE_CHECK(!algorithm.reload(std::filesystem::path("nonexistent_algorithm_library")));
        FOGRE_CHECK(!algorithm.reload(kPluginBadAbiPath));
        FOGRE_CHECK(!algorithm.reload(kPluginNoEntryPath));
        FOGRE_CHECK(algorithm.library_path() == kPluginBPath);
        auto result_still_b = algorithm.on_step(bundle, 789);
        FOGRE_CHECK(result_still_b.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result_still_b.command.has_value());
        if (result_still_b.command) {
            FOGRE_CHECK(result_still_b.command->speed_mps == 0.8);
        }

        algorithm.on_reset();
        algorithm.on_shutdown();
        algorithm.on_shutdown();  // idempotent
    }

    // C ABI v2 plugin: sensor observations reach plugins and frame-less sensor
    // steps are delivered through the shared library entry point.
    {
        DynamicAlgorithm algorithm(kPluginV2Path);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);
        ObservationBundle bundle;
        bundle.session_generation = 3;
        fogrescue::core::ImuSample imu;
        imu.valid = true;
        imu.sample_time_ns = 100;
        imu.delivery_time_ns = 120;
        imu.accel_forward_mps2 = 0.5;
        bundle.imu = imu;
        fogrescue::core::EncoderSample encoder;
        encoder.valid = true;
        encoder.left_ticks = 7;
        bundle.encoder = encoder;
        fogrescue::core::RangeSensorSample range;
        range.sensor_id = "tof_front";
        range.kind = fogrescue::core::RangeSensorKind::kTof;
        range.valid = true;
        range.detections.push_back(fogrescue::core::RangeDetection{1.25, 0.0});
        bundle.range_sensors.push_back(range);
        const auto result = algorithm.on_step(bundle, 200);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK(result.command->speed_mps == 0.6);
            FOGRE_CHECK(result.command->steering_value == 0.05);
        }
        FOGRE_CHECK(result.debug.texts.size() == 1);
        if (result.debug.texts.size() == 1) {
            FOGRE_CHECK(result.debug.texts[0].find("v2 step=1 frame=0 imu=1 enc=1 ranges=1") !=
                        std::string::npos);
        }
        algorithm.on_reset();
        algorithm.on_shutdown();
    }

    // End-to-end runtime integration and hot reload while paused.
    {
        std::shared_ptr<SceneDefinition> scene = std::make_shared<SceneDefinition>();
        DynamicAlgorithm algorithm(kPluginAPath);
        {
            RuntimeConfig config;
            config.session.scene = scene;
            config.observation.base_delay_ns = 0;
            config.command.base_delay_ns = 0;
            SimulationRuntime runtime(config, algorithm);
            FOGRE_CHECK(runtime.is_healthy());
            FOGRE_CHECK(runtime.error_count() == 0);

            FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(runtime.effective_commands().size() == 1);
            if (runtime.effective_commands().size() == 1) {
                FOGRE_CHECK(runtime.effective_commands()[0].original_speed_mps == 0.4);
                FOGRE_CHECK(runtime.effective_commands()[0].steering_kind ==
                            SteeringKind::kFrontWheelRad);
            }
            FOGRE_CHECK(contains_text(runtime.debug_outputs(), "plugin_a step=1 gen=1"));

            runtime.pause();
            FOGRE_CHECK(algorithm.reload(kPluginBPath));
            runtime.resume();

            const std::int64_t capture = runtime.now_ns();
            FOGRE_CHECK(runtime.submit_frame(make_frame(2, 1, capture)) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(runtime.effective_commands().size() == 2);
            if (runtime.effective_commands().size() == 2) {
                const auto& cmd = runtime.effective_commands()[1];
                FOGRE_CHECK(cmd.original_speed_mps == 0.8);
                FOGRE_CHECK(cmd.steering_kind == SteeringKind::kYawRateRadPerS);
                FOGRE_CHECK(cmd.original_steering_value == -0.2);
            }
            FOGRE_CHECK(contains_text(runtime.debug_outputs(), "plugin_b step=1 gen=1"));

            FOGRE_CHECK(!algorithm.reload(kPluginBadAbiPath));
            const std::int64_t capture2 = runtime.now_ns();
            FOGRE_CHECK(runtime.submit_frame(make_frame(3, 1, capture2)) ==
                        FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(runtime.effective_commands().size() == 3);
            if (runtime.effective_commands().size() == 3) {
                FOGRE_CHECK(runtime.effective_commands()[2].original_speed_mps == 0.8);
            }
            FOGRE_CHECK(contains_text(runtime.debug_outputs(), "plugin_b step=2 gen=1"));
            FOGRE_CHECK(runtime.error_count() == 0);
        }
        // Runtime destroyed: DynamicAlgorithm shut down and library unloaded cleanly.
    }

    // C ABI v3 plugin: accepts multi-rate decision/control/emergency tasks and
    // receives task kind through the v3 view; v2 plugins remain observation-only.
    {
        DynamicAlgorithm algorithm(kPluginV3Path);
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);

        RuntimeConfig config;
        config.session.scene = std::make_shared<SceneDefinition>();
        config.session.physics_step_ns = 10'000'000;
        config.observation.base_delay_ns = 0;
        config.command.base_delay_ns = 0;
        MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 20'000'000;
        schedule.control_enabled = true;
        schedule.control_period_ns = 10'000'000;
        config.multirate = schedule;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.is_healthy());
        for (int i = 0; i < 2; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.control_task_steps() == 2U);
        FOGRE_CHECK(runtime.decision_task_steps() == 1U);
        FOGRE_CHECK(runtime.emergency_task_steps() == 0U);
        runtime.request_emergency_task();
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.control_task_steps() == 3U);
        FOGRE_CHECK(runtime.emergency_task_steps() == 1U);
        FOGRE_CHECK(contains_text(runtime.debug_outputs(), "v3 step="));
        FOGRE_CHECK(contains_text(runtime.debug_outputs(), "task=2"));
        FOGRE_CHECK(contains_text(runtime.debug_outputs(), "task=3"));
        FOGRE_CHECK(contains_text(runtime.debug_outputs(), "task=4"));
        FOGRE_CHECK(contains_text(runtime.debug_outputs(), "frame=0"));
        FOGRE_CHECK(!runtime.effective_commands().empty());
        bool saw_control = false;
        bool saw_emergency = false;
        bool saw_decision = false;
        for (auto const& command : runtime.effective_commands()) {
            if (command.original_speed_mps == 0.2 && command.original_steering_value == -0.05) {
                saw_control = true;
            }
            if (command.original_speed_mps == 0.0) {
                saw_emergency = true;
            }
            if (command.original_speed_mps == 0.3) {
                saw_decision = true;
            }
        }
        FOGRE_CHECK(saw_control);
        FOGRE_CHECK(saw_emergency);
        FOGRE_CHECK(saw_decision);
        FOGRE_CHECK(runtime.error_count() == 0);
        runtime.reset(0);
        FOGRE_CHECK(runtime.decision_task_steps() == 0U);
        FOGRE_CHECK(runtime.control_task_steps() == 0U);
        FOGRE_CHECK(runtime.emergency_task_steps() == 0U);
    }
    {
        DynamicAlgorithm v2(kPluginV2Path);
        FOGRE_CHECK(v2.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(!v2.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(!v2.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!v2.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(v2.on_init() == AlgorithmStatus::kOk);
        RuntimeConfig config;
        config.session.scene = std::make_shared<SceneDefinition>();
        config.session.physics_step_ns = 10'000'000;
        MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 20'000'000;
        schedule.control_enabled = true;
        schedule.control_period_ns = 10'000'000;
        config.multirate = schedule;
        SimulationRuntime runtime(config, v2);
        for (int i = 0; i < 3; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.decision_task_steps() == 0U);
        FOGRE_CHECK(runtime.control_task_steps() == 0U);
        FOGRE_CHECK(runtime.effective_commands().empty());
    }

    // Hot reload updates the lock-free task-kind capability snapshot: v2 only
    // observation, v3 advertises its mask, reverting to v2 restores observation-only.
    {
        DynamicAlgorithm algorithm(kPluginV2Path);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(algorithm.reload(kPluginV3Path));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(algorithm.reload(kPluginV2Path));
        FOGRE_CHECK(algorithm.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(!algorithm.reload(kPluginBadAbiPath));
        FOGRE_CHECK(!algorithm.accepts_task_kind(AlgorithmTaskKind::kDecision));
        algorithm.on_shutdown();
    }

    // Concurrent on_step calls from an async worker and hot reload must not
    // race library unloading or use freed plugin state.
    {
        DynamicAlgorithm algorithm(kPluginAPath);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        std::atomic<bool> stop{false};
        std::atomic<int> failures{0};
        std::thread worker([&] {
            while (!stop.load(std::memory_order_acquire)) {
                const auto result = algorithm.on_step(bundle, 123'456);
                if (result.status != AlgorithmStatus::kOk || !result.command.has_value() ||
                    !(result.command->speed_mps == 0.4 || result.command->speed_mps == 0.8)) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
        for (int i = 0; i < 40; ++i) {
            const auto& target = (i % 2 == 0) ? kPluginBPath : kPluginAPath;
            if (!algorithm.reload(target)) {
                failures.fetch_add(1, std::memory_order_relaxed);
            }
        }
        stop.store(true, std::memory_order_release);
        worker.join();
        FOGRE_CHECK(failures.load() == 0);
        algorithm.on_shutdown();
    }

    return fogrescue::test::summary("test_dynamic_algorithm");
}
