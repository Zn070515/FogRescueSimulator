// Headless W4 workbench demo: deterministic synthetic test-harness frames feed
// DemoVisionAlgorithm through WorkbenchController and export experiment log.
// Frames are synthetic harness inputs, not a substitute for the world renderer.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/workbench.hpp"

namespace {

using fogrescue::core::Frame;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;

std::string read_file(std::string const& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open scene file: " + path);
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

Frame make_harness_frame(std::uint64_t frame_id, std::uint64_t generation,
                         std::int64_t capture_time_ns, bool include_red_obstacle)
{
    constexpr int kWidth = 48;
    constexpr int kHeight = 36;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3), 0U);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const std::size_t base =
                (static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 3U;
            const bool road = y >= kHeight / 2 && x >= kWidth / 8 && x < kWidth * 7 / 8;
            if (road) {
                pixels[base] = 235U;
                pixels[base + 1] = 235U;
                pixels[base + 2] = 235U;
            }
            if (include_red_obstacle && x >= kWidth / 2 && x < kWidth / 2 + 8 && y >= 8 && y < 16) {
                pixels[base] = 220U;
                pixels[base + 1] = 30U;
                pixels[base + 2] = 30U;
            }
        }
    }
    return Frame(1, frame_id, generation, capture_time_ns, capture_time_ns,
                 ObservationSource::kVirtualCamera, kWidth, kHeight, PixelFormat::kRgb8,
                 std::move(pixels));
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "usage: fogrescue_workbench_demo <scene.json> <output_dir>\n";
        return 2;
    }
    try {
        const std::string scene_path = argv[1];
        const std::filesystem::path output_dir = argv[2];
        std::filesystem::create_directories(output_dir);
        const auto scene = std::make_shared<fogrescue::core::SceneDefinition>(
            fogrescue::core::load_scene_from_file(scene_path));

        WorkbenchConfig config;
        config.runtime.session.scene = scene;
        config.runtime.session.master_seed = 7;
        config.runtime.session.physics_step_ns = 5'000'000;
        config.runtime.observation.base_delay_ns = 10'000'000;
        config.runtime.observation.capacity = 16;
        config.runtime.command.base_delay_ns = 10'000'000;
        config.runtime.command.noise.speed_sigma_mps = 0.02;
        config.runtime.command.noise.steering_sigma_rad = 0.005;
        config.runtime.command.capacity = 16;
        config.log.max_events = 2048;
        config.record_frame_pixels = true;
        config.max_recorded_frame_bytes = 1U * 1024U * 1024U;
        config.metadata.scenario_id = scene->id;
        config.metadata.scenario_json = read_file(scene_path);
        config.metadata.algorithm_id = "DemoVisionAlgorithm";
        config.metadata.algorithm_version = "demo-harness";
        config.metadata.model_id = "none";

        fogrescue::algorithms::DemoVisionAlgorithm algorithm;
        WorkbenchController controller(std::move(config), algorithm);

        // Demonstrate pause/manual single-step behavior before the main run.
        controller.pause();
        if (!controller.step_once() || !controller.is_paused()) {
            std::cerr << "pause/step_once control failed\n";
            return 3;
        }
        controller.resume();

        std::uint64_t frame_id = 1;
        for (int step = 0; step < 80; ++step) {
            const std::int64_t now = controller.runtime().now_ns();
            if (step % 8 == 0) {
                const bool obstacle = (frame_id % 3U) == 0U;
                const Frame frame =
                    make_harness_frame(frame_id, controller.runtime().generation(), now, obstacle);
                if (controller.submit_frame(frame) !=
                    fogrescue::core::FrameSubmissionResult::kAccepted) {
                    std::cerr << "frame submission rejected\n";
                    return 4;
                }
                ++frame_id;
            }
            if (step == 32) {
                controller.pause();
            }
            if (step == 34) {
                controller.resume();
            }
            (void)controller.run_step();
        }
        const auto telemetry = controller.telemetry();
        controller.save_experiment_json(output_dir / "experiment.json");
        controller.save_experiment_csv(output_dir / "experiment.csv");

        std::cout << "sim_time_ns=" << telemetry.sim_time_ns
                  << " generation=" << telemetry.generation
                  << " delivered_observations=" << telemetry.delivered_observations
                  << " submitted_commands=" << telemetry.submitted_commands
                  << " effective_commands=" << telemetry.effective_commands
                  << " events=" << telemetry.recorded_events
                  << " dropped_events=" << telemetry.dropped_events << '\n';
        if (telemetry.delivered_observations == 0 || telemetry.effective_commands == 0) {
            std::cerr << "workbench demo did not produce observation/command events\n";
            return 5;
        }
        return 0;
    } catch (std::exception const& error) {
        std::cerr << "workbench demo error: " << error.what() << '\n';
        return 1;
    }
}
