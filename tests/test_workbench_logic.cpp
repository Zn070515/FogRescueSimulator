// Non-GL workbench logic smoke tests (built when FOGRE_BUILD_WORKBENCH_GUI=ON):
// model/algorithm workspace configuration, error states, plugin lifecycle and
// state JSON without requiring an OpenGL context.
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "algorithm_workspace.hpp"
#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/algorithm_slot.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/world.hpp"
#include "latest_wins_task_runner.hpp"
#include "model_workspace.hpp"

using fogrescue::core::Frame;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::workbench_ui::AlgorithmWorkspace;
using fogrescue::workbench_ui::AlgorithmWorkspaceConfig;
using fogrescue::workbench_ui::ModelBackend;
using fogrescue::workbench_ui::ModelWorkspace;
using fogrescue::workbench_ui::ModelWorkspaceConfig;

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
        FOGRE_CHECK(workspace.state().error_message.find(
                        "ONNX backend supports classification only") != std::string::npos);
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

    return fogrescue::test::summary("test_workbench_logic");
}
