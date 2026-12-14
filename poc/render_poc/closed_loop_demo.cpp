// W2/W3 closed-loop demo using the formal renderer module:
// scene JSON -> fixed-resolution virtual display (refreshed from WorldSnapshot) ->
// experimental screen-capture camera -> ObservationSource full chain ->
// SimulationRuntime (40 ms image delay + jitter) -> DemoVisionAlgorithm pixel
// processing -> command channel (20 ms delay + jitter + Gaussian noise) ->
// effective command CSV trace and debug output.
//
// Usage: fogrescue_closed_loop_demo <scene_json> <qr_png> <out_dir> <window_w> <window_h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/vehicle_camera.hpp"
#include "fogrescue/render/observation_source.hpp"
#include "fogrescue/render/renderer.hpp"

namespace {

using fogrescue::algorithms::DemoVisionAlgorithm;
using fogrescue::core::camera_pose_from_vehicle_pose;
using fogrescue::core::CameraPose;
using fogrescue::core::CommandNoiseConfig;
using fogrescue::core::EntityKind;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::Pose2D;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SceneLoadError;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::TestVehicleStub;
using fogrescue::core::TestVehicleStubConfig;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::VehicleCameraMount;
using fogrescue::render::ObservationChainMode;
using fogrescue::render::RendererConfig;
using fogrescue::render::RenderObservationSource;
using fogrescue::render::RenderObservationSourceConfig;
using fogrescue::render::WorldRenderer;

std::string steering_kind_name(fogrescue::core::SteeringKind kind)
{
    switch (kind) {
        case fogrescue::core::SteeringKind::kFrontWheelRad:
            return "front_wheel_rad";
        case fogrescue::core::SteeringKind::kYawRateRadPerS:
            return "yaw_rate_rad_per_s";
        case fogrescue::core::SteeringKind::kServoShafRad:
            return "servo_shaft_rad";
    }
    return "unknown";
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 6) {
        std::fprintf(stderr, "usage: %s <scene_json> <qr_png> <out_dir> <window_w> <window_h>\n",
                     argv[0]);
        return 2;
    }
    const std::filesystem::path scene_path = argv[1];
    const std::filesystem::path qr_path = argv[2];
    const std::filesystem::path out_dir = argv[3];
    const int window_w = std::atoi(argv[4]);
    const int window_h = std::atoi(argv[5]);
    if (window_w <= 0 || window_h <= 0) {
        std::fprintf(stderr, "invalid window size\n");
        return 2;
    }
    std::filesystem::create_directories(out_dir);

    auto scene = std::make_shared<SceneDefinition>();
    try {
        *scene = load_scene_from_file(scene_path.string());
    } catch (SceneLoadError const& error) {
        std::fprintf(stderr, "scene load error: %s\n", error.what());
        return 1;
    }

    RuntimeConfig runtime_config;
    runtime_config.session.scene = scene;
    runtime_config.session.master_seed = 20261214;
    runtime_config.observation.base_delay_ns = 40'000'000;
    runtime_config.observation.max_jitter_ns = 5'000'000;
    runtime_config.observation.capacity = 32;
    runtime_config.command.base_delay_ns = 20'000'000;
    runtime_config.command.max_jitter_ns = 5'000'000;
    runtime_config.command.noise = CommandNoiseConfig{0.05, 0.008726646};
    runtime_config.command.capacity = 64;

    // Demo-only uncalibrated vehicle stub: camera follows its authoritative pose.
    // This is NOT a real vehicle dynamics model or calibrated trajectory.
    TestVehicleStubConfig vehicle_config;
    vehicle_config.test_speed_scale = 1.0;
    TestVehicleStub vehicle(vehicle_config, Pose2D{0.15, 1.2, 0.0});
    runtime_config.vehicle = &vehicle;
    VehicleCameraMount camera_mount;  // defaults reproduce the original front camera

    RendererConfig render_config;
    render_config.view_width = 720;
    render_config.view_height = 540;
    render_config.vertical_fov_deg = 60.0;
    render_config.developer_camera =
        CameraPose::look_at(Vec3{0.2, 1.2, 2.4}, Vec3{1.9, 1.2, 0.2}, Vec3{0, 0, 1});
    render_config.referee_camera =
        CameraPose::look_at(Vec3{1.6, 3.2, 3.0}, Vec3{1.6, 1.2, 0.0}, Vec3{0, 0, 1});
    render_config.vehicle_camera = camera_mount;
    render_config.display.width = 720;
    render_config.display.height = 540;
    render_config.display.refresh_interval_ns = 20'000'000;
    render_config.display.refresh_phase_ns = 0;
    render_config.capture.width = 720;
    render_config.capture.height = 540;
    render_config.capture.exposure_ns = 10'000'000;
    render_config.capture.reference_exposure_ns = 10'000'000;
    render_config.capture.line_time_ns = 0;
    render_config.capture.k1 = 0.0;
    render_config.capture.k2 = 0.0;
    render_config.hidden_window_width = window_w;
    render_config.hidden_window_height = window_h;
    for (auto const& entity : scene->entities) {
        if (entity.kind == EntityKind::kQrMarker) {
            render_config.qr_assets[entity.label] = qr_path.string();
        }
    }

    DemoVisionAlgorithm algorithm;
    SimulationRuntime runtime(runtime_config, algorithm);
    std::unique_ptr<WorldRenderer> renderer;
    try {
        renderer = std::make_unique<WorldRenderer>(render_config);
    } catch (std::exception const& error) {
        std::fprintf(stderr, "renderer init error: %s\n", error.what());
        return 1;
    }

    RenderObservationSourceConfig source_config;
    source_config.mode = ObservationChainMode::kScreenCapture;
    source_config.capture_period_ns = 20'000'000;
    source_config.capture_phase_ns = 0;
    source_config.start_time_ns = 0;
    source_config.stop_time_ns = 200'000'000;
    RenderObservationSource source(*renderer, source_config);

    constexpr int total_steps = 120;  // 300 ms at 2.5 ms steps
    std::uint64_t frames_rendered = 0;
    std::uint64_t submit_rejected = 0;
    std::vector<std::array<double, 8>> pose_trace;

    auto process_due_captures = [&]() {
        auto frames =
            source.advance(runtime.current_snapshot(), runtime.now_ns(), runtime.generation());
        for (auto const& frame : frames) {
            const Pose2D pose = runtime.current_snapshot()->physical.vehicle_pose;
            const CameraPose camera_pose = camera_pose_from_vehicle_pose(pose, camera_mount);
            pose_trace.push_back(std::array<double, 8>{
                static_cast<double>(frame.frame_id()), static_cast<double>(runtime.now_ns()),
                pose.x_m, pose.y_m, pose.yaw_rad, camera_pose.position_m.x,
                camera_pose.position_m.y, camera_pose.position_m.z});
            char name[64] = {};
            std::snprintf(name, sizeof(name), "frame_%04llu.png",
                          static_cast<unsigned long long>(frame.frame_id()));
            WorldRenderer::write_rgb8_png(
                out_dir / name, frame.width(), frame.height(),
                std::span<std::uint8_t const>(frame.data(), frame.byte_size()));
            ++frames_rendered;
            if (runtime.submit_frame(frame) != FrameSubmissionResult::kAccepted) {
                ++submit_rejected;
            }
        }
    };

    try {
        process_due_captures();  // display refresh + capture at t = 0
        for (int step = 0; step < total_steps; ++step) {
            runtime.step_physics();
            process_due_captures();
        }
    } catch (std::exception const& error) {
        std::fprintf(stderr, "render/capture error: %s\n", error.what());
        return 1;
    }

    // Persist vehicle/camera pose trace, command provenance CSV and debug output.
    {
        std::ofstream pose_csv(out_dir / "pose_trace.csv");
        pose_csv << "frame_id,time_ns,vehicle_x_m,vehicle_y_m,vehicle_yaw_rad,camera_x_m,"
                    "camera_y_m,camera_z_m\n";
        pose_csv << std::setprecision(9);
        for (auto const& row : pose_trace) {
            pose_csv << row[0] << ',' << static_cast<long long>(row[1]) << ',' << row[2] << ','
                     << row[3] << ',' << row[4] << ',' << row[5] << ',' << row[6] << ',' << row[7]
                     << '\n';
        }
    }
    {
        std::ofstream csv(out_dir / "commands.csv");
        csv << "command_sequence,session_generation,steering_kind,issued_time_ns,"
               "target_effective_time_ns,actual_effective_time_ns,original_speed_mps,"
               "speed_noise_delta_mps,effective_speed_mps,original_steering_value,"
               "steering_noise_delta,effective_steering_value\n";
        csv << std::setprecision(9);
        for (auto const& cmd : runtime.effective_commands()) {
            csv << cmd.command_sequence << ',' << cmd.session_generation << ','
                << steering_kind_name(cmd.steering_kind) << ',' << cmd.issued_time_ns << ','
                << cmd.target_effective_time_ns << ',' << cmd.actual_effective_time_ns << ','
                << cmd.original_speed_mps << ',' << cmd.speed_noise_delta_mps << ','
                << cmd.effective_speed_mps << ',' << cmd.original_steering_value << ','
                << cmd.steering_noise_delta << ',' << cmd.effective_steering_value << '\n';
        }
    }
    {
        std::ofstream debug(out_dir / "debug.txt");
        for (auto const& output : runtime.debug_outputs()) {
            debug << "frame_id=" << output.source_frame_id
                  << " generation=" << output.session_generation << '\n';
            for (auto const& text : output.texts) {
                debug << "  text: " << text << '\n';
            }
            for (auto const& det : output.detections) {
                debug << "  detection: " << det.label << " conf=" << det.confidence << " bbox=("
                      << det.x_px << ',' << det.y_px << ',' << det.width_px << ',' << det.height_px
                      << ")\n";
            }
        }
    }

    const Pose2D final_pose = runtime.current_snapshot()->physical.vehicle_pose;
    std::printf(
        "closed_loop scene=%s window=%dx%d frames_rendered=%llu submit_rejected=%llu "
        "observations_delivered=%zu debug_outputs=%zu commands_submitted=%llu "
        "commands_effective=%zu errors=%zu healthy=%d vehicle_model=%s calibrated=%d "
        "optics_calibrated=0 final_pose=(%.4f,%.4f,%.4f)\n",
        scene->id.c_str(), window_w, window_h, static_cast<unsigned long long>(frames_rendered),
        static_cast<unsigned long long>(submit_rejected), runtime.delivered_observations().size(),
        runtime.debug_outputs().size(),
        static_cast<unsigned long long>(runtime.submitted_command_count()),
        runtime.effective_commands().size(), runtime.error_count(), runtime.is_healthy() ? 1 : 0,
        runtime.vehicle_model() != nullptr
            ? std::string(runtime.vehicle_model()->model_id()).c_str()
            : "none",
        runtime.vehicle_calibrated() ? 1 : 0, final_pose.x_m, final_pose.y_m, final_pose.yaw_rad);
    for (auto const& cmd : runtime.effective_commands()) {
        std::printf(
            "cmd seq=%llu gen=%llu kind=%s issued=%lld target=%lld actual=%lld orig_v=%.4f "
            "dv=%+.4f eff_v=%.4f orig_s=%.5f ds=%+.5f eff_s=%.5f\n",
            static_cast<unsigned long long>(cmd.command_sequence),
            static_cast<unsigned long long>(cmd.session_generation),
            steering_kind_name(cmd.steering_kind).c_str(),
            static_cast<long long>(cmd.issued_time_ns),
            static_cast<long long>(cmd.target_effective_time_ns),
            static_cast<long long>(cmd.actual_effective_time_ns), cmd.original_speed_mps,
            cmd.speed_noise_delta_mps, cmd.effective_speed_mps, cmd.original_steering_value,
            cmd.steering_noise_delta, cmd.effective_steering_value);
    }
    std::fflush(stdout);

    return runtime.is_healthy() && runtime.error_count() == 0 ? 0 : 1;
}
