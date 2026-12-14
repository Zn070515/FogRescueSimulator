// W2/W3 closed-loop demo: scene JSON -> raylib offscreen observation frames ->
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
#include "raylib.h"
#include "raymath.h"

namespace {

using fogrescue::algorithms::DemoVisionAlgorithm;
using fogrescue::core::camera_pose_from_vehicle_pose;
using fogrescue::core::CameraPose;
using fogrescue::core::CommandNoiseConfig;
using fogrescue::core::DurationNs;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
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

constexpr int kOutputWidth = 720;
constexpr int kOutputHeight = 540;
constexpr float kFovYDeg = 60.0f;

Vector3 to_render(Vec3 world)
{
    return Vector3{static_cast<float>(world.x), static_cast<float>(world.z),
                   static_cast<float>(-world.y)};
}

Camera3D make_raylib_camera(Vec3 position, Vec3 target)
{
    Camera3D cam{};
    cam.position = to_render(position);
    cam.target = to_render(target);
    cam.up = Vector3{0.0f, 1.0f, 0.0f};
    cam.fovy = kFovYDeg;
    cam.projection = CAMERA_PERSPECTIVE;
    return cam;
}

Camera3D make_raylib_camera(CameraPose const& pose)
{
    const Vec3 target{pose.position_m.x + pose.forward.x, pose.position_m.y + pose.forward.y,
                      pose.position_m.z + pose.forward.z};
    return make_raylib_camera(pose.position_m, target);
}

Color color_for(EntityKind kind)
{
    switch (kind) {
        case EntityKind::kRoad:
            return Color{245, 245, 245, 255};
        case EntityKind::kBoundary:
            return Color{245, 210, 40, 255};
        case EntityKind::kRealObstacle:
            return DARKGRAY;
        case EntityKind::kVirtualEntity:
            return RED;
        case EntityKind::kSign:
            return Color{40, 180, 90, 255};
        case EntityKind::kFogZone:
            return Color{220, 230, 240, 70};
        case EntityKind::kQrMarker:
            return WHITE;
    }
    return WHITE;
}

void draw_entity(EntityDefinition const& entity, Model& sign_model)
{
    if (!entity.visible || !entity.observation_visible) {
        return;
    }
    const Color color = color_for(entity.kind);
    const Vec3& position = entity.placement.position_m;

    if (entity.kind == EntityKind::kQrMarker) {
        const Vec3 center{position.x, position.y, position.z + entity.extent_z_m * 0.5};
        const Vector3 pos = to_render(center);
        sign_model.transform =
            MatrixMultiply(MatrixRotateZ(90.0f * DEG2RAD), MatrixTranslate(pos.x, pos.y, pos.z));
        DrawModel(sign_model, Vector3{0.0f, 0.0f, 0.0f}, 1.0f, WHITE);
        return;
    }

    if (entity.shape == EntityShape::kCylinder) {
        const float radius = static_cast<float>(entity.extent_x_m * 0.5);
        DrawCylinder(to_render(position), radius, radius, static_cast<float>(entity.extent_z_m), 24,
                     color);
        return;
    }

    const Vec3 center{position.x, position.y, position.z + entity.extent_z_m * 0.5};
    const Vector3 pos = to_render(center);
    const auto sx = static_cast<float>(entity.extent_x_m);
    const auto sy = static_cast<float>(entity.extent_z_m);
    const auto sz = static_cast<float>(entity.extent_y_m);
    if (entity.kind == EntityKind::kFogZone) {
        DrawCubeWires(pos, sx, sy, sz, Color{230, 240, 250, 255});
        return;
    }
    DrawCube(pos, sx, sy, sz, color);
}

void draw_scene(SceneDefinition const& scene, Model& sign_model)
{
    for (auto const& entity : scene.entities) {
        draw_entity(entity, sign_model);
    }
}

Frame capture_frame(RenderTexture2D target, Camera3D cam, SceneDefinition const& scene,
                    Model& sign_model, std::uint64_t frame_id, std::uint64_t generation,
                    TimeNs capture_time_ns, std::filesystem::path const& png_path)
{
    BeginTextureMode(target);
    ClearBackground(Color{25, 80, 190, 255});
    BeginMode3D(cam);
    draw_scene(scene, sign_model);
    EndMode3D();
    EndTextureMode();

    Image image = LoadImageFromTexture(target.texture);
    ImageFlipVertical(&image);

    std::vector<std::uint8_t> rgb;
    rgb.reserve(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) *
                3U);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = GetImageColor(image, x, y);
            rgb.push_back(c.r);
            rgb.push_back(c.g);
            rgb.push_back(c.b);
        }
    }

    ExportImage(image, png_path.string().c_str());
    const int width = image.width;
    const int height = image.height;
    UnloadImage(image);

    return Frame(1, frame_id, generation, capture_time_ns, capture_time_ns,
                 ObservationSource::kVirtualCamera, width, height, PixelFormat::kRgb8,
                 std::move(rgb));
}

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

    DemoVisionAlgorithm algorithm;
    SimulationRuntime runtime(runtime_config, algorithm);

    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(window_w, window_h, "FogRescue Closed Loop Demo");
    BeginDrawing();
    ClearBackground(BLACK);
    EndDrawing();

    Image qr_image = LoadImage(qr_path.string().c_str());
    if (qr_image.data == nullptr) {
        std::fprintf(stderr, "failed to load QR image %s\n", qr_path.string().c_str());
        CloseWindow();
        return 1;
    }
    Texture2D qr_texture = LoadTextureFromImage(qr_image);
    UnloadImage(qr_image);
    SetTextureFilter(qr_texture, TEXTURE_FILTER_POINT);

    float qr_size = 0.45f;
    for (auto const& entity : scene->entities) {
        if (entity.kind == EntityKind::kQrMarker) {
            qr_size = static_cast<float>(std::max(entity.extent_y_m, entity.extent_z_m));
            break;
        }
    }
    Mesh plane = GenMeshPlane(qr_size, qr_size, 1, 1);
    Model sign_model = LoadModelFromMesh(plane);
    sign_model.materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = qr_texture;

    RenderTexture2D target = LoadRenderTexture(kOutputWidth, kOutputHeight);

    constexpr DurationNs capture_interval_ns = 20'000'000;  // 50 Hz
    constexpr TimeNs capture_stop_ns = 200'000'000;
    constexpr int total_steps = 120;  // 300 ms at 2.5 ms steps
    std::uint64_t frames_rendered = 0;
    std::uint64_t submit_rejected = 0;
    std::vector<std::array<double, 8>> pose_trace;

    auto capture_and_submit = [&]() {
        ++frames_rendered;
        char name[64] = {};
        std::snprintf(name, sizeof(name), "frame_%04llu.png",
                      static_cast<unsigned long long>(frames_rendered));
        const Pose2D pose = runtime.current_snapshot()->physical.vehicle_pose;
        const CameraPose camera_pose = camera_pose_from_vehicle_pose(pose, camera_mount);
        pose_trace.push_back(std::array<double, 8>{
            static_cast<double>(frames_rendered), static_cast<double>(runtime.now_ns()), pose.x_m,
            pose.y_m, pose.yaw_rad, camera_pose.position_m.x, camera_pose.position_m.y,
            camera_pose.position_m.z});
        Frame frame =
            capture_frame(target, make_raylib_camera(camera_pose), *scene, sign_model,
                          frames_rendered, runtime.generation(), runtime.now_ns(), out_dir / name);
        if (runtime.submit_frame(frame) != FrameSubmissionResult::kAccepted) {
            ++submit_rejected;
        }
    };

    capture_and_submit();  // capture at t = 0
    for (int step = 0; step < total_steps; ++step) {
        runtime.step_physics();
        const TimeNs now = runtime.now_ns();
        if (now < capture_stop_ns && now % capture_interval_ns == 0) {
            capture_and_submit();
        }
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
        "final_pose=(%.4f,%.4f,%.4f)\n",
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

    UnloadRenderTexture(target);
    UnloadModel(sign_model);
    UnloadTexture(qr_texture);
    CloseWindow();
    return runtime.is_healthy() && runtime.error_count() == 0 ? 0 : 1;
}
