#include "workbench_session.hpp"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/algorithms/onnx_model_algorithm.hpp"
#include "fogrescue/algorithms/tflite_model_algorithm.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/file_replace.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/sha256.hpp"
#include "fogrescue/core/vehicle.hpp"

namespace fogrescue::workbench_ui {
namespace {

using Json = nlohmann::json;

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto pixel_format_name(core::PixelFormat format) -> char const*
{
    switch (format) {
        case core::PixelFormat::kRgb8:
            return "rgb8";
        case core::PixelFormat::kBgr8:
            return "bgr8";
        case core::PixelFormat::kGray8:
            return "gray8";
    }
    return "unknown";
}

auto observation_source_name(core::ObservationSource source) -> char const*
{
    switch (source) {
        case core::ObservationSource::kVirtualCamera:
            return "virtual_camera";
        case core::ObservationSource::kScreenCapture:
            return "screen_capture";
    }
    return "unknown";
}

auto steering_kind_name(core::SteeringKind kind) -> char const*
{
    switch (kind) {
        case core::SteeringKind::kFrontWheelRad:
            return "front_wheel_rad";
        case core::SteeringKind::kYawRateRadPerS:
            return "yaw_rate_rad_s";
        case core::SteeringKind::kServoShafRad:
            return "servo_shaft_rad";
    }
    return "unknown";
}

auto append_file_asset(std::vector<core::WorkbenchAssetFingerprint>& assets,
                       std::string const& role, std::filesystem::path const& path) -> void
{
    if (path.empty() || !std::filesystem::exists(path)) {
        return;
    }
    std::error_code size_error;
    const std::uint64_t size = std::filesystem::file_size(path, size_error);
    const auto sha = core::sha256_file_hex(path);
    if (size_error || !sha.has_value()) {
        return;
    }
    core::WorkbenchAssetFingerprint asset;
    asset.role = role;
    asset.file = path.filename().string();
    asset.size_bytes = size;
    asset.sha256 = *sha;
    assets.push_back(std::move(asset));
}

void remove_algorithm_assets(std::vector<core::WorkbenchAssetFingerprint>& assets)
{
    assets.erase(std::remove_if(assets.begin(), assets.end(),
                                [](core::WorkbenchAssetFingerprint const& asset) {
                                    return asset.role == "algorithm_plugin" ||
                                           asset.role == "model_profile" || asset.role == "model" ||
                                           asset.role == "model_runtime";
                                }),
                 assets.end());
}

auto demo_algorithm_config_json(algorithms::DemoVisionConfig const& algorithm) -> std::string
{
    return Json{{"demo_vision",
                 {{"cruise_speed_mps", algorithm.cruise_speed_mps},
                  {"slowed_speed_mps", algorithm.slowed_speed_mps},
                  {"steering_gain_rad", algorithm.steering_gain_rad},
                  {"red_area_threshold", algorithm.red_area_threshold},
                  {"min_road_brightness", algorithm.min_road_brightness},
                  {"stop_when_road_lost", algorithm.stop_when_road_lost}}}}
        .dump();
}

void validate_config(WorkbenchSessionConfig const& config)
{
    if (!config.scene) {
        throw std::invalid_argument("workbench scene must not be null");
    }
    if (config.physics_step_ns <= 0) {
        throw std::invalid_argument("physics_step_ns must be positive");
    }
    if (config.observation_delay_ns < 0 || config.observation_jitter_ns < 0 ||
        config.command_delay_ns < 0 || config.command_jitter_ns < 0) {
        throw std::invalid_argument("delays and jitter must be non-negative");
    }
    if (!finite(config.speed_noise_sigma_mps) || config.speed_noise_sigma_mps < 0.0 ||
        !finite(config.steering_noise_sigma_rad) || config.steering_noise_sigma_rad < 0.0) {
        throw std::invalid_argument("command noise sigmas must be finite and non-negative");
    }
    if (config.view_width <= 0 || config.view_height <= 0 || config.display_width <= 0 ||
        config.display_height <= 0 || config.capture_width <= 0 || config.capture_height <= 0) {
        throw std::invalid_argument("workbench view/display/capture dimensions must be positive");
    }
    if (config.display_refresh_interval_ns <= 0 || config.capture_period_ns <= 0) {
        throw std::invalid_argument("display refresh interval and capture period must be positive");
    }
    if (config.capture_exposure_ns <= 0 || config.capture_line_time_ns < 0 ||
        !finite(config.capture_k1) || !finite(config.capture_k2)) {
        throw std::invalid_argument("capture optic parameters are invalid");
    }
    if (config.frame_store_enabled && config.output_dir.empty()) {
        throw std::invalid_argument("frame store requires a non-empty output directory");
    }
    if (config.frame_store_stride == 0U) {
        throw std::invalid_argument("frame store stride must be positive");
    }
    if (config.frame_store_compression != core::FrameStoreCompression::kAutoFrsqInter &&
        config.frame_store_compression != core::FrameStoreCompression::kAutoFrsq &&
        config.frame_store_compression != core::FrameStoreCompression::kRawOnly) {
        throw std::invalid_argument("unsupported frame store compression mode");
    }
    if (config.experimental_kinematic_vehicle) {
        if (!std::isfinite(config.kinematic_vehicle.wheelbase_m) ||
            !(config.kinematic_vehicle.wheelbase_m > 0.0) ||
            !std::isfinite(config.kinematic_vehicle.max_front_wheel_rad) ||
            !(config.kinematic_vehicle.max_front_wheel_rad > 0.0) ||
            !std::isfinite(config.kinematic_vehicle.max_speed_mps) ||
            !(config.kinematic_vehicle.max_speed_mps > 0.0)) {
            throw std::invalid_argument(
                "experimental kinematic vehicle requires explicit positive wheelbase_m, "
                "max_front_wheel_rad and max_speed_mps");
        }
        if (config.kinematic_vehicle.servo_shaft_to_front_wheel_rad.has_value() &&
            (!std::isfinite(*config.kinematic_vehicle.servo_shaft_to_front_wheel_rad) ||
             !(*config.kinematic_vehicle.servo_shaft_to_front_wheel_rad > 0.0))) {
            throw std::invalid_argument(
                "experimental kinematic vehicle servo mapping must be finite and > 0");
        }
    }
}

}  // namespace

WorkbenchSession::WorkbenchSession(WorkbenchSessionConfig config)
    : config_(std::move(config)),
      demo_algorithm_(std::make_shared<algorithms::DemoVisionAlgorithm>(config_.algorithm)),
      algorithm_slot_(
          std::make_shared<core::AlgorithmSlot>(demo_algorithm_, "DemoVisionAlgorithm")),
      active_algorithm_id_("DemoVisionAlgorithm"),
      active_plugin_path_(config_.active_plugin_path),
      active_model_config_(config_.active_model),
      current_algorithm_kind_(config_.active_algorithm)
{
    validate_config(config_);
    validate_scene_assets();
    if (config_.experimental_kinematic_vehicle) {
        vehicle_ = std::make_unique<core::ExperimentalKinematicVehicleModel>(
            config_.kinematic_vehicle, config_.initial_vehicle_pose);
    } else {
        vehicle_ = std::make_unique<core::TestVehicleStub>(core::TestVehicleStubConfig{1.0},
                                                           config_.initial_vehicle_pose);
    }

    const core::SceneDefinition& scene = *config_.scene;
    const double arena_w = scene.arena_width_m > 0.0 ? scene.arena_width_m : 3.2;
    const double arena_h = scene.arena_height_m > 0.0 ? scene.arena_height_m : 2.4;
    const double span = std::max(arena_w, arena_h);

    render::RendererConfig renderer_config;
    renderer_config.use_existing_window = true;
    renderer_config.view_width = config_.view_width;
    renderer_config.view_height = config_.view_height;
    renderer_config.vertical_fov_deg = 60.0;
    renderer_config.developer_camera = core::CameraPose::look_at(
        core::Vec3{arena_w * 0.0625, arena_h * 0.5, span * 0.85},
        core::Vec3{arena_w * 0.6, arena_h * 0.5, 0.2}, core::Vec3{0.0, 0.0, 1.0});
    renderer_config.referee_camera = core::CameraPose::look_at(
        core::Vec3{arena_w * 0.5, arena_h + span * 0.4, span * 1.1},
        core::Vec3{arena_w * 0.5, arena_h * 0.5, 0.0}, core::Vec3{0.0, 0.0, 1.0});
    renderer_config.vehicle_camera = core::VehicleCameraMount{};
    renderer_config.display.width = config_.display_width;
    renderer_config.display.height = config_.display_height;
    renderer_config.display.refresh_interval_ns = config_.display_refresh_interval_ns;
    renderer_config.display.refresh_phase_ns = 0;
    renderer_config.display.fit = core::DisplayFitMode::kContain;
    renderer_config.display.dual_view = config_.display_dual_view;
    if (renderer_config.display.dual_view.enabled) {
        // Experimental preview inset uses the configurable referee overview
        // camera; this is not a confirmed official dual-view protocol.
        renderer_config.dual_view_camera = renderer_config.referee_camera;
    }
    renderer_config.capture.width = config_.capture_width;
    renderer_config.capture.height = config_.capture_height;
    renderer_config.capture.exposure_ns = config_.capture_exposure_ns;
    renderer_config.capture.reference_exposure_ns = config_.capture_exposure_ns;
    renderer_config.capture.line_time_ns = config_.capture_line_time_ns;
    renderer_config.capture.k1 = config_.capture_k1;
    renderer_config.capture.k2 = config_.capture_k2;
    renderer_config.qr_assets = config_.qr_assets;
    renderer_config.use_measured_vehicle_pose =
        config_.localization.has_value() && config_.localization->enabled;
    renderer_config.vehicle_pose_transform = config_.vehicle_pose_transform;
    renderer_config.localization_pose_policy = config_.localization_pose_policy;
    renderer_config.initial_vehicle_pose = core::map_physical_pose_to_virtual(
        config_.initial_vehicle_pose, config_.vehicle_pose_transform);

    Json renderer_meta = Json::object();
    renderer_meta["view_width"] = renderer_config.view_width;
    renderer_meta["view_height"] = renderer_config.view_height;
    renderer_meta["vertical_fov_deg"] = renderer_config.vertical_fov_deg;
    renderer_meta["use_measured_vehicle_pose"] = renderer_config.use_measured_vehicle_pose;
    renderer_meta["vehicle_pose_transform"] = {
        {"scale", renderer_config.vehicle_pose_transform.scale},
        {"yaw_rad", renderer_config.vehicle_pose_transform.yaw_rad},
        {"offset_x_m", renderer_config.vehicle_pose_transform.offset_x_m},
        {"offset_y_m", renderer_config.vehicle_pose_transform.offset_y_m}};
    renderer_meta["display"] = {
        {"width", renderer_config.display.width},
        {"height", renderer_config.display.height},
        {"refresh_interval_ns", renderer_config.display.refresh_interval_ns},
        {"refresh_phase_ns", renderer_config.display.refresh_phase_ns},
        {"fit", renderer_config.display.fit == core::DisplayFitMode::kFill ? "fill" : "contain"},
        {"dual_view",
         {{"enabled", renderer_config.display.dual_view.enabled},
          {"corner", core::dual_view_corner_name(renderer_config.display.dual_view.corner)},
          {"inset_fraction", renderer_config.display.dual_view.inset_fraction},
          {"margin_fraction", renderer_config.display.dual_view.margin_fraction},
          {"border_px", renderer_config.display.dual_view.border_px},
          {"experimental_not_official", true},
          {"inset_camera", "referee_overview"}}}};
    renderer_meta["capture"] = {
        {"width", renderer_config.capture.width},
        {"height", renderer_config.capture.height},
        {"exposure_ns", renderer_config.capture.exposure_ns},
        {"reference_exposure_ns", renderer_config.capture.reference_exposure_ns},
        {"line_time_ns", renderer_config.capture.line_time_ns},
        {"k1", renderer_config.capture.k1},
        {"k2", renderer_config.capture.k2}};
    Json fog_meta = Json::object();
    fog_meta["density_per_m"] = renderer_config.fog.density_per_m;
    fog_meta["fog_color_rgb"] =
        Json::array({renderer_config.fog.fog_color_rgb[0], renderer_config.fog.fog_color_rgb[1],
                     renderer_config.fog.fog_color_rgb[2]});
    fog_meta["fully_obscured_transmittance"] = renderer_config.fog.fully_obscured_transmittance;
    fog_meta["max_path_m"] = renderer_config.fog.max_path_m;
    Json zone_density = Json::object();
    for (auto const& [id, density] : renderer_config.fog.zone_density_overrides) {
        zone_density[id] = density;
    }
    fog_meta["zone_density_overrides"] = std::move(zone_density);
    renderer_meta["fog"] = std::move(fog_meta);
    renderer_meta["vehicle_camera"] = {
        {"offset_forward_m", renderer_config.vehicle_camera.offset_forward_m},
        {"offset_left_m", renderer_config.vehicle_camera.offset_left_m},
        {"camera_height_m", renderer_config.vehicle_camera.camera_height_m},
        {"look_ahead_m", renderer_config.vehicle_camera.look_ahead_m},
        {"look_height_m", renderer_config.vehicle_camera.look_height_m}};
    Json qr_assets_meta = Json::object();
    for (auto const& [label, path] : renderer_config.qr_assets) {
        qr_assets_meta[label] = std::filesystem::path(path).filename().string();
    }
    renderer_meta["qr_assets"] = std::move(qr_assets_meta);
    renderer_meta["localization_pose_policy"] =
        renderer_config.localization_pose_policy ==
                core::LocalizationPosePolicy::kGroundTruthFallback
            ? "ground_truth_fallback"
        : renderer_config.localization_pose_policy == core::LocalizationPosePolicy::kInvalidDisplay
            ? "invalid_display"
        : renderer_config.localization_pose_policy == core::LocalizationPosePolicy::kInitialPose
            ? "initial_pose"
            : "hold_last";
    renderer_meta["initial_virtual_vehicle_pose"] = {
        {"x_m", renderer_config.initial_vehicle_pose.x_m},
        {"y_m", renderer_config.initial_vehicle_pose.y_m},
        {"yaw_rad", renderer_config.initial_vehicle_pose.yaw_rad}};
    renderer_meta["virtual_task_pose_source"] =
        config_.virtual_task_pose_source == core::VirtualTaskPoseSource::kVirtualObservedPose
            ? "virtual_observed_pose"
            : "virtual_ground_truth";
    renderer_meta["observation_source"] = {{"mode", "screen_capture"},
                                           {"capture_period_ns", config_.capture_period_ns},
                                           {"capture_phase_ns", 0},
                                           {"start_time_ns", 0}};
    renderer_ = std::make_unique<render::WorldRenderer>(renderer_config);

    core::WorkbenchConfig workbench_config;
    workbench_config.runtime.session.scene = config_.scene;
    workbench_config.runtime.session.master_seed = config_.seed;
    workbench_config.runtime.session.physics_step_ns = config_.physics_step_ns;
    workbench_config.runtime.observation.base_delay_ns = config_.observation_delay_ns;
    workbench_config.runtime.observation.max_jitter_ns = config_.observation_jitter_ns;
    workbench_config.runtime.observation.capacity = 32;
    workbench_config.runtime.command.base_delay_ns = config_.command_delay_ns;
    workbench_config.runtime.command.max_jitter_ns = config_.command_jitter_ns;
    workbench_config.runtime.command.capacity = 64;
    workbench_config.runtime.command.noise =
        core::CommandNoiseConfig{config_.speed_noise_sigma_mps, config_.steering_noise_sigma_rad};
    workbench_config.runtime.vehicle = vehicle_.get();
    workbench_config.runtime.algorithm_mode = config_.algorithm_mode;
    workbench_config.runtime.entity_dynamics = config_.entity_dynamics;
    workbench_config.runtime.sensors = config_.sensors;
    workbench_config.runtime.localization = config_.localization;
    workbench_config.runtime.localization_fusion = config_.localization_fusion;
    workbench_config.runtime.collisions = config_.collisions;
    workbench_config.runtime.target_timing = config_.target_timing;
    workbench_config.runtime.mission = config_.mission;
    workbench_config.runtime.multirate = config_.multirate;
    workbench_config.runtime.virtual_frame_transform = config_.vehicle_pose_transform;
    workbench_config.runtime.virtual_task_pose_source = config_.virtual_task_pose_source;
    workbench_config.runtime.localization_pose_policy = config_.localization_pose_policy;
    workbench_config.runtime.sensor_triggered_algorithm = config_.sensor_triggered_algorithm;
    workbench_config.runtime.algorithm_epoch_provider = [this]() {
        return algorithm_slot_->switch_count();
    };
    workbench_config.log.max_events = 8192;
    workbench_config.log.overflow = core::ExperimentLogOverflow::kDropOldest;
    workbench_config.record_frame_pixels = config_.record_frame_pixels;
    workbench_config.max_recorded_frame_bytes = config_.record_frame_budget_bytes;
    workbench_config.frame_store.enabled = config_.frame_store_enabled;
    if (config_.frame_store_enabled) {
        workbench_config.frame_store.path = config_.output_dir / core::kFrameStoreDefaultFileName;
    }
    workbench_config.frame_store.max_bytes = config_.frame_store_budget_bytes;
    workbench_config.frame_store.overflow = config_.frame_store_overflow;
    workbench_config.frame_store.compression = config_.frame_store_compression;
    workbench_config.frame_store.max_inter_frames = config_.frame_store_max_inter_frames;
    workbench_config.frame_store.frame_stride = config_.frame_store_stride;
    workbench_config.metadata.scenario_id = scene.id;
    workbench_config.metadata.scenario_json = config_.scene_json;
    workbench_config.metadata.renderer_config_json = renderer_meta.dump();
    workbench_config.metadata.algorithm_config_json =
        current_algorithm_kind_ == ActiveAlgorithmKind::kDemo
            ? demo_algorithm_config_json(config_.algorithm)
            : std::string("{}");
    workbench_config.metadata.algorithm_version = "workbench-session";
    if (current_algorithm_kind_ == ActiveAlgorithmKind::kDemo) {
        workbench_config.metadata.algorithm_id = "DemoVisionAlgorithm";
    } else if (current_algorithm_kind_ == ActiveAlgorithmKind::kPlugin) {
        workbench_config.metadata.algorithm_id = "DynamicAlgorithm";
    } else {
        workbench_config.metadata.algorithm_id = "ConfiguredModelAlgorithm";
    }
    workbench_config.metadata.model_id = "none";
    active_model_id_ = "none";
    if (current_algorithm_kind_ == ActiveAlgorithmKind::kModel &&
        active_model_config_.has_value()) {
        try {
            const core::ModelProfile profile =
                core::load_model_profile_from_file(active_model_config_->profile_path.string());
            active_model_id_ = profile.id;
        } catch (std::exception const&) {
            active_model_id_ = active_model_config_->profile_path.filename().string();
        }
        workbench_config.metadata.model_id = active_model_id_;
    }
    append_file_asset(workbench_config.metadata.assets, "scene", config_.scene_path);
    if (current_algorithm_kind_ == ActiveAlgorithmKind::kPlugin) {
        append_file_asset(workbench_config.metadata.assets, "algorithm_plugin",
                          active_plugin_path_);
    }
    if (current_algorithm_kind_ == ActiveAlgorithmKind::kModel &&
        active_model_config_.has_value()) {
        append_file_asset(workbench_config.metadata.assets, "model_profile",
                          active_model_config_->profile_path);
        append_file_asset(workbench_config.metadata.assets, "model",
                          active_model_config_->model_path);
        append_file_asset(workbench_config.metadata.assets, "model_runtime",
                          active_model_config_->runtime_library_path);
    }
    for (auto const& [label, path] : config_.qr_assets) {
        append_file_asset(workbench_config.metadata.assets, "qr_asset:" + label, path);
    }
    controller_ = std::make_unique<core::WorkbenchController>(workbench_config, *algorithm_slot_);

    render::RenderObservationSourceConfig source_config;
    source_config.mode = render::ObservationChainMode::kScreenCapture;
    source_config.capture_period_ns = config_.capture_period_ns;
    source_config.capture_phase_ns = 0;
    source_config.start_time_ns = 0;
    source_ = std::make_unique<render::RenderObservationSource>(*renderer_, source_config);

    if (config_.active_algorithm == ActiveAlgorithmKind::kPlugin) {
        active_algorithm_error_ = set_active_plugin(config_.active_plugin_path);
    } else if (config_.active_algorithm == ActiveAlgorithmKind::kModel) {
        if (!config_.active_model.has_value()) {
            active_algorithm_error_ = "missing model algorithm configuration";
        } else {
            active_algorithm_error_ = set_active_model(*config_.active_model);
        }
    }
    if (!active_algorithm_error_.empty()) {
        active_algorithm_id_ = algorithm_slot_->active_id();
        record_active_algorithm_event("error", active_algorithm_error_);
    }

    // Initial display refresh + capture at t = 0.
    sync_measured_vehicle_pose();
    submit_due_frames();
}

WorkbenchSession::~WorkbenchSession() = default;

void WorkbenchSession::validate_scene_assets() const
{
    for (auto const& entity : config_.scene->entities) {
        if (entity.kind == core::EntityKind::kQrMarker &&
            config_.qr_assets.find(entity.label) == config_.qr_assets.end()) {
            throw std::invalid_argument("missing QR asset for entity '" + entity.id + "' label '" +
                                        entity.label + "'");
        }
    }
}

auto WorkbenchSession::config() const noexcept -> WorkbenchSessionConfig const&
{
    return config_;
}

auto WorkbenchSession::scene() const noexcept -> core::SceneDefinition const&
{
    return *config_.scene;
}

auto WorkbenchSession::controller() noexcept -> core::WorkbenchController&
{
    return *controller_;
}

auto WorkbenchSession::controller() const noexcept -> core::WorkbenchController const&
{
    return *controller_;
}

auto WorkbenchSession::runtime() noexcept -> core::SimulationRuntime&
{
    return controller_->runtime();
}

auto WorkbenchSession::runtime() const noexcept -> core::SimulationRuntime const&
{
    return controller_->runtime();
}

auto WorkbenchSession::renderer() noexcept -> render::WorldRenderer&
{
    return *renderer_;
}

auto WorkbenchSession::renderer() const noexcept -> render::WorldRenderer const&
{
    return *renderer_;
}

auto WorkbenchSession::algorithm_config() const noexcept -> algorithms::DemoVisionConfig const&
{
    return demo_algorithm_->config();
}

auto WorkbenchSession::algorithm_frames_processed() const noexcept -> std::uint64_t
{
    return demo_algorithm_->frames_processed();
}

auto WorkbenchSession::applied_parameter_names() const noexcept -> std::vector<std::string> const&
{
    return applied_parameter_names_;
}

auto WorkbenchSession::active_algorithm_id() const -> std::string
{
    return active_algorithm_id_;
}

auto WorkbenchSession::active_algorithm_error() const -> std::string const&
{
    return active_algorithm_error_;
}

auto WorkbenchSession::active_algorithm_is_demo() const noexcept -> bool
{
    return algorithm_slot_ != nullptr && algorithm_slot_->active_algorithm() == demo_algorithm_;
}

auto WorkbenchSession::algorithm_switch_count() const noexcept -> std::uint64_t
{
    return algorithm_slot_ != nullptr ? algorithm_slot_->switch_count() : 0U;
}

void WorkbenchSession::record_active_algorithm_event(std::string const& kind, std::string const& id)
{
    if (controller_ == nullptr) {
        return;
    }
    Json payload = Json::object();
    payload["event"] = kind;
    payload["algorithm_id"] = id;
    payload["generation"] = runtime().generation();
    controller_->recorder().record(runtime().now_ns(), "active_algorithm", payload.dump(),
                                   runtime().generation());
}

void WorkbenchSession::refresh_active_algorithm_metadata()
{
    if (controller_ == nullptr) {
        return;
    }
    core::WorkbenchMetadata meta = controller_->metadata();
    remove_algorithm_assets(meta.assets);
    if (current_algorithm_kind_ == ActiveAlgorithmKind::kDemo) {
        meta.algorithm_id = "DemoVisionAlgorithm";
        meta.model_id = "none";
        meta.algorithm_config_json = demo_algorithm_config_json(demo_algorithm_->config());
    } else if (current_algorithm_kind_ == ActiveAlgorithmKind::kPlugin) {
        meta.algorithm_id = "DynamicAlgorithm";
        meta.model_id = "none";
        meta.algorithm_config_json = "{}";
        append_file_asset(meta.assets, "algorithm_plugin", active_plugin_path_);
    } else {
        meta.algorithm_id = "ConfiguredModelAlgorithm";
        meta.model_id = active_model_id_;
        meta.algorithm_config_json = "{}";
        if (active_model_config_.has_value()) {
            append_file_asset(meta.assets, "model_profile", active_model_config_->profile_path);
            append_file_asset(meta.assets, "model", active_model_config_->model_path);
            append_file_asset(meta.assets, "model_runtime",
                              active_model_config_->runtime_library_path);
        }
    }
    controller_->update_metadata(std::move(meta));
}

auto WorkbenchSession::set_active_demo_algorithm() -> std::string
{
    try {
        auto candidate =
            std::make_shared<algorithms::DemoVisionAlgorithm>(demo_algorithm_->config());
        if (!algorithm_slot_->replace(candidate, "DemoVisionAlgorithm")) {
            return "DemoVisionAlgorithm initialization failed";
        }
        demo_algorithm_ = std::move(candidate);
        active_algorithm_id_ = "DemoVisionAlgorithm";
        active_algorithm_error_.clear();
        current_algorithm_kind_ = ActiveAlgorithmKind::kDemo;
        active_plugin_path_.clear();
        active_model_config_.reset();
        active_model_id_ = "none";
        refresh_active_algorithm_metadata();
        record_active_algorithm_event("switched", active_algorithm_id_);
        return {};
    } catch (std::exception const& error) {
        return error.what();
    }
}

auto WorkbenchSession::set_active_plugin(std::filesystem::path const& plugin_path) -> std::string
{
    if (plugin_path.empty()) {
        return "missing algorithm plugin path (use --algorithm-plugin=<shared-library>)";
    }
    try {
        auto candidate = std::make_shared<core::DynamicAlgorithm>(plugin_path);
        const std::string id = "plugin:" + plugin_path.filename().string();
        if (!algorithm_slot_->replace(candidate, id)) {
            return "algorithm plugin initialization failed: " + plugin_path.filename().string();
        }
        active_algorithm_id_ = id;
        active_algorithm_error_.clear();
        current_algorithm_kind_ = ActiveAlgorithmKind::kPlugin;
        active_plugin_path_ = plugin_path;
        active_model_config_.reset();
        active_model_id_ = "none";
        refresh_active_algorithm_metadata();
        record_active_algorithm_event("switched", active_algorithm_id_);
        return {};
    } catch (std::exception const& error) {
        return error.what();
    }
}

auto WorkbenchSession::set_active_model(ActiveModelAlgorithmConfig const& model_config)
    -> std::string
{
    try {
        const core::ModelProfile profile =
            core::load_model_profile_from_file(model_config.profile_path.string());
        std::shared_ptr<core::IAlgorithm> candidate;
        if (model_config.backend == ActiveModelBackend::kOnnx) {
            candidate = std::make_shared<algorithms::OnnxModelAlgorithm>(
                profile, model_config.runtime_library_path, model_config.model_path);
        } else {
            candidate = std::make_shared<algorithms::TfliteModelAlgorithm>(
                profile, model_config.runtime_library_path, model_config.model_path);
        }
        const std::string id = "model:" + profile.id;
        if (!algorithm_slot_->replace(candidate, id)) {
            return "model algorithm initialization failed: " + profile.id;
        }
        active_algorithm_id_ = id;
        active_algorithm_error_.clear();
        current_algorithm_kind_ = ActiveAlgorithmKind::kModel;
        active_plugin_path_.clear();
        active_model_config_ = model_config;
        active_model_id_ = profile.id;
        refresh_active_algorithm_metadata();
        record_active_algorithm_event("switched", active_algorithm_id_);
        return {};
    } catch (std::exception const& error) {
        return error.what();
    }
}

auto WorkbenchSession::is_paused() const noexcept -> bool
{
    return runtime().is_paused();
}

void WorkbenchSession::set_paused(bool paused)
{
    if (paused) {
        controller_->pause();
    } else {
        controller_->resume();
    }
}

void WorkbenchSession::submit_due_frames()
{
    const core::WorldSnapshot snapshot = runtime().current_snapshot();
    auto frames = source_->advance(snapshot, runtime().now_ns(), runtime().generation());
    for (auto const& frame : frames) {
        latest_captured_frame_ = frame;
        (void)controller_->submit_frame(frame);
    }
}

void WorkbenchSession::sync_measured_vehicle_pose()
{
    if (!config_.localization.has_value() || !config_.localization->enabled) {
        return;
    }
    const auto* sample = runtime().latest_localization();
    if (sample == nullptr) {
        return;
    }
    const core::Pose2D physical{sample->x_m, sample->y_m, sample->yaw_rad};
    const core::Pose2D virtual_pose =
        core::map_physical_pose_to_virtual(physical, config_.vehicle_pose_transform);
    renderer_->record_measured_vehicle_pose(sample->sample_time_ns, virtual_pose, sample->valid);
}

auto WorkbenchSession::advance_one_physics_step() -> bool
{
    if (runtime().is_paused()) {
        return false;
    }
    if (!controller_->run_step()) {
        return false;
    }
    sync_measured_vehicle_pose();
    submit_due_frames();
    return true;
}

auto WorkbenchSession::step_once() -> bool
{
    const bool was_paused = runtime().is_paused();
    if (!was_paused) {
        controller_->pause();
    }
    const bool stepped = controller_->step_once();
    sync_measured_vehicle_pose();
    submit_due_frames();
    return stepped;
}

void WorkbenchSession::reset_session()
{
    const bool was_paused = runtime().is_paused();
    controller_->reset(0);
    source_->reset();
    renderer_->clear_measured_vehicle_poses();
    for (auto& slot : view_cache_) {
        slot.reset();
    }
    latest_captured_frame_.reset();
    view_frame_counter_ = 1;
    if (was_paused) {
        controller_->pause();
    } else {
        controller_->resume();
    }
    sync_measured_vehicle_pose();
    submit_due_frames();
}

auto WorkbenchSession::apply_algorithm_parameter(std::string const& name, double value)
    -> std::string
{
    if (!finite(value)) {
        return "parameter value must be finite";
    }
    algorithms::DemoVisionConfig updated = demo_algorithm_->config();
    if (name == "demo_vision.cruise_speed_mps") {
        updated.cruise_speed_mps = value;
    } else if (name == "demo_vision.slowed_speed_mps") {
        updated.slowed_speed_mps = value;
    } else if (name == "demo_vision.steering_gain_rad") {
        updated.steering_gain_rad = value;
    } else if (name == "demo_vision.red_area_threshold") {
        updated.red_area_threshold = value;
    } else if (name == "demo_vision.min_road_brightness") {
        updated.min_road_brightness = value;
    } else {
        return "unknown parameter: " + name;
    }
    try {
        const std::string value_json = Json(value).dump();
        controller_->apply_parameter_change(name, value_json,
                                            [&] { demo_algorithm_->set_config(updated); });
    } catch (std::exception const& error) {
        return error.what();
    } catch (...) {
        return "algorithm parameter change failed";
    }
    if (std::find(applied_parameter_names_.begin(), applied_parameter_names_.end(), name) ==
        applied_parameter_names_.end()) {
        applied_parameter_names_.push_back(name);
    }
    refresh_active_algorithm_metadata();
    return {};
}

auto WorkbenchSession::render_direct_view(core::ViewKind view) -> render::RenderedImage const&
{
    const std::size_t index = static_cast<std::size_t>(view) - 1U;
    if (index >= view_cache_.size()) {
        throw std::invalid_argument("unknown direct render view");
    }
    const core::WorldSnapshot snapshot = runtime().current_snapshot();
    view_cache_[index] =
        renderer_->render_view(snapshot, view, runtime().now_ns(), view_frame_counter_++);
    return *view_cache_[index];
}

auto WorkbenchSession::latest_display_image() const noexcept -> render::RenderedImage const*
{
    return renderer_->latest_display_image();
}

auto WorkbenchSession::latest_captured_frame() const noexcept -> core::Frame const*
{
    if (!latest_captured_frame_.has_value()) {
        return nullptr;
    }
    return &(*latest_captured_frame_);
}

auto WorkbenchSession::latest_delivered_observation() const noexcept
    -> std::optional<core::DeliveredObservation>
{
    auto const& observations = runtime().delivered_observations();
    if (observations.empty()) {
        return std::nullopt;
    }
    const core::DeliveredObservation& latest = observations.back();
    if (!latest.frame.is_current_for(runtime().generation())) {
        return std::nullopt;
    }
    return latest;
}

auto WorkbenchSession::debug_output_for(core::Frame const& frame) const noexcept
    -> core::DebugOutput const*
{
    auto const& outputs = runtime().debug_outputs();
    for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
        if (it->matches_frame(frame)) {
            return &(*it);
        }
    }
    return nullptr;
}

auto WorkbenchSession::latest_effective_command() const noexcept
    -> std::optional<core::AppliedCommand>
{
    auto const& commands = runtime().effective_commands();
    if (commands.empty()) {
        return std::nullopt;
    }
    return commands.back();
}

auto WorkbenchSession::telemetry() const -> core::WorkbenchTelemetry
{
    return controller_->telemetry();
}

auto WorkbenchSession::events() const noexcept -> std::vector<core::ExperimentEvent> const&
{
    return controller_->recorder().events();
}

void WorkbenchSession::save_experiment_json(std::filesystem::path const& path) const
{
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    controller_->save_experiment_json(path);
    if (!config_.frame_store_enabled) {
        return;
    }
    const std::filesystem::path source_sidecar =
        config_.output_dir / core::kFrameStoreDefaultFileName;
    const std::filesystem::path destination_dir =
        path.parent_path().empty() ? std::filesystem::current_path() : path.parent_path();
    const std::filesystem::path destination_sidecar =
        destination_dir / core::kFrameStoreDefaultFileName;
    std::error_code exists_error;
    if (!std::filesystem::exists(source_sidecar, exists_error) || exists_error) {
        return;
    }
    std::error_code equivalent_error;
    if (std::filesystem::exists(destination_sidecar, equivalent_error) && !equivalent_error &&
        std::filesystem::equivalent(source_sidecar, destination_sidecar, equivalent_error) &&
        !equivalent_error) {
        return;
    }
    std::filesystem::path temp_sidecar = destination_sidecar;
    temp_sidecar += ".tmp";
    std::error_code copy_error;
    std::filesystem::copy_file(source_sidecar, temp_sidecar,
                               std::filesystem::copy_options::overwrite_existing, copy_error);
    if (copy_error) {
        std::error_code ignored;
        std::filesystem::remove(temp_sidecar, ignored);
        throw std::runtime_error("failed to copy frame store sidecar next to saved experiment: " +
                                 copy_error.message());
    }
    std::error_code replace_error;
    if (!core::replace_file_safely(temp_sidecar, destination_sidecar, replace_error)) {
        std::error_code ignored;
        std::filesystem::remove(temp_sidecar, ignored);
        throw std::runtime_error("failed to finalize frame store sidecar copy: " +
                                 replace_error.message());
    }
}

void WorkbenchSession::save_experiment_csv(std::filesystem::path const& path) const
{
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    controller_->save_experiment_csv(path);
}

auto WorkbenchSession::export_state_json() const -> std::string
{
    // State snapshots must reflect final async frame-store receipts and
    // integrity fields, not only the last export/save call.
    controller_->refresh_frame_store_integrity();
    const core::WorkbenchTelemetry t = telemetry();
    Json root = Json::object();
    root["scene_id"] = scene().id;
    root["scene_status"] = scene().status;
    root["algorithm_id"] = "DemoVisionAlgorithm";
    root["active_algorithm_id"] = active_algorithm_id_;
    root["active_algorithm_error"] = active_algorithm_error_;
    root["algorithm_switch_count"] = algorithm_switch_count();
    root["algorithm_mode"] =
        config_.algorithm_mode == core::AlgorithmExecutionMode::kAsynchronousWorker
            ? "asynchronous_worker"
            : "deterministic_synchronous";
    root["model_id"] = active_model_id_;
    root["display"] = {
        {"layout", config_.display_dual_view.enabled ? "dual_experimental" : "single"},
        {"dual_view_enabled", config_.display_dual_view.enabled},
        {"dual_view_corner", core::dual_view_corner_name(config_.display_dual_view.corner)},
        {"dual_view_inset_fraction", config_.display_dual_view.inset_fraction},
        {"dual_view_margin_fraction", config_.display_dual_view.margin_fraction},
        {"dual_view_border_px", config_.display_dual_view.border_px},
        {"dual_view_protocol", "experimental_not_official"}};
    root["optics_calibrated"] = false;
    root["vehicle_model_id"] = t.vehicle_model_id;
    root["vehicle_calibration_status"] = t.vehicle_calibration_status;
    root["vehicle_calibrated"] = t.vehicle_calibrated;
    root["generation"] = t.generation;
    root["paused"] = t.paused;
    root["healthy"] = t.healthy;
    const core::FrameStoreStats frame_store = controller_->frame_store_stats();
    const char* compression_name = "auto_frsq_inter";
    if (config_.frame_store_compression == core::FrameStoreCompression::kRawOnly) {
        compression_name = "raw";
    } else if (config_.frame_store_compression == core::FrameStoreCompression::kAutoFrsq) {
        compression_name = "auto_frsq";
    }
    root["frame_store"] = {
        {"enabled", frame_store.enabled},
        {"healthy", frame_store.healthy},
        {"format", "FGFS"},
        {"format_version", core::kFrameStoreFormatVersion},
        {"file", frame_store.file},
        {"max_bytes", frame_store.max_bytes},
        {"current_bytes", frame_store.current_bytes},
        {"active_records", frame_store.active_records},
        {"frames_stored", frame_store.frames_stored},
        {"frames_dropped_budget", frame_store.frames_dropped_budget},
        {"frames_dropped_io", frame_store.frames_dropped_io},
        {"frames_dropped_queue", frame_store.frames_dropped_queue},
        {"frames_queued", frame_store.frames_queued},
        {"frames_evicted", frame_store.frames_evicted},
        {"frames_compressed", frame_store.frames_compressed},
        {"frames_inter", frame_store.frames_inter},
        {"compression", compression_name},
        {"max_inter_frames", config_.frame_store_max_inter_frames},
        {"payload_bytes_written", frame_store.payload_bytes_written},
        {"stored_payload_bytes_written", frame_store.stored_payload_bytes_written},
        {"frame_stride", config_.frame_store_stride},
        {"overflow", config_.frame_store_overflow == core::FrameStoreOverflow::kDropOldest
                         ? "drop_oldest"
                         : "drop_new"},
        {"error", frame_store.error}};
    root["sim_time_ns"] = t.sim_time_ns;
    root["algorithm_frames_processed"] = algorithm_frames_processed();
    root["event_count"] = events().size();
    root["applied_parameters"] = applied_parameter_names_;

    Json telemetry_json = Json::object();
    telemetry_json["sim_time_ns"] = t.sim_time_ns;
    telemetry_json["generation"] = t.generation;
    telemetry_json["identity_epoch"] = t.identity_epoch;
    telemetry_json["paused"] = t.paused;
    telemetry_json["healthy"] = t.healthy;
    telemetry_json["observation_pending"] = t.observation_pending;
    telemetry_json["observation_rejected_full"] = t.observation_rejected_full;
    telemetry_json["observation_dropped"] = t.observation_dropped;
    telemetry_json["observation_stale_rejected"] = t.observation_stale_rejected;
    telemetry_json["observation_stale_discarded"] = t.observation_stale_discarded;
    telemetry_json["observation_out_of_order_dropped"] = t.observation_out_of_order_dropped;
    telemetry_json["command_pending"] = t.command_pending;
    telemetry_json["command_rejected_full"] = t.command_rejected_full;
    telemetry_json["command_dropped"] = t.command_dropped;
    telemetry_json["command_stale_rejected"] = t.command_stale_rejected;
    telemetry_json["command_out_of_order_rejected"] = t.command_out_of_order_rejected;
    telemetry_json["command_invalid_rejected"] = t.command_invalid_rejected;
    telemetry_json["history_dropped"] = t.history_dropped;
    telemetry_json["submitted_commands"] = t.submitted_commands;
    telemetry_json["delivered_observations"] = t.delivered_observations;
    telemetry_json["effective_commands"] = t.effective_commands;
    telemetry_json["algorithm_errors"] = t.algorithm_errors;
    telemetry_json["dropped_algorithm_jobs"] = t.dropped_algorithm_jobs;
    telemetry_json["stale_algorithm_results"] = t.stale_algorithm_results;
    telemetry_json["recorded_events"] = t.recorded_events;
    telemetry_json["dropped_events"] = t.dropped_events;
    telemetry_json["frame_pixels_truncated"] = t.frame_pixels_truncated;
    telemetry_json["frame_store_flush_ok"] = t.frame_store_flush_ok;
    telemetry_json["frame_store_committed_frames"] = t.frame_store_committed_frames;
    telemetry_json["frame_store_failed_frames"] = t.frame_store_failed_frames;
    telemetry_json["frame_store_evicted_frames"] = t.frame_store_evicted_frames;
    telemetry_json["resimulation_capable"] = t.resimulation_capable;
    if (t.latest_frame_age_ns.has_value()) {
        telemetry_json["latest_frame_age_ms"] = static_cast<double>(*t.latest_frame_age_ns) / 1.0e6;
    }
    if (t.latest_observation_latency_ns.has_value()) {
        telemetry_json["latest_observation_latency_ms"] =
            static_cast<double>(*t.latest_observation_latency_ns) / 1.0e6;
    }
    if (t.latest_observation_lag_ns.has_value()) {
        telemetry_json["latest_observation_lag_ms"] =
            static_cast<double>(*t.latest_observation_lag_ns) / 1.0e6;
    }
    if (t.last_algorithm_wall_duration_ns.has_value()) {
        telemetry_json["last_algorithm_wall_duration_ms"] =
            static_cast<double>(*t.last_algorithm_wall_duration_ns) / 1.0e6;
    }
    if (t.last_algorithm_application_time_ns.has_value()) {
        telemetry_json["last_algorithm_application_time_ns"] =
            *t.last_algorithm_application_time_ns;
    }
    telemetry_json["mission_id"] = t.mission_id;
    telemetry_json["mission_status"] = t.mission_status;
    telemetry_json["mission_events_recorded"] = t.mission_events_recorded;
    telemetry_json["collision_events_recorded"] = t.collision_events_recorded;
    telemetry_json["entity_pair_collision_events_recorded"] =
        t.entity_pair_collision_events_recorded;
    telemetry_json["target_chip_id"] = t.target_chip_id;
    telemetry_json["target_chip_max_frequency_hz"] = t.target_chip_max_frequency_hz;
    telemetry_json["target_effective_frequency_hz"] = t.target_effective_frequency_hz;
    telemetry_json["target_reference_frequency_hz"] = t.target_reference_frequency_hz;
    telemetry_json["target_timing_enabled"] = t.target_timing_enabled;
    telemetry_json["target_timing_dropped_jobs"] = t.target_timing_dropped_jobs;
    if (t.last_target_service_time_ns.has_value()) {
        telemetry_json["last_target_service_time_ns"] = *t.last_target_service_time_ns;
    }
    if (t.last_target_completion_time_ns.has_value()) {
        telemetry_json["last_target_completion_time_ns"] = *t.last_target_completion_time_ns;
    }
    telemetry_json["last_target_deadline_missed"] = t.last_target_deadline_missed;
    telemetry_json["sensor_triggered_algorithm_steps"] = t.sensor_triggered_algorithm_steps;
    telemetry_json["decision_task_steps"] = t.decision_task_steps;
    telemetry_json["control_task_steps"] = t.control_task_steps;
    telemetry_json["emergency_task_steps"] = t.emergency_task_steps;
    auto task_stats_json = [](core::AlgorithmTaskStats const& stats) {
        return Json{{"released", stats.released},
                    {"started", stats.started},
                    {"computed", stats.computed},
                    {"delivered", stats.delivered},
                    {"completed", stats.completed},
                    {"dropped", stats.dropped},
                    {"cancelled", stats.cancelled},
                    {"result_dropped", stats.result_dropped},
                    {"deadline_missed", stats.deadline_missed},
                    {"delivery_deadline_missed", stats.delivery_deadline_missed}};
    };
    telemetry_json["task_stats"] = {{"observation", task_stats_json(t.observation_task_stats)},
                                    {"decision", task_stats_json(t.decision_task_stats)},
                                    {"control", task_stats_json(t.control_task_stats)},
                                    {"emergency", task_stats_json(t.emergency_task_stats)}};
    telemetry_json["control_handoffs"] = t.control_handoffs;
    telemetry_json["epoch_discarded_results"] = t.epoch_discarded_results;
    root["telemetry"] = std::move(telemetry_json);

    if (latest_captured_frame_.has_value()) {
        const core::Frame& frame = *latest_captured_frame_;
        Json captured = Json::object();
        captured["frame_id"] = frame.frame_id();
        captured["generation"] = frame.session_generation();
        captured["source"] = observation_source_name(frame.source());
        captured["capture_time_ns"] = frame.capture_time_ns();
        captured["width"] = frame.width();
        captured["height"] = frame.height();
        captured["pixel_format"] = pixel_format_name(frame.pixel_format());
        root["latest_captured_frame"] = std::move(captured);
    } else {
        root["latest_captured_frame"] = nullptr;
    }

    const auto observation = latest_delivered_observation();
    if (observation.has_value()) {
        const core::Frame& frame = observation->frame;
        Json obs = Json::object();
        obs["frame_id"] = observation->frame_id;
        obs["generation"] = observation->session_generation;
        obs["source"] = observation_source_name(frame.source());
        obs["capture_time_ns"] = observation->capture_time_ns;
        obs["target_delivery_time_ns"] = observation->target_delivery_time_ns;
        obs["actual_delivery_time_ns"] = observation->actual_delivery_time_ns;
        obs["width"] = frame.width();
        obs["height"] = frame.height();
        obs["pixel_format"] = pixel_format_name(frame.pixel_format());
        obs["byte_size"] = frame.byte_size();
        obs["age_ms"] = static_cast<double>(runtime().now_ns() - frame.capture_time_ns()) / 1.0e6;
        obs["latency_ms"] =
            static_cast<double>(observation->actual_delivery_time_ns - frame.capture_time_ns()) /
            1.0e6;
        obs["lag_ms"] = static_cast<double>(observation->actual_delivery_time_ns -
                                            observation->target_delivery_time_ns) /
                        1.0e6;
        root["latest_observation"] = std::move(obs);

        const core::DebugOutput* debug = debug_output_for(frame);
        if (debug != nullptr) {
            Json dbg = Json::object();
            dbg["matched"] = true;
            dbg["source_frame_id"] = debug->source_frame_id;
            dbg["generation"] = debug->session_generation;
            dbg["texts"] = debug->texts;
            Json detections = Json::array();
            for (auto const& detection : debug->detections) {
                Json item = Json::object();
                item["label"] = detection.label;
                item["confidence"] = detection.confidence;
                item["x_px"] = detection.x_px;
                item["y_px"] = detection.y_px;
                item["width_px"] = detection.width_px;
                item["height_px"] = detection.height_px;
                detections.push_back(std::move(item));
            }
            dbg["detections"] = std::move(detections);
            root["latest_debug_output"] = std::move(dbg);
        } else {
            Json dbg = Json::object();
            dbg["matched"] = false;
            dbg["expected_frame_id"] = frame.frame_id();
            dbg["generation"] = frame.session_generation();
            root["latest_debug_output"] = std::move(dbg);
        }
    } else {
        root["latest_observation"] = nullptr;
        root["latest_debug_output"] = nullptr;
    }

    const auto command = latest_effective_command();
    if (command.has_value()) {
        Json cmd = Json::object();
        cmd["command_sequence"] = command->command_sequence;
        cmd["generation"] = command->session_generation;
        cmd["steering_kind"] = steering_kind_name(command->steering_kind);
        cmd["issued_time_ns"] = command->issued_time_ns;
        cmd["target_effective_time_ns"] = command->target_effective_time_ns;
        cmd["actual_effective_time_ns"] = command->actual_effective_time_ns;
        cmd["original_speed_mps"] = command->original_speed_mps;
        cmd["speed_noise_delta_mps"] = command->speed_noise_delta_mps;
        cmd["effective_speed_mps"] = command->effective_speed_mps;
        cmd["original_steering_value"] = command->original_steering_value;
        cmd["steering_noise_delta"] = command->steering_noise_delta;
        cmd["effective_steering_value"] = command->effective_steering_value;
        root["latest_command"] = std::move(cmd);
    } else {
        root["latest_command"] = nullptr;
    }

    const render::RenderedImage* display = latest_display_image();
    if (display != nullptr) {
        Json d = Json::object();
        d["width"] = display->width;
        d["height"] = display->height;
        d["world_time_ns"] = display->world_time_ns;
        d["frame_id"] = display->frame_id;
        d["measured_pose_used"] = display->measured_pose_used;
        d["localization_pose_invalid"] = display->localization_pose_invalid;
        d["ground_truth_pose_fallback"] = display->ground_truth_pose_fallback;
        d["initial_pose_fallback"] = display->initial_pose_fallback;
        d["dual_view_applied"] = display->dual_view_applied;
        d["pose_sample_time_ns"] = display->pose_sample_time_ns;
        d["pose_transform_identity"] = config_.vehicle_pose_transform.scale == 1.0 &&
                                       config_.vehicle_pose_transform.yaw_rad == 0.0 &&
                                       config_.vehicle_pose_transform.offset_x_m == 0.0 &&
                                       config_.vehicle_pose_transform.offset_y_m == 0.0;
        root["latest_display"] = std::move(d);
    } else {
        root["latest_display"] = nullptr;
    }

    const core::WorldSnapshot snapshot = runtime().current_snapshot();
    Json entity_states = Json::object();
    Json physical_entities = Json::array();
    for (auto const& state : snapshot->physical.entity_states) {
        Json item = Json::object();
        item["id"] = state.entity_id;
        item["x_m"] = state.position_m.x;
        item["y_m"] = state.position_m.y;
        item["z_m"] = state.position_m.z;
        item["yaw_rad"] = state.yaw_rad;
        item["active"] = state.active;
        physical_entities.push_back(std::move(item));
    }
    Json virtual_entities = Json::array();
    for (auto const& state : snapshot->virtual_world.entity_states) {
        Json item = Json::object();
        item["id"] = state.entity_id;
        item["x_m"] = state.position_m.x;
        item["y_m"] = state.position_m.y;
        item["z_m"] = state.position_m.z;
        item["yaw_rad"] = state.yaw_rad;
        item["active"] = state.active;
        virtual_entities.push_back(std::move(item));
    }
    entity_states["physical"] = std::move(physical_entities);
    entity_states["virtual"] = std::move(virtual_entities);
    root["entity_states"] = std::move(entity_states);

    const core::SensorSuiteOutput* sensor_out = runtime().latest_sensor_output();
    if (sensor_out == nullptr) {
        root["sensors"] = nullptr;
    } else {
        Json sensors = Json::object();
        if (sensor_out->imu.has_value()) {
            Json imu = Json::object();
            imu["valid"] = sensor_out->imu->valid;
            imu["sample_time_ns"] = sensor_out->imu->sample_time_ns;
            imu["accel_forward_mps2"] = sensor_out->imu->accel_forward_mps2;
            imu["accel_left_mps2"] = sensor_out->imu->accel_left_mps2;
            imu["accel_up_mps2"] = sensor_out->imu->accel_up_mps2;
            imu["gyro_yaw_radps"] = sensor_out->imu->gyro_yaw_radps;
            sensors["imu"] = std::move(imu);
        } else {
            sensors["imu"] = nullptr;
        }
        if (sensor_out->encoder.has_value()) {
            Json encoder = Json::object();
            encoder["valid"] = sensor_out->encoder->valid;
            encoder["sample_time_ns"] = sensor_out->encoder->sample_time_ns;
            encoder["left_ticks"] = sensor_out->encoder->left_ticks;
            encoder["right_ticks"] = sensor_out->encoder->right_ticks;
            encoder["left_distance_m"] = sensor_out->encoder->left_distance_m;
            encoder["right_distance_m"] = sensor_out->encoder->right_distance_m;
            encoder["left_speed_mps"] = sensor_out->encoder->left_speed_mps;
            encoder["right_speed_mps"] = sensor_out->encoder->right_speed_mps;
            sensors["encoder"] = std::move(encoder);
        } else {
            sensors["encoder"] = nullptr;
        }
        Json ranges = Json::array();
        for (auto const& sample : sensor_out->range_sensors) {
            Json item = Json::object();
            item["sensor_id"] = sample.sensor_id;
            item["kind"] = sample.kind == core::RangeSensorKind::kRadar ? "radar" : "tof";
            item["valid"] = sample.valid;
            item["sample_time_ns"] = sample.sample_time_ns;
            Json detections = Json::array();
            for (auto const& detection : sample.detections) {
                Json entry = Json::object();
                entry["range_m"] = detection.range_m;
                entry["bearing_rad"] = detection.bearing_rad;
                detections.push_back(std::move(entry));
            }
            item["detections"] = std::move(detections);
            ranges.push_back(std::move(item));
        }
        sensors["range_sensors"] = std::move(ranges);
        sensors["atmospheric_fog_enabled"] =
            config_.sensors.has_value() && config_.sensors->atmospheric_fog.enabled;
        sensors["atmospheric_fog_extinction_per_m"] =
            config_.sensors.has_value() ? config_.sensors->atmospheric_fog.extinction_per_m : 0.0;
        root["sensors"] = std::move(sensors);
    }
    root["collision_events_recorded"] = runtime().collision_event_count();
    root["entity_pair_collision_events_recorded"] = runtime().entity_pair_collision_event_count();
    root["collisions_calibrated"] = false;
    if (!runtime().collision_events().empty()) {
        const auto& collision = runtime().collision_events().back();
        Json entry = Json::object();
        entry["time_ns"] = collision.time_ns;
        entry["entity_id"] = collision.entity_id;
        entry["layer"] = collision.layer == core::WorldLayer::kPhysical ? "physical" : "virtual";
        entry["interaction"] =
            collision.interaction == core::InteractionKind::kPhysical ? "physical" : "virtual_task";
        entry["penetration_m"] = collision.penetration_m;
        entry["vehicle_x_m"] = collision.vehicle_position_m.x;
        entry["vehicle_y_m"] = collision.vehicle_position_m.y;
        entry["entity_x_m"] = collision.entity_position_m.x;
        entry["entity_y_m"] = collision.entity_position_m.y;
        root["latest_collision"] = std::move(entry);
    } else {
        root["latest_collision"] = nullptr;
    }
    root["localization_calibrated"] = false;
    root["virtual_task_pose_source"] =
        config_.virtual_task_pose_source == core::VirtualTaskPoseSource::kVirtualObservedPose
            ? "virtual_observed_pose"
            : "virtual_ground_truth";
    root["localization_pose_policy"] =
        config_.localization_pose_policy == core::LocalizationPosePolicy::kGroundTruthFallback
            ? "ground_truth_fallback"
        : config_.localization_pose_policy == core::LocalizationPosePolicy::kInvalidDisplay
            ? "invalid_display"
        : config_.localization_pose_policy == core::LocalizationPosePolicy::kInitialPose
            ? "initial_pose"
            : "hold_last";
    {
        const auto& vpose = snapshot->virtual_world.vehicle_pose;
        root["virtual_pose_contract"] = {
            {"ground_truth",
             {{"x_m", vpose.ground_truth_pose.x_m},
              {"y_m", vpose.ground_truth_pose.y_m},
              {"yaw_rad", vpose.ground_truth_pose.yaw_rad}}},
            {"has_observed", vpose.has_observed_pose},
            {"observed_valid", vpose.observed_valid},
            {"observed",
             {{"x_m", vpose.observed_pose.x_m},
              {"y_m", vpose.observed_pose.y_m},
              {"yaw_rad", vpose.observed_pose.yaw_rad}}},
            {"observed_sample_time_ns", vpose.observed_sample_time_ns},
            {"observed_source_time_ns", vpose.observed_source_time_ns}};
    }
    if (const auto* localization = runtime().latest_localization(); localization != nullptr) {
        Json entry = Json::object();
        entry["valid"] = localization->valid;
        entry["sample_time_ns"] = localization->sample_time_ns;
        entry["source_time_ns"] = localization->source_time_ns;
        entry["x_m"] = localization->x_m;
        entry["y_m"] = localization->y_m;
        entry["yaw_rad"] = localization->yaw_rad;
        root["localization"] = std::move(entry);
    } else {
        root["localization"] = nullptr;
    }
    if (const auto* fused = runtime().latest_fused_localization(); fused != nullptr) {
        root["fused_localization"] = {{"valid", fused->valid},
                                      {"time_ns", fused->time_ns},
                                      {"x_m", fused->x_m},
                                      {"y_m", fused->y_m},
                                      {"yaw_rad", fused->yaw_rad},
                                      {"dead_reckoning_only", fused->dead_reckoning_only},
                                      {"localization_applied", fused->localization_applied},
                                      {"correction_x_m", fused->correction_x_m},
                                      {"correction_y_m", fused->correction_y_m},
                                      {"correction_yaw_rad", fused->correction_yaw_rad},
                                      {"speed_mps", fused->speed_mps},
                                      {"yaw_rate_radps", fused->yaw_rate_radps},
                                      {"uncalibrated", true}};
    } else {
        root["fused_localization"] = nullptr;
    }
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
