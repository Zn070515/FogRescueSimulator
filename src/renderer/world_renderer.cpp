#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/core/checked_math.hpp"
#include "fogrescue/core/vehicle_camera.hpp"
#include "fogrescue/render/renderer.hpp"
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"

namespace fogrescue::render {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto finite_vec(core::Vec3 value) noexcept -> bool
{
    return finite(value.x) && finite(value.y) && finite(value.z);
}

void validate_camera_pose(core::CameraPose const& pose, char const* name)
{
    if (!finite_vec(pose.position_m) || !finite_vec(pose.forward) || !finite_vec(pose.up)) {
        throw RenderInitError(std::string(name) + " camera pose must be finite");
    }
    const double forward_len = std::sqrt(core::dot(pose.forward, pose.forward));
    const double up_len = std::sqrt(core::dot(pose.up, pose.up));
    if (!(forward_len > 1e-9) || !(up_len > 1e-9)) {
        throw RenderInitError(std::string(name) + " camera pose has degenerate basis");
    }
}

void validate_config(RendererConfig const& config)
{
    if (config.view_width <= 0 || config.view_height <= 0) {
        throw RenderInitError("renderer view dimensions must be positive");
    }
    if (!finite(config.vertical_fov_deg) || !(config.vertical_fov_deg > 0.0) ||
        !(config.vertical_fov_deg < 180.0)) {
        throw RenderInitError("renderer vertical_fov_deg must be in (0, 180)");
    }
    if (!config.use_existing_window &&
        (config.hidden_window_width <= 0 || config.hidden_window_height <= 0)) {
        throw RenderInitError("renderer hidden window dimensions must be positive");
    }
    validate_camera_pose(config.developer_camera, "developer");
    validate_camera_pose(config.referee_camera, "referee");
    if (config.dual_view_camera.has_value()) {
        validate_camera_pose(*config.dual_view_camera, "dual-view inset");
    }
    // Validate display schedule and experimental dual-view layout eagerly.
    try {
        (void)core::DisplayRefreshSchedule(config.display);
    } catch (std::invalid_argument const& error) {
        throw RenderInitError(std::string("invalid display configuration: ") + error.what());
    }
    if (!finite(config.fog.density_per_m) || config.fog.density_per_m < 0.0) {
        throw RenderInitError("renderer fog density must be finite and non-negative");
    }
    if (!finite(config.fog.fully_obscured_transmittance) ||
        config.fog.fully_obscured_transmittance < 0.0 ||
        config.fog.fully_obscured_transmittance > 1.0) {
        throw RenderInitError("renderer fog threshold must be in [0, 1]");
    }
    if (!finite(config.fog.max_path_m) || config.fog.max_path_m < 0.0) {
        throw RenderInitError("renderer fog max path must be finite and non-negative");
    }
    for (auto const& item : config.qr_assets) {
        if (item.first.empty() || item.second.empty()) {
            throw RenderInitError("renderer QR asset entries must have non-empty label and path");
        }
    }
    if (!finite(config.vehicle_pose_transform.scale) ||
        !(config.vehicle_pose_transform.scale > 0.0) ||
        !finite(config.vehicle_pose_transform.yaw_rad) ||
        !finite(config.vehicle_pose_transform.offset_x_m) ||
        !finite(config.vehicle_pose_transform.offset_y_m)) {
        throw RenderInitError("renderer physical-to-virtual pose transform is invalid");
    }
    if (!finite(config.initial_vehicle_pose.x_m) || !finite(config.initial_vehicle_pose.y_m) ||
        !finite(config.initial_vehicle_pose.yaw_rad)) {
        throw RenderInitError("renderer initial_vehicle_pose must be finite");
    }
}

auto to_render(core::Vec3 world) -> Vector3
{
    return Vector3{static_cast<float>(world.x), static_cast<float>(world.z),
                   static_cast<float>(-world.y)};
}

auto make_raylib_camera(core::CameraPose const& pose, double vertical_fov_deg) -> Camera3D
{
    Camera3D cam{};
    cam.position = to_render(pose.position_m);
    const core::Vec3 target{pose.position_m.x + pose.forward.x, pose.position_m.y + pose.forward.y,
                            pose.position_m.z + pose.forward.z};
    cam.target = to_render(target);
    cam.up = Vector3{0.0f, 1.0f, 0.0f};
    cam.fovy = static_cast<float>(vertical_fov_deg);
    cam.projection = CAMERA_PERSPECTIVE;
    return cam;
}

auto color_from_rgb(std::array<std::uint8_t, 3> rgb, std::uint8_t alpha = 255U) -> Color
{
    return Color{rgb[0], rgb[1], rgb[2], alpha};
}

auto base_color_for(core::EntityKind kind) -> std::array<std::uint8_t, 3>
{
    switch (kind) {
        case core::EntityKind::kRoad:
            return {245U, 245U, 245U};
        case core::EntityKind::kBoundary:
            return {245U, 210U, 40U};
        case core::EntityKind::kRealObstacle:
            return {130U, 130U, 130U};
        case core::EntityKind::kVirtualEntity:
            return {230U, 30U, 30U};
        case core::EntityKind::kSign:
            return {40U, 180U, 90U};
        case core::EntityKind::kFogZone:
            return {230U, 240U, 250U};
        case core::EntityKind::kQrMarker:
            return {255U, 255U, 255U};
    }
    return {255U, 255U, 255U};
}

auto yaw_degrees(double yaw_rad) noexcept -> float
{
    return static_cast<float>(yaw_rad * 180.0 / kPi);
}

void draw_cube_wire_entity(core::EntityDefinition const& entity, Color color)
{
    const core::Vec3& position = entity.placement.position_m;
    const Vector3 center =
        to_render(core::Vec3{position.x, position.y, position.z + entity.extent_z_m * 0.5});
    rlPushMatrix();
    rlTranslatef(center.x, center.y, center.z);
    rlRotatef(yaw_degrees(entity.placement.yaw_rad), 0.0f, 1.0f, 0.0f);
    DrawCubeWires(Vector3{0.0f, 0.0f, 0.0f}, static_cast<float>(entity.extent_x_m),
                  static_cast<float>(entity.extent_z_m), static_cast<float>(entity.extent_y_m),
                  color);
    rlPopMatrix();
}

void draw_debug_overlay(core::WorldSnapshot const& snapshot, RendererConfig const& config)
{
    const core::Pose2D& pose = snapshot->physical.vehicle_pose;
    // Ground-truth vehicle marker and heading (developer view only).
    const Vector3 vehicle = to_render(core::Vec3{pose.x_m, pose.y_m, 0.08});
    DrawSphere(vehicle, 0.08f, MAGENTA);
    const core::Vec3 heading{pose.x_m + std::cos(pose.yaw_rad) * 0.4,
                             pose.y_m + std::sin(pose.yaw_rad) * 0.4, 0.08};
    DrawLine3D(vehicle, to_render(heading), MAGENTA);

    // Vehicle camera frustum.
    core::CameraPose const camera_pose =
        core::camera_pose_from_vehicle_pose(pose, config.vehicle_camera);
    const core::Vec3 forward = camera_pose.forward;
    const core::Vec3 right = core::cross(forward, camera_pose.up);
    const core::Vec3 up = core::cross(right, forward);
    const double f_len = std::sqrt(core::dot(forward, forward));
    const double r_len = std::sqrt(core::dot(right, right));
    const double u_len = std::sqrt(core::dot(up, up));
    if (f_len > 1e-9 && r_len > 1e-9 && u_len > 1e-9) {
        const double tan_half = std::tan(config.vertical_fov_deg * kPi / 360.0);
        const double aspect =
            static_cast<double>(config.view_width) / static_cast<double>(config.view_height);
        const double depth = 2.5;
        const core::Vec3 origin = camera_pose.position_m;
        core::Vec3 corners[4];
        const double signs[4U][2U] = {{-1.0, -1.0}, {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0}};
        for (std::size_t i = 0; i < 4U; ++i) {
            const double sx = signs[i][0] * aspect * tan_half;
            const double sy = signs[i][1] * tan_half;
            corners[i] = core::Vec3{
                origin.x + depth * (forward.x / f_len + sx * right.x / r_len + sy * up.x / u_len),
                origin.y + depth * (forward.y / f_len + sx * right.y / r_len + sy * up.y / u_len),
                origin.z + depth * (forward.z / f_len + sx * right.z / r_len + sy * up.z / u_len)};
        }
        const Vector3 render_origin = to_render(origin);
        for (std::size_t i = 0; i < 4U; ++i) {
            DrawLine3D(render_origin, to_render(corners[i]), MAGENTA);
            DrawLine3D(to_render(corners[i]), to_render(corners[(i + 1U) % 4U]), MAGENTA);
        }
    }

    // Entities hidden from algorithm observations are outlined in developer view.
    if (snapshot->scene) {
        for (auto const& entity : snapshot->scene->entities) {
            if (entity.visible && !entity.observation_visible) {
                draw_cube_wire_entity(entity, MAGENTA);
            }
        }
    }
}

}  // namespace

struct WorldRenderer::Impl
{
    Impl() = default;
    Impl(Impl const&) = delete;
    auto operator=(Impl const&) -> Impl& = delete;
    Impl(Impl&&) = delete;
    auto operator=(Impl&&) -> Impl& = delete;

    struct DisplayFrame
    {
        core::TimeNs refresh_time_ns = 0;
        core::RgbImage8 image{};
    };

    struct MeasuredPose
    {
        core::TimeNs time_ns = 0;
        core::Pose2D pose{};
        bool valid = true;
    };

    RendererConfig config{};
    bool window_ready = false;
    RenderTexture2D target{};
    std::map<std::string, Texture2D, std::less<>> qr_textures;
    std::map<std::string, Model, std::less<>> qr_models;
    std::deque<DisplayFrame> display_history;
    std::size_t max_display_history = 4U;
    std::deque<MeasuredPose> measured_poses;
    std::size_t max_measured_poses = 4096U;
    std::array<std::optional<RenderedImage>, 4U> latest_views{};

    void record_measured_pose(core::TimeNs sample_time_ns, core::Pose2D pose, bool valid)
    {
        if (!finite_pose(pose)) {
            throw std::invalid_argument("measured vehicle pose must be finite");
        }
        if (!measured_poses.empty() && sample_time_ns < measured_poses.back().time_ns) {
            auto it = std::lower_bound(measured_poses.begin(), measured_poses.end(), sample_time_ns,
                                       [](MeasuredPose const& entry, core::TimeNs time_ns) {
                                           return entry.time_ns < time_ns;
                                       });
            if (it != measured_poses.end() && it->time_ns == sample_time_ns) {
                it->pose = pose;
                it->valid = valid;
            } else {
                measured_poses.insert(it, MeasuredPose{sample_time_ns, pose, valid});
            }
        } else if (!measured_poses.empty() && measured_poses.back().time_ns == sample_time_ns) {
            measured_poses.back().pose = pose;
            measured_poses.back().valid = valid;
        } else {
            measured_poses.push_back(MeasuredPose{sample_time_ns, pose, valid});
        }
        while (measured_poses.size() > max_measured_poses) {
            measured_poses.pop_front();
        }
    }

    auto measured_pose_at_or_before(core::TimeNs event_time_ns) const -> MeasuredPose const*
    {
        MeasuredPose const* result = nullptr;
        for (auto const& entry : measured_poses) {
            if (entry.time_ns > event_time_ns) {
                break;
            }
            result = &entry;
        }
        return result;
    }

    auto latest_valid_measured_pose_at_or_before(core::TimeNs event_time_ns) const
        -> MeasuredPose const*
    {
        MeasuredPose const* result = nullptr;
        for (auto const& entry : measured_poses) {
            if (entry.time_ns > event_time_ns) {
                break;
            }
            if (entry.valid) {
                result = &entry;
            }
        }
        return result;
    }

    ~Impl()
    {
        for (auto& item : qr_models) {
            UnloadModel(item.second);
        }
        qr_models.clear();
        for (auto& item : qr_textures) {
            UnloadTexture(item.second);
        }
        qr_textures.clear();
        if (target.texture.id != 0U) {
            UnloadRenderTexture(target);
            target = RenderTexture2D{};
        }
        if (window_ready) {
            CloseWindow();
            window_ready = false;
        }
    }

    auto finite_pose(core::Pose2D const& pose) noexcept -> bool
    {
        return finite(pose.x_m) && finite(pose.y_m) && finite(pose.yaw_rad);
    }

    void initialize(RendererConfig input)
    {
        validate_config(input);
        config = std::move(input);
        if (config.use_existing_window) {
            if (!IsWindowReady()) {
                throw RenderInitError(
                    "renderer use_existing_window requires an initialized raylib window");
            }
        } else {
            SetTraceLogLevel(LOG_WARNING);
            SetConfigFlags(FLAG_WINDOW_HIDDEN);
            InitWindow(config.hidden_window_width, config.hidden_window_height,
                       "FogRescue Renderer");
            if (!IsWindowReady()) {
                throw RenderInitError("failed to initialize hidden raylib/OpenGL window");
            }
            window_ready = true;
        }
        target = LoadRenderTexture(config.view_width, config.view_height);
        if (target.texture.id == 0U || target.texture.width != config.view_width ||
            target.texture.height != config.view_height) {
            throw RenderInitError("failed to create fixed-resolution render texture");
        }
        // Keep enough display refreshes to cover a full rolling-shutter/exposure
        // capture window even for arbitrary capture/refresh rate combinations.
        const core::DurationNs capture_duration =
            config.capture.exposure_ns +
            static_cast<core::DurationNs>(config.capture.height > 0 ? config.capture.height - 1
                                                                    : 0) *
                config.capture.line_time_ns;
        const core::DurationNs refresh_interval =
            std::max<core::DurationNs>(1, config.display.refresh_interval_ns);
        const std::size_t needed =
            static_cast<std::size_t>(capture_duration / refresh_interval) + 3U;
        max_display_history = std::clamp<std::size_t>(needed, 4U, 256U);
        for (auto const& asset : config.qr_assets) {
            Image image = LoadImage(asset.second.c_str());
            if (image.data == nullptr) {
                throw RenderInitError("failed to load QR asset for label '" + asset.first +
                                      "' from '" + asset.second + "'");
            }
            Texture2D texture = LoadTextureFromImage(image);
            UnloadImage(image);
            if (texture.id == 0U) {
                throw RenderInitError("failed to upload QR texture for label '" + asset.first +
                                      "'");
            }
            SetTextureFilter(texture, TEXTURE_FILTER_POINT);
            try {
                qr_textures.emplace(asset.first, texture);
            } catch (...) {
                UnloadTexture(texture);
                throw;
            }
        }
    }

    auto qr_model_for(core::EntityDefinition const& entity) -> Model&
    {
        auto const tex_it = qr_textures.find(entity.label);
        if (tex_it == qr_textures.end()) {
            throw RenderInitError("no QR texture asset configured for entity '" + entity.id +
                                  "' label '" + entity.label + "'");
        }
        std::ostringstream key;
        key << entity.label << '|' << entity.extent_z_m << '|' << entity.extent_y_m;
        auto const model_it = qr_models.find(key.str());
        if (model_it != qr_models.end()) {
            return model_it->second;
        }
        // Plane local X becomes world Z (height) after RotateZ(90 deg); plane
        // local Z becomes horizontal width along world Y.
        Mesh mesh = GenMeshPlane(static_cast<float>(entity.extent_z_m),
                                 static_cast<float>(entity.extent_y_m), 1, 1);
        Model model = LoadModelFromMesh(mesh);
        if (model.meshCount == 0 || model.materialCount == 0) {
            throw RenderInitError("failed to build QR plane model for entity '" + entity.id + "'");
        }
        model.materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = tex_it->second;
        auto inserted = qr_models.emplace(key.str(), model);
        return inserted.first->second;
    }

    void draw_entity(core::EntityDefinition const& entity, core::ViewKind view,
                     core::CameraPose const& camera_pose, core::SceneDefinition const& scene)
    {
        if (entity.kind == core::EntityKind::kFogZone) {
            if (!core::view_applies_fog_optics(view)) {
                draw_cube_wire_entity(entity, color_from_rgb(base_color_for(entity.kind)));
            }
            return;
        }

        const core::Vec3& position = entity.placement.position_m;
        core::Vec3 target_point{position.x, position.y, position.z + entity.extent_z_m * 0.5};
        double transmittance = 1.0;
        if (core::view_applies_fog_optics(view)) {
            const core::FogAttenuation fog = core::compute_fog_attenuation(
                camera_pose.position_m, target_point, scene, config.fog);
            if (fog.obscured) {
                return;
            }
            transmittance = fog.transmittance;
        }
        const auto base = base_color_for(entity.kind);
        const std::array<std::uint8_t, 3> color_rgb =
            core::apply_fog_to_color(base, transmittance, config.fog.fog_color_rgb);
        const Color color = color_from_rgb(color_rgb);
        const float yaw_deg = yaw_degrees(entity.placement.yaw_rad);

        if (entity.kind == core::EntityKind::kQrMarker) {
            Model& model = qr_model_for(entity);
            const Vector3 center = to_render(target_point);
            const std::array<std::uint8_t, 3> tint_rgb = core::apply_fog_to_color(
                {255U, 255U, 255U}, transmittance, config.fog.fog_color_rgb);
            rlPushMatrix();
            rlTranslatef(center.x, center.y, center.z);
            rlRotatef(yaw_deg, 0.0f, 1.0f, 0.0f);
            rlRotatef(90.0f, 0.0f, 0.0f, 1.0f);
            DrawModel(model, Vector3{0.0f, 0.0f, 0.0f}, 1.0f, color_from_rgb(tint_rgb));
            rlPopMatrix();
            return;
        }

        if (entity.shape == core::EntityShape::kCylinder) {
            const float radius = static_cast<float>(entity.extent_x_m * 0.5);
            const float height = static_cast<float>(entity.extent_z_m);
            const Vector3 base_pos = to_render(position);
            rlPushMatrix();
            rlTranslatef(base_pos.x, base_pos.y, base_pos.z);
            rlRotatef(yaw_deg, 0.0f, 1.0f, 0.0f);
            DrawCylinder(Vector3{0.0f, 0.0f, 0.0f}, radius, radius, height, 24, color);
            rlPopMatrix();
            return;
        }

        if (entity.shape == core::EntityShape::kPlane) {
            const Vector3 pos = to_render(position);
            rlPushMatrix();
            rlTranslatef(pos.x, pos.y, pos.z);
            rlRotatef(yaw_deg, 0.0f, 1.0f, 0.0f);
            DrawPlane(Vector3{0.0f, 0.0f, 0.0f},
                      Vector2{static_cast<float>(entity.extent_x_m),
                              static_cast<float>(entity.extent_y_m)},
                      color);
            rlPopMatrix();
            return;
        }

        const Vector3 center = to_render(target_point);
        const auto sx = static_cast<float>(entity.extent_x_m);
        const auto sy = static_cast<float>(entity.extent_z_m);
        const auto sz = static_cast<float>(entity.extent_y_m);
        if (entity.kind == core::EntityKind::kFogZone || entity.shape == core::EntityShape::kZone) {
            draw_cube_wire_entity(entity, color);
            return;
        }
        rlPushMatrix();
        rlTranslatef(center.x, center.y, center.z);
        rlRotatef(yaw_deg, 0.0f, 1.0f, 0.0f);
        DrawCube(Vector3{0.0f, 0.0f, 0.0f}, sx, sy, sz, color);
        rlPopMatrix();
    }

    auto render_scene_pass(core::WorldSnapshot const& snapshot, core::ViewKind view,
                           core::CameraPose const& camera_pose, bool localization_pose_invalid,
                           core::TimeNs time_ns) -> RenderedImage
    {
        {
            BeginTextureMode(target);
            ClearBackground(color_from_rgb(config.background_rgb));
            bool in_3d_mode = false;
            bool in_texture_mode = true;
            struct RenderModeGuard
            {
                bool& in_3d;
                bool& in_texture;
                RenderModeGuard(bool& three_d, bool& texture) : in_3d(three_d), in_texture(texture)
                {
                }
                RenderModeGuard(RenderModeGuard const&) = delete;
                auto operator=(RenderModeGuard const&) -> RenderModeGuard& = delete;
                RenderModeGuard(RenderModeGuard&&) = delete;
                auto operator=(RenderModeGuard&&) -> RenderModeGuard& = delete;
                ~RenderModeGuard()
                {
                    if (in_3d) {
                        EndMode3D();
                    }
                    if (in_texture) {
                        EndTextureMode();
                    }
                }
            } mode_guard{in_3d_mode, in_texture_mode};
            if (localization_pose_invalid) {
                ClearBackground(Color{42, 8, 12, 255});
                DrawRectangleLinesEx(Rectangle{0.0f, 0.0f, static_cast<float>(target.texture.width),
                                               static_cast<float>(target.texture.height)},
                                     6.0f, Color{236, 92, 96, 255});
                const char* message = "LOCALIZATION INVALID";
                const int font_size = std::max(14, target.texture.width / 24);
                const int text_w = MeasureText(message, font_size);
                DrawText(message, (target.texture.width - text_w) / 2,
                         target.texture.height / 2 - font_size / 2, font_size,
                         Color{255, 220, 220, 255});
            } else {
                BeginMode3D(make_raylib_camera(camera_pose, config.vertical_fov_deg));
                in_3d_mode = true;
            }
            if (!localization_pose_invalid) {
                for (auto const& scene_entity : snapshot->scene->entities) {
                    core::EntityDefinition entity = scene_entity;
                    bool entity_active = true;
                    auto apply_runtime_state =
                        [&](std::vector<core::EntityRuntimeState> const& states) {
                            for (auto const& state : states) {
                                if (state.entity_id == entity.id) {
                                    entity_active = state.active;
                                    entity.placement.position_m = state.position_m;
                                    entity.placement.yaw_rad = state.yaw_rad;
                                    return;
                                }
                            }
                        };
                    apply_runtime_state(snapshot->physical.entity_states);
                    if (entity_active) {
                        apply_runtime_state(snapshot->virtual_world.entity_states);
                    }
                    if (!entity_active || !core::entity_visible_in_view(entity, view)) {
                        continue;
                    }
                    draw_entity(entity, view, camera_pose, *snapshot->scene);
                }
                if (view == core::ViewKind::kDeveloper) {
                    draw_debug_overlay(snapshot, config);
                }
            }
        }

        Image image = LoadImageFromTexture(target.texture);
        struct ImageGuard
        {
            Image* image;
            explicit ImageGuard(Image* target_image) : image(target_image) {}
            ImageGuard(ImageGuard const&) = delete;
            auto operator=(ImageGuard const&) -> ImageGuard& = delete;
            ImageGuard(ImageGuard&&) = delete;
            auto operator=(ImageGuard&&) -> ImageGuard& = delete;
            ~ImageGuard()
            {
                if (image != nullptr && image->data != nullptr) {
                    UnloadImage(*image);
                }
            }
        } image_guard{&image};
        if (image.data == nullptr || image.width <= 0 || image.height <= 0) {
            throw RenderInitError("failed to read rendered view image back from texture");
        }
        ImageFlipVertical(&image);
        RenderedImage rendered;
        rendered.view = view;
        rendered.width = image.width;
        rendered.height = image.height;
        rendered.pixel_format = core::PixelFormat::kRgb8;
        rendered.pixels.reserve(
            core::checked_pixel_bytes(image.width, image.height, 3U, "rendered image"));
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                const Color c = GetImageColor(image, x, y);
                rendered.pixels.push_back(c.r);
                rendered.pixels.push_back(c.g);
                rendered.pixels.push_back(c.b);
            }
        }
        rendered.world_time_ns = time_ns;
        rendered.camera_pose = camera_pose;
        rendered.debug_overlay = core::view_allows_debug_overlay(view);
        rendered.algorithm_input_allowed = core::view_is_algorithm_input(view);
        rendered.optics_calibrated = false;
        return rendered;
    }

    auto render_camera_image(core::WorldSnapshot const& snapshot, core::ViewKind view,
                             core::TimeNs time_ns, std::uint64_t frame_id) -> RenderedImage
    {
        if (!snapshot || !snapshot->scene) {
            throw std::invalid_argument("render snapshot/scene must not be null");
        }
        core::Pose2D vehicle_pose = snapshot->physical.vehicle_pose;
        bool measured_pose_used = false;
        bool localization_pose_invalid = false;
        bool ground_truth_pose_fallback = false;
        bool initial_pose_fallback = false;
        core::TimeNs pose_sample_time_ns = 0;
        const bool competition_camera =
            view == core::ViewKind::kCompetitionDisplay || view == core::ViewKind::kVehicleCamera;
        if (config.use_measured_vehicle_pose && competition_camera) {
            const MeasuredPose* latest = measured_pose_at_or_before(time_ns);
            if (latest != nullptr && latest->valid) {
                vehicle_pose = latest->pose;
                measured_pose_used = true;
                pose_sample_time_ns = latest->time_ns;
            } else {
                switch (config.localization_pose_policy) {
                    case core::LocalizationPosePolicy::kGroundTruthFallback:
                        vehicle_pose = core::map_physical_pose_to_virtual(
                            snapshot->physical.vehicle_pose, config.vehicle_pose_transform);
                        ground_truth_pose_fallback = true;
                        break;
                    case core::LocalizationPosePolicy::kInitialPose:
                        vehicle_pose = config.initial_vehicle_pose;
                        initial_pose_fallback = true;
                        break;
                    case core::LocalizationPosePolicy::kHoldLast:
                        if (const MeasuredPose* previous =
                                latest_valid_measured_pose_at_or_before(time_ns);
                            previous != nullptr) {
                            vehicle_pose = previous->pose;
                            measured_pose_used = true;
                            pose_sample_time_ns = previous->time_ns;
                        } else {
                            vehicle_pose = config.initial_vehicle_pose;
                            initial_pose_fallback = true;
                        }
                        break;
                    case core::LocalizationPosePolicy::kInvalidDisplay:
                        vehicle_pose = config.initial_vehicle_pose;
                        localization_pose_invalid = true;
                        initial_pose_fallback = true;
                        break;
                }
            }
        }
        core::CameraPose const camera_pose = [&]() -> core::CameraPose {
            switch (view) {
                case core::ViewKind::kDeveloper:
                    return config.developer_camera;
                case core::ViewKind::kReferee:
                    return config.referee_camera;
                case core::ViewKind::kCompetitionDisplay:
                case core::ViewKind::kVehicleCamera:
                    return core::camera_pose_from_vehicle_pose(vehicle_pose, config.vehicle_camera);
            }
            throw std::invalid_argument("unknown render view kind");
        }();
        validate_camera_pose(camera_pose, "render");

        RenderedImage rendered =
            render_scene_pass(snapshot, view, camera_pose, localization_pose_invalid, time_ns);
        rendered.measured_pose_used = measured_pose_used;
        rendered.localization_pose_invalid = localization_pose_invalid;
        rendered.ground_truth_pose_fallback = ground_truth_pose_fallback;
        rendered.initial_pose_fallback = initial_pose_fallback;
        rendered.pose_sample_time_ns = pose_sample_time_ns;
        rendered.frame_id = frame_id;

        if (view == core::ViewKind::kCompetitionDisplay) {
            core::RgbImage8 main_source;
            main_source.width = rendered.width;
            main_source.height = rendered.height;
            main_source.pixels = std::move(rendered.pixels);
            core::RgbImage8 composed;
            if (config.display.dual_view.enabled && !localization_pose_invalid) {
                const core::CameraPose inset_camera = config.dual_view_camera.has_value()
                                                          ? *config.dual_view_camera
                                                          : config.referee_camera;
                validate_camera_pose(inset_camera, "dual-view inset");
                RenderedImage inset =
                    render_scene_pass(snapshot, view, inset_camera, false, time_ns);
                core::RgbImage8 inset_source;
                inset_source.width = inset.width;
                inset_source.height = inset.height;
                inset_source.pixels = std::move(inset.pixels);
                composed = core::compose_dual_view_image(main_source, inset_source, config.display);
                rendered.dual_view_applied = true;
            } else {
                composed = core::compose_display_image(main_source, config.display);
            }
            rendered.width = composed.width;
            rendered.height = composed.height;
            rendered.pixels = std::move(composed.pixels);
        }
        return rendered;
    }

    static auto view_index(core::ViewKind view) noexcept -> std::size_t
    {
        return static_cast<std::size_t>(view) - 1U;
    }
};

WorldRenderer::WorldRenderer(RendererConfig config) : impl_(std::make_unique<Impl>())
{
    impl_->initialize(std::move(config));
}

WorldRenderer::~WorldRenderer() = default;

auto WorldRenderer::config() const noexcept -> RendererConfig const&
{
    return impl_->config;
}

auto WorldRenderer::render_view(core::WorldSnapshot const& snapshot, core::ViewKind view,
                                core::TimeNs capture_time_ns, std::uint64_t frame_id)
    -> RenderedImage
{
    const std::size_t index = Impl::view_index(view);
    if (index >= impl_->latest_views.size()) {
        throw std::invalid_argument("unknown render view kind");
    }
    RenderedImage image = impl_->render_camera_image(snapshot, view, capture_time_ns, frame_id);
    impl_->latest_views[index] = image;
    return image;
}

void WorldRenderer::refresh_display(core::WorldSnapshot const& snapshot,
                                    core::TimeNs refresh_time_ns)
{
    RenderedImage image = impl_->render_camera_image(snapshot, core::ViewKind::kCompetitionDisplay,
                                                     refresh_time_ns, 0);
    Impl::DisplayFrame frame;
    frame.refresh_time_ns = refresh_time_ns;
    frame.image.width = image.width;
    frame.image.height = image.height;
    frame.image.pixels = image.pixels;
    impl_->display_history.push_back(std::move(frame));
    while (impl_->display_history.size() > impl_->max_display_history) {
        impl_->display_history.pop_front();
    }
    impl_->latest_views[Impl::view_index(core::ViewKind::kCompetitionDisplay)] = std::move(image);
}

void WorldRenderer::clear_display_history() noexcept
{
    impl_->display_history.clear();
}

auto WorldRenderer::capture_observation(std::uint64_t frame_id, std::uint64_t generation,
                                        core::TimeNs exposure_start_ns) -> core::Frame
{
    if (impl_->display_history.empty()) {
        throw std::runtime_error("capture_observation requires at least one display refresh");
    }
    std::vector<core::DisplayFrameView> views;
    views.reserve(impl_->display_history.size());
    for (auto const& frame : impl_->display_history) {
        core::DisplayFrameView view;
        view.refresh_time_ns = frame.refresh_time_ns;
        view.width = frame.image.width;
        view.height = frame.image.height;
        view.pixels = frame.image.pixels.data();
        views.push_back(view);
    }
    core::ScreenCaptureResult captured =
        core::capture_screen_pixels(views, impl_->config.capture, exposure_start_ns);
    return core::Frame(1U, frame_id, generation, exposure_start_ns, captured.completed_time_ns,
                       core::ObservationSource::kScreenCapture, captured.width, captured.height,
                       core::PixelFormat::kRgb8, std::move(captured.pixels));
}

auto WorldRenderer::latest_view_image(core::ViewKind view) const noexcept -> RenderedImage const*
{
    const std::size_t index = Impl::view_index(view);
    if (index >= impl_->latest_views.size() || !impl_->latest_views[index].has_value()) {
        return nullptr;
    }
    return &(*impl_->latest_views[index]);
}

auto WorldRenderer::latest_display_image() const noexcept -> RenderedImage const*
{
    return latest_view_image(core::ViewKind::kCompetitionDisplay);
}

auto WorldRenderer::display_history_size() const noexcept -> std::size_t
{
    return impl_->display_history.size();
}

void WorldRenderer::record_measured_vehicle_pose(core::TimeNs sample_time_ns,
                                                 core::Pose2D virtual_pose, bool valid)
{
    impl_->record_measured_pose(sample_time_ns, virtual_pose, valid);
}

void WorldRenderer::clear_measured_vehicle_poses() noexcept
{
    impl_->measured_poses.clear();
}

auto WorldRenderer::measured_pose_history_size() const noexcept -> std::size_t
{
    return impl_->measured_poses.size();
}

void WorldRenderer::write_rgb8_png(std::filesystem::path const& path, int width, int height,
                                   std::span<std::uint8_t const> pixels)
{
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("PNG dimensions must be positive");
    }
    const std::size_t expected = core::checked_pixel_bytes(width, height, 3U, "PNG image");
    if (pixels.size() != expected) {
        throw std::invalid_argument("PNG pixel buffer size mismatch");
    }
    Image image{};
    // ExportImage only reads image.data; ownership stays with the caller span.
    image.data = const_cast<std::uint8_t*>(pixels.data());
    image.width = width;
    image.height = height;
    image.mipmaps = 1;
    image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8;
    if (!ExportImage(image, path.string().c_str())) {
        throw RenderInitError("failed to write PNG: " + path.string());
    }
}

void write_png(std::filesystem::path const& path, RenderedImage const& image)
{
    WorldRenderer::write_rgb8_png(
        path, image.width, image.height,
        std::span<std::uint8_t const>(image.pixels.data(), image.pixels.size()));
}

}  // namespace fogrescue::render
