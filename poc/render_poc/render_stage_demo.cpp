// Render stage demo: renders the four required views plus a real captured
// observation frame from one immutable WorldSnapshot and exports PNGs +
// metadata. All optics/display parameters are experimental/uncalibrated.
//
// Usage:
//   fogrescue_render_stage_demo <scene_json> <out_dir> [label=qr.png ...] [--window=WxH]
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/render_model.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/world.hpp"
#include "fogrescue/render/renderer.hpp"
#include "nlohmann/json.hpp"

namespace {

using fogrescue::core::CameraPose;
using fogrescue::core::EntityKind;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SceneLoadError;
using fogrescue::core::Vec3;
using fogrescue::core::ViewKind;
using fogrescue::core::WorldSnapshot;
using fogrescue::core::WorldState;
using fogrescue::render::RenderedImage;
using fogrescue::render::RendererConfig;
using fogrescue::render::WorldRenderer;

struct CliOptions
{
    std::filesystem::path scene_path;
    std::filesystem::path out_dir;
    std::map<std::string, std::string, std::less<>> qr_assets;
    int window_width = 64;
    int window_height = 64;
    std::optional<double> fog_density;
    double pose_x_m = 0.15;
    double pose_y_m = 1.2;
    double pose_yaw_rad = 0.0;
    bool tear_demo = false;
};

auto parse_double(std::string const& text, char const* what) -> double
{
    std::size_t used = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &used);
    } catch (std::exception const&) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    if (used != text.size() || !std::isfinite(value)) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    return value;
}

void parse_pose(std::string const& value, CliOptions& options)
{
    const auto first = value.find(',');
    const auto second =
        first == std::string::npos ? std::string::npos : value.find(',', first + 1U);
    if (first == std::string::npos || second == std::string::npos ||
        value.find(',', second + 1U) != std::string::npos) {
        throw std::invalid_argument("expected --pose=x,y,yaw, got: " + value);
    }
    options.pose_x_m = parse_double(value.substr(0, first), "pose x");
    options.pose_y_m = parse_double(value.substr(first + 1U, second - first - 1U), "pose y");
    options.pose_yaw_rad = parse_double(value.substr(second + 1U), "pose yaw");
}

auto parse_window(std::string const& value, int& width, int& height) -> bool
{
    const auto split = value.find('x');
    if (split == std::string::npos) {
        return false;
    }
    try {
        width = std::stoi(value.substr(0, split));
        height = std::stoi(value.substr(split + 1U));
    } catch (std::exception const&) {
        return false;
    }
    return width > 0 && height > 0;
}

CliOptions parse_args(int argc, char** argv)
{
    if (argc < 3) {
        throw std::invalid_argument(
            "usage: fogrescue_render_stage_demo <scene_json> <out_dir> "
            "[label=qr.png ...] [--window=WxH]");
    }
    CliOptions options;
    options.scene_path = argv[1];
    options.out_dir = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg.rfind("--window=", 0) == 0) {
            if (!parse_window(arg.substr(9U), options.window_width, options.window_height)) {
                throw std::invalid_argument("invalid --window value: " + arg);
            }
            continue;
        }
        if (arg.rfind("--fog-density=", 0) == 0) {
            const std::string value = arg.substr(14U);
            const double density = parse_double(value, "--fog-density");
            if (density < 0.0) {
                throw std::invalid_argument("invalid --fog-density value: " + arg);
            }
            options.fog_density = density;
            continue;
        }
        if (arg.rfind("--pose=", 0) == 0) {
            parse_pose(arg.substr(7U), options);
            continue;
        }
        if (arg == "--tear-demo") {
            options.tear_demo = true;
            continue;
        }
        const auto equals = arg.find('=');
        if (equals == std::string::npos || equals == 0U || equals + 1U >= arg.size()) {
            throw std::invalid_argument("expected label=path QR asset argument, got: " + arg);
        }
        options.qr_assets[arg.substr(0, equals)] = arg.substr(equals + 1U);
    }
    return options;
}

nlohmann::json view_metadata(RenderedImage const& image, char const* name)
{
    nlohmann::json item = nlohmann::json::object();
    item["name"] = name;
    item["view"] = fogrescue::core::view_kind_name(image.view);
    item["width"] = image.width;
    item["height"] = image.height;
    item["pixel_format"] = "rgb8";
    item["world_time_ns"] = image.world_time_ns;
    item["debug_overlay"] = image.debug_overlay;
    item["algorithm_input_allowed"] = image.algorithm_input_allowed;
    item["optics_calibrated"] = image.optics_calibrated;
    item["frame_id"] = image.frame_id;
    return item;
}

}  // namespace

int main(int argc, char** argv)
{
    try {
        const CliOptions options = parse_args(argc, argv);
        std::filesystem::create_directories(options.out_dir);

        SceneDefinition scene;
        try {
            scene = fogrescue::core::load_scene_from_file(options.scene_path.string());
        } catch (SceneLoadError const& error) {
            std::cerr << "scene load error: " << error.what() << '\n';
            return 1;
        }

        nlohmann::json qr_labels = nlohmann::json::array();
        for (auto const& entity : scene.entities) {
            if (entity.kind == EntityKind::kQrMarker) {
                qr_labels.push_back(entity.label);
            }
        }

        RendererConfig config;
        config.view_width = 720;
        config.view_height = 540;
        config.vertical_fov_deg = 60.0;
        config.developer_camera =
            CameraPose::look_at(Vec3{0.2, 1.2, 2.4}, Vec3{1.9, 1.2, 0.2}, Vec3{0, 0, 1});
        config.referee_camera =
            CameraPose::look_at(Vec3{1.6, 3.2, 3.0}, Vec3{1.6, 1.2, 0.0}, Vec3{0, 0, 1});
        config.display.width = 960;
        config.display.height = 720;
        config.display.refresh_interval_ns = 16'666'667;
        config.display.refresh_phase_ns = 0;
        config.capture.width = 720;
        config.capture.height = 540;
        config.capture.exposure_ns = 10'000'000;
        config.capture.reference_exposure_ns = 10'000'000;
        config.capture.line_time_ns = 30'000;
        config.capture.k1 = 0.01;
        config.capture.k2 = -0.002;
        config.hidden_window_width = options.window_width;
        config.hidden_window_height = options.window_height;
        config.qr_assets = options.qr_assets;
        if (options.fog_density.has_value()) {
            config.fog.density_per_m = *options.fog_density;
        }

        auto state = std::make_shared<WorldState>();
        state->simulation_time_ns = 0;
        state->revision = 1;
        state->session_generation = 1;
        state->scene = std::make_shared<SceneDefinition>(scene);
        state->physical.vehicle_pose =
            fogrescue::core::Pose2D{options.pose_x_m, options.pose_y_m, options.pose_yaw_rad};
        const WorldSnapshot snapshot = state;

        WorldRenderer renderer(config);
        RenderedImage const developer = renderer.render_view(snapshot, ViewKind::kDeveloper, 0, 1);
        RenderedImage const referee = renderer.render_view(snapshot, ViewKind::kReferee, 0, 2);
        RenderedImage const vehicle_camera =
            renderer.render_view(snapshot, ViewKind::kVehicleCamera, 0, 3);
        RenderedImage const competition_display =
            renderer.render_view(snapshot, ViewKind::kCompetitionDisplay, 0, 4);
        renderer.refresh_display(snapshot, 0);
        if (options.tear_demo) {
            auto moved = std::make_shared<WorldState>(*state);
            moved->simulation_time_ns = 25'000'000;
            moved->revision = 2;
            moved->physical.vehicle_pose.x_m += 0.25;
            renderer.refresh_display(moved, 25'000'000);
        }
        const fogrescue::core::Frame captured = renderer.capture_observation(5, 1, 0);
        RenderedImage capture_camera;
        capture_camera.view = ViewKind::kCompetitionDisplay;
        capture_camera.width = captured.width();
        capture_camera.height = captured.height();
        capture_camera.pixels.assign(captured.data(), captured.data() + captured.byte_size());
        capture_camera.algorithm_input_allowed = true;
        capture_camera.optics_calibrated = false;

        fogrescue::render::write_png(options.out_dir / "developer.png", developer);
        fogrescue::render::write_png(options.out_dir / "referee.png", referee);
        fogrescue::render::write_png(options.out_dir / "competition_display.png",
                                     competition_display);
        fogrescue::render::write_png(options.out_dir / "vehicle_camera.png", vehicle_camera);
        fogrescue::render::write_png(options.out_dir / "capture_camera.png", capture_camera);

        nlohmann::json metadata = nlohmann::json::object();
        metadata["scene_id"] = scene.id;
        metadata["scene_status"] = scene.status;
        metadata["optics_calibrated"] = false;
        metadata["qr_labels"] = qr_labels;
        metadata["views"] = nlohmann::json::array(
            {view_metadata(developer, "developer"), view_metadata(referee, "referee"),
             view_metadata(competition_display, "competition_display"),
             view_metadata(vehicle_camera, "vehicle_camera")});
        nlohmann::json capture_json = nlohmann::json::object();
        capture_json["name"] = "capture_camera";
        capture_json["source"] =
            captured.source() == fogrescue::core::ObservationSource::kScreenCapture
                ? "screen_capture"
                : "virtual_camera";
        capture_json["tear_demo"] = options.tear_demo;
        if (options.tear_demo) {
            capture_json["second_refresh_time_ns"] = 25'000'000;
            capture_json["expected_tear_row"] = static_cast<int>(
                (25'000'000 - config.capture.exposure_ns) / config.capture.line_time_ns);
        }
        capture_json["width"] = capture_camera.width;
        capture_json["height"] = capture_camera.height;
        capture_json["exposure_start_ns"] = 0;
        capture_json["display_width"] = config.display.width;
        capture_json["display_height"] = config.display.height;
        capture_json["display_refresh_interval_ns"] = config.display.refresh_interval_ns;
        capture_json["exposure_ns"] = config.capture.exposure_ns;
        capture_json["line_time_ns"] = config.capture.line_time_ns;
        capture_json["k1"] = config.capture.k1;
        capture_json["k2"] = config.capture.k2;
        capture_json["optics_calibrated"] = false;
        metadata["capture"] = std::move(capture_json);
        nlohmann::json renderer_json = nlohmann::json::object();
        renderer_json["view_width"] = config.view_width;
        renderer_json["view_height"] = config.view_height;
        renderer_json["vertical_fov_deg"] = config.vertical_fov_deg;
        renderer_json["hidden_window_width"] = config.hidden_window_width;
        renderer_json["hidden_window_height"] = config.hidden_window_height;
        renderer_json["optics_calibrated"] = false;
        metadata["renderer"] = std::move(renderer_json);
        nlohmann::json fog_json = nlohmann::json::object();
        fog_json["density_per_m"] = config.fog.density_per_m;
        fog_json["fully_obscured_transmittance"] = config.fog.fully_obscured_transmittance;
        fog_json["max_path_m"] = config.fog.max_path_m;
        fog_json["fog_color_rgb"] =
            nlohmann::json::array({config.fog.fog_color_rgb[0], config.fog.fog_color_rgb[1],
                                   config.fog.fog_color_rgb[2]});
        fog_json["calibrated"] = false;
        metadata["fog"] = std::move(fog_json);
        nlohmann::json pose_json = nlohmann::json::object();
        pose_json["x_m"] = options.pose_x_m;
        pose_json["y_m"] = options.pose_y_m;
        pose_json["yaw_rad"] = options.pose_yaw_rad;
        metadata["vehicle_pose"] = std::move(pose_json);

        std::ofstream metadata_file(options.out_dir / "render_metadata.json");
        metadata_file << metadata.dump(2) << '\n';

        std::cout << "stage scene=" << scene.id << " out=" << options.out_dir.string()
                  << " developer=" << developer.width << 'x' << developer.height
                  << " referee=" << referee.width << 'x' << referee.height
                  << " competition_display=" << competition_display.width << 'x'
                  << competition_display.height << " vehicle_camera=" << vehicle_camera.width << 'x'
                  << vehicle_camera.height << " capture_camera=" << capture_camera.width << 'x'
                  << capture_camera.height << " optics_calibrated=0\n";
        return 0;
    } catch (std::exception const& error) {
        std::cerr << "render stage demo error: " << error.what() << '\n';
        return 1;
    }
}
