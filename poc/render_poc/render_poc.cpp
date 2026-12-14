// W2 render-selection PoC: hidden-window raylib/OpenGL offscreen rendering,
// fixed-resolution multi-view readback, and projection cross-check.
//
// Usage: fogrescue_render_poc <qr_png> <out_dir> <window_w> <window_h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "fogrescue/core/camera.hpp"
#include "raylib.h"
#include "raymath.h"

namespace {

using fogrescue::core::CameraIntrinsics;
using fogrescue::core::CameraPose;
using fogrescue::core::PinholeCamera;
using fogrescue::core::Vec3;

constexpr int kOutputWidth = 720;
constexpr int kOutputHeight = 540;
constexpr float kFovYDeg = 60.0f;

const Vec3 kMarkerWorld{2.5, -0.3, 0.45};
constexpr float kMarkerRadius = 0.07f;

const Vec3 kFrontPos{0.3, 0.0, 0.9};
const Vec3 kFrontTarget{4.0, 0.0, 0.35};
const Vec3 kSidePos{1.0, 2.6, 2.2};
const Vec3 kSideTarget{4.0, 0.0, 0.2};

// World (X/Y ground, Z up) -> raylib (X right/Y up/Z) with matching handedness.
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

void draw_scene(Model& sign_model)
{
    const Color kRoad{245, 245, 245, 255};
    const Color kBoundary{245, 210, 40, 255};

    // Road: world X in [0.5, 8.0], Y in [-0.65, 0.65], Z ~ 0.
    DrawCube(to_render(Vec3{4.25, 0.0, 0.01}), 7.5f, 0.02f, 1.3f, kRoad);
    DrawCube(to_render(Vec3{4.25, 0.65, 0.02}), 7.5f, 0.03f, 0.05f, kBoundary);
    DrawCube(to_render(Vec3{4.25, -0.65, 0.02}), 7.5f, 0.03f, 0.05f, kBoundary);

    // Real physical obstacle (cylinder) and virtual entity (floating red cube).
    DrawCylinder(to_render(Vec3{4.3, 0.35, 0.02}), 0.25f, 0.25f, 0.55f, 24, DARKGRAY);
    DrawCube(to_render(Vec3{5.2, -0.3, 0.35}), 0.3f, 0.3f, 0.3f, RED);

    // QR sign: vertical plane facing -X (toward the front camera).
    const Vec3 sign_center{3.4, 0.05, 0.55};
    const Vector3 sign_pos = to_render(sign_center);
    sign_model.transform = MatrixMultiply(MatrixRotateZ(90.0f * DEG2RAD),
                                          MatrixTranslate(sign_pos.x, sign_pos.y, sign_pos.z));
    DrawModel(sign_model, Vector3{0.0f, 0.0f, 0.0f}, 1.0f, WHITE);

    // Magenta marker at a known world point for projection error measurement.
    DrawSphere(to_render(kMarkerWorld), kMarkerRadius, MAGENTA);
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
};

RenderStats render_view(RenderTexture2D target, Camera3D cam, Model& sign_model,
                        std::filesystem::path const& out_path)
{
    RenderStats stats;
    stats.path = out_path.string();
    const auto started = std::chrono::steady_clock::now();

    BeginTextureMode(target);
    ClearBackground(Color{25, 80, 190, 255});
    BeginMode3D(cam);
    draw_scene(sign_model);
    EndMode3D();
    EndTextureMode();

    Image image = LoadImageFromTexture(target.texture);
    ImageFlipVertical(&image);

    stats.width = image.width;
    stats.height = image.height;
    stats.format = static_cast<int>(image.format);

    double sum_u = 0.0;
    double sum_v = 0.0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = GetImageColor(image, x, y);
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

    ExportImage(image, out_path.string().c_str());
    UnloadImage(image);
    const auto finished = std::chrono::steady_clock::now();
    stats.render_ms = std::chrono::duration<double, std::milli>(finished - started).count();
    return stats;
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 5) {
        std::fprintf(stderr, "usage: %s <qr_png> <out_dir> <window_w> <window_h>\n", argv[0]);
        return 2;
    }
    const std::filesystem::path qr_path = argv[1];
    const std::filesystem::path out_dir = argv[2];
    const int window_w = std::atoi(argv[3]);
    const int window_h = std::atoi(argv[4]);
    if (window_w <= 0 || window_h <= 0) {
        std::fprintf(stderr, "invalid window size\n");
        return 2;
    }
    std::filesystem::create_directories(out_dir);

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

    Mesh plane = GenMeshPlane(0.55f, 0.55f, 1, 1);
    Model sign_model = LoadModelFromMesh(plane);
    sign_model.materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = qr_texture;

    RenderTexture2D target = LoadRenderTexture(kOutputWidth, kOutputHeight);

    const Camera3D front_cam = make_raylib_camera(kFrontPos, kFrontTarget);
    const Camera3D side_cam = make_raylib_camera(kSidePos, kSideTarget);
    const RenderStats front = render_view(target, front_cam, sign_model, out_dir / "front.png");
    const RenderStats side = render_view(target, side_cam, sign_model, out_dir / "side.png");

    // Analytic projection check against the core PinholeCamera.
    const CameraIntrinsics intrinsics =
        CameraIntrinsics::from_fov(kOutputWidth, kOutputHeight, kFovYDeg);
    const PinholeCamera analytic(intrinsics,
                                 CameraPose::look_at(kFrontPos, kFrontTarget, Vec3{0, 0, 1}));
    const auto expected = analytic.project(kMarkerWorld);
    const double error_px = front.marker_pixels > 0 ? std::hypot(front.centroid_u - expected.u_px,
                                                                 front.centroid_v - expected.v_px)
                                                    : -1.0;

    std::printf("window=%dx%d output=%dx%d window_hidden=1\n", window_w, window_h, front.width,
                front.height);
    std::printf(
        "front path=%s format=%d marker_pixels=%d centroid=(%.2f,%.2f) "
        "expected=(%.2f,%.2f) error_px=%.2f render_ms=%.2f\n",
        front.path.c_str(), front.format, front.marker_pixels, front.centroid_u, front.centroid_v,
        expected.u_px, expected.v_px, error_px, front.render_ms);
    std::printf("side path=%s format=%d render_ms=%.2f\n", side.path.c_str(), side.format,
                side.render_ms);
    std::fflush(stdout);

    UnloadRenderTexture(target);
    UnloadModel(sign_model);
    UnloadTexture(qr_texture);
    CloseWindow();
    return 0;
}
