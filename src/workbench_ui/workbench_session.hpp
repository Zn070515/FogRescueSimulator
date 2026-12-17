#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/algorithm_slot.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/workbench.hpp"
#include "fogrescue/render/observation_source.hpp"
#include "fogrescue/render/renderer.hpp"

namespace fogrescue::workbench_ui {

enum class ActiveAlgorithmKind : std::uint8_t {
    kDemo = 1,
    kPlugin = 2,
    kModel = 3,
};

enum class ActiveModelBackend : std::uint8_t {
    kOnnx = 1,
    kTflite = 2,
};

struct ActiveModelAlgorithmConfig
{
    ActiveModelBackend backend = ActiveModelBackend::kOnnx;
    std::filesystem::path profile_path;
    std::filesystem::path model_path;
    std::filesystem::path runtime_library_path;
};

struct WorkbenchSessionConfig
{
    std::filesystem::path scene_path;
    std::string scene_json;
    std::shared_ptr<core::SceneDefinition> scene;
    std::filesystem::path output_dir;

    std::map<std::string, std::string, std::less<>> qr_assets;

    std::uint64_t seed = 20261214;
    core::DurationNs physics_step_ns = core::kDefaultPhysicsStepNs;
    core::DurationNs observation_delay_ns = 40'000'000;
    core::DurationNs observation_jitter_ns = 5'000'000;
    core::DurationNs command_delay_ns = 20'000'000;
    core::DurationNs command_jitter_ns = 5'000'000;
    double speed_noise_sigma_mps = 0.05;
    double steering_noise_sigma_rad = 0.008726646;

    int view_width = 720;
    int view_height = 540;
    int display_width = 960;
    int display_height = 720;
    int capture_width = 720;
    int capture_height = 540;
    core::DurationNs display_refresh_interval_ns = 20'000'000;
    /// Experimental dual-view display layout (default single view; official
    /// dual-view protocol/layout has not been confirmed).
    core::DualViewDisplayConfig display_dual_view{};
    core::DurationNs capture_period_ns = 20'000'000;
    core::TimeNs capture_exposure_ns = 10'000'000;
    core::TimeNs capture_line_time_ns = 30'000;
    double capture_k1 = 0.01;
    double capture_k2 = -0.002;

    core::Pose2D initial_vehicle_pose{0.15, 1.2, 0.0};
    /// Opt-in experimental uncalibrated kinematic bicycle test vehicle. All
    /// mandatory parameters must be explicitly provided (no assumed defaults).
    bool experimental_kinematic_vehicle = false;
    core::ExperimentalKinematicVehicleConfig kinematic_vehicle{};
    algorithms::DemoVisionConfig algorithm{};
    /// Which backend initially controls the runtime vehicle commands.
    ActiveAlgorithmKind active_algorithm = ActiveAlgorithmKind::kDemo;
    std::filesystem::path active_plugin_path;
    std::optional<ActiveModelAlgorithmConfig> active_model;
    /// Runtime execution mode for the active algorithm (sync deterministic or async worker).
    core::AlgorithmExecutionMode algorithm_mode =
        core::AlgorithmExecutionMode::kDeterministicSynchronous;
    /// Optional scripted dynamic entity motion and experimental sensor suite.
    std::optional<core::EntityDynamicsConfig> entity_dynamics;
    std::optional<core::SensorSuiteConfig> sensors;
    std::optional<core::LocalizationConfig> localization;
    std::optional<core::LocalizationFusionConfig> localization_fusion;
    std::optional<core::CollisionConfig> collisions;
    std::optional<core::TargetTimingConfig> target_timing;
    /// Optional versioned experimental mission definition.
    std::optional<core::MissionDefinition> mission;
    /// Optional fixed-period decision/control task schedule.
    std::optional<core::MultiRateScheduleConfig> multirate;
    /// Explicit PhysicalFrame -> VirtualFrame mapping used when localization
    /// measurements drive competition display/vehicle camera rendering.
    core::PhysicalToVirtualTransform vehicle_pose_transform{};
    /// Behavior when no valid localization measurement covers a render event
    /// (default Hold Last; ground-truth fallback is debug-only).
    core::LocalizationPosePolicy localization_pose_policy = core::LocalizationPosePolicy::kHoldLast;
    /// Pose source for virtual-layer collision/task judgement (configurable
    /// because official competition rule pose semantics are not yet confirmed).
    core::VirtualTaskPoseSource virtual_task_pose_source =
        core::VirtualTaskPoseSource::kVirtualGroundTruth;
    /// Allow sensor samples to trigger algorithm steps without a camera frame.
    bool sensor_triggered_algorithm = false;
    /// Optionally embed delivered frame pixels (base64, bounded by budget) into
    /// experiment logs so the Replay workspace can display them.
    bool record_frame_pixels = false;
    std::size_t record_frame_budget_bytes = 8U * 1024U * 1024U;
    /// Bounded binary sidecar frame recording ("experiment.frames.bin" in
    /// output_dir). Takes precedence over inline base64 pixel recording.
    bool frame_store_enabled = false;
    std::uint64_t frame_store_budget_bytes = 256ULL * 1024ULL * 1024ULL;
    core::FrameStoreOverflow frame_store_overflow = core::FrameStoreOverflow::kDropOldest;
    core::FrameStoreCompression frame_store_compression =
        core::FrameStoreCompression::kAutoFrsqInter;
    std::uint32_t frame_store_max_inter_frames = 30U;
    std::uint32_t frame_store_stride = 1U;
};

/// UI-agnostic workbench session: owns the simulation runtime, headless
/// workbench controller, optional formal renderer and observation source.
/// The caller must initialize the raylib window before constructing this
/// object and destroy this session before closing that window.
class WorkbenchSession
{
   public:
    explicit WorkbenchSession(WorkbenchSessionConfig config);
    ~WorkbenchSession();

    WorkbenchSession(WorkbenchSession const&) = delete;
    auto operator=(WorkbenchSession const&) -> WorkbenchSession& = delete;

    auto config() const noexcept -> WorkbenchSessionConfig const&;
    auto scene() const noexcept -> core::SceneDefinition const&;
    auto controller() noexcept -> core::WorkbenchController&;
    auto controller() const noexcept -> core::WorkbenchController const&;
    auto runtime() noexcept -> core::SimulationRuntime&;
    auto runtime() const noexcept -> core::SimulationRuntime const&;
    auto renderer() noexcept -> render::WorldRenderer&;
    auto renderer() const noexcept -> render::WorldRenderer const&;
    auto algorithm_config() const noexcept -> algorithms::DemoVisionConfig const&;
    auto algorithm_frames_processed() const noexcept -> std::uint64_t;
    auto applied_parameter_names() const noexcept -> std::vector<std::string> const&;

    /// Active runtime algorithm selection (Active Algorithm Selection).
    auto active_algorithm_id() const -> std::string;
    auto active_algorithm_error() const -> std::string const&;
    auto active_algorithm_is_demo() const noexcept -> bool;
    auto algorithm_switch_count() const noexcept -> std::uint64_t;
    auto set_active_demo_algorithm() -> std::string;
    auto set_active_plugin(std::filesystem::path const& plugin_path) -> std::string;
    auto set_active_model(ActiveModelAlgorithmConfig const& model_config) -> std::string;

    auto is_paused() const noexcept -> bool;
    void set_paused(bool paused);
    auto advance_one_physics_step() -> bool;
    auto step_once() -> bool;
    void reset_session();

    /// Applies a validated live algorithm parameter change and records a
    /// parameter_change event. Returns an empty string on success, otherwise
    /// an error message and leaves configuration unchanged.
    auto apply_algorithm_parameter(std::string const& name, double value) -> std::string;

    /// Renders one direct view from the current snapshot (developer/referee/
    /// vehicle camera) and returns the cached image.
    auto render_direct_view(core::ViewKind view) -> render::RenderedImage const&;
    auto latest_display_image() const noexcept -> render::RenderedImage const*;
    auto latest_captured_frame() const noexcept -> core::Frame const*;
    auto latest_delivered_observation() const noexcept -> std::optional<core::DeliveredObservation>;
    auto debug_output_for(core::Frame const& frame) const noexcept -> core::DebugOutput const*;
    auto latest_effective_command() const noexcept -> std::optional<core::AppliedCommand>;
    auto telemetry() const -> core::WorkbenchTelemetry;
    auto events() const noexcept -> std::vector<core::ExperimentEvent> const&;

    void save_experiment_json(std::filesystem::path const& path) const;
    void save_experiment_csv(std::filesystem::path const& path) const;
    auto export_state_json() const -> std::string;

   private:
    void submit_due_frames();
    void sync_measured_vehicle_pose();
    void validate_scene_assets() const;
    void record_active_algorithm_event(std::string const& kind, std::string const& id);
    void refresh_active_algorithm_metadata();

    WorkbenchSessionConfig config_;
    std::shared_ptr<algorithms::DemoVisionAlgorithm> demo_algorithm_;
    std::shared_ptr<core::AlgorithmSlot> algorithm_slot_;
    std::string active_algorithm_id_;
    std::string active_algorithm_error_;
    std::string active_model_id_ = "none";
    std::filesystem::path active_plugin_path_;
    std::optional<ActiveModelAlgorithmConfig> active_model_config_;
    ActiveAlgorithmKind current_algorithm_kind_ = ActiveAlgorithmKind::kDemo;
    std::unique_ptr<core::IVehicleModel> vehicle_;
    std::unique_ptr<core::WorkbenchController> controller_;
    std::unique_ptr<render::WorldRenderer> renderer_;
    std::unique_ptr<render::RenderObservationSource> source_;
    std::array<std::optional<render::RenderedImage>, 4U> view_cache_{};
    std::optional<core::Frame> latest_captured_frame_;
    std::uint64_t view_frame_counter_ = 1;
    std::vector<std::string> applied_parameter_names_;
};

}  // namespace fogrescue::workbench_ui
