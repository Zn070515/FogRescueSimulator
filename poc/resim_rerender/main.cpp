// Offline deterministic re-simulation + arbitrary-view PNG re-render tool.
// Executes a saved experiment (deterministic synchronous, recorded frame
// inputs) with the selected algorithm and renders requested views at requested
// simulation times from the reconstructed WorldSnapshots. Uses Virtual Ground
// Truth vehicle pose for competition/vehicle cameras (does not replay
// localization noise); outputs are experimental/uncalibrated evidence.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/algorithms/onnx_model_algorithm.hpp"
#include "fogrescue/algorithms/tflite_model_algorithm.hpp"
#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/fog.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/render_model.hpp"
#include "fogrescue/core/resimulation.hpp"
#include "fogrescue/core/screen_camera.hpp"
#include "fogrescue/core/sha256.hpp"
#include "fogrescue/core/vehicle_camera.hpp"
#include "fogrescue/render/observation_source.hpp"
#include "fogrescue/render/renderer.hpp"

namespace {

using Json = nlohmann::json;
using fogrescue::core::IAlgorithm;
using fogrescue::core::ResimulationAlgorithmIdentity;
using fogrescue::core::ResimulationOptions;
using fogrescue::core::ResimulationPlan;
using fogrescue::core::ResimulationResult;
using fogrescue::core::TimeNs;
using fogrescue::core::WorldSnapshot;
using fogrescue::render::RendererConfig;

struct Args
{
    std::filesystem::path experiment_path;
    std::uint64_t generation = 0;
    std::filesystem::path out_dir;
    std::vector<std::string> views;
    std::vector<TimeNs> times_ns;
    std::map<std::string, std::string, std::less<>> qr_assets;
    std::string algorithm = "demo";
    std::filesystem::path plugin_path;
    std::string model_backend;
    std::filesystem::path model_profile_path;
    std::filesystem::path model_path;
    std::filesystem::path runtime_library_path;
    bool closed_loop = false;
};

struct BuiltAlgorithm
{
    std::unique_ptr<IAlgorithm> algorithm;
    std::string label;
    ResimulationAlgorithmIdentity identity;
};

auto parse_u64(std::string const& text, char const* what) -> std::uint64_t
{
    std::size_t consumed = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &consumed, 10);
    } catch (std::exception const&) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    if (consumed != text.size()) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    return static_cast<std::uint64_t>(value);
}

auto parse_double(std::string const& text, char const* what) -> double
{
    std::size_t consumed = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &consumed);
    } catch (std::exception const&) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    if (consumed != text.size() || !std::isfinite(value)) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    return value;
}

auto split_csv(std::string const& text) -> std::vector<std::string>
{
    std::vector<std::string> values;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto comma = text.find(',', start);
        const std::string item =
            comma == std::string::npos ? text.substr(start) : text.substr(start, comma - start);
        if (!item.empty()) {
            values.push_back(item);
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1U;
    }
    return values;
}

auto view_kind_from_name(std::string const& name) -> fogrescue::core::ViewKind
{
    if (name == "developer") {
        return fogrescue::core::ViewKind::kDeveloper;
    }
    if (name == "referee") {
        return fogrescue::core::ViewKind::kReferee;
    }
    if (name == "competition" || name == "competition_display") {
        return fogrescue::core::ViewKind::kCompetitionDisplay;
    }
    if (name == "vehicle" || name == "vehicle_camera") {
        return fogrescue::core::ViewKind::kVehicleCamera;
    }
    throw std::invalid_argument("unknown view '" + name +
                                "' (expected developer, referee, competition, vehicle)");
}

auto parse_args(int argc, char** argv) -> Args
{
    Args args;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value_of = [&](char const* prefix) -> std::string {
            return arg.substr(std::string(prefix).size());
        };
        if (arg == "--closed-loop") {
            args.closed_loop = true;
        } else if (arg.rfind("--generation=", 0) == 0) {
            args.generation = parse_u64(value_of("--generation="), "generation");
        } else if (arg.rfind("--out-dir=", 0) == 0) {
            args.out_dir = value_of("--out-dir=");
        } else if (arg.rfind("--time-ms=", 0) == 0) {
            for (auto const& item : split_csv(value_of("--time-ms="))) {
                const double ms = parse_double(item, "time-ms");
                if (ms < 0.0) {
                    throw std::invalid_argument("--time-ms values must be non-negative");
                }
                const double ns_double = ms * 1.0e6;
                if (!std::isfinite(ns_double) ||
                    ns_double > static_cast<double>(std::numeric_limits<TimeNs>::max())) {
                    throw std::invalid_argument("--time-ms value overflows nanoseconds");
                }
                args.times_ns.push_back(static_cast<TimeNs>(std::llround(ns_double)));
            }
        } else if (arg.rfind("--view=", 0) == 0) {
            for (auto const& item : split_csv(value_of("--view="))) {
                std::string normalized = item;
                // Validate by mapping; keep canonical user-facing names.
                (void)view_kind_from_name(normalized);
                if (normalized == "competition_display") {
                    normalized = "competition";
                }
                if (normalized == "vehicle_camera") {
                    normalized = "vehicle";
                }
                if (std::find(args.views.begin(), args.views.end(), normalized) ==
                    args.views.end()) {
                    args.views.push_back(std::move(normalized));
                }
            }
        } else if (arg.rfind("--algorithm=", 0) == 0) {
            args.algorithm = value_of("--algorithm=");
            if (args.algorithm != "demo" && args.algorithm != "plugin" &&
                args.algorithm != "model") {
                throw std::invalid_argument("--algorithm must be demo, plugin or model");
            }
        } else if (arg.rfind("--plugin=", 0) == 0) {
            args.plugin_path = value_of("--plugin=");
        } else if (arg.rfind("--model-backend=", 0) == 0) {
            args.model_backend = value_of("--model-backend=");
        } else if (arg.rfind("--model-profile=", 0) == 0) {
            args.model_profile_path = value_of("--model-profile=");
        } else if (arg.rfind("--model-path=", 0) == 0) {
            args.model_path = value_of("--model-path=");
        } else if (arg.rfind("--runtime-library=", 0) == 0) {
            args.runtime_library_path = value_of("--runtime-library=");
        } else if (!arg.empty() && arg[0] == '-') {
            throw std::invalid_argument("unknown option: " + arg);
        } else {
            const auto equals = arg.find('=');
            if (equals == std::string::npos) {
                if (args.experiment_path.empty()) {
                    args.experiment_path = arg;
                } else {
                    throw std::invalid_argument("unexpected positional argument: " + arg);
                }
            } else {
                if (equals == 0U || equals + 1U >= arg.size()) {
                    throw std::invalid_argument("expected label=qr.png argument, got: " + arg);
                }
                args.qr_assets[arg.substr(0, equals)] = arg.substr(equals + 1U);
            }
        }
    }
    if (args.experiment_path.empty() || args.out_dir.empty() ||
        (!args.closed_loop && (args.times_ns.empty() || args.views.empty()))) {
        throw std::invalid_argument(
            "usage: fogrescue_rerender <experiment.json> --out-dir=<dir> "
            "--time-ms=T[,T...] --view=developer|referee|competition|vehicle[,...] "
            "[--generation=N] [--closed-loop] "
            "[--algorithm=demo|plugin|model] [--plugin=<lib>] "
            "[--model-backend=onnx|tflite --model-profile=<json> --model-path=<model> "
            "--runtime-library=<lib>] [label=qr.png ...]");
    }
    std::sort(args.times_ns.begin(), args.times_ns.end());
    args.times_ns.erase(std::unique(args.times_ns.begin(), args.times_ns.end()),
                        args.times_ns.end());
    return args;
}

auto json_object_or(Json const& parent, char const* key) -> Json
{
    if (!parent.is_object()) {
        return Json::object();
    }
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_object()) {
        return Json::object();
    }
    return *it;
}

auto json_string_or(Json const& object, char const* key, std::string const& fallback) -> std::string
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return fallback;
    }
    return it->get<std::string>();
}

auto json_bool_or(Json const& object, char const* key, bool fallback) -> bool
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_boolean()) {
        return fallback;
    }
    return it->get<bool>();
}

auto json_double_or(Json const& object, char const* key, double fallback) -> double
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    const double value = it->get<double>();
    return std::isfinite(value) ? value : fallback;
}

auto json_i64_or(Json const& object, char const* key, std::int64_t fallback) -> std::int64_t
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    if (it->is_number_unsigned()) {
        const auto value = it->get<std::uint64_t>();
        if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return fallback;
        }
        return static_cast<std::int64_t>(value);
    }
    if (it->is_number_integer()) {
        return it->get<std::int64_t>();
    }
    return fallback;
}

auto parse_rgb_or(Json const& value, std::array<std::uint8_t, 3> fallback)
    -> std::array<std::uint8_t, 3>
{
    if (!value.is_array() || value.size() != 3U) {
        return fallback;
    }
    std::array<std::uint8_t, 3> rgb{};
    for (std::size_t i = 0; i < 3U; ++i) {
        if (!value[i].is_number()) {
            return fallback;
        }
        const double channel = value[i].get<double>();
        if (!std::isfinite(channel) || channel < 0.0 || channel > 255.0) {
            return fallback;
        }
        rgb[i] = static_cast<std::uint8_t>(std::lround(channel));
    }
    return rgb;
}

auto build_demo_config(ResimulationPlan const& plan) -> fogrescue::algorithms::DemoVisionConfig
{
    fogrescue::algorithms::DemoVisionConfig config;
    const Json metadata =
        Json::parse(plan.workbench_config.metadata.algorithm_config_json, nullptr, false);
    if (metadata.is_discarded() || !metadata.is_object() || !metadata.contains("demo_vision") ||
        !metadata.at("demo_vision").is_object()) {
        return config;
    }
    const Json demo = metadata.at("demo_vision");
    config.cruise_speed_mps = json_double_or(demo, "cruise_speed_mps", config.cruise_speed_mps);
    config.slowed_speed_mps = json_double_or(demo, "slowed_speed_mps", config.slowed_speed_mps);
    config.steering_gain_rad = json_double_or(demo, "steering_gain_rad", config.steering_gain_rad);
    config.red_area_threshold =
        json_double_or(demo, "red_area_threshold", config.red_area_threshold);
    config.min_road_brightness =
        json_double_or(demo, "min_road_brightness", config.min_road_brightness);
    config.stop_when_road_lost =
        json_bool_or(demo, "stop_when_road_lost", config.stop_when_road_lost);
    return config;
}

auto append_asset(ResimulationAlgorithmIdentity& identity, std::string const& role,
                  std::filesystem::path const& path) -> void
{
    if (path.empty() || !std::filesystem::is_regular_file(path)) {
        return;
    }
    std::error_code size_error;
    const std::uint64_t size = std::filesystem::file_size(path, size_error);
    const auto sha = fogrescue::core::sha256_file_hex(path);
    if (size_error || !sha.has_value()) {
        throw std::runtime_error("failed to fingerprint rerender asset: " + path.string());
    }
    fogrescue::core::WorkbenchAssetFingerprint asset;
    asset.role = role;
    asset.file = path.filename().string();
    asset.size_bytes = size;
    asset.sha256 = *sha;
    identity.assets.push_back(std::move(asset));
}

auto build_algorithm(Args const& args, ResimulationPlan const& plan) -> BuiltAlgorithm
{
    BuiltAlgorithm built;
    built.identity.algorithm_version = "resim-rerender";
    if (args.algorithm == "demo") {
        built.algorithm =
            std::make_unique<fogrescue::algorithms::DemoVisionAlgorithm>(build_demo_config(plan));
        built.label = "DemoVisionAlgorithm";
        built.identity.algorithm_id = built.label;
        built.identity.model_id = "none";
        built.identity.algorithm_config_json = plan.workbench_config.metadata.algorithm_config_json;
        return built;
    }
    if (args.algorithm == "plugin") {
        if (args.plugin_path.empty()) {
            throw std::invalid_argument("--algorithm=plugin requires --plugin=<shared-library>");
        }
        built.algorithm = std::make_unique<fogrescue::core::DynamicAlgorithm>(args.plugin_path);
        built.label = "plugin:" + args.plugin_path.filename().string();
        built.identity.algorithm_id = built.label;
        built.identity.model_id = "none";
        built.identity.algorithm_config_json = "{}";
        append_asset(built.identity, "algorithm_plugin", args.plugin_path);
        return built;
    }
    if (args.model_backend.empty() || args.model_profile_path.empty() || args.model_path.empty() ||
        args.runtime_library_path.empty()) {
        throw std::invalid_argument(
            "--algorithm=model requires --model-backend, --model-profile, --model-path and "
            "--runtime-library");
    }
    const fogrescue::core::ModelProfile profile =
        fogrescue::core::load_model_profile_from_file(args.model_profile_path.string());
    if (args.model_backend == "onnx") {
        built.algorithm = std::make_unique<fogrescue::algorithms::OnnxModelAlgorithm>(
            profile, args.runtime_library_path, args.model_path);
    } else if (args.model_backend == "tflite") {
        built.algorithm = std::make_unique<fogrescue::algorithms::TfliteModelAlgorithm>(
            profile, args.runtime_library_path, args.model_path);
    } else {
        throw std::invalid_argument("--model-backend must be onnx or tflite");
    }
    built.label = "model:" + profile.id;
    built.identity.algorithm_id = built.label;
    built.identity.model_id = profile.id;
    built.identity.algorithm_config_json = "{}";
    append_asset(built.identity, "model_profile", args.model_profile_path);
    append_asset(built.identity, "model", args.model_path);
    append_asset(built.identity, "model_runtime", args.runtime_library_path);
    return built;
}

auto build_renderer_config(ResimulationPlan const& plan,
                           std::map<std::string, std::string, std::less<>> const& qr_assets,
                           bool formal_closed_loop = false) -> RendererConfig
{
    const auto& scene_ptr = plan.workbench_config.runtime.session.scene;
    if (!scene_ptr) {
        throw std::runtime_error("resimulation plan has no scene");
    }
    const fogrescue::core::SceneDefinition& scene = *scene_ptr;
    const double arena_w = scene.arena_width_m > 0.0 ? scene.arena_width_m : 3.2;
    const double arena_h = scene.arena_height_m > 0.0 ? scene.arena_height_m : 2.4;
    const double span = std::max(arena_w, arena_h);
    RendererConfig config;
    config.use_existing_window = false;
    config.developer_camera = fogrescue::core::CameraPose::look_at(
        fogrescue::core::Vec3{arena_w * 0.0625, arena_h * 0.5, span * 0.85},
        fogrescue::core::Vec3{arena_w * 0.6, arena_h * 0.5, 0.2},
        fogrescue::core::Vec3{0.0, 0.0, 1.0});
    config.referee_camera = fogrescue::core::CameraPose::look_at(
        fogrescue::core::Vec3{arena_w * 0.5, arena_h + span * 0.4, span * 1.1},
        fogrescue::core::Vec3{arena_w * 0.5, arena_h * 0.5, 0.0},
        fogrescue::core::Vec3{0.0, 0.0, 1.0});

    const Json meta =
        Json::parse(plan.workbench_config.metadata.renderer_config_json, nullptr, false);
    const Json renderer = meta.is_discarded() ? Json::object() : meta;
    const int view_w = static_cast<int>(json_i64_or(renderer, "view_width", 720));
    const int view_h = static_cast<int>(json_i64_or(renderer, "view_height", 540));
    if (view_w > 0 && view_h > 0) {
        config.view_width = view_w;
        config.view_height = view_h;
    }
    config.vertical_fov_deg = json_double_or(renderer, "vertical_fov_deg", 60.0);

    const Json display = json_object_or(renderer, "display");
    const int display_w = static_cast<int>(json_i64_or(display, "width", 960));
    const int display_h = static_cast<int>(json_i64_or(display, "height", 720));
    if (display_w > 0 && display_h > 0) {
        config.display.width = display_w;
        config.display.height = display_h;
    }
    config.display.refresh_interval_ns = static_cast<fogrescue::core::DurationNs>(
        json_i64_or(display, "refresh_interval_ns", 20'000'000));
    config.display.refresh_phase_ns =
        static_cast<TimeNs>(json_i64_or(display, "refresh_phase_ns", 0));
    config.display.fit = json_string_or(display, "fit", "contain") == "fill"
                             ? fogrescue::core::DisplayFitMode::kFill
                             : fogrescue::core::DisplayFitMode::kContain;
    const Json dual = json_object_or(display, "dual_view");
    config.display.dual_view.enabled = json_bool_or(dual, "enabled", false);
    const std::string corner = json_string_or(dual, "corner", "tr");
    if (corner == "tl") {
        config.display.dual_view.corner = fogrescue::core::DualViewCorner::kTopLeft;
    } else if (corner == "tr") {
        config.display.dual_view.corner = fogrescue::core::DualViewCorner::kTopRight;
    } else if (corner == "bl") {
        config.display.dual_view.corner = fogrescue::core::DualViewCorner::kBottomLeft;
    } else if (corner == "br") {
        config.display.dual_view.corner = fogrescue::core::DualViewCorner::kBottomRight;
    } else {
        throw std::runtime_error("manifest display.dual_view.corner is invalid");
    }
    config.display.dual_view.inset_fraction = json_double_or(dual, "inset_fraction", 0.30);
    config.display.dual_view.margin_fraction = json_double_or(dual, "margin_fraction", 0.02);
    config.display.dual_view.border_px = static_cast<int>(json_i64_or(dual, "border_px", 2));
    if (config.display.dual_view.enabled) {
        config.dual_view_camera = config.referee_camera;
    }

    const Json camera = json_object_or(renderer, "vehicle_camera");
    config.vehicle_camera.offset_forward_m =
        json_double_or(camera, "offset_forward_m", config.vehicle_camera.offset_forward_m);
    config.vehicle_camera.offset_left_m =
        json_double_or(camera, "offset_left_m", config.vehicle_camera.offset_left_m);
    config.vehicle_camera.camera_height_m =
        json_double_or(camera, "camera_height_m", config.vehicle_camera.camera_height_m);
    config.vehicle_camera.look_ahead_m =
        json_double_or(camera, "look_ahead_m", config.vehicle_camera.look_ahead_m);
    config.vehicle_camera.look_height_m =
        json_double_or(camera, "look_height_m", config.vehicle_camera.look_height_m);

    const Json capture = json_object_or(renderer, "capture");
    const int capture_w = static_cast<int>(json_i64_or(capture, "width", config.capture.width));
    const int capture_h = static_cast<int>(json_i64_or(capture, "height", config.capture.height));
    if (capture_w > 0 && capture_h > 0) {
        config.capture.width = capture_w;
        config.capture.height = capture_h;
    }
    config.capture.exposure_ns =
        static_cast<TimeNs>(json_i64_or(capture, "exposure_ns", config.capture.exposure_ns));
    config.capture.reference_exposure_ns = static_cast<TimeNs>(
        json_i64_or(capture, "reference_exposure_ns", config.capture.reference_exposure_ns));
    config.capture.line_time_ns =
        static_cast<TimeNs>(json_i64_or(capture, "line_time_ns", config.capture.line_time_ns));
    config.capture.k1 = json_double_or(capture, "k1", config.capture.k1);
    config.capture.k2 = json_double_or(capture, "k2", config.capture.k2);

    const Json fog = json_object_or(renderer, "fog");
    config.fog.density_per_m = json_double_or(fog, "density_per_m", config.fog.density_per_m);
    if (fog.contains("fog_color_rgb")) {
        config.fog.fog_color_rgb = parse_rgb_or(fog.at("fog_color_rgb"), config.fog.fog_color_rgb);
    }
    config.fog.fully_obscured_transmittance = json_double_or(
        fog, "fully_obscured_transmittance", config.fog.fully_obscured_transmittance);
    config.fog.max_path_m = json_double_or(fog, "max_path_m", config.fog.max_path_m);
    for (auto const& item : json_object_or(fog, "zone_density_overrides").items()) {
        if (item.value().is_number()) {
            const double density = item.value().get<double>();
            if (std::isfinite(density)) {
                config.fog.zone_density_overrides[item.key()] = density;
            }
        }
    }

    if (formal_closed_loop) {
        // Formal closed-loop observation chain: use the manifest's recorded
        // localization/display/capture settings instead of forcing GT pose.
        config.use_measured_vehicle_pose =
            json_bool_or(renderer, "use_measured_vehicle_pose", false);
        const Json pose_transform = json_object_or(renderer, "vehicle_pose_transform");
        config.vehicle_pose_transform.scale = json_double_or(pose_transform, "scale", 1.0);
        config.vehicle_pose_transform.yaw_rad = json_double_or(pose_transform, "yaw_rad", 0.0);
        config.vehicle_pose_transform.offset_x_m =
            json_double_or(pose_transform, "offset_x_m", 0.0);
        config.vehicle_pose_transform.offset_y_m =
            json_double_or(pose_transform, "offset_y_m", 0.0);
        const std::string policy =
            json_string_or(renderer, "localization_pose_policy", "hold_last");
        if (policy == "initial_pose") {
            config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kInitialPose;
        } else if (policy == "invalid_display") {
            config.localization_pose_policy =
                fogrescue::core::LocalizationPosePolicy::kInvalidDisplay;
        } else if (policy == "ground_truth_fallback") {
            config.localization_pose_policy =
                fogrescue::core::LocalizationPosePolicy::kGroundTruthFallback;
        } else {
            config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kHoldLast;
        }
        const Json initial_pose = json_object_or(renderer, "initial_virtual_vehicle_pose");
        config.initial_vehicle_pose.x_m = json_double_or(initial_pose, "x_m", 0.0);
        config.initial_vehicle_pose.y_m = json_double_or(initial_pose, "y_m", 0.0);
        config.initial_vehicle_pose.yaw_rad = json_double_or(initial_pose, "yaw_rad", 0.0);
    } else {
        // Offline re-render uses Virtual Ground Truth pose recorded per snapshot;
        // it does not replay localization noise/dropout policies.
        config.use_measured_vehicle_pose = true;
        config.vehicle_pose_transform = {};
    }
    config.qr_assets = qr_assets;
    for (auto const& entity : scene.entities) {
        if (entity.kind == fogrescue::core::EntityKind::kQrMarker &&
            qr_assets.find(entity.label) == qr_assets.end()) {
            throw std::runtime_error("missing QR asset for entity '" + entity.id + "' label '" +
                                     entity.label + "' (pass label=qr.png)");
        }
    }
    return config;
}

void write_report(std::filesystem::path const& path, Json const& report)
{
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("failed to open report file: " + path.string());
    }
    out << report.dump(2) << '\n';
    if (!out) {
        throw std::runtime_error("failed to write report file: " + path.string());
    }
}

}  // namespace

int main(int argc, char** argv)
{
    Args args;
    try {
        args = parse_args(argc, argv);
    } catch (std::exception const& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    try {
        ResimulationOptions options;
        options.experiment_path = args.experiment_path;
        options.generation = args.generation;
        options.mode = args.closed_loop ? fogrescue::core::ResimulationMode::kClosedLoop
                                        : fogrescue::core::ResimulationMode::kFixedInput;
        const ResimulationPlan plan = fogrescue::core::load_resimulation_plan(options);
        RendererConfig renderer_config =
            build_renderer_config(plan, args.qr_assets, args.closed_loop);
        BuiltAlgorithm built = build_algorithm(args, plan);

        struct CapturedSnapshot
        {
            TimeNs time_ns = 0;
            WorldSnapshot snapshot;
        };
        std::vector<CapturedSnapshot> captured(args.times_ns.size());
        std::size_t next_pending = 0;
        WorldSnapshot previous_snapshot;
        TimeNs previous_time = 0;
        bool has_previous = false;
        const auto capture_observer = [&](TimeNs time_ns, WorldSnapshot const& snapshot) {
            while (next_pending < args.times_ns.size() && args.times_ns[next_pending] < time_ns) {
                if (has_previous) {
                    captured[next_pending] = CapturedSnapshot{previous_time, previous_snapshot};
                } else {
                    captured[next_pending] = CapturedSnapshot{time_ns, snapshot};
                }
                ++next_pending;
            }
            previous_time = time_ns;
            previous_snapshot = snapshot;
            has_previous = true;
        };

        std::unique_ptr<fogrescue::render::WorldRenderer> closed_loop_renderer;
        std::unique_ptr<fogrescue::render::RenderObservationSource> observation_source;
        std::vector<Json> generated_frames;
        ResimulationResult result;
        if (args.closed_loop) {
            closed_loop_renderer =
                std::make_unique<fogrescue::render::WorldRenderer>(renderer_config);
            const Json meta =
                Json::parse(plan.workbench_config.metadata.renderer_config_json, nullptr, false);
            const Json renderer_json = meta.is_discarded() ? Json::object() : meta;
            const Json observation_json = json_object_or(renderer_json, "observation_source");
            fogrescue::render::RenderObservationSourceConfig source_config;
            source_config.mode =
                json_string_or(observation_json, "mode", "screen_capture") == "virtual_camera"
                    ? fogrescue::render::ObservationChainMode::kVirtualCamera
                    : fogrescue::render::ObservationChainMode::kScreenCapture;
            source_config.capture_period_ns = static_cast<fogrescue::core::DurationNs>(
                json_i64_or(observation_json, "capture_period_ns", 20'000'000));
            // Align the observation source schedule to the selected generation
            // start: a reset generation may begin later than t=0 and has no
            // causal snapshot before plan.start_time_ns. The capture phase is
            // the first planned capture at/after the generation start.
            source_config.start_time_ns = plan.start_time_ns;
            source_config.capture_phase_ns = 0;
            if (!plan.closed_loop_capture_times_ns.empty() && source_config.capture_period_ns > 0) {
                const TimeNs first_capture = plan.closed_loop_capture_times_ns.front();
                const TimeNs offset = first_capture - plan.start_time_ns;
                if (offset >= 0 && offset < source_config.capture_period_ns) {
                    source_config.capture_phase_ns =
                        static_cast<fogrescue::core::DurationNs>(offset);
                } else {
                    source_config.start_time_ns = first_capture;
                    source_config.capture_phase_ns = 0;
                }
            } else {
                source_config.capture_phase_ns = static_cast<fogrescue::core::DurationNs>(
                    json_i64_or(observation_json, "capture_phase_ns", 0));
            }
            if (plan.end_time_ns < std::numeric_limits<TimeNs>::max()) {
                source_config.stop_time_ns = plan.end_time_ns + 1;
            }
            observation_source = std::make_unique<fogrescue::render::RenderObservationSource>(
                *closed_loop_renderer, source_config);
            TimeNs last_measured_pose_time = std::numeric_limits<TimeNs>::min();
            const auto step_provider = [&](TimeNs now_ns, WorldSnapshot const& snapshot,
                                           std::uint64_t generation) {
                const auto& pose_contract = snapshot->virtual_world.vehicle_pose;
                if (pose_contract.has_observed_pose &&
                    pose_contract.observed_sample_time_ns != last_measured_pose_time) {
                    closed_loop_renderer->record_measured_vehicle_pose(
                        pose_contract.observed_sample_time_ns, pose_contract.observed_pose,
                        pose_contract.observed_valid);
                    last_measured_pose_time = pose_contract.observed_sample_time_ns;
                }
                std::vector<fogrescue::core::Frame> frames =
                    observation_source->advance(snapshot, now_ns, generation);
                for (const auto& frame : frames) {
                    generated_frames.push_back(
                        Json{{"frame_id", frame.frame_id()},
                             {"generation", frame.session_generation()},
                             {"capture_time_ns", frame.capture_time_ns()},
                             {"delivery_time_ns", frame.delivery_time_ns()},
                             {"width", frame.width()},
                             {"height", frame.height()},
                             {"source",
                              frame.source() == fogrescue::core::ObservationSource::kVirtualCamera
                                  ? "virtual_camera"
                                  : "screen_capture"}});
                }
                return frames;
            };
            result = fogrescue::core::run_resimulation(plan, *built.algorithm, built.identity,
                                                       capture_observer, {}, step_provider);
        } else {
            result = fogrescue::core::run_resimulation(plan, *built.algorithm, built.identity,
                                                       capture_observer);
        }
        if (!result.ok) {
            std::cerr << "re-render resimulation failed: " << result.error << '\n';
            return 1;
        }
        while (next_pending < args.times_ns.size()) {
            if (has_previous) {
                captured[next_pending] = CapturedSnapshot{previous_time, previous_snapshot};
            }
            ++next_pending;
        }

        std::filesystem::create_directories(args.out_dir);
        if (!closed_loop_renderer) {
            closed_loop_renderer =
                std::make_unique<fogrescue::render::WorldRenderer>(renderer_config);
        }
        fogrescue::render::WorldRenderer& renderer = *closed_loop_renderer;
        Json report = Json::object();
        report["experiment"] = args.experiment_path.filename().string();
        report["algorithm"] = built.label;
        report["mode"] = args.closed_loop ? "closed_loop" : "fixed_input";
        report["closed_loop"] = args.closed_loop;
        report["original_generation"] = result.original_generation;
        report["matches_original"] = result.matches_original;
        report["pose_source"] =
            args.closed_loop ? "formal_observation_source_chain" : "virtual_ground_truth";
        report["optics_calibrated"] = false;
        report["vehicle_calibrated"] = false;
        report["resimulation_warnings"] = result.warnings;
        report["frames_submitted"] = result.frames_submitted;
        if (args.closed_loop) {
            report["generated_frames"] = generated_frames;
            report["observation_source_frames_generated"] =
                observation_source != nullptr ? observation_source->frames_generated() : 0U;
        }
        Json renders = Json::array();
        TimeNs last_recorded_pose_time = -1;
        std::uint64_t render_frame_id = 1;
        for (std::size_t i = 0; i < args.times_ns.size(); ++i) {
            if (captured[i].snapshot == nullptr) {
                throw std::runtime_error("missing reconstructed snapshot");
            }
            const WorldSnapshot& snapshot = captured[i].snapshot;
            const TimeNs snapshot_time = snapshot->simulation_time_ns;
            if (!args.closed_loop && snapshot_time != last_recorded_pose_time) {
                renderer.record_measured_vehicle_pose(
                    snapshot_time, snapshot->virtual_world.vehicle_pose.ground_truth_pose, true);
                last_recorded_pose_time = snapshot_time;
            }
            for (auto const& view_name : args.views) {
                const auto kind = view_kind_from_name(view_name);
                const auto image =
                    renderer.render_view(snapshot, kind, snapshot_time, render_frame_id++);
                const std::string file = view_name + "_" + std::to_string(i) + ".png";
                const auto output_path = args.out_dir / file;
                fogrescue::render::write_png(output_path, image);
                Json entry = Json::object();
                entry["view"] = view_name;
                entry["requested_time_ms"] = static_cast<double>(args.times_ns[i]) / 1.0e6;
                entry["snapshot_time_ms"] = static_cast<double>(snapshot_time) / 1.0e6;
                entry["width"] = image.width;
                entry["height"] = image.height;
                entry["file"] = file;
                entry["algorithm_input_allowed"] = image.algorithm_input_allowed;
                entry["optics_calibrated"] = image.optics_calibrated;
                renders.push_back(std::move(entry));
            }
        }
        report["renders"] = std::move(renders);
        const auto report_path = args.out_dir / "rerender_report.json";
        write_report(report_path, report);
        std::cout << "rerender status=ok algorithm=" << built.label
                  << " renders=" << report["renders"].size() << " out_dir=" << args.out_dir.string()
                  << " report=" << report_path.string() << '\n';
        return 0;
    } catch (std::exception const& error) {
        std::cerr << "rerender error: " << error.what() << '\n';
        return 1;
    }
}
