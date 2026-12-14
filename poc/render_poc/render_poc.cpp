// W2 render-selection PoC: loads a scene JSON through core::scene, renders it
// offscreen with a hidden raylib/OpenGL window into fixed 720x540 targets,
// reads back frames, builds immutable core::observation::Frame objects, and
// cross-checks a projected marker against core::camera::PinholeCamera.
//
// Usage: fogrescue_render_poc <scene_json> <qr_png> <out_dir> <window_w> <window_h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/scene.hpp"
#include "raylib.h"
#include "raymath.h"

namespace {

using fogrescue::core::CameraIntrinsics;
using fogrescue::core::CameraPose;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::Frame;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::ObservationSource;
using fogrescue::core::PinholeCamera;
using fogrescue::core::PixelFormat;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SceneLoadError;
using fogrescue::core::Vec3;
using fogrescue::core::WorldLayer;

constexpr int kOutputWidth = 720;
constexpr int kOutputHeight = 540;
constexpr float kFovYDeg = 60.0f;

// Extra debug marker not part of the scene JSON (projection cross-check only).
const Vec3 kMarkerWorld{1.7, 0.4, 0.3};
constexpr float kMarkerRadius = 0.07f;

const Vec3 kFrontPos{0.15, 1.2, 0.85};
const Vec3 kFrontTarget{2.0, 1.2, 0.42};
const Vec3 kSidePos{0.2, 1.2, 2.4};
const Vec3 kSideTarget{1.9, 1.2, 0.2};

// World (X/Y ground, Z up) -> raylib (X/Y up/Z) with matching handedness.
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
    // The PoC cameras produce observation frames, so entities hidden from
    // observations must not leak into algorithm-facing pixels.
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

void draw_scene(SceneDefinition const& scene, Model& sign_model, bool debug_marker_pass)
{
    for (auto const& entity : scene.entities) {
        draw_entity(entity, sign_model);
    }
    if (debug_marker_pass) {
        // Debug-only projection marker; never included in observation frames.
        DrawSphere(to_render(kMarkerWorld), kMarkerRadius, MAGENTA);
    }
}

struct RenderStats
{
    std::string path;
    int width = 0;
    int height = 0;
    int format = 0;
    double render_ms = 0.0;
    int marker_pixels = 0;
    double centroid_u = -1.0;
    double centroid_v = -1.0;
    std::uint64_t frame_id = 0;
    std::size_t frame_bytes = 0;
    std::uint64_t frame_checksum = 0;
};

RenderStats render_view(RenderTexture2D target, Camera3D cam, SceneDefinition const& scene,
                        Model& sign_model, std::filesystem::path const& out_path,
                        std::uint64_t frame_id, bool debug_marker_pass)
{
    RenderStats stats;
    stats.path = out_path.string();
    const auto started = std::chrono::steady_clock::now();

    BeginTextureMode(target);
    ClearBackground(Color{25, 80, 190, 255});
    BeginMode3D(cam);
    draw_scene(scene, sign_model, debug_marker_pass);
    EndMode3D();
    EndTextureMode();

    Image image = LoadImageFromTexture(target.texture);
    ImageFlipVertical(&image);

    stats.width = image.width;
    stats.height = image.height;
    stats.format = static_cast<int>(image.format);

    const bool emit_frame = !debug_marker_pass;
    std::vector<std::uint8_t> rgb;
    if (emit_frame) {
        rgb.reserve(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) *
                    3U);
    }
    double sum_u = 0.0;
    double sum_v = 0.0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = GetImageColor(image, x, y);
            if (emit_frame) {
                rgb.push_back(c.r);
                rgb.push_back(c.g);
                rgb.push_back(c.b);
            }
            if (c.r > 180 && c.b > 180 && c.g < 90) {
                sum_u += static_cast<double>(x);
                sum_v += static_cast<double>(y);
                ++stats.marker_pixels;
            }
        }
    }
    if (stats.marker_pixels > 0) {
        stats.centroid_u = sum_u / stats.marker_pixels;
        stats.centroid_v = sum_v / stats.marker_pixels;
    }

    if (emit_frame) {
        const Frame frame(1, frame_id, 1, 0, 0, ObservationSource::kVirtualCamera, image.width,
                          image.height, PixelFormat::kRgb8, std::move(rgb));
        stats.frame_id = frame.frame_id();
        stats.frame_bytes = frame.byte_size();
        std::uint64_t checksum = 14695981039346656037ULL;
        for (std::size_t i = 0; i < frame.byte_size(); ++i) {
            checksum ^= static_cast<std::uint64_t>(frame.data()[i]);
            checksum *= 1099511628211ULL;
        }
        stats.frame_checksum = checksum;
    }

    ExportImage(image, out_path.string().c_str());
    UnloadImage(image);
    const auto finished = std::chrono::steady_clock::now();
    stats.render_ms = std::chrono::duration<double, std::milli>(finished - started).count();
    return stats;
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

    SceneDefinition scene;
    try {
        scene = load_scene_from_file(scene_path.string());
    } catch (SceneLoadError const& error) {
        std::fprintf(stderr, "scene load error: %s\n", error.what());
        return 1;
    }

    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(window_w, window_h, "FogRescue Render PoC");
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
    for (auto const& entity : scene.entities) {
        if (entity.kind == EntityKind::kQrMarker) {
            qr_size = static_cast<float>(std::max(entity.extent_y_m, entity.extent_z_m));
            break;
        }
    }
    Mesh plane = GenMeshPlane(qr_size, qr_size, 1, 1);
    Model sign_model = LoadModelFromMesh(plane);
    sign_model.materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = qr_texture;

    RenderTexture2D target = LoadRenderTexture(kOutputWidth, kOutputHeight);

    const Camera3D front_cam = make_raylib_camera(kFrontPos, kFrontTarget);
    const Camera3D side_cam = make_raylib_camera(kSidePos, kSideTarget);
    const RenderStats front =
        render_view(target, front_cam, scene, sign_model, out_dir / "front.png", 1, false);
    const RenderStats side =
        render_view(target, side_cam, scene, sign_model, out_dir / "side.png", 2, false);
    const RenderStats debug =
        render_view(target, front_cam, scene, sign_model, out_dir / "front_debug.png", 0, true);

    const CameraIntrinsics intrinsics =
        CameraIntrinsics::from_fov(kOutputWidth, kOutputHeight, kFovYDeg);
    const PinholeCamera analytic(intrinsics,
                                 CameraPose::look_at(kFrontPos, kFrontTarget, Vec3{0, 0, 1}));
    const auto expected = analytic.project(kMarkerWorld);
    const double error_px = debug.marker_pixels > 0 ? std::hypot(debug.centroid_u - expected.u_px,
                                                                 debug.centroid_v - expected.v_px)
                                                    : -1.0;

    std::printf(
        "scene id=%s entities=%zu physical=%zu virtual=%zu window=%dx%d output=%dx%d "
        "window_hidden=1\n",
        scene.id.c_str(), scene.entities.size(),
        scene.entities_in_layer(WorldLayer::kPhysical).size(),
        scene.entities_in_layer(WorldLayer::kVirtual).size(), window_w, window_h, front.width,
        front.height);
    std::printf(
        "front path=%s format=%d marker_pixels=%d render_ms=%.2f frame_id=%llu "
        "frame_bytes=%zu frame_checksum=%016llx\n",
        front.path.c_str(), front.format, front.marker_pixels, front.render_ms,
        static_cast<unsigned long long>(front.frame_id), front.frame_bytes,
        static_cast<unsigned long long>(front.frame_checksum));
    std::printf(
        "debug path=%s marker_pixels=%d centroid=(%.2f,%.2f) expected=(%.2f,%.2f) "
        "error_px=%.2f render_ms=%.2f\n",
        debug.path.c_str(), debug.marker_pixels, debug.centroid_u, debug.centroid_v, expected.u_px,
        expected.v_px, error_px, debug.render_ms);
    std::printf(
        "side path=%s format=%d marker_pixels=%d render_ms=%.2f frame_id=%llu frame_bytes=%zu "
        "frame_checksum=%016llx\n",
        side.path.c_str(), side.format, side.marker_pixels, side.render_ms,
        static_cast<unsigned long long>(side.frame_id), side.frame_bytes,
        static_cast<unsigned long long>(side.frame_checksum));
    std::fflush(stdout);

    UnloadRenderTexture(target);
    UnloadModel(sign_model);
    UnloadTexture(qr_texture);
    CloseWindow();
    return 0;
}
