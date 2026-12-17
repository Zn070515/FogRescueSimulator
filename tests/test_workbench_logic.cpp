// Non-GL workbench logic smoke tests (built when FOGRE_BUILD_WORKBENCH_GUI=ON):
// model/algorithm workspace configuration, error states, plugin lifecycle and
// state JSON without requiring an OpenGL context.
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "algorithm_workspace.hpp"
#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/algorithm_slot.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/world.hpp"
#include "latest_wins_task_runner.hpp"
#include "model_workspace.hpp"
#include "replay_workspace.hpp"
#include "scene_map.hpp"
#include "scene_workspace.hpp"

using fogrescue::core::Frame;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::workbench_ui::AlgorithmWorkspace;
using fogrescue::workbench_ui::AlgorithmWorkspaceConfig;
using fogrescue::workbench_ui::ModelBackend;
using fogrescue::workbench_ui::ModelWorkspace;
using fogrescue::workbench_ui::ModelWorkspaceConfig;
using fogrescue::workbench_ui::ReplayWorkspace;
using fogrescue::workbench_ui::ReplayWorkspaceConfig;
using fogrescue::workbench_ui::scene_entity_contains;
using fogrescue::workbench_ui::SceneEntityInfo;
using fogrescue::workbench_ui::SceneMapInteraction;
using fogrescue::workbench_ui::SceneMapTransform;
using fogrescue::workbench_ui::SceneWorkspace;
using fogrescue::workbench_ui::SceneWorkspaceConfig;

namespace {

Frame make_frame()
{
    return Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kGray8,
                 std::vector<std::uint8_t>{1, 2, 3, 4});
}

Frame make_frame_with_id(std::uint64_t frame_id)
{
    return Frame(1, frame_id, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kGray8,
                 std::vector<std::uint8_t>{1, 2, 3, 4});
}

struct TaskGate
{
    std::mutex mutex;
    std::condition_variable cv;
    bool started = false;
    bool release = false;
    std::vector<std::uint64_t> executed;
};

template <typename Exception, typename Fn>
bool throws_as(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (Exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    const Frame frame = make_frame();

    // Latest-wins task runner: one in-flight job is preserved, the pending slot
    // keeps only the newest submission, and results are delivered to the caller.
    {
        auto gate = std::make_shared<TaskGate>();
        fogrescue::workbench_ui::LatestWinsTaskRunner<std::uint64_t> runner(
            [gate](Frame const& submitted) -> std::uint64_t {
                {
                    std::unique_lock<std::mutex> lock(gate->mutex);
                    gate->executed.push_back(submitted.frame_id());
                    gate->started = true;
                    gate->cv.notify_all();
                    gate->cv.wait(lock, [&gate] { return gate->release; });
                }
                return submitted.frame_id() * 10U;
            });
        const auto first = runner.submit(make_frame_with_id(1));
        FOGRE_CHECK(first.accepted);
        FOGRE_CHECK(!first.replaced);
        {
            std::unique_lock<std::mutex> lock(gate->mutex);
            gate->cv.wait(lock, [&gate] { return gate->started; });
        }
        const auto second = runner.submit(make_frame_with_id(2));
        FOGRE_CHECK(second.accepted);
        FOGRE_CHECK(!second.replaced);
        const auto third = runner.submit(make_frame_with_id(3));
        FOGRE_CHECK(third.accepted);
        FOGRE_CHECK(third.replaced);
        {
            std::lock_guard<std::mutex> lock(gate->mutex);
            gate->release = true;
        }
        gate->cv.notify_all();
        runner.wait_idle();
        const auto completed = runner.take_completed();
        FOGRE_CHECK(completed.size() == 2U);
        if (completed.size() == 2U) {
            FOGRE_CHECK(completed[0] == 10U);
            FOGRE_CHECK(completed[1] == 30U);
        }
        FOGRE_CHECK(gate->executed.size() == 2U);
        if (gate->executed.size() == 2U) {
            FOGRE_CHECK(gate->executed[0] == 1U);
            FOGRE_CHECK(gate->executed[1] == 3U);
        }
        const auto status = runner.status();
        FOGRE_CHECK(!status.pending);
        FOGRE_CHECK(!status.in_flight);
        FOGRE_CHECK(status.submitted_count == 3U);
        FOGRE_CHECK(status.replaced_count == 1U);
        FOGRE_CHECK(status.completed_count == 2U);
        runner.stop();
        FOGRE_CHECK(!runner.submit(make_frame_with_id(5)).accepted);
    }

    // Latest-wins task runner: cancel_and_wait drops pending, lets in-flight finish,
    // discard_completed clears undelivered results and stop is idempotent.
    {
        auto gate = std::make_shared<TaskGate>();
        fogrescue::workbench_ui::LatestWinsTaskRunner<std::uint64_t> runner(
            [gate](Frame const& submitted) -> std::uint64_t {
                {
                    std::unique_lock<std::mutex> lock(gate->mutex);
                    gate->executed.push_back(submitted.frame_id());
                    gate->started = true;
                    gate->cv.notify_all();
                    gate->cv.wait(lock, [&gate] { return gate->release; });
                }
                return submitted.frame_id() * 10U;
            });
        FOGRE_CHECK(runner.submit(make_frame_with_id(1)).accepted);
        {
            std::unique_lock<std::mutex> lock(gate->mutex);
            gate->cv.wait(lock, [&gate] { return gate->started; });
        }
        FOGRE_CHECK(runner.submit(make_frame_with_id(2)).accepted);
        std::thread canceller([&runner] { runner.cancel_and_wait(); });
        for (int spins = 0; spins < 100000 && runner.status().pending; ++spins) {
            std::this_thread::yield();
        }
        FOGRE_CHECK(!runner.status().pending);
        FOGRE_CHECK(runner.status().in_flight);
        {
            std::lock_guard<std::mutex> lock(gate->mutex);
            gate->release = true;
        }
        gate->cv.notify_all();
        canceller.join();
        runner.wait_idle();
        FOGRE_CHECK(!runner.status().pending);
        FOGRE_CHECK(!runner.status().in_flight);
        const auto completed = runner.take_completed();
        FOGRE_CHECK(completed.size() == 1U);
        if (completed.size() == 1U) {
            FOGRE_CHECK(completed[0] == 10U);
        }
        FOGRE_CHECK(gate->executed.size() == 1U);
        if (gate->executed.size() == 1U) {
            FOGRE_CHECK(gate->executed[0] == 1U);
        }
        FOGRE_CHECK(runner.submit(make_frame_with_id(3)).accepted);
        runner.wait_idle();
        runner.discard_completed();
        FOGRE_CHECK(runner.take_completed().empty());
        runner.stop();
        runner.stop();
        FOGRE_CHECK(!runner.submit(make_frame_with_id(4)).accepted);
    }

    // Latest-wins task runner: an exception thrown by the task must not terminate
    // the worker thread; the runner delivers a default result and stays usable.
    {
        fogrescue::workbench_ui::LatestWinsTaskRunner<std::uint64_t> runner(
            [](Frame const&) -> std::uint64_t { throw std::runtime_error("task failed"); });
        FOGRE_CHECK(runner.submit(make_frame_with_id(1)).accepted);
        runner.wait_idle();
        const auto completed = runner.take_completed();
        FOGRE_CHECK(completed.size() == 1U);
        if (completed.size() == 1U) {
            FOGRE_CHECK(completed[0] == 0U);
        }
        FOGRE_CHECK(runner.status().completed_count == 1U);
        FOGRE_CHECK(!runner.submit(make_frame_with_id(2)).replaced);
        runner.wait_idle();
        FOGRE_CHECK(runner.take_completed().size() == 1U);
        runner.stop();
    }

    // Model workspace: not configured.
    {
        ModelWorkspace workspace(ModelWorkspaceConfig{});
        const auto& state = workspace.state();
        FOGRE_CHECK(state.status == "not_configured");
        FOGRE_CHECK(!state.configured);
        FOGRE_CHECK(!workspace.run_on_frame(frame));
        FOGRE_CHECK(!workspace.submit_frame(frame));
        FOGRE_CHECK(!workspace.poll_async());
        FOGRE_CHECK(!state.has_result);
        FOGRE_CHECK(state.reload_count == 0);
        const std::string json = workspace.state_json(true, 1, 1);
        FOGRE_CHECK(json.find("\"status\": \"not_configured\"") != std::string::npos);
        FOGRE_CHECK(json.find("\"has_result\": false") != std::string::npos);
    }

    // Model workspace: unsupported backend becomes ERROR state.
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend_text = "foo";
        ModelWorkspace workspace(config);
        const auto& state = workspace.state();
        FOGRE_CHECK(state.status == "error");
        FOGRE_CHECK(state.error_message.find("unsupported model backend 'foo'") !=
                    std::string::npos);
        FOGRE_CHECK(!state.has_result);
        FOGRE_CHECK(!workspace.run_on_frame(frame));
        FOGRE_CHECK(state.attempt_count == 0);
        const std::string json = workspace.state_json(true, 1, 1);
        FOGRE_CHECK(json.find("\"backend\": \"foo\"") != std::string::npos);
    }

    // Model workspace: incomplete configuration / missing runtime library.
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend = ModelBackend::kOnnx;
        config.backend_text = "onnx";
        ModelWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "error");
        FOGRE_CHECK(workspace.state().error_message.find("--model-profile") != std::string::npos);
        FOGRE_CHECK(!workspace.state().has_profile);
    }

    // Model workspace: missing model path, missing runtime, profile load error
    // and unsupported ONNX task all produce explicit ERROR states.
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend = ModelBackend::kOnnx;
        config.backend_text = "onnx";
        config.profile_path = "profile.json";
        ModelWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "error");
        FOGRE_CHECK(workspace.state().error_message.find("--model-path") != std::string::npos);
    }
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend = ModelBackend::kOnnx;
        config.backend_text = "onnx";
        config.profile_path = "profile.json";
        config.model_path = "model.onnx";
        ModelWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "error");
        FOGRE_CHECK(workspace.state().error_message.find("missing runtime library for onnx") !=
                    std::string::npos);
    }
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend = ModelBackend::kTflite;
        config.backend_text = "tflite";
        config.profile_path = "nonexistent_profile.json";
        config.model_path = "model.tflite";
        config.runtime_library_path = "runtime.dll";
        ModelWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "error");
        FOGRE_CHECK(workspace.state().error_message.find("profile load error") !=
                    std::string::npos);
        FOGRE_CHECK(!workspace.state().has_profile);
    }
#ifdef FOGRE_SOURCE_DIR
    {
        ModelWorkspaceConfig config;
        config.supplied_any_option = true;
        config.backend = ModelBackend::kOnnx;
        config.backend_text = "onnx";
        config.profile_path =
            std::string(FOGRE_SOURCE_DIR) + "/config/models/yolo_grid_detection.example.json";
        config.model_path = "model.onnx";
        config.runtime_library_path = "runtime.dll";
        ModelWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "error");
        FOGRE_CHECK(workspace.state().has_profile);
        FOGRE_CHECK(workspace.state().error_message.find("model load error") != std::string::npos);
        FOGRE_CHECK(workspace.state().attempt_count == 0);
        const std::string json = workspace.state_json(true, 1, 1);
        FOGRE_CHECK(json.find("\"has_profile\": true") != std::string::npos);
        FOGRE_CHECK(json.find("\"task\": \"detection\"") != std::string::npos);
        FOGRE_CHECK(json.find("\"id\": \"yolo_grid_5class_example\"") != std::string::npos);
    }
#endif

    // Algorithm workspace: not configured and missing plugin errors.
    {
        AlgorithmWorkspace workspace(AlgorithmWorkspaceConfig{});
        FOGRE_CHECK(workspace.state().status == "not_configured");
        FOGRE_CHECK(!workspace.run_on_frame(frame));
        FOGRE_CHECK(!workspace.submit_frame(frame));
        FOGRE_CHECK(!workspace.poll_async());
        FOGRE_CHECK(workspace.state().reload_count == 0);
        FOGRE_CHECK(workspace.state_json(true, 1, 1).find("\"abi_version\": 2") !=
                    std::string::npos);
        FOGRE_CHECK(workspace.state_json(true, 1, 1).find("\"abi_versions_supported\"") !=
                    std::string::npos);

        AlgorithmWorkspaceConfig missing;
        missing.supplied_any_option = true;
        missing.plugin_path = "nonexistent_workbench_plugin";
        AlgorithmWorkspace broken(missing);
        FOGRE_CHECK(broken.state().status == "error");
        FOGRE_CHECK(!broken.state().error_message.empty());
        FOGRE_CHECK(!broken.run_on_frame(frame));
        FOGRE_CHECK(broken.state().attempt_count == 0);
    }

#ifdef FOGRE_PLUGIN_A_PATH
    // AlgorithmSlot: safe switch between demo-like and plugin backends (no GL).
    // (covered by core.algorithm_slot as well; this smoke keeps workspace logic embedded)
#ifdef FOGRE_PLUGIN_A_PATH
    {
        auto demo = std::make_shared<fogrescue::algorithms::DemoVisionAlgorithm>();
        fogrescue::core::AlgorithmSlot slot(demo, "DemoVisionAlgorithm");
        FOGRE_CHECK(slot.on_init() == fogrescue::core::AlgorithmStatus::kOk);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        bundle.frame = frame;
        auto demo_result = slot.on_step(bundle, 0);
        FOGRE_CHECK(demo_result.status == fogrescue::core::AlgorithmStatus::kOk);
        auto plugin = std::make_shared<fogrescue::core::DynamicAlgorithm>(FOGRE_PLUGIN_A_PATH);
        FOGRE_CHECK(slot.replace(plugin, "plugin:fogrescue_test_plugin_a.dll"));
        FOGRE_CHECK(slot.active_id().find("plugin:") == 0);
        FOGRE_CHECK(slot.switch_count() == 1);
        auto plugin_result = slot.on_step(bundle, 0);
        FOGRE_CHECK(plugin_result.status == fogrescue::core::AlgorithmStatus::kOk);
        FOGRE_CHECK(plugin_result.command.has_value());
        if (plugin_result.command) {
            FOGRE_CHECK_NEAR(plugin_result.command->speed_mps, 0.4, 1e-12);
        }
        FOGRE_CHECK(slot.replace(demo, "DemoVisionAlgorithm"));
        FOGRE_CHECK(slot.active_id() == "DemoVisionAlgorithm");
    }
#endif

    // Algorithm workspace: load test plugin A, execute, hot reload and verify outputs.
    {
        AlgorithmWorkspaceConfig config;
        config.supplied_any_option = true;
        config.plugin_path = FOGRE_PLUGIN_A_PATH;
        AlgorithmWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "ready");
        FOGRE_CHECK(workspace.state().reload_count == 1);
        FOGRE_CHECK(workspace.run_on_frame(frame));
        const auto& state = workspace.state();
        FOGRE_CHECK(state.has_result);
        FOGRE_CHECK(state.has_command);
        FOGRE_CHECK_NEAR(state.command_speed_mps, 0.4, 1e-12);
        FOGRE_CHECK(state.steering_kind == "front_wheel_rad");
        FOGRE_CHECK_NEAR(state.command_steering_value, 0.1, 1e-12);
        FOGRE_CHECK(!state.texts.empty());
        if (!state.texts.empty()) {
            FOGRE_CHECK(state.texts[0].find("plugin_a step=1 gen=1") != std::string::npos);
        }
        FOGRE_CHECK(state.result_frame_id == 1);
        FOGRE_CHECK(state.result_generation == 1);
        FOGRE_CHECK(!workspace.is_result_stale(true, 1, 1));
        FOGRE_CHECK(workspace.is_result_stale(true, 2, 1));
        FOGRE_CHECK(workspace.is_result_stale(false, 0, 0));
        FOGRE_CHECK(workspace.state_json(true, 1, 1).find("\"result_stale\": false") !=
                    std::string::npos);

        FOGRE_CHECK(workspace.reload());
        FOGRE_CHECK(workspace.state().status == "ready");
        FOGRE_CHECK(workspace.state().reload_count == 2);
        FOGRE_CHECK(!workspace.state().has_result);
        FOGRE_CHECK(workspace.run_on_frame(frame));
        FOGRE_CHECK(workspace.state().success_count == 1);
    }

    // Algorithm workspace: async latest-wins worker runs real plugin off the caller thread.
    {
        AlgorithmWorkspaceConfig config;
        config.supplied_any_option = true;
        config.plugin_path = FOGRE_PLUGIN_A_PATH;
        AlgorithmWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "ready");
        const Frame async_frame = make_frame_with_id(2);
        FOGRE_CHECK(workspace.submit_frame(async_frame));
        FOGRE_CHECK(workspace.state().attempt_count == 1);
        FOGRE_CHECK(workspace.state().async_busy);
        workspace.wait_async_idle();
        FOGRE_CHECK(!workspace.state().async_busy);
        FOGRE_CHECK(workspace.poll_async());
        const auto& async_state = workspace.state();
        FOGRE_CHECK(async_state.has_result);
        FOGRE_CHECK(async_state.success_count == 1);
        FOGRE_CHECK(async_state.result_frame_id == 2);
        FOGRE_CHECK(async_state.result_generation == 1);
        FOGRE_CHECK(async_state.has_command);
        FOGRE_CHECK_NEAR(async_state.command_speed_mps, 0.4, 1e-12);
        FOGRE_CHECK(!async_state.texts.empty());
        if (!async_state.texts.empty()) {
            FOGRE_CHECK(async_state.texts[0].find("plugin_a step=1 gen=1") != std::string::npos);
        }
        FOGRE_CHECK(!workspace.poll_async());
        const std::string async_json = workspace.state_json(true, 2, 1);
        FOGRE_CHECK(async_json.find("\"execution\": \"async_worker\"") != std::string::npos);
        FOGRE_CHECK(async_json.find("\"async_busy\": false") != std::string::npos);
        FOGRE_CHECK(async_json.find("\"replaced_count\": 0") != std::string::npos);
        // Sync helper after async use remains consistent.
        FOGRE_CHECK(workspace.run_on_frame(frame));
        FOGRE_CHECK(workspace.state().result_frame_id == 1);
    }
#endif

    // Replay workspace: strict log loading, generation selection, time/event
    // scrubbing, playback and recorded-frame preview decoding.
    {
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_replay_workspace_test";
        std::filesystem::create_directories(temp_dir);
        const auto log_path = temp_dir / "experiment.json";
        using Json = nlohmann::json;
        const Json metadata = {
            {"manifest_version", 2},
            {"scenario_id", "replay_test"},
            {"algorithm_id", "DemoVisionAlgorithm"},
            {"model_id", "none"},
            {"build_version", "test-build"},
            {"determinism", "fixed-seed synchronous deterministic"},
            {"vehicle",
             {{"model_id", "TestVehicleStub"},
              {"calibration_status", "UNCALIBRATED"},
              {"calibrated", false}}},
            {"mission",
             {{"id", "replay_mission"},
              {"status", "experimental"},
              {"rule_count", 1},
              {"rules", Json::array()}}},
            {"run_config",
             {{"scene_status", "experimental"},
              {"algorithm_mode", "deterministic_synchronous"},
              {"sensor_triggered_algorithm", true},
              {"sensors", {{"configured", true}}},
              {"localization", {{"configured", true}}},
              {"collisions", {{"enabled", true}}},
              {"target_timing", {{"enabled", false}}}}},
            {"recording",
             {{"record_frame_pixels", true}, {"max_events", 16}, {"overflow", "drop_oldest"}}}};

        fogrescue::core::ExperimentRecorderConfig rec_config;
        rec_config.max_events = 32;
        fogrescue::core::ExperimentRecorder recorder(rec_config, metadata.dump());
        const std::vector<std::uint8_t> pixels1{255, 0, 0, 0, 255, 0, 0, 0, 255, 1, 2, 3};
        const std::vector<std::uint8_t> pixels2{9, 8, 7, 6, 5, 4, 3, 2, 1, 10, 20, 30};
        auto obs_payload = [](std::uint64_t frame_id, std::uint64_t generation,
                              std::int64_t capture_ns, std::vector<std::uint8_t> const& pixels) {
            Json payload = {{"frame_id", frame_id},
                            {"session_generation", generation},
                            {"capture_time_ns", capture_ns},
                            {"width", 2},
                            {"height", 2},
                            {"pixel_format", "rgb8"},
                            {"frame_pixels_recorded", true},
                            {"frame_pixels_base64",
                             fogrescue::core::base64_encode(
                                 std::span<std::uint8_t const>(pixels.data(), pixels.size()))}};
            return payload.dump();
        };
        recorder.record(0, "session_start", R"({"generation":1})", 1);
        recorder.record(10'000'000, "observation", obs_payload(1, 1, 5'000'000, pixels1), 1);
        recorder.record(20'000'000, "effective_command",
                        R"({"command_sequence":1,"original_speed_mps":0.5})", 1);
        recorder.record(0, "session_reset", R"({"old_generation":1,"new_generation":2})", 2);
        recorder.record(5'000'000, "observation", obs_payload(1, 2, 2'000'000, pixels2), 2);
        recorder.record(15'000'000, "debug_output", R"({"texts":["road_center_x"]})", 2);
        recorder.save_json(log_path);

        ReplayWorkspaceConfig config;
        config.log_path = log_path;
        config.supplied_any_option = true;
        ReplayWorkspace workspace(config);
        const auto& loaded_state = workspace.state();
        FOGRE_CHECK(loaded_state.status == "loaded");
        FOGRE_CHECK(loaded_state.loaded);
        FOGRE_CHECK(loaded_state.total_events == 6U);
        FOGRE_CHECK(loaded_state.generations.size() == 2U);
        if (loaded_state.generations.size() == 2U) {
            FOGRE_CHECK(loaded_state.generations[0] == 1U);
            FOGRE_CHECK(loaded_state.generations[1] == 2U);
        }
        FOGRE_CHECK(loaded_state.selected_generation == 2U);
        FOGRE_CHECK(loaded_state.event_count_in_generation == 3U);
        FOGRE_CHECK(loaded_state.start_time_ns == 0);
        FOGRE_CHECK(loaded_state.end_time_ns == 15'000'000);
        FOGRE_CHECK(loaded_state.cursor_time_ns == 0);
        FOGRE_CHECK(loaded_state.has_selected_event);
        FOGRE_CHECK(loaded_state.selected_event_kind == "session_reset");
        FOGRE_CHECK(loaded_state.cursor_event_count == 1U);
        FOGRE_CHECK(loaded_state.frames_with_pixels == 1U);
        FOGRE_CHECK(loaded_state.frame.rgb.empty());
        FOGRE_CHECK(loaded_state.metadata_lines.size() >= 6U);

        workspace.set_cursor_time(5'000'000);
        FOGRE_CHECK(workspace.state().cursor_event_count == 2U);
        FOGRE_CHECK(workspace.state().selected_event_kind == "observation");
        FOGRE_CHECK(workspace.state().frame.width == 2);
        FOGRE_CHECK(workspace.state().frame.height == 2);
        FOGRE_CHECK(!workspace.state().frame.rgb.empty());
        if (!workspace.state().frame.rgb.empty()) {
            FOGRE_CHECK(workspace.state().frame.rgb.size() == 12U);
            FOGRE_CHECK(workspace.state().frame.rgb[0] == 9U);
            FOGRE_CHECK(workspace.state().frame.rgb[11] == 30U);
        }
        workspace.step_event(1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 15'000'000);
        FOGRE_CHECK(workspace.state().selected_event_kind == "debug_output");
        FOGRE_CHECK(!workspace.state().frame.rgb.empty());
        workspace.step_event(-1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 5'000'000);

        workspace.cycle_generation();
        FOGRE_CHECK(workspace.state().selected_generation == 1U);
        workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(workspace.state().selected_event_kind == "observation");
        FOGRE_CHECK(!workspace.state().frame.rgb.empty());
        if (!workspace.state().frame.rgb.empty()) {
            FOGRE_CHECK(workspace.state().frame.rgb[0] == 255U);
            FOGRE_CHECK(workspace.state().frame.rgb[1] == 0U);
        }
        workspace.seek_relative(-5'000'000);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 5'000'000);
        workspace.seek_start();
        FOGRE_CHECK(workspace.state().cursor_time_ns == 0);
        workspace.seek_end();
        FOGRE_CHECK(workspace.state().cursor_time_ns == 20'000'000);
        workspace.toggle_playing();
        FOGRE_CHECK(workspace.state().playing);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 0);
        workspace.advance_playback(12'000'000);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 12'000'000);
        FOGRE_CHECK(workspace.state().playing);
        workspace.advance_playback(20'000'000);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 20'000'000);
        FOGRE_CHECK(!workspace.state().playing);
        const std::string replay_json = workspace.state_json();
        FOGRE_CHECK(replay_json.find("\"selected_generation\": 1") != std::string::npos);
        FOGRE_CHECK(replay_json.find("\"loaded\": true") != std::string::npos);

        // Playback rate scales wall-clock advance; invalid rates are rejected.
        workspace.seek_start();
        workspace.set_playback_rate(2.0);
        FOGRE_CHECK_NEAR(workspace.state().playback_rate, 2.0, 1e-12);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 0);
        workspace.toggle_playing();
        workspace.advance_playback(5'000'000);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 10'000'000);
        FOGRE_CHECK(workspace.state().playing);
        workspace.advance_playback(10'000'000);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 20'000'000);
        FOGRE_CHECK(!workspace.state().playing);
        FOGRE_CHECK(throws_as<std::invalid_argument>([&] { workspace.set_playback_rate(0.1); }));
        FOGRE_CHECK(throws_as<std::invalid_argument>([&] { workspace.set_playback_rate(9.0); }));
        FOGRE_CHECK(throws_as<std::invalid_argument>(
            [&] { workspace.set_playback_rate(std::numeric_limits<double>::quiet_NaN()); }));
        FOGRE_CHECK_NEAR(workspace.state().playback_rate, 2.0, 1e-12);

        // Recorded-frame stepping jumps between observation events with pixels.
        workspace.seek_start();
        FOGRE_CHECK(workspace.state().recorded_frame_events == 1U);
        FOGRE_CHECK(workspace.state().frame_step_index == 0U);
        workspace.step_frame(1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 10'000'000);
        FOGRE_CHECK(workspace.state().frame_step_index == 1U);
        FOGRE_CHECK(!workspace.state().frame.rgb.empty());
        workspace.step_frame(1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 10'000'000);
        workspace.seek_end();
        FOGRE_CHECK(workspace.state().frame_step_index == 1U);
        workspace.step_frame(-1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 10'000'000);
        FOGRE_CHECK(workspace.state().selected_event_kind == "observation");

        // Event kind filter and search restrict matching events/stepping.
        workspace.set_event_filter("effective_command", "");
        FOGRE_CHECK(workspace.state().event_kind_filter == "effective_command");
        FOGRE_CHECK(workspace.state().matching_event_count == 1U);
        workspace.seek_start();
        workspace.step_matching_event(1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 20'000'000);
        FOGRE_CHECK(workspace.state().selected_event_kind == "effective_command");
        workspace.step_matching_event(-1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 0);

        workspace.set_event_filter("", "original_speed");
        FOGRE_CHECK(workspace.state().matching_event_count == 1U);
        workspace.set_event_filter("", "EFFECTIVE_COMMAND");
        FOGRE_CHECK(workspace.state().matching_event_count == 1U);
        workspace.set_event_filter("observation", "no-such-text");
        FOGRE_CHECK(workspace.state().matching_event_count == 0U);
        workspace.seek_start();
        workspace.step_matching_event(1);
        FOGRE_CHECK(workspace.state().cursor_time_ns == 0);

        // Filter cycling: all -> each kind present -> all.
        workspace.set_event_filter("", "");
        FOGRE_CHECK(workspace.state().matching_event_count == 3U);
        FOGRE_CHECK(workspace.state().event_kinds.size() == 3U);
        workspace.cycle_event_kind_filter();
        FOGRE_CHECK(workspace.state().event_kind_filter == "session_start");
        workspace.cycle_event_kind_filter();
        FOGRE_CHECK(workspace.state().event_kind_filter == "observation");
        workspace.cycle_event_kind_filter();
        FOGRE_CHECK(workspace.state().event_kind_filter == "effective_command");
        workspace.cycle_event_kind_filter();
        FOGRE_CHECK(workspace.state().event_kind_filter.empty());
        FOGRE_CHECK(workspace.state().matching_event_count == 3U);

        const std::string enhanced_json = workspace.state_json();
        FOGRE_CHECK(enhanced_json.find("\"playback_rate\": 2") != std::string::npos);
        FOGRE_CHECK(enhanced_json.find("\"recorded_frame_events\": 1") != std::string::npos);
        FOGRE_CHECK(enhanced_json.find("\"frame_step_index\"") != std::string::npos);
        FOGRE_CHECK(enhanced_json.find("\"matching_event_count\": 3") != std::string::npos);
        FOGRE_CHECK(enhanced_json.find("\"event_kinds\"") != std::string::npos);
        workspace.reload();
        FOGRE_CHECK(workspace.state().status == "loaded");

        // Recorded-frame stepping uses chronological order even when raw log
        // events are stored out of timestamp order (20 ms before 10 ms).
        {
            const auto unsorted_path = temp_dir / "unsorted_experiment.json";
            fogrescue::core::ExperimentRecorder unsorted_recorder(rec_config, metadata.dump());
            unsorted_recorder.record(0, "session_start", R"({"generation":1})", 1);
            unsorted_recorder.record(20'000'000, "observation",
                                     obs_payload(2, 1, 20'000'000, pixels1), 1);
            unsorted_recorder.record(10'000'000, "observation",
                                     obs_payload(1, 1, 10'000'000, pixels2), 1);
            unsorted_recorder.save_json(unsorted_path);
            ReplayWorkspaceConfig unsorted_config;
            unsorted_config.log_path = unsorted_path;
            unsorted_config.supplied_any_option = true;
            ReplayWorkspace unsorted(unsorted_config);
            FOGRE_CHECK(unsorted.state().status == "loaded");
            FOGRE_CHECK(unsorted.state().recorded_frame_events == 2U);
            FOGRE_CHECK(unsorted.state().frame_step_index == 0U);
            unsorted.step_frame(1);
            FOGRE_CHECK(unsorted.state().cursor_time_ns == 10'000'000);
            FOGRE_CHECK(unsorted.state().frame_step_index == 1U);
            FOGRE_CHECK(!unsorted.state().frame.rgb.empty());
            if (!unsorted.state().frame.rgb.empty()) {
                FOGRE_CHECK(unsorted.state().frame.rgb[0] == 9U);
            }
            unsorted.step_frame(1);
            FOGRE_CHECK(unsorted.state().cursor_time_ns == 20'000'000);
            FOGRE_CHECK(unsorted.state().frame_step_index == 2U);
            unsorted.step_frame(-1);
            FOGRE_CHECK(unsorted.state().cursor_time_ns == 10'000'000);
            FOGRE_CHECK(unsorted.state().frame_step_index == 1U);
            unsorted.seek_end();
            FOGRE_CHECK(unsorted.state().frame_step_index == 2U);
        }

        ReplayWorkspaceConfig missing;
        missing.log_path = temp_dir / "missing.json";
        missing.supplied_any_option = true;
        ReplayWorkspace broken(missing);
        FOGRE_CHECK(broken.state().status == "error");
        FOGRE_CHECK(!broken.state().error.empty());
        ReplayWorkspace unconfigured(ReplayWorkspaceConfig{});
        FOGRE_CHECK(unconfigured.state().status == "not_configured");
        FOGRE_CHECK(!unconfigured.reload());
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
    }

    // Binary FGFS sidecar replay: observation frame_store references resolve
    // through the indexed sidecar; missing/corrupt/invalid sidecars are explicit
    // non-fatal notes instead of breaking log loading or fabricating pixels.
    {
        using Json = nlohmann::json;
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_replay_framestore_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);
        const auto sidecar_path = temp_dir / "experiment.frames.bin";
        const std::vector<std::uint8_t> pixels1{255, 0, 0, 0, 255, 0, 0, 0, 255, 1, 2, 3};
        const std::vector<std::uint8_t> pixels2{9, 8, 7, 6, 5, 4, 3, 2, 1, 10, 20, 30};
        const Frame frame1(1, 1, 1, 5'000'000, 6'000'000, ObservationSource::kScreenCapture, 2, 2,
                           PixelFormat::kRgb8, pixels1);
        const Frame frame2(1, 2, 1, 15'000'000, 16'000'000, ObservationSource::kScreenCapture, 2, 2,
                           PixelFormat::kRgb8, pixels2);
        fogrescue::core::FrameStoreRecordRef ref1;
        fogrescue::core::FrameStoreRecordRef ref2;
        {
            fogrescue::core::FrameStoreConfig fs_config;
            fs_config.path = sidecar_path;
            fs_config.max_bytes = 1024U * 1024U;
            fogrescue::core::ExperimentFrameStore store(fs_config);
            const auto result1 = store.store(frame1);
            const auto result2 = store.store(frame2);
            FOGRE_CHECK(result1.status == fogrescue::core::FrameStoreStoreStatus::kStored);
            FOGRE_CHECK(result2.status == fogrescue::core::FrameStoreStoreStatus::kStored);
            ref1 = result1.ref;
            ref2 = result2.ref;
            store.close();
        }
        auto make_metadata = [](std::string const& file_name) {
            return Json{{"manifest_version", 4},
                        {"scenario_id", "framestore_replay"},
                        {"algorithm_id", "DemoVisionAlgorithm"},
                        {"model_id", "none"},
                        {"build_version", "test-build"},
                        {"determinism", "deterministic"},
                        {"recording",
                         {{"record_frame_pixels", false},
                          {"frame_store",
                           {{"enabled", true},
                            {"format", "FGFS"},
                            {"format_version", 2},
                            {"file", file_name},
                            {"max_bytes", 1048576},
                            {"overflow", "drop_oldest"},
                            {"frame_stride", 1}}}}}};
        };
        auto observation_payload = [](std::uint64_t frame_id, std::int64_t capture_ns, int width,
                                      int height, fogrescue::core::FrameStoreRecordRef const& ref,
                                      std::uint64_t record_override = UINT64_MAX) {
            const std::uint64_t index =
                record_override == UINT64_MAX ? ref.record_index : record_override;
            return Json{{"frame_id", frame_id},
                        {"session_generation", 1},
                        {"capture_time_ns", capture_ns},
                        {"width", width},
                        {"height", height},
                        {"pixel_format", "rgb8"},
                        {"frame_pixels_recorded", true},
                        {"frame_store",
                         {{"file", ref.file},
                          {"record_index", index},
                          {"payload_bytes", ref.payload_bytes},
                          {"crc32", ref.crc32}}}}
                .dump();
        };
        const auto log_path = temp_dir / "experiment.json";
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 32;
            fogrescue::core::ExperimentRecorder recorder(
                rec_config, make_metadata("experiment.frames.bin").dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            recorder.record(10'000'000, "observation",
                            observation_payload(1, 5'000'000, 2, 2, ref1), 1);
            recorder.record(20'000'000, "observation",
                            observation_payload(2, 15'000'000, 2, 2, ref2), 1);
            recorder.save_json(log_path);
        }
        ReplayWorkspaceConfig config;
        config.log_path = log_path;
        config.supplied_any_option = true;
        ReplayWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "loaded");
        FOGRE_CHECK(workspace.state().frame_store_loaded);
        FOGRE_CHECK(workspace.state().frame_store_file == "experiment.frames.bin");
        FOGRE_CHECK(workspace.state().frame_store_records == 2U);
        FOGRE_CHECK(workspace.state().frame_store_error.empty());
        FOGRE_CHECK(workspace.state().frames_with_pixels == 2U);
        FOGRE_CHECK(workspace.state().metadata_lines.size() >= 7U);
        workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(!workspace.state().frame.rgb.empty());
        FOGRE_CHECK(workspace.state().frame.rgb == pixels1);
        FOGRE_CHECK(workspace.state().frame.from_frame_store);
        workspace.set_cursor_time(20'000'000);
        FOGRE_CHECK(workspace.state().frame.rgb == pixels2);
        FOGRE_CHECK(workspace.state().frame.from_frame_store);
        const std::string replay_state = workspace.state_json();
        FOGRE_CHECK(replay_state.find("\"from_frame_store\": true") != std::string::npos);
        FOGRE_CHECK(replay_state.find("\"loaded\": true") != std::string::npos);

        // Missing sidecar: log still loads, frame preview explains failure.
        const auto missing_dir = temp_dir / "missing_sidecar";
        std::filesystem::create_directories(missing_dir);
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(
                rec_config, make_metadata("experiment.frames.bin").dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            recorder.record(10'000'000, "observation",
                            observation_payload(1, 5'000'000, 2, 2, ref1), 1);
            recorder.save_json(missing_dir / "experiment.json");
        }
        ReplayWorkspaceConfig missing_config;
        missing_config.log_path = missing_dir / "experiment.json";
        missing_config.supplied_any_option = true;
        ReplayWorkspace missing_workspace(missing_config);
        FOGRE_CHECK(missing_workspace.state().status == "loaded");
        FOGRE_CHECK(!missing_workspace.state().frame_store_loaded);
        FOGRE_CHECK(!missing_workspace.state().frame_store_error.empty());
        missing_workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(missing_workspace.state().frame.rgb.empty());
        FOGRE_CHECK(missing_workspace.state().frame.note.find("frame store sidecar") !=
                    std::string::npos);

        // Corrupted payload fails CRC on read before any pixels are returned.
        const auto corrupt_dir = temp_dir / "corrupt_sidecar";
        std::filesystem::create_directories(corrupt_dir);
        std::filesystem::copy_file(sidecar_path, corrupt_dir / "experiment.frames.bin",
                                   std::filesystem::copy_options::overwrite_existing);
        {
            std::uint64_t corrupt_offset = 0;
            {
                fogrescue::core::FrameStoreReader sidecar_reader(sidecar_path);
                const auto* first_record = sidecar_reader.find_record(0);
                FOGRE_CHECK(first_record != nullptr);
                if (first_record != nullptr) {
                    corrupt_offset = first_record->payload_offset;
                }
            }
            FOGRE_CHECK(corrupt_offset > 0U);
            std::fstream corrupt_file(corrupt_dir / "experiment.frames.bin",
                                      std::ios::binary | std::ios::in | std::ios::out);
            corrupt_file.seekg(static_cast<std::streamoff>(corrupt_offset), std::ios::beg);
            char byte = 0;
            corrupt_file.read(&byte, 1);
            byte = static_cast<char>(byte ^ 0x5A);
            corrupt_file.seekp(static_cast<std::streamoff>(corrupt_offset), std::ios::beg);
            corrupt_file.write(&byte, 1);
        }
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(
                rec_config, make_metadata("experiment.frames.bin").dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            recorder.record(10'000'000, "observation",
                            observation_payload(1, 5'000'000, 2, 2, ref1), 1);
            recorder.save_json(corrupt_dir / "experiment.json");
        }
        ReplayWorkspaceConfig corrupt_config;
        corrupt_config.log_path = corrupt_dir / "experiment.json";
        corrupt_config.supplied_any_option = true;
        ReplayWorkspace corrupt_workspace(corrupt_config);
        FOGRE_CHECK(corrupt_workspace.state().status == "loaded");
        FOGRE_CHECK(corrupt_workspace.state().frame_store_loaded);
        corrupt_workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(corrupt_workspace.state().frame.rgb.empty());
        FOGRE_CHECK(corrupt_workspace.state().frame.note.find("CRC mismatch") != std::string::npos);

        // Invalid filename traversal and unknown/evicted record references are
        // rejected with explicit notes.
        const auto invalid_dir = temp_dir / "invalid_ref";
        std::filesystem::create_directories(invalid_dir);
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(
                rec_config, make_metadata("../escape.frames.bin").dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            recorder.record(10'000'000, "observation",
                            observation_payload(1, 5'000'000, 2, 2, ref1), 1);
            recorder.save_json(invalid_dir / "experiment.json");
        }
        ReplayWorkspaceConfig invalid_config;
        invalid_config.log_path = invalid_dir / "experiment.json";
        invalid_config.supplied_any_option = true;
        ReplayWorkspace invalid_workspace(invalid_config);
        FOGRE_CHECK(invalid_workspace.state().status == "loaded");
        FOGRE_CHECK(!invalid_workspace.state().frame_store_loaded);
        FOGRE_CHECK(invalid_workspace.state().frame_store_error.find("invalid") !=
                    std::string::npos);
        invalid_workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(invalid_workspace.state().frame.rgb.empty());
        FOGRE_CHECK(invalid_workspace.state().frame.note.find("sidecar") != std::string::npos);

        {
            const auto evicted_dir = temp_dir / "evicted_ref";
            std::filesystem::create_directories(evicted_dir);
            std::filesystem::copy_file(sidecar_path, evicted_dir / "experiment.frames.bin",
                                       std::filesystem::copy_options::overwrite_existing);
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(
                rec_config, make_metadata("experiment.frames.bin").dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            recorder.record(10'000'000, "observation",
                            observation_payload(1, 5'000'000, 2, 2, ref1, 99U), 1);
            recorder.save_json(evicted_dir / "experiment.json");
            ReplayWorkspaceConfig evicted_config;
            evicted_config.log_path = evicted_dir / "experiment.json";
            evicted_config.supplied_any_option = true;
            ReplayWorkspace evicted_workspace(evicted_config);
            evicted_workspace.set_cursor_time(10'000'000);
            FOGRE_CHECK(evicted_workspace.state().frame.rgb.empty());
            FOGRE_CHECK(evicted_workspace.state().frame.note.find("not found") !=
                        std::string::npos);
        }
        std::filesystem::remove_all(temp_dir, ignored);
    }

    // Malformed-but-valid experiment metadata/payload robustness: nested JSON
    // wrong types, Windows drive-colon sidecar names and out-of-range integer
    // fields must never throw out of reload/cursor updates.
    {
        using Json = nlohmann::json;
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_replay_malformed_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);
        const auto log_path = temp_dir / "experiment.json";

        const Json metadata = {{"manifest_version", 4},
                               {"run_config", "not-an-object"},
                               {"vehicle", Json::array()},
                               {"mission", 123},
                               {"recording", Json::array()}};
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(rec_config, metadata.dump());
            recorder.record(0, "session_start", R"({"generation":1})", 1);
            const Json payload = {
                {"frame_id", 1},
                {"session_generation", 1},
                {"capture_time_ns", 5'000'000},
                {"width", 2},
                {"height", 2},
                {"pixel_format", "rgb8"},
                {"frame_pixels_recorded", true},
                {"frame_store",
                 {{"file", "bad:sidecar.bin"}, {"record_index", 0}, {"payload_bytes", 12}}}};
            recorder.record(10'000'000, "observation", payload.dump(), 1);
            recorder.save_json(log_path);
        }
        ReplayWorkspaceConfig config;
        config.log_path = log_path;
        config.supplied_any_option = true;
        ReplayWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "loaded");
        FOGRE_CHECK(!workspace.state().metadata_lines.empty());
        FOGRE_CHECK(workspace.state().frame_store_file == "bad:sidecar.bin");
        FOGRE_CHECK(!workspace.state().frame_store_loaded);
        FOGRE_CHECK(workspace.state().frame_store_error.find("invalid") != std::string::npos);
        workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(workspace.state().frame.rgb.empty());
        FOGRE_CHECK(workspace.state().frame.note.find("sidecar") != std::string::npos);

        const auto malformed_payload_path = temp_dir / "malformed_payload.json";
        {
            fogrescue::core::ExperimentRecorderConfig rec_config;
            rec_config.max_events = 16;
            fogrescue::core::ExperimentRecorder recorder(rec_config, R"({"manifest_version":4})");
            const Json payload = {{"frame_id", 1},
                                  {"session_generation", 1},
                                  {"capture_time_ns", 5'000'000},
                                  {"width", 2},
                                  {"height", 2},
                                  {"pixel_format", "rgb8"},
                                  {"frame_pixels_recorded", true},
                                  {"frame_store",
                                   {{"file", "experiment.frames.bin"},
                                    {"record_index", std::numeric_limits<std::uint64_t>::max()}}}};
            recorder.record(10'000'000, "observation", payload.dump(), 1);
            recorder.save_json(malformed_payload_path);
        }
        ReplayWorkspaceConfig payload_config;
        payload_config.log_path = malformed_payload_path;
        payload_config.supplied_any_option = true;
        ReplayWorkspace payload_workspace(payload_config);
        FOGRE_CHECK(payload_workspace.state().status == "loaded");
        payload_workspace.set_cursor_time(10'000'000);
        FOGRE_CHECK(payload_workspace.state().frame.rgb.empty());
        FOGRE_CHECK(payload_workspace.state().frame.note.find("reference invalid") !=
                    std::string::npos);
        FOGRE_CHECK(!payload_workspace.state_json().empty());
        std::filesystem::remove_all(temp_dir, ignored);
    }

    // FRS-34: replay timeline index sorts by (sim_time_ns, sequence) even when
    // an imported log's raw event order is not time-monotonic.
    {
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_replay_sorted_test";
        std::filesystem::create_directories(temp_dir);
        const auto log_path = temp_dir / "out_of_order.json";
        fogrescue::core::ExperimentRecorderConfig rec_config;
        rec_config.max_events = 16;
        fogrescue::core::ExperimentRecorder recorder(rec_config, "{}");
        recorder.record(20'000'000, "late_event", R"({"value":1})", 1);
        recorder.record(10'000'000, "early_event", R"({"value":2})", 1);
        recorder.record(15'000'000, "middle_event", R"({"value":3})", 1);
        recorder.save_json(log_path);
        ReplayWorkspaceConfig config;
        config.log_path = log_path;
        config.supplied_any_option = true;
        ReplayWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "loaded");
        FOGRE_CHECK(workspace.state().start_time_ns == 10'000'000);
        FOGRE_CHECK(workspace.state().end_time_ns == 20'000'000);
        FOGRE_CHECK(workspace.state().selected_event_kind == "early_event");
        workspace.step_event(1);
        FOGRE_CHECK(workspace.state().selected_event_kind == "middle_event");
        FOGRE_CHECK(workspace.state().cursor_time_ns == 15'000'000);
        workspace.step_event(1);
        FOGRE_CHECK(workspace.state().selected_event_kind == "late_event");
        FOGRE_CHECK(workspace.state().cursor_time_ns == 20'000'000);
        workspace.step_event(-1);
        FOGRE_CHECK(workspace.state().selected_event_kind == "middle_event");
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
    }

    // Scene workspace (phase-1 parameter editing): strict load, validated edits,
    // rejections leave state unchanged, save/round-trip and error states.
    {
        SceneWorkspace unconfigured(SceneWorkspaceConfig{});
        FOGRE_CHECK(unconfigured.state().status == "not_configured");
        FOGRE_CHECK(unconfigured.scene() == nullptr);
        FOGRE_CHECK(!unconfigured.adjust_position(0, 0.1));
        FOGRE_CHECK(!unconfigured.adjust_yaw(0.1));
        FOGRE_CHECK(!unconfigured.adjust_extent(0, 0.1));
        FOGRE_CHECK(!unconfigured.adjust_reflectivity(0.1));
        FOGRE_CHECK(!unconfigured.adjust_arena(0, 0.1));
        FOGRE_CHECK(!unconfigured.toggle_visible());
        FOGRE_CHECK(!unconfigured.toggle_observation_visible());
        FOGRE_CHECK(!unconfigured.toggle_sensor_visible());
        FOGRE_CHECK(!unconfigured.toggle_collidable());
        FOGRE_CHECK(!unconfigured.toggle_virtual_collidable());
        FOGRE_CHECK(!unconfigured.duplicate_selected());
        FOGRE_CHECK(!unconfigured.add_obstacle());
        FOGRE_CHECK(!unconfigured.remove_selected());
        FOGRE_CHECK(!unconfigured.reset_edits());
        FOGRE_CHECK(!unconfigured.validate());
        FOGRE_CHECK(!unconfigured.save());
        FOGRE_CHECK(unconfigured.state_json().find("\"status\": \"not_configured\"") !=
                    std::string::npos);

        SceneWorkspaceConfig missing;
        missing.scene_path = "missing_scene_file.json";
        missing.supplied_any_option = true;
        SceneWorkspace broken(missing);
        FOGRE_CHECK(broken.state().status == "error");
        FOGRE_CHECK(!broken.state().error.empty());
        FOGRE_CHECK(broken.state_json().find("\"loaded\": false") != std::string::npos);

        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_scene_workspace_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);
        const auto save_path = temp_dir / "edited_scene.json";

        SceneWorkspaceConfig config;
        config.scene_path =
            std::filesystem::path(FOGRE_SOURCE_DIR) / "config" / "scenes" / "demo_fog_rescue.json";
        config.save_path = save_path;
        config.supplied_any_option = true;
        SceneWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "loaded");
        FOGRE_CHECK(workspace.state().loaded);
        FOGRE_CHECK(workspace.state().scene_id == "demo_fog_rescue");
        FOGRE_CHECK(workspace.state().entities.size() == 7U);
        FOGRE_CHECK(workspace.scene() != nullptr);
        FOGRE_CHECK(!workspace.state().dirty);
        FOGRE_CHECK(workspace.state().validation_ok);
        FOGRE_CHECK(!workspace.state().saved);

        workspace.select_delta(1);
        FOGRE_CHECK(workspace.state().selected_index == 1U);
        workspace.select_delta(-1);
        FOGRE_CHECK(workspace.state().selected_index == 0U);
        workspace.select_delta(-1);
        FOGRE_CHECK(workspace.state().selected_index == 6U);
        workspace.select_index(4);  // obstacle_barrel_1
        FOGRE_CHECK(workspace.state().selected_index == 4U);
        workspace.select_index(999);
        FOGRE_CHECK(workspace.state().selected_index == 6U);
        workspace.select_delta(0);

        workspace.select_index(4);
        FOGRE_CHECK(workspace.adjust_position(0, 0.05));
        FOGRE_CHECK(workspace.adjust_position(1, -0.05));
        FOGRE_CHECK(workspace.adjust_position(2, 0.01));
        FOGRE_CHECK(workspace.adjust_yaw(0.05));
        FOGRE_CHECK(workspace.adjust_extent(0, 0.05));
        FOGRE_CHECK(workspace.adjust_extent(1, -0.05));
        FOGRE_CHECK(workspace.adjust_extent(2, 0.05));
        FOGRE_CHECK(workspace.adjust_arena(0, 0.1));
        FOGRE_CHECK(workspace.adjust_arena(1, -0.1));
        FOGRE_CHECK(workspace.state().dirty);
        FOGRE_CHECK(workspace.state().edit_count == 9U);
        FOGRE_CHECK_NEAR(workspace.state().entities[4].x_m, 2.4, 1e-9);
        FOGRE_CHECK_NEAR(workspace.state().arena_width_m, 3.3, 1e-9);
        FOGRE_CHECK(!workspace.adjust_position(3, 0.1));
        FOGRE_CHECK(!workspace.adjust_position(-1, 0.1));
        FOGRE_CHECK(!workspace.adjust_extent(4, 0.1));
        FOGRE_CHECK(!workspace.adjust_arena(2, 0.1));
        FOGRE_CHECK(workspace.state().edit_count == 9U);

        FOGRE_CHECK(workspace.toggle_visible());
        FOGRE_CHECK(!workspace.state().entities[4].visible);
        FOGRE_CHECK(workspace.toggle_observation_visible());
        FOGRE_CHECK(!workspace.state().entities[4].observation_visible);
        FOGRE_CHECK(workspace.toggle_sensor_visible());
        FOGRE_CHECK(!workspace.state().entities[4].sensor_visible);
        FOGRE_CHECK(workspace.toggle_virtual_collidable());
        FOGRE_CHECK(!workspace.state().entities[4].virtual_collidable);
        FOGRE_CHECK(workspace.toggle_collidable());
        FOGRE_CHECK(!workspace.state().entities[4].collidable);
        FOGRE_CHECK(workspace.state().edit_count == 14U);

        // Invalid physics-collision edit on a virtual entity is rejected and leaves state intact.
        workspace.select_index(5);  // pedestrian_1 (virtual layer)
        FOGRE_CHECK(!workspace.toggle_collidable());
        FOGRE_CHECK(!workspace.state().error.empty());
        FOGRE_CHECK(!workspace.state().entities[5].collidable);
        FOGRE_CHECK(workspace.state().edit_count == 14U);
        FOGRE_CHECK(workspace.toggle_sensor_visible());
        FOGRE_CHECK(workspace.state().edit_count == 15U);

        FOGRE_CHECK(workspace.validate());
        FOGRE_CHECK(workspace.state().validation_ok);
        const std::string state_json = workspace.state_json();
        FOGRE_CHECK(state_json.find("\"validation_state\": \"valid\"") != std::string::npos);
        FOGRE_CHECK(state_json.find("\"dirty\": true") != std::string::npos);
        FOGRE_CHECK(state_json.find("\"selected_entity\"") != std::string::npos);

        // Save writes validated JSON; reload discards edits and restores the source.
        FOGRE_CHECK(workspace.save());
        FOGRE_CHECK(workspace.state().saved);
        FOGRE_CHECK(workspace.state().save_count == 1U);
        FOGRE_CHECK(workspace.state().save_error.empty());
        FOGRE_CHECK(std::filesystem::exists(save_path));
        const auto saved_scene = fogrescue::core::load_scene_from_file(save_path.string());
        FOGRE_CHECK(saved_scene.id == "demo_fog_rescue");
        FOGRE_CHECK_NEAR(saved_scene.arena_width_m, 3.3, 1e-9);
        FOGRE_CHECK(workspace.state_json().find("\"saved\": true") != std::string::npos);

        FOGRE_CHECK(workspace.reset_edits());
        FOGRE_CHECK(!workspace.state().dirty);
        FOGRE_CHECK(workspace.state().edit_count == 0U);
        FOGRE_CHECK_NEAR(workspace.state().entities[4].x_m, 2.35, 1e-9);
        FOGRE_CHECK(workspace.state().entities[4].visible);
        FOGRE_CHECK(workspace.reload());
        FOGRE_CHECK(workspace.state().loaded);
        FOGRE_CHECK(!workspace.state().dirty);

        // Phase-2 entity lifecycle: duplicate selected (+0.1 m x, new selected id),
        // add a sample obstacle at the arena centre, delete the selected entity.
        workspace.select_index(4);  // obstacle_barrel_1
        FOGRE_CHECK(workspace.duplicate_selected());
        FOGRE_CHECK(workspace.state().entities.size() == 8U);
        FOGRE_CHECK(workspace.state().selected_index == 7U);
        FOGRE_CHECK(workspace.state().entities[7].id == "obstacle_barrel_1_copy");
        FOGRE_CHECK_NEAR(workspace.state().entities[7].x_m, 2.45, 1e-9);
        FOGRE_CHECK(workspace.state().entities[7].kind == "real_obstacle");
        FOGRE_CHECK(workspace.state().last_edit == "duplicate");
        FOGRE_CHECK(workspace.state().edit_count == 1U);
        FOGRE_CHECK(workspace.add_obstacle());
        FOGRE_CHECK(workspace.state().entities.size() == 9U);
        FOGRE_CHECK(workspace.state().selected_index == 8U);
        FOGRE_CHECK(workspace.state().entities[8].id == "obstacle_added_1");
        FOGRE_CHECK(workspace.state().entities[8].kind == "real_obstacle");
        FOGRE_CHECK(workspace.state().entities[8].collidable);
        FOGRE_CHECK_NEAR(workspace.state().entities[8].x_m, 1.6, 1e-9);
        FOGRE_CHECK_NEAR(workspace.state().entities[8].y_m, 1.2, 1e-9);
        FOGRE_CHECK(workspace.state().last_edit == "add_obstacle");
        FOGRE_CHECK(workspace.state().edit_count == 2U);
        FOGRE_CHECK(workspace.remove_selected());
        FOGRE_CHECK(workspace.state().entities.size() == 8U);
        FOGRE_CHECK(workspace.state().selected_index == 7U);
        FOGRE_CHECK(workspace.state().entities[7].id == "obstacle_barrel_1_copy");
        FOGRE_CHECK(workspace.scene()->find_entity("obstacle_added_1") == nullptr);
        FOGRE_CHECK(workspace.state().edit_count == 3U);
        FOGRE_CHECK(workspace.state().validation_ok);
        FOGRE_CHECK(workspace.state_json().find("obstacle_barrel_1_copy") != std::string::npos);
        FOGRE_CHECK(workspace.save());
        const auto lifecycle_saved = fogrescue::core::load_scene_from_file(save_path.string());
        FOGRE_CHECK(lifecycle_saved.entities.size() == 8U);
        FOGRE_CHECK(lifecycle_saved.find_entity("obstacle_barrel_1_copy") != nullptr);
        FOGRE_CHECK(lifecycle_saved.find_entity("obstacle_added_1") == nullptr);
        FOGRE_CHECK(workspace.reset_edits());
        FOGRE_CHECK(workspace.state().entities.size() == 7U);
        FOGRE_CHECK(workspace.scene()->find_entity("obstacle_barrel_1_copy") == nullptr);

        // Save without a configured destination fails explicitly.
        SceneWorkspaceConfig no_save;
        no_save.scene_path = config.scene_path;
        no_save.supplied_any_option = true;
        SceneWorkspace no_save_workspace(no_save);
        FOGRE_CHECK(no_save_workspace.state().status == "loaded");
        FOGRE_CHECK(no_save_workspace.adjust_position(0, 0.1));
        FOGRE_CHECK(!no_save_workspace.save());
        FOGRE_CHECK(no_save_workspace.state().save_error.find("--scene-save") != std::string::npos);
        FOGRE_CHECK(!no_save_workspace.state().saved);

        std::filesystem::remove_all(temp_dir, ignored);
    }

    // Scene map transform: fit, round-trip, zoom around cursor, pan clamp and
    // footprint hit testing (pure math, no GL context).
    {
        SceneMapTransform transform = SceneMapTransform::fitted(0.0, 0.0, 320.0, 240.0, 3.2, 2.4);
        FOGRE_CHECK_NEAR(transform.scale_px_per_m(), 100.0, 1e-9);
        auto screen = transform.to_screen(1.6, 1.2);
        FOGRE_CHECK_NEAR(screen.first, 160.0, 1e-9);
        FOGRE_CHECK_NEAR(screen.second, 120.0, 1e-9);
        screen = transform.to_screen(0.0, 0.0);
        FOGRE_CHECK_NEAR(screen.first, 0.0, 1e-9);
        FOGRE_CHECK_NEAR(screen.second, 240.0, 1e-9);
        screen = transform.to_screen(3.2, 2.4);
        FOGRE_CHECK_NEAR(screen.first, 320.0, 1e-9);
        FOGRE_CHECK_NEAR(screen.second, 0.0, 1e-9);
        const auto world = transform.to_world(160.0, 120.0);
        FOGRE_CHECK_NEAR(world.first, 1.6, 1e-9);
        FOGRE_CHECK_NEAR(world.second, 1.2, 1e-9);
        const auto round_trip = transform.to_screen(2.4, 0.6);
        const auto world2 = transform.to_world(round_trip.first, round_trip.second);
        FOGRE_CHECK_NEAR(world2.first, 2.4, 1e-9);
        FOGRE_CHECK_NEAR(world2.second, 0.6, 1e-9);

        transform.zoom_at(160.0, 120.0, 2.0);
        FOGRE_CHECK_NEAR(transform.scale_px_per_m(), 200.0, 1e-9);
        FOGRE_CHECK_NEAR(transform.center_x_m, 1.6, 1e-9);
        FOGRE_CHECK_NEAR(transform.center_y_m, 1.2, 1e-9);
        const auto anchor_before = transform.to_world(0.0, 240.0);
        transform.zoom_at(0.0, 240.0, 2.0);
        FOGRE_CHECK_NEAR(transform.scale_px_per_m(), 400.0, 1e-9);
        const auto anchor_after = transform.to_screen(anchor_before.first, anchor_before.second);
        FOGRE_CHECK_NEAR(anchor_after.first, 0.0, 1e-6);
        FOGRE_CHECK_NEAR(anchor_after.second, 240.0, 1e-6);

        const double before_center = transform.center_x_m;
        const double scale = transform.scale_px_per_m();
        transform.pan(10.0, 0.0);
        FOGRE_CHECK_NEAR(transform.center_x_m, before_center - 10.0 / scale, 1e-9);
        transform.pan(100000.0, 100000.0);
        FOGRE_CHECK_NEAR(transform.center_x_m, 0.0, 1e-9);
        FOGRE_CHECK_NEAR(transform.center_y_m, 2.4, 1e-9);
        // Zoom clamps to [0.5, 8.0].
        transform.zoom_at(160.0, 120.0, 1000.0);
        FOGRE_CHECK_NEAR(transform.zoom, 8.0, 1e-9);
        transform.zoom_at(160.0, 120.0, 0.0001);
        FOGRE_CHECK_NEAR(transform.zoom, 0.5, 1e-9);

        SceneMapInteraction interaction;
        interaction.ensure(3.2, 2.4);
        interaction.zoom = 2.5;
        interaction.center_x_m = 1.0;
        interaction.ensure(3.2, 2.4);
        FOGRE_CHECK_NEAR(interaction.zoom, 2.5, 1e-9);
        interaction.ensure(4.0, 3.0);
        FOGRE_CHECK_NEAR(interaction.zoom, 1.0, 1e-9);
        FOGRE_CHECK_NEAR(interaction.center_x_m, 2.0, 1e-9);
        interaction.dragging = true;
        interaction.panning = true;
        interaction.reset();
        FOGRE_CHECK(!interaction.initialized);
        FOGRE_CHECK(!interaction.dragging);
        FOGRE_CHECK(!interaction.panning);

        SceneEntityInfo box;
        box.shape = "box";
        box.x_m = 1.0;
        box.y_m = 1.0;
        box.yaw_rad = 3.14159265358979323846 / 2.0;
        box.extent_x_m = 2.0;
        box.extent_y_m = 0.5;
        FOGRE_CHECK(scene_entity_contains(box, 1.1, 1.8));
        FOGRE_CHECK(!scene_entity_contains(box, 1.9, 1.0));
        SceneEntityInfo cylinder;
        cylinder.shape = "cylinder";
        cylinder.x_m = 2.0;
        cylinder.y_m = 1.0;
        cylinder.extent_x_m = 0.4;
        FOGRE_CHECK(scene_entity_contains(cylinder, 2.1, 1.1));
        FOGRE_CHECK(!scene_entity_contains(cylinder, 2.3, 1.0));
    }

    // Scene workspace undo/redo/move lifecycle.
    {
        const auto temp_dir =
            std::filesystem::temp_directory_path() / "fogrescue_scene_workspace_history_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);
        SceneWorkspaceConfig config;
        config.scene_path =
            std::filesystem::path(FOGRE_SOURCE_DIR) / "config" / "scenes" / "demo_fog_rescue.json";
        config.save_path = temp_dir / "saved.json";
        config.supplied_any_option = true;
        SceneWorkspace workspace(config);
        FOGRE_CHECK(workspace.state().status == "loaded");
        FOGRE_CHECK(!workspace.undo());
        FOGRE_CHECK(!workspace.redo());
        workspace.select_index(4);  // obstacle_barrel_1
        FOGRE_CHECK(workspace.adjust_position(0, 0.1));
        FOGRE_CHECK(workspace.duplicate_selected());
        FOGRE_CHECK(workspace.add_obstacle());
        FOGRE_CHECK(workspace.state().entities.size() == 9U);
        FOGRE_CHECK(workspace.state().edit_count == 3U);
        FOGRE_CHECK(workspace.state().undo_depth == 3U);
        FOGRE_CHECK(workspace.state().redo_depth == 0U);
        FOGRE_CHECK(workspace.undo());
        FOGRE_CHECK(workspace.state().entities.size() == 8U);
        FOGRE_CHECK(workspace.state().edit_count == 2U);
        FOGRE_CHECK(workspace.state().undo_depth == 2U);
        FOGRE_CHECK(workspace.state().redo_depth == 1U);
        FOGRE_CHECK(workspace.state().last_edit == "undo");
        FOGRE_CHECK(workspace.scene()->find_entity("obstacle_added_1") == nullptr);
        FOGRE_CHECK(workspace.redo());
        FOGRE_CHECK(workspace.state().entities.size() == 9U);
        FOGRE_CHECK(workspace.scene()->find_entity("obstacle_added_1") != nullptr);
        FOGRE_CHECK(workspace.state().edit_count == 3U);
        FOGRE_CHECK(workspace.state().undo_depth == 3U);
        FOGRE_CHECK(workspace.state().redo_depth == 0U);
        FOGRE_CHECK(workspace.state().last_edit == "redo");

        workspace.select_index(4);
        FOGRE_CHECK(workspace.move_selected_to(2.0, 1.0));
        FOGRE_CHECK(workspace.state().edit_count == 4U);
        FOGRE_CHECK_NEAR(workspace.state().entities[4].x_m, 2.0, 1e-9);
        FOGRE_CHECK_NEAR(workspace.state().entities[4].y_m, 1.0, 1e-9);
        FOGRE_CHECK_NEAR(workspace.state().entities[4].z_m, 0.0, 1e-9);
        const std::string state_json = workspace.state_json();
        FOGRE_CHECK(state_json.find("\"undo_depth\": 4") != std::string::npos);
        FOGRE_CHECK(state_json.find("\"redo_depth\": 0") != std::string::npos);

        FOGRE_CHECK(workspace.save());
        FOGRE_CHECK(workspace.state().saved);
        FOGRE_CHECK(workspace.undo());
        FOGRE_CHECK(!workspace.state().saved);
        FOGRE_CHECK(workspace.state().last_edit == "undo");
        FOGRE_CHECK(workspace.adjust_position(0, 0.05));
        FOGRE_CHECK(workspace.state().redo_depth == 0U);
        FOGRE_CHECK(!workspace.redo());
        FOGRE_CHECK(workspace.reset_edits());
        FOGRE_CHECK(workspace.state().undo_depth == 0U);
        FOGRE_CHECK(workspace.state().redo_depth == 0U);
        FOGRE_CHECK(!workspace.move_selected_to(std::numeric_limits<double>::quiet_NaN(), 0.0));
        FOGRE_CHECK(!workspace.state().error.empty());

        // Reflectivity adjust clamps to [0, 1] and is exported in state JSON.
        workspace.select_index(4);
        FOGRE_CHECK(workspace.adjust_reflectivity(-0.95));
        FOGRE_CHECK_NEAR(workspace.state().entities[4].range_reflectivity, 0.05, 1e-9);
        FOGRE_CHECK(workspace.state_json().find("\"range_reflectivity\": 0.05") !=
                    std::string::npos);
        FOGRE_CHECK(workspace.adjust_reflectivity(2.0));
        FOGRE_CHECK_NEAR(workspace.state().entities[4].range_reflectivity, 1.0, 1e-9);

        // Layout diagnostics: default demo is clean; out-of-arena move warns;
        // overlapping physical obstacles warn; Reset clears warnings.
        FOGRE_CHECK(workspace.state().layout_warnings.empty());
        FOGRE_CHECK(workspace.state_json().find("\"layout_warning_count\": 0") !=
                    std::string::npos);
        workspace.select_index(4);
        FOGRE_CHECK(workspace.move_selected_to(3.1, 1.5));
        FOGRE_CHECK(workspace.state().layout_warnings.size() == 1U);
        if (workspace.state().layout_warnings.size() == 1U) {
            FOGRE_CHECK(workspace.state().layout_warnings[0].code == "out_of_arena");
            FOGRE_CHECK(workspace.state().layout_warnings[0].entity_id == "obstacle_barrel_1");
        }
        FOGRE_CHECK(workspace.state_json().find("out_of_arena") != std::string::npos);
        FOGRE_CHECK(workspace.reset_edits());
        FOGRE_CHECK(workspace.state().layout_warnings.empty());
        workspace.select_index(4);
        FOGRE_CHECK(workspace.add_obstacle());
        FOGRE_CHECK(workspace.move_selected_to(2.35, 1.55));
        FOGRE_CHECK(!workspace.state().layout_warnings.empty());
        bool saw_overlap = false;
        for (const auto& warning : workspace.state().layout_warnings) {
            if (warning.code == "physical_overlap" && warning.entity_id == "obstacle_barrel_1" &&
                warning.other_entity_id == "obstacle_added_1") {
                saw_overlap = true;
            }
        }
        FOGRE_CHECK(saw_overlap);

        SceneWorkspace un(SceneWorkspaceConfig{});
        FOGRE_CHECK(!un.undo());
        FOGRE_CHECK(!un.redo());
        FOGRE_CHECK(!un.move_selected_to(0.0, 0.0));
        std::filesystem::remove_all(temp_dir, ignored);
    }

    return fogrescue::test::summary("test_workbench_logic");
}
