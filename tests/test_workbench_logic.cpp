// Non-GL workbench logic smoke tests (built when FOGRE_BUILD_WORKBENCH_GUI=ON):
// model/algorithm workspace configuration, error states, plugin lifecycle and
// state JSON without requiring an OpenGL context.
#include <cstdint>
#include <string>
#include <vector>

#include "algorithm_workspace.hpp"
#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/algorithm_slot.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/world.hpp"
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

}  // namespace

int main()
{
    const Frame frame = make_frame();

    // Model workspace: not configured.
    {
        ModelWorkspace workspace(ModelWorkspaceConfig{});
        const auto& state = workspace.state();
        FOGRE_CHECK(state.status == "not_configured");
        FOGRE_CHECK(!state.configured);
        FOGRE_CHECK(!workspace.run_on_frame(frame));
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

    // Algorithm workspace: not configured and missing plugin errors.
    {
        AlgorithmWorkspace workspace(AlgorithmWorkspaceConfig{});
        FOGRE_CHECK(workspace.state().status == "not_configured");
        FOGRE_CHECK(!workspace.run_on_frame(frame));
        FOGRE_CHECK(workspace.state().reload_count == 0);
        FOGRE_CHECK(workspace.state_json(true, 1, 1).find("\"abi_version\": 1") !=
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
#endif

    return fogrescue::test::summary("test_workbench_logic");
}
