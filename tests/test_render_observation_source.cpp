// FRS-01/02/03 causality tests for the render observation scheduler:
// - display refresh events use the latest WorldSnapshot at or before the event
//   time (zero-order hold), never a future snapshot;
// - screen capture is split into CaptureStart -> display refreshes ->
//   CaptureComplete, with frame delivery_time_ns = exposure/readout completion;
// - rolling shutter rows sample the correct display refresh history across
//   refresh boundaries during real time-driven scheduling;
// - reset clears display history and pending captures.
#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/screen_camera.hpp"
#include "fogrescue/core/world.hpp"
#include "fogrescue/render/observation_source.hpp"
#include "fogrescue/render/renderer.hpp"

using fogrescue::core::CameraPose;
using fogrescue::core::DisplayFrameView;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::Frame;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::SceneDefinition;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::WorldSnapshot;
using fogrescue::core::WorldState;
using fogrescue::render::ObservationChainMode;
using fogrescue::render::RenderedImage;
using fogrescue::render::RendererConfig;
using fogrescue::render::RenderObservationSource;
using fogrescue::render::RenderObservationSourceConfig;
using fogrescue::render::WorldRenderer;

namespace {

auto make_scene() -> std::shared_ptr<SceneDefinition>
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "render_source_causality";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 2.4;
    EntityDefinition road;
    road.id = "road";
    road.layer = fogrescue::core::WorldLayer::kVirtual;
    road.kind = EntityKind::kRoad;
    road.shape = EntityShape::kBox;
    road.placement.position_m = Vec3{2.0, 1.2, 0.0};
    road.extent_x_m = 3.6;
    road.extent_y_m = 1.2;
    road.extent_z_m = 0.02;
    road.observation_visible = true;
    road.visible = true;
    EntityDefinition obstacle;
    obstacle.id = "obstacle";
    obstacle.layer = fogrescue::core::WorldLayer::kPhysical;
    obstacle.kind = EntityKind::kRealObstacle;
    obstacle.shape = EntityShape::kBox;
    obstacle.placement.position_m = Vec3{2.6, 1.5, 0.0};
    obstacle.extent_x_m = 0.5;
    obstacle.extent_y_m = 0.5;
    obstacle.extent_z_m = 0.6;
    obstacle.collidable = true;
    obstacle.observation_visible = true;
    obstacle.visible = true;
    scene->entities.push_back(road);
    scene->entities.push_back(obstacle);
    return scene;
}

auto make_snapshot(std::shared_ptr<SceneDefinition> const& scene, TimeNs time_ns, double x_m,
                   double y_m = 1.2, double yaw_rad = 0.0) -> WorldSnapshot
{
    auto state = std::make_shared<WorldState>();
    state->simulation_time_ns = time_ns;
    state->revision = static_cast<std::uint64_t>(time_ns + 1);
    state->session_generation = 1;
    state->scene = scene;
    state->physical.vehicle_pose = fogrescue::core::Pose2D{x_m, y_m, yaw_rad};
    return state;
}

auto make_config() -> RendererConfig
{
    RendererConfig config;
    config.view_width = 32;
    config.view_height = 24;
    config.display.width = 32;
    config.display.height = 24;
    config.display.refresh_interval_ns = 5'000'000;
    config.display.refresh_phase_ns = 0;
    config.capture.width = 32;
    config.capture.height = 24;
    config.capture.exposure_ns = 2'000'000;
    config.capture.reference_exposure_ns = 2'000'000;
    config.capture.line_time_ns = 1'000'000;
    config.capture.k1 = 0.0;
    config.capture.k2 = 0.0;
    config.developer_camera =
        CameraPose::look_at(Vec3{0.2, 1.2, 2.4}, Vec3{2.0, 1.2, 0.2}, Vec3{0, 0, 1});
    config.referee_camera =
        CameraPose::look_at(Vec3{2.0, 3.2, 3.0}, Vec3{2.0, 1.2, 0.0}, Vec3{0, 0, 1});
    return config;
}

}  // namespace

int main()
{
    // FRS-01: a refresh event due between snapshots uses zero-order hold from
    // the latest snapshot at/before the event time, not the current/future one.
    {
        RendererConfig config = make_config();
        config.display.refresh_interval_ns = 5'000'000;
        config.display.refresh_phase_ns = 1'000'000;
        config.capture.width = 32;
        config.capture.height = 24;
        auto scene = make_scene();
        WorldRenderer renderer(config);
        const WorldSnapshot snapshot0 = make_snapshot(scene, 0, 0.15, 1.2, 0.0);
        const WorldSnapshot snapshot2 = make_snapshot(scene, 2'000'000, 2.2, 1.2, 0.3);
        const auto reference0 =
            renderer.render_view(snapshot0, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
        const auto reference2 =
            renderer.render_view(snapshot2, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
        FOGRE_CHECK(reference0.pixels != reference2.pixels);

        RenderObservationSourceConfig source_config;
        source_config.mode = ObservationChainMode::kScreenCapture;
        source_config.capture_period_ns = 1'000'000'000;
        source_config.capture_phase_ns = 20'000'000;
        source_config.start_time_ns = 0;
        RenderObservationSource source(renderer, source_config);

        // Record snapshot at t=0; no refresh/capture is due yet.
        FOGRE_CHECK(source.advance(snapshot0, 0, 1).empty());
        // At t=2ms the refresh event at t=1ms is due and must use snapshot0.
        FOGRE_CHECK(source.advance(snapshot2, 2'000'000, 1).empty());
        const auto* display = renderer.latest_display_image();
        FOGRE_CHECK(display != nullptr);
        if (display != nullptr) {
            FOGRE_CHECK(display->world_time_ns == 1'000'000);
            FOGRE_CHECK(display->width == reference0.width && display->height == reference0.height);
            FOGRE_CHECK(display->pixels == reference0.pixels);
            FOGRE_CHECK(display->pixels != reference2.pixels);
        }
    }

    // FRS-02/03: real scheduling across a display refresh boundary. Capture
    // starts at t=0, exposure+readout completes at t=7ms, refresh at t=5ms uses
    // the t=5ms snapshot, and rows after the refresh boundary sample it.
    {
        RendererConfig config = make_config();
        config.view_width = 32;
        config.view_height = 6;
        config.display.width = 32;
        config.display.height = 6;
        config.capture.width = 32;
        config.capture.height = 6;
        config.display.refresh_interval_ns = 5'000'000;
        config.display.refresh_phase_ns = 0;
        auto scene = make_scene();
        WorldRenderer renderer(config);
        constexpr TimeNs kMs = 1'000'000;
        const WorldSnapshot snapshot0 = make_snapshot(scene, 0, 0.15, 1.2, 0.0);
        const WorldSnapshot snapshot5 = make_snapshot(scene, 5 * kMs, 2.3, 1.2, 0.25);
        const auto display0 =
            renderer.render_view(snapshot0, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
        const auto display5 = renderer.render_view(
            snapshot5, fogrescue::core::ViewKind::kCompetitionDisplay, 5 * kMs);
        FOGRE_CHECK(display0.pixels != display5.pixels);

        std::vector<DisplayFrameView> reference_views;
        DisplayFrameView v0;
        v0.refresh_time_ns = 0;
        v0.width = display0.width;
        v0.height = display0.height;
        v0.pixels = display0.pixels.data();
        DisplayFrameView v5;
        v5.refresh_time_ns = 5 * kMs;
        v5.width = display5.width;
        v5.height = display5.height;
        v5.pixels = display5.pixels.data();
        reference_views.push_back(v0);
        reference_views.push_back(v5);
        const auto expected =
            fogrescue::core::capture_screen_pixels(reference_views, config.capture, 0);
        FOGRE_CHECK(expected.completed_time_ns == 7 * kMs);
        FOGRE_CHECK(!expected.tear_rows.empty());

        RenderObservationSourceConfig source_config;
        source_config.mode = ObservationChainMode::kScreenCapture;
        source_config.capture_period_ns = 100 * kMs;
        source_config.capture_phase_ns = 0;
        source_config.start_time_ns = 0;
        RenderObservationSource source(renderer, source_config);

        std::vector<Frame> emitted;
        for (int t = 0; t <= 8; ++t) {
            const TimeNs now = static_cast<TimeNs>(t) * kMs;
            // Intermediate snapshots preserve the reference poses at t=0 and t=5ms.
            double x = 0.15;
            double yaw = 0.0;
            if (t >= 5) {
                x = 2.3;
                yaw = 0.25;
            } else if (t > 0) {
                x = 0.15 + (2.3 - 0.15) * static_cast<double>(t) / 5.0;
            }
            const WorldSnapshot snapshot = make_snapshot(scene, now, x, 1.2, yaw);
            auto frames = source.advance(snapshot, now, 1);
            if (t < 7) {
                FOGRE_CHECK(frames.empty());
                FOGRE_CHECK(source.pending_capture_count() == 1);
            } else if (t == 7) {
                FOGRE_CHECK(frames.size() == 1);
                emitted.insert(emitted.end(), frames.begin(), frames.end());
            } else {
                FOGRE_CHECK(frames.empty());
            }
        }
        FOGRE_CHECK(emitted.size() == 1);
        if (emitted.size() == 1) {
            const Frame& frame = emitted[0];
            FOGRE_CHECK(frame.frame_id() == 1);
            FOGRE_CHECK(frame.source() == ObservationSource::kScreenCapture);
            FOGRE_CHECK(frame.capture_time_ns() == 0);
            FOGRE_CHECK(frame.delivery_time_ns() == 7 * kMs);
            FOGRE_CHECK(frame.width() == expected.width && frame.height() == expected.height);
            FOGRE_CHECK(std::equal(frame.data(), frame.data() + frame.byte_size(),
                                   expected.pixels.begin()));
        }
        FOGRE_CHECK(source.frames_generated() == 1);
        FOGRE_CHECK(source.pending_capture_count() == 0);

        // Reset clears display history, snapshot history and pending captures.
        source.reset();
        FOGRE_CHECK(source.frames_generated() == 0);
        FOGRE_CHECK(source.pending_capture_count() == 0);
        FOGRE_CHECK(renderer.display_history_size() == 0);
    }

    // Localization measurement drives competition display/vehicle camera pose
    // with causal zero-order hold; developer view keeps ground truth.
    {
        auto scene = make_scene();
        // Reference render of a snapshot whose true pose equals the measured pose.
        std::vector<std::uint8_t> reference_pixels;
        {
            RendererConfig truth_config = make_config();
            WorldRenderer truth_renderer(truth_config);
            const WorldSnapshot measured_snapshot = make_snapshot(scene, 0, 2.2, 1.2, 0.3);
            const auto reference = truth_renderer.render_view(
                measured_snapshot, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            reference_pixels = reference.pixels;
        }

        RendererConfig config = make_config();
        config.use_measured_vehicle_pose = true;
        config.localization_pose_policy =
            fogrescue::core::LocalizationPosePolicy::kGroundTruthFallback;
        WorldRenderer renderer(config);
        const WorldSnapshot truth = make_snapshot(scene, 0, 0.15, 1.2, 0.0);
        // Explicit debug-only ground-truth fallback when no measurement exists.
        const auto fallback =
            renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
        FOGRE_CHECK(!fallback.measured_pose_used);
        FOGRE_CHECK(fallback.ground_truth_pose_fallback);

        const fogrescue::core::Pose2D measured_pose{2.2, 1.2, 0.3};
        renderer.record_measured_vehicle_pose(0, measured_pose);
        FOGRE_CHECK(renderer.measured_pose_history_size() == 1U);
        const auto at_zero =
            renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
        FOGRE_CHECK(at_zero.measured_pose_used);
        FOGRE_CHECK(at_zero.pose_sample_time_ns == 0);
        FOGRE_CHECK(at_zero.camera_pose.position_m.x != fallback.camera_pose.position_m.x ||
                    at_zero.camera_pose.position_m.y != fallback.camera_pose.position_m.y);
        FOGRE_CHECK(at_zero.pixels != fallback.pixels);
        FOGRE_CHECK(at_zero.pixels == reference_pixels);

        // A later measurement must not leak into an earlier render event time.
        renderer.record_measured_vehicle_pose(10'000'000, fogrescue::core::Pose2D{0.5, 1.2, 0.0});
        const auto before_measurement =
            renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 5'000'000);
        FOGRE_CHECK(before_measurement.measured_pose_used);
        FOGRE_CHECK(before_measurement.pose_sample_time_ns == 0);
        FOGRE_CHECK(before_measurement.pixels == at_zero.pixels);
        const auto after_measurement =
            renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 10'000'000);
        FOGRE_CHECK(after_measurement.pose_sample_time_ns == 10'000'000);
        FOGRE_CHECK(after_measurement.pixels != at_zero.pixels);

        // Vehicle camera uses measured pose; developer view still uses truth.
        const auto vehicle =
            renderer.render_view(truth, fogrescue::core::ViewKind::kVehicleCamera, 5'000'000);
        FOGRE_CHECK(vehicle.measured_pose_used);
        FOGRE_CHECK(vehicle.pixels != fallback.pixels);
        const auto developer =
            renderer.render_view(truth, fogrescue::core::ViewKind::kDeveloper, 5'000'000);
        FOGRE_CHECK(!developer.measured_pose_used);

        renderer.clear_measured_vehicle_poses();
        FOGRE_CHECK(renderer.measured_pose_history_size() == 0U);
        const auto cleared =
            renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 5'000'000);
        FOGRE_CHECK(!cleared.measured_pose_used);
    }

    // FRS-30: missing/invalid localization policies do not unconditionally fall
    // back to ground truth in competition views.
    {
        auto scene = make_scene();
        const WorldSnapshot truth = make_snapshot(scene, 0, 0.15, 1.2, 0.0);
        // HoldLast: before first valid sample uses initial pose; after valid sample
        // an invalid (dropout) sample keeps the previous valid measurement.
        {
            RendererConfig config = make_config();
            config.use_measured_vehicle_pose = true;
            config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kHoldLast;
            config.initial_vehicle_pose = fogrescue::core::Pose2D{1.0, 1.2, 0.0};
            WorldRenderer renderer(config);
            const auto initial =
                renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            FOGRE_CHECK(!initial.measured_pose_used);
            FOGRE_CHECK(initial.initial_pose_fallback);
            FOGRE_CHECK(!initial.ground_truth_pose_fallback);
            FOGRE_CHECK(!initial.localization_pose_invalid);
            renderer.record_measured_vehicle_pose(0, fogrescue::core::Pose2D{2.2, 1.2, 0.3}, true);
            renderer.record_measured_vehicle_pose(10'000'000,
                                                  fogrescue::core::Pose2D{0.0, 0.0, 0.0}, false);
            const auto held_valid =
                renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            const auto held_after_dropout = renderer.render_view(
                truth, fogrescue::core::ViewKind::kCompetitionDisplay, 10'000'000);
            FOGRE_CHECK(held_valid.measured_pose_used);
            FOGRE_CHECK(held_after_dropout.measured_pose_used);
            FOGRE_CHECK(held_after_dropout.pose_sample_time_ns == 0);
            FOGRE_CHECK(held_after_dropout.pixels == held_valid.pixels);
        }
        // InvalidDisplay: no valid measurement renders explicit invalid frame,
        // never the ground-truth scene.
        {
            RendererConfig config = make_config();
            config.use_measured_vehicle_pose = true;
            config.localization_pose_policy =
                fogrescue::core::LocalizationPosePolicy::kInvalidDisplay;
            config.initial_vehicle_pose = fogrescue::core::Pose2D{1.0, 1.2, 0.0};
            WorldRenderer renderer(config);
            const auto invalid =
                renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            FOGRE_CHECK(invalid.localization_pose_invalid);
            FOGRE_CHECK(!invalid.measured_pose_used);
            FOGRE_CHECK(!invalid.ground_truth_pose_fallback);
            renderer.record_measured_vehicle_pose(0, fogrescue::core::Pose2D{2.2, 1.2, 0.3}, true);
            renderer.record_measured_vehicle_pose(10'000'000,
                                                  fogrescue::core::Pose2D{0.0, 0.0, 0.0}, false);
            const auto valid =
                renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            FOGRE_CHECK(valid.measured_pose_used);
            FOGRE_CHECK(!valid.localization_pose_invalid);
            const auto dropped = renderer.render_view(
                truth, fogrescue::core::ViewKind::kCompetitionDisplay, 10'000'000);
            FOGRE_CHECK(dropped.localization_pose_invalid);
            FOGRE_CHECK(dropped.pixels != valid.pixels);
        }
        // InitialPose: invalid/missing samples hold the configured initial pose.
        {
            RendererConfig config = make_config();
            config.use_measured_vehicle_pose = true;
            config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kInitialPose;
            config.initial_vehicle_pose = fogrescue::core::Pose2D{1.0, 1.2, 0.0};
            WorldRenderer renderer(config);
            renderer.record_measured_vehicle_pose(0, fogrescue::core::Pose2D{2.2, 1.2, 0.3}, true);
            renderer.record_measured_vehicle_pose(10'000'000,
                                                  fogrescue::core::Pose2D{0.0, 0.0, 0.0}, false);
            const auto initial_again = renderer.render_view(
                truth, fogrescue::core::ViewKind::kCompetitionDisplay, 10'000'000);
            FOGRE_CHECK(!initial_again.measured_pose_used);
            FOGRE_CHECK(initial_again.initial_pose_fallback);
            FOGRE_CHECK(!initial_again.localization_pose_invalid);
        }
        // GroundTruthFallback applies the explicit Physical->Virtual transform.
        {
            RendererConfig config = make_config();
            config.use_measured_vehicle_pose = true;
            config.localization_pose_policy =
                fogrescue::core::LocalizationPosePolicy::kGroundTruthFallback;
            config.vehicle_pose_transform.scale = 2.0;
            config.vehicle_pose_transform.offset_x_m = 0.5;
            WorldRenderer renderer(config);
            const auto mapped =
                renderer.render_view(truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            FOGRE_CHECK(mapped.ground_truth_pose_fallback);
            FOGRE_CHECK(!mapped.measured_pose_used);
            // Mapped truth x = 0.15*2 + 0.5 = 0.8 -> vehicle camera offset x ~0.8.
            FOGRE_CHECK_NEAR(mapped.camera_pose.position_m.x, 0.8, 1e-3);
        }
        // Experimental dual-view display renders the configured secondary
        // camera into a bordered corner inset inside the display buffer.
        {
            // raylib uses one global window/GL context, so renderer instances
            // are created one at a time within separate scopes.
            RenderedImage single;
            {
                RendererConfig single_config = make_config();
                WorldRenderer single_renderer(single_config);
                single = single_renderer.render_view(
                    truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
                FOGRE_CHECK(!single.dual_view_applied);
            }

            RendererConfig dual_config = make_config();
            dual_config.display.dual_view.enabled = true;
            dual_config.display.dual_view.corner = fogrescue::core::DualViewCorner::kTopRight;
            dual_config.display.dual_view.inset_fraction = 0.5;
            dual_config.display.dual_view.margin_fraction = 0.125;
            dual_config.display.dual_view.border_px = 1;
            dual_config.display.dual_view.border_rgb = {10, 20, 30};
            RenderedImage dual;
            {
                WorldRenderer dual_renderer(dual_config);
                dual = dual_renderer.render_view(truth,
                                                 fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            }
            FOGRE_CHECK(dual.dual_view_applied);
            FOGRE_CHECK(dual.width == single.width && dual.height == single.height);
            FOGRE_CHECK(dual.pixels != single.pixels);
            // Top-right inset: margin=3, inset 16x12, x0=13, y0=3, border=1.
            const std::size_t border_pixel = (5U * 32U + 12U) * 3U;
            FOGRE_CHECK(dual.pixels[border_pixel] == 10U && dual.pixels[border_pixel + 1U] == 20U &&
                        dual.pixels[border_pixel + 2U] == 30U);

            RendererConfig invalid_config = dual_config;
            invalid_config.use_measured_vehicle_pose = true;
            invalid_config.localization_pose_policy =
                fogrescue::core::LocalizationPosePolicy::kInvalidDisplay;
            RenderedImage invalid;
            {
                WorldRenderer invalid_renderer(invalid_config);
                invalid = invalid_renderer.render_view(
                    truth, fogrescue::core::ViewKind::kCompetitionDisplay, 0);
            }
            FOGRE_CHECK(invalid.localization_pose_invalid);
            FOGRE_CHECK(!invalid.dual_view_applied);
        }
    }

    // Generation-start alignment: a reset generation starting later than t=0
    // configures the source at its start time with the capture phase equal to
    // the first planned capture offset; no pre-start capture may be scheduled.
    {
        RendererConfig config = make_config();
        config.display.refresh_interval_ns = 5'000'000;
        config.display.refresh_phase_ns = 0;
        config.capture.line_time_ns = 0;
        auto scene = make_scene();
        WorldRenderer renderer(config);
        constexpr TimeNs kMs = 1'000'000;
        RenderObservationSourceConfig source_config;
        source_config.mode = ObservationChainMode::kScreenCapture;
        source_config.capture_period_ns = 10 * kMs;
        source_config.start_time_ns = 2 * kMs;
        source_config.capture_phase_ns = 8 * kMs;  // first capture at 10 ms
        source_config.stop_time_ns = 30 * kMs;
        RenderObservationSource source(renderer, source_config);
        std::vector<Frame> emitted;
        for (TimeNs now = 2 * kMs; now <= 20 * kMs; now += kMs) {
            const double x = 0.15 + static_cast<double>(now - 2 * kMs) / 100'000'000.0;
            const WorldSnapshot snapshot = make_snapshot(scene, now, x, 1.2, 0.0);
            auto frames = source.advance(snapshot, now, 2);
            emitted.insert(emitted.end(), frames.begin(), frames.end());
        }
        FOGRE_CHECK(!emitted.empty());
        if (!emitted.empty()) {
            FOGRE_CHECK(emitted[0].capture_time_ns() == 10 * kMs);
            FOGRE_CHECK(emitted[0].delivery_time_ns() >= 10 * kMs);
            FOGRE_CHECK(emitted[0].session_generation() == 2U);
        }
    }

    return fogrescue::test::summary("test_render_observation_source");
}
