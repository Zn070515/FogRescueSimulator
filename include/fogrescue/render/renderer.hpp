#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/fog.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/render_model.hpp"
#include "fogrescue/core/screen_camera.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/vehicle_camera.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::render {

/// Raised when the renderer cannot initialize GL/window state or load assets.
class RenderInitError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

/// One rendered view image and its display/observation metadata. Debug
/// overlays are only present when `debug_overlay` is true (developer view).
struct RenderedImage
{
    core::ViewKind view = core::ViewKind::kDeveloper;
    int width = 0;
    int height = 0;
    core::PixelFormat pixel_format = core::PixelFormat::kRgb8;
    std::vector<std::uint8_t> pixels;  // row-major RGB8
    core::TimeNs world_time_ns = 0;
    core::CameraPose camera_pose{};
    bool debug_overlay = false;
    bool algorithm_input_allowed = false;
    bool optics_calibrated = false;
    bool measured_pose_used = false;
    bool localization_pose_invalid = false;
    bool ground_truth_pose_fallback = false;
    bool initial_pose_fallback = false;
    bool dual_view_applied = false;
    core::TimeNs pose_sample_time_ns = 0;
    std::uint64_t frame_id = 0;

    auto byte_size() const noexcept -> std::size_t
    {
        return pixels.size();
    }
};

/// Renderer configuration. Camera mounts, display timing, screen-capture
/// optics and fog parameters are experimental/uncalibrated assumptions.
struct RendererConfig
{
    int view_width = 720;
    int view_height = 540;
    double vertical_fov_deg = 60.0;
    std::array<std::uint8_t, 3> background_rgb{25, 80, 190};

    /// Free/debug camera used for the developer view.
    core::CameraPose developer_camera{};
    /// Referee camera (virtual scene, no debug overlays).
    core::CameraPose referee_camera{};
    /// Vehicle-mounted camera geometry (uncalibrated defaults).
    core::VehicleCameraMount vehicle_camera{};

    /// Fixed-resolution virtual competition display (experimental timing/layout).
    core::DisplayConfig display{};
    /// Optional camera for the experimental dual-view inset. When unset, the
    /// referee camera is used. The official dual-view protocol/layout is not
    /// confirmed; an inset is rendered only when display.dual_view.enabled.
    std::optional<core::CameraPose> dual_view_camera{};
    /// Experimental screen-capture camera (exposure/readout/distortion).
    core::ScreenCaptureCameraConfig capture{};
    /// Experimental fog-zone optics.
    core::FogOpticalConfig fog{};

    /// QR texture assets keyed by `qr_marker` entity label.
    std::map<std::string, std::string, std::less<>> qr_assets{};

    /// Hidden host window size. Fixed view resolutions never depend on it.
    int hidden_window_width = 64;
    int hidden_window_height = 64;

    /// When true, reuse an already-initialized caller window/GL context
    /// (IsWindowReady() must be true before constructing WorldRenderer); the
    /// renderer will not call InitWindow/CloseWindow or alter window config.
    /// The caller must destroy the renderer before closing its window.
    bool use_existing_window = false;

    /// Experimental end-to-end off-board localization chain (docs/03_WORLD.md,
    /// docs/04_TIME_AND_FIDELITY.md): when true, competition display and vehicle
    /// camera views render using the latest recorded localization measurement
    /// mapped into VirtualFrame at or before the render event time (zero-order
    /// hold, never a future measurement). Developer/referee views keep ground truth.
    bool use_measured_vehicle_pose = false;
    core::PhysicalToVirtualTransform vehicle_pose_transform{};
    /// Behavior when no valid localization measurement covers a render event
    /// (startup or 100% dropout). Ground-truth fallback is debug-only.
    core::LocalizationPosePolicy localization_pose_policy = core::LocalizationPosePolicy::kHoldLast;
    /// Initial VirtualFrame vehicle pose used by HoldLast-before-first-sample and
    /// InitialPose policies.
    core::Pose2D initial_vehicle_pose{};
};

/// Optional formal renderer. Consumes immutable WorldSnapshot values only and
/// never advances or mutates authoritative world state. raylib/OpenGL types are
/// hidden behind this PIMPL interface.
class WorldRenderer
{
   public:
    explicit WorldRenderer(RendererConfig config);
    ~WorldRenderer();

    WorldRenderer(WorldRenderer const&) = delete;
    auto operator=(WorldRenderer const&) -> WorldRenderer& = delete;

    auto config() const noexcept -> RendererConfig const&;

    /// Renders one view at its fixed resolution. Competition display output is
    /// composed into the virtual display resolution; other views use
    /// view_width x view_height.
    auto render_view(core::WorldSnapshot const& snapshot, core::ViewKind view,
                     core::TimeNs capture_time_ns, std::uint64_t frame_id = 0) -> RenderedImage;

    /// Renders the competition display camera into the virtual display buffer
    /// and records it in the bounded display refresh history.
    void refresh_display(core::WorldSnapshot const& snapshot, core::TimeNs refresh_time_ns);

    /// Clears the bounded display refresh history (used on session reset so old
    /// generation display frames cannot be sampled by new captures).
    void clear_display_history() noexcept;

    /// Captures the display through the experimental screen-capture camera.
    /// Requires at least one prior refresh_display() call.
    auto capture_observation(std::uint64_t frame_id, std::uint64_t generation,
                             core::TimeNs exposure_start_ns) -> core::Frame;

    /// Latest cached view/display images for workbench presentation. Pointers
    /// remain valid until the next render call; may be null.
    auto latest_view_image(core::ViewKind view) const noexcept -> RenderedImage const*;
    auto latest_display_image() const noexcept -> RenderedImage const*;
    auto display_history_size() const noexcept -> std::size_t;

    /// Records an off-board localization measurement (already mapped into
    /// VirtualFrame) for time-ordered lookup by competition display/vehicle
    /// camera render events. Invalid (dropped) samples are retained with
    /// valid=false so the configured missing/invalid pose policy applies.
    /// History is bounded; timestamps earlier than render events only.
    void record_measured_vehicle_pose(core::TimeNs sample_time_ns, core::Pose2D virtual_pose,
                                      bool valid = true);
    void clear_measured_vehicle_poses() noexcept;
    auto measured_pose_history_size() const noexcept -> std::size_t;

    /// Convenience save helpers (PNG via raylib image writer).
    static void write_rgb8_png(std::filesystem::path const& path, int width, int height,
                               std::span<std::uint8_t const> pixels);

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Writes a RenderedImage as PNG.
void write_png(std::filesystem::path const& path, RenderedImage const& image);

}  // namespace fogrescue::render
