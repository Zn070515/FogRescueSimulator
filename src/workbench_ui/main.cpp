// Graphical workbench main workspace.
// SYNTHETIC / experimental simulation with explicitly uncalibrated vehicle and
// optics assumptions. raylib window/UI only; world state is owned by the
// simulation session and the renderer consumes immutable snapshots.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "algorithm_workspace.hpp"
#include "fogrescue/core/render_model.hpp"
#include "fogrescue/render/renderer.hpp"
#include "model_workspace.hpp"
#include "raylib.h"
#include "replay_workspace.hpp"
#include "scene_map.hpp"
#include "scene_workspace.hpp"
#include "ui_canvas.hpp"
#include "workbench_session.hpp"

namespace {

using fogrescue::core::EntityKind;
using fogrescue::core::Frame;
using fogrescue::core::ObservationSource;
using fogrescue::core::TimeNs;
using fogrescue::core::ViewKind;
using fogrescue::render::RenderedImage;
using fogrescue::workbench_ui::ActiveAlgorithmKind;
using fogrescue::workbench_ui::ActiveModelAlgorithmConfig;
using fogrescue::workbench_ui::ActiveModelBackend;
using fogrescue::workbench_ui::AlgorithmWorkspace;
using fogrescue::workbench_ui::AlgorithmWorkspaceConfig;
using fogrescue::workbench_ui::AlgorithmWorkspaceState;
using fogrescue::workbench_ui::draw_button;
using fogrescue::workbench_ui::draw_detections;
using fogrescue::workbench_ui::draw_image_fit;
using fogrescue::workbench_ui::draw_panel;
using fogrescue::workbench_ui::draw_plot;
using fogrescue::workbench_ui::draw_text;
using fogrescue::workbench_ui::draw_text_centered;
using fogrescue::workbench_ui::FontHandle;
using fogrescue::workbench_ui::ImagePlacement;
using fogrescue::workbench_ui::kColorAccent;
using fogrescue::workbench_ui::kColorBackground;
using fogrescue::workbench_ui::kColorBorder;
using fogrescue::workbench_ui::kColorGreen;
using fogrescue::workbench_ui::kColorMuted;
using fogrescue::workbench_ui::kColorOrange;
using fogrescue::workbench_ui::kColorPanel;
using fogrescue::workbench_ui::kColorPanelAlt;
using fogrescue::workbench_ui::kColorPurple;
using fogrescue::workbench_ui::kColorRed;
using fogrescue::workbench_ui::kColorText;
using fogrescue::workbench_ui::kColorYellow;
using fogrescue::workbench_ui::ModelBackend;
using fogrescue::workbench_ui::ModelPreviewImage;
using fogrescue::workbench_ui::ModelWorkspace;
using fogrescue::workbench_ui::ModelWorkspaceConfig;
using fogrescue::workbench_ui::ModelWorkspaceState;
using fogrescue::workbench_ui::PlotPoint;
using fogrescue::workbench_ui::PlotSeries;
using fogrescue::workbench_ui::RectF;
using fogrescue::workbench_ui::ReplayWorkspace;
using fogrescue::workbench_ui::ReplayWorkspaceConfig;
using fogrescue::workbench_ui::ReplayWorkspaceState;
using fogrescue::workbench_ui::scene_entity_contains;
using fogrescue::workbench_ui::SceneEntityInfo;
using fogrescue::workbench_ui::SceneMapInteraction;
using fogrescue::workbench_ui::SceneMapTransform;
using fogrescue::workbench_ui::SceneWorkspace;
using fogrescue::workbench_ui::SceneWorkspaceConfig;
using fogrescue::workbench_ui::SceneWorkspaceState;
using fogrescue::workbench_ui::text_width;
using fogrescue::workbench_ui::TextureSlot;
using fogrescue::workbench_ui::WorkbenchSession;
using fogrescue::workbench_ui::WorkbenchSessionConfig;

constexpr int kTabCount = 5;
constexpr char const* kTabNames[kTabCount] = {"Developer", "Referee", "Competition", "Vehicle",
                                              "Capture"};
constexpr double kSpeedMultipliers[3] = {1.0, 2.0, 5.0};
constexpr char const* kSpeedLabels[3] = {"x1", "x2", "x5"};
constexpr double kDirectViewIntervalSeconds = 0.08;
constexpr double kMaxWallDeltaSeconds = 0.10;
constexpr int kMaxStepsPerUiFrame = 100;

struct CliOptions  // NOLINT(bugprone-exception-escape)
{
    std::filesystem::path scene_path;
    std::filesystem::path out_dir;
    std::map<std::string, std::string, std::less<>> qr_assets;
    std::uint64_t seed = 20261214;
    double obs_delay_ms = 40.0;
    double obs_jitter_ms = 5.0;
    double cmd_delay_ms = 20.0;
    double cmd_jitter_ms = 5.0;
    double speed_sigma = 0.05;
    double steer_sigma = 0.008726646;
    int window_width = 1600;
    int window_height = 900;
    std::string font_path;
    int auto_steps = -1;
    std::vector<std::pair<std::string, double>> auto_params;
    bool auto_reset = false;
    int initial_tab = 0;
    std::string screenshot_path;
    bool hidden = false;

    std::string model_backend;
    std::filesystem::path model_profile_path;
    std::filesystem::path model_path;
    std::filesystem::path ort_library_path;
    std::filesystem::path litert_library_path;
    std::string page = "main";
    std::filesystem::path replay_log_path;
    bool replay_log_supplied = false;
    double replay_rate = 1.0;
    std::string replay_filter_kind;
    std::string replay_search;
    std::filesystem::path scene_save_path;
    /// Optional deterministic Scene Workspace auto-mode entity operations
    /// (--scene-auto-ops=entities: duplicate selected, add sample obstacle, delete selected).
    std::string scene_auto_ops;
    std::filesystem::path algorithm_plugin_path;
    std::string active_algorithm = "demo";
    std::string algorithm_mode = "sync";
    bool sensors_enabled = false;
    bool sensor_triggered_algorithm = false;
    bool multirate_enabled = false;
    double decision_period_ms = 20.0;
    double control_period_ms = 2.5;
    bool record_frame_pixels = false;
    int record_frame_budget_mb = 8;
    bool frame_store_enabled = false;
    bool frame_store_tuning_given = false;
    int frame_store_budget_mb = 256;
    int frame_store_stride = 1;
    std::string frame_store_overflow = "drop_oldest";
    std::string frame_store_compression = "auto_frsq_inter";
    int frame_store_max_inter_frames = 30;
    double range_fog_extinction = 0.0;
    bool localization_enabled = false;
    bool localization_fusion_enabled = false;
    bool dual_view_enabled = false;
    bool dual_view_tuning_given = false;
    fogrescue::core::DualViewCorner dual_view_corner = fogrescue::core::DualViewCorner::kTopRight;
    double dual_view_fraction = 0.30;
    double dual_view_margin = 0.02;
    int dual_view_border_px = 2;
    std::string localization_policy = "hold";
    bool kinematic_vehicle = false;
    bool vehicle_tuning_given = false;
    double kinematic_wheelbase_m = 0.0;
    double kinematic_max_front_wheel_rad = 0.0;
    double kinematic_max_speed_mps = 0.0;
    bool kinematic_servo_given = false;
    double kinematic_servo_to_wheel_rad = 0.0;
    std::string virtual_task_pose = "ground_truth";
    bool collisions_enabled = false;
    bool entity_collisions_enabled = false;
    std::filesystem::path mission_path;
    double target_service_ms = 0.0;
    std::string target_chip;
    std::uint64_t target_chip_frequency_hz = 0;
    std::uint64_t target_service_reference_hz = 0;
    double target_observation_service_ms = 0.0;
    double target_decision_service_ms = 0.0;
    double target_control_service_ms = 0.0;
    double target_emergency_service_ms = 0.0;
    std::string target_late_policy = "apply";
    bool target_realtime = false;
    std::vector<std::pair<std::string, std::pair<double, double>>> entity_velocities;
    std::vector<fogrescue::core::EntityPathSpec> entity_paths;
    std::filesystem::path entity_behaviors_path;
};

struct TimelineEntry
{
    std::uint64_t sequence = 0;
    TimeNs sim_time_ns = 0;
    std::uint64_t generation = 0;
    std::string kind;
    std::string summary;
};

struct ViewKey
{
    int slot = -1;
    std::uint64_t generation = 0;
    std::uint64_t stamp = 0;

    auto operator==(ViewKey const& other) const noexcept -> bool
    {
        return slot == other.slot && generation == other.generation && stamp == other.stamp;
    }
};

struct UiState
{
    int active_tab = 0;
    bool running = false;
    int speed_index = 0;
    double step_accumulator_seconds = 0.0;
    std::string status_message = "Ready on frame view";
    bool status_error = false;

    double timeline_scroll_lines = 0.0;
    std::uint64_t last_event_sequence = 0;
    std::deque<TimelineEntry> timeline;

    double last_direct_render_seconds = -1000.0;
    bool direct_rendered = false;
    bool force_direct_render = true;

    bool have_aux_key = false;
    ViewKey aux_key{};
    bool have_obs_key = false;
    ViewKey obs_key{};

    int page = 0;  // 0 main workspace, 1 model workspace
    bool model_auto_run = false;
    bool have_model_preview = false;
    std::uint64_t model_preview_success_count = 0;
    std::uint64_t model_preview_frame_id = 0;
    std::uint64_t model_preview_generation = 0;
    std::uint64_t model_auto_frame_id = 0;
    std::uint64_t model_auto_generation = 0;

    bool algorithm_auto_run = false;
    std::uint64_t algorithm_auto_frame_id = 0;
    std::uint64_t algorithm_auto_generation = 0;
    bool model_manual_pending = false;
    bool algorithm_manual_pending = false;

    // Replay preview texture cache key.
    bool replay_tex_valid = false;
    std::uint64_t replay_tex_frame_id = 0;
    std::uint64_t replay_tex_generation = 0;
    std::uint64_t replay_tex_width = 0;
    std::uint64_t replay_tex_height = 0;
    std::uint64_t replay_tex_load_serial = 0;

    // Scene Workspace map view/drag state (persists across UI frames).
    SceneMapInteraction scene_map;
};

struct UiActions
{
    bool toggle_run = false;
    bool step = false;
    bool reset = false;
    bool cycle_speed = false;
    bool save_json = false;
    bool save_csv = false;
    int select_tab = -1;
    bool has_param = false;
    std::string param_name;
    double param_value = 0.0;
    bool toggle_page = false;
    bool algorithm_toggle_page = false;
    bool go_main = false;
    bool model_run = false;
    bool model_reload = false;
    bool model_toggle_auto = false;
    bool algorithm_run = false;
    bool algorithm_reload = false;
    bool algorithm_toggle_auto = false;
    bool activate_model = false;
    bool activate_algorithm = false;
    bool activate_demo = false;
    // Replay workspace actions.
    bool replay_toggle_page = false;
    bool replay_reload = false;
    bool replay_toggle_play = false;
    bool replay_step_prev = false;
    bool replay_step_next = false;
    bool replay_back_100ms = false;
    bool replay_forward_100ms = false;
    bool replay_seek_start = false;
    bool replay_seek_end = false;
    bool replay_cycle_generation = false;
    bool replay_speed_down = false;
    bool replay_speed_up = false;
    bool replay_frame_prev = false;
    bool replay_frame_next = false;
    bool replay_match_prev = false;
    bool replay_match_next = false;
    bool replay_filter_cycle = false;
    double replay_seek_fraction = -1.0;
    // Scene workspace actions (offline validated parameter editing).
    bool scene_toggle_page = false;
    int scene_select_delta = 0;
    int scene_select_index = -1;
    std::string scene_edit;
    double scene_delta = 0.0;
    std::string scene_toggle;
    bool scene_reset = false;
    bool scene_validate = false;
    bool scene_save = false;
    bool scene_reload = false;
    std::string scene_entity_op;
    bool scene_undo = false;
    bool scene_redo = false;
    bool scene_move_active = false;
    double scene_move_x_m = 0.0;
    double scene_move_y_m = 0.0;
};

auto fmt(char const* format, ...) -> std::string
{
    char buffer[512] = {};
    va_list args{};
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

auto parse_double(std::string const& text, char const* what) -> double
{
    std::size_t used = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &used);
    } catch (std::exception const&) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    if (used != text.size() || !std::isfinite(value)) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    return value;
}

auto parse_uint64(std::string const& text, char const* what) -> std::uint64_t
{
    std::size_t used = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &used, 10);
    } catch (std::exception const&) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    if (used != text.size()) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    return static_cast<std::uint64_t>(value);
}

auto parse_int(std::string const& text, char const* what) -> int
{
    std::size_t used = 0;
    int value = 0;
    try {
        value = std::stoi(text, &used, 10);
    } catch (std::exception const&) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    if (used != text.size()) {
        throw std::invalid_argument(fmt("invalid %s: %s", what, text.c_str()));
    }
    return value;
}

void parse_window(std::string const& value, CliOptions& options)
{
    const auto split = value.find('x');
    if (split == std::string::npos) {
        throw std::invalid_argument("expected --window=WxH, got: " + value);
    }
    options.window_width = parse_int(value.substr(0, split), "window width");
    options.window_height = parse_int(value.substr(split + 1U), "window height");
    if (options.window_width <= 0 || options.window_height <= 0) {
        throw std::invalid_argument("window dimensions must be positive");
    }
}

void parse_auto_param(std::string const& value, CliOptions& options)
{
    const auto equals = value.find('=');
    if (equals == std::string::npos || equals == 0U || equals + 1U >= value.size()) {
        throw std::invalid_argument("expected --auto-param=name=value, got: " + value);
    }
    options.auto_params.emplace_back(value.substr(0, equals),
                                     parse_double(value.substr(equals + 1U), "auto param value"));
}

CliOptions parse_args(int argc, char** argv)
{
    if (argc < 3) {
        throw std::invalid_argument(
            "usage: fogrescue_workbench_gui <scene_json> <out_dir> [label=qr.png ...] "
            "[--seed=N] [--obs-delay-ms=F] [--obs-jitter-ms=F] [--cmd-delay-ms=F] "
            "[--cmd-jitter-ms=F] [--speed-sigma=F] [--steer-sigma=F] [--window=WxH] "
            "[--font=path] [--auto-steps=N] [--auto-param=name=value]... [--auto-reset] "
            "[--tab=0..4] [--page=main|model|algorithm|replay|scene] "
            "[--replay-log=<experiment.json>] "
            "[--replay-rate=F] [--replay-filter-kind=KIND] [--replay-search=TEXT] "
            "[--scene-save=<path>] [--scene-auto-ops=entities] "
            "[--screenshot=path] [--hidden] "
            "[--model-backend=onnx|tflite] [--model-profile=path] [--model-path=path] "
            "[--ort-library=path] [--litert-library=path] "
            "[--algorithm-plugin=path] [--active-algorithm=demo|plugin|model] "
            "[--algorithm-mode=sync|async] [--sensors=on|off] [--sensor-triggered=on|off] "
            "[--multirate=on|off] [--decision-ms=F] [--control-ms=F] "
            "[--record-frame-pixels=on|off] [--record-frame-budget-mb=N] "
            "[--frame-store=on|off] [--frame-store-budget-mb=N] [--frame-store-stride=N] "
            "[--frame-store-overflow=drop_oldest|drop_new] "
            "[--frame-store-compression=auto_frsq_inter|auto_frsq|raw] "
            "[--frame-store-gop=N] [--range-fog=<1/m>] "
            "[--localization=on|off] [--localization-fusion=on|off] "
            "[--localization-policy=hold|initial|invalid|truth] "
            "[--display-layout=single|dual] [--dual-view-corner=tr|tl|br|bl] "
            "[--dual-view-fraction=F] [--dual-view-margin=F] [--dual-view-border-px=N] "
            "[--virtual-task-pose=ground_truth|observed] "
            "[--vehicle-model=stub|kinematic_test] [--wheelbase-m=F] "
            "[--max-front-wheel-rad=F] [--max-speed-mps=F] [--servo-to-wheel-rad=F] "
            "[--collisions=on|off] [--entity-collisions=on|off] [--mission=<path>] "
            "[--target-service-ms=<ms>] "
            "[--target-observation-service-ms=<ms>] [--target-decision-service-ms=<ms>] "
            "[--target-control-service-ms=<ms>] [--target-emergency-service-ms=<ms>] "
            "[--target-late-policy=apply|drop] [--target-realtime] "
            "[--target-chip=loongson_2k0300|loongson_2k0301] [--target-chip-freq-hz=N] "
            "[--target-service-reference-hz=N] "
            "[--entity-velocity=<id>=<vx>,<vy>] "
            "[--entity-path=<id>=<speed>,<loop|pingpong>,<x1>,<y1>,<x2>,<y2>[,...]] "
            "[--entity-behaviors=<json>]");
    }
    CliOptions options;
    options.scene_path = argv[1];
    options.out_dir = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--hidden") {
            options.hidden = true;
            continue;
        }
        if (arg == "--auto-reset") {
            options.auto_reset = true;
            continue;
        }
        if (arg == "--target-realtime") {
            options.target_realtime = true;
            continue;
        }
        if (arg.rfind("--window=", 0) == 0) {
            parse_window(arg.substr(9U), options);
        } else if (arg.rfind("--font=", 0) == 0) {
            options.font_path = arg.substr(7U);
        } else if (arg.rfind("--seed=", 0) == 0) {
            options.seed = parse_uint64(arg.substr(7U), "seed");
        } else if (arg.rfind("--obs-delay-ms=", 0) == 0) {
            options.obs_delay_ms = parse_double(arg.substr(15U), "observation delay");
        } else if (arg.rfind("--obs-jitter-ms=", 0) == 0) {
            options.obs_jitter_ms = parse_double(arg.substr(16U), "observation jitter");
        } else if (arg.rfind("--cmd-delay-ms=", 0) == 0) {
            options.cmd_delay_ms = parse_double(arg.substr(15U), "command delay");
        } else if (arg.rfind("--cmd-jitter-ms=", 0) == 0) {
            options.cmd_jitter_ms = parse_double(arg.substr(16U), "command jitter");
        } else if (arg.rfind("--speed-sigma=", 0) == 0) {
            options.speed_sigma = parse_double(arg.substr(14U), "speed sigma");
        } else if (arg.rfind("--steer-sigma=", 0) == 0) {
            options.steer_sigma = parse_double(arg.substr(14U), "steering sigma");
        } else if (arg.rfind("--auto-steps=", 0) == 0) {
            options.auto_steps = parse_int(arg.substr(13U), "auto steps");
        } else if (arg.rfind("--auto-param=", 0) == 0) {
            parse_auto_param(arg.substr(13U), options);
        } else if (arg.rfind("--tab=", 0) == 0) {
            options.initial_tab = parse_int(arg.substr(6U), "tab");
            if (options.initial_tab < 0 || options.initial_tab >= kTabCount) {
                throw std::invalid_argument("--tab must be in [0, 4]");
            }
        } else if (arg.rfind("--screenshot=", 0) == 0) {
            options.screenshot_path = arg.substr(13U);
        } else if (arg.rfind("--model-backend=", 0) == 0) {
            options.model_backend = arg.substr(16U);
        } else if (arg.rfind("--model-profile=", 0) == 0) {
            options.model_profile_path = arg.substr(16U);
        } else if (arg.rfind("--model-path=", 0) == 0) {
            options.model_path = arg.substr(13U);
        } else if (arg.rfind("--ort-library=", 0) == 0) {
            options.ort_library_path = arg.substr(14U);
        } else if (arg.rfind("--litert-library=", 0) == 0) {
            options.litert_library_path = arg.substr(17U);
        } else if (arg.rfind("--page=", 0) == 0) {
            options.page = arg.substr(7U);
            if (options.page != "main" && options.page != "model" && options.page != "algorithm" &&
                options.page != "replay" && options.page != "scene") {
                throw std::invalid_argument(
                    "--page must be main, model, algorithm, replay or scene");
            }
        } else if (arg.rfind("--replay-log=", 0) == 0) {
            options.replay_log_path = arg.substr(13U);
            options.replay_log_supplied = true;
            if (options.replay_log_path.empty()) {
                throw std::invalid_argument("--replay-log requires an experiment JSON path");
            }
        } else if (arg.rfind("--replay-rate=", 0) == 0) {
            options.replay_rate = parse_double(arg.substr(14U), "replay rate");
            if (!(options.replay_rate >= 0.25 && options.replay_rate <= 8.0)) {
                throw std::invalid_argument("--replay-rate must be in [0.25, 8.0]");
            }
        } else if (arg.rfind("--replay-filter-kind=", 0) == 0) {
            options.replay_filter_kind = arg.substr(21U);
            if (options.replay_filter_kind.empty()) {
                throw std::invalid_argument("--replay-filter-kind requires a non-empty event kind");
            }
        } else if (arg.rfind("--replay-search=", 0) == 0) {
            options.replay_search = arg.substr(16U);
        } else if (arg.rfind("--scene-save=", 0) == 0) {
            options.scene_save_path = arg.substr(13U);
            if (options.scene_save_path.empty()) {
                throw std::invalid_argument("--scene-save requires an output JSON path");
            }
        } else if (arg.rfind("--scene-auto-ops=", 0) == 0) {
            options.scene_auto_ops = arg.substr(17U);
            if (options.scene_auto_ops != "entities") {
                throw std::invalid_argument("--scene-auto-ops only supports 'entities'");
            }
        } else if (arg.rfind("--algorithm-plugin=", 0) == 0) {
            options.algorithm_plugin_path = arg.substr(19U);
        } else if (arg.rfind("--active-algorithm=", 0) == 0) {
            options.active_algorithm = arg.substr(19U);
            if (options.active_algorithm != "demo" && options.active_algorithm != "plugin" &&
                options.active_algorithm != "model") {
                throw std::invalid_argument("--active-algorithm must be demo, plugin or model");
            }
        } else if (arg.rfind("--algorithm-mode=", 0) == 0) {
            options.algorithm_mode = arg.substr(17U);
            if (options.algorithm_mode != "sync" && options.algorithm_mode != "async") {
                throw std::invalid_argument("--algorithm-mode must be sync or async");
            }
        } else if (arg.rfind("--sensors=", 0) == 0) {
            const std::string value = arg.substr(10U);
            if (value == "on") {
                options.sensors_enabled = true;
            } else if (value == "off") {
                options.sensors_enabled = false;
            } else {
                throw std::invalid_argument("--sensors must be on or off");
            }
        } else if (arg.rfind("--sensor-triggered=", 0) == 0) {
            const std::string value = arg.substr(19U);
            if (value == "on") {
                options.sensor_triggered_algorithm = true;
            } else if (value == "off") {
                options.sensor_triggered_algorithm = false;
            } else {
                throw std::invalid_argument("--sensor-triggered must be on or off");
            }
        } else if (arg.rfind("--record-frame-pixels=", 0) == 0) {
            const std::string value = arg.substr(22U);
            if (value == "on") {
                options.record_frame_pixels = true;
            } else if (value == "off") {
                options.record_frame_pixels = false;
            } else {
                throw std::invalid_argument("--record-frame-pixels must be on or off");
            }
        } else if (arg.rfind("--record-frame-budget-mb=", 0) == 0) {
            options.record_frame_budget_mb = parse_int(arg.substr(25U), "record frame budget MB");
            if (options.record_frame_budget_mb <= 0) {
                throw std::invalid_argument("--record-frame-budget-mb must be positive");
            }
        } else if (arg.rfind("--frame-store=", 0) == 0) {
            const std::string value = arg.substr(14U);
            if (value == "on") {
                options.frame_store_enabled = true;
            } else if (value == "off") {
                options.frame_store_enabled = false;
            } else {
                throw std::invalid_argument("--frame-store must be on or off");
            }
        } else if (arg.rfind("--frame-store-budget-mb=", 0) == 0) {
            options.frame_store_budget_mb = parse_int(arg.substr(24U), "frame store budget MB");
            options.frame_store_tuning_given = true;
            if (options.frame_store_budget_mb <= 0) {
                throw std::invalid_argument("--frame-store-budget-mb must be positive");
            }
        } else if (arg.rfind("--frame-store-stride=", 0) == 0) {
            options.frame_store_stride = parse_int(arg.substr(21U), "frame store stride");
            options.frame_store_tuning_given = true;
            if (options.frame_store_stride < 1 || options.frame_store_stride > 100000) {
                throw std::invalid_argument("--frame-store-stride must be in [1, 100000]");
            }
        } else if (arg.rfind("--frame-store-overflow=", 0) == 0) {
            options.frame_store_overflow = arg.substr(23U);
            options.frame_store_tuning_given = true;
            if (options.frame_store_overflow != "drop_oldest" &&
                options.frame_store_overflow != "drop_new") {
                throw std::invalid_argument(
                    "--frame-store-overflow must be drop_oldest or drop_new");
            }
        } else if (arg.rfind("--frame-store-compression=", 0) == 0) {
            options.frame_store_compression = arg.substr(26U);
            options.frame_store_tuning_given = true;
            if (options.frame_store_compression != "auto_frsq_inter" &&
                options.frame_store_compression != "auto_frsq" &&
                options.frame_store_compression != "raw") {
                throw std::invalid_argument(
                    "--frame-store-compression must be auto_frsq_inter, auto_frsq or raw");
            }
        } else if (arg.rfind("--frame-store-gop=", 0) == 0) {
            options.frame_store_max_inter_frames = parse_int(arg.substr(20U), "frame store gop");
            options.frame_store_tuning_given = true;
            if (options.frame_store_max_inter_frames < 0 ||
                options.frame_store_max_inter_frames > 100000) {
                throw std::invalid_argument("--frame-store-gop must be in [0, 100000]");
            }
        } else if (arg.rfind("--multirate=", 0) == 0) {
            const std::string value = arg.substr(12U);
            if (value == "on") {
                options.multirate_enabled = true;
            } else if (value == "off") {
                options.multirate_enabled = false;
            } else {
                throw std::invalid_argument("--multirate must be on or off");
            }
        } else if (arg.rfind("--decision-ms=", 0) == 0) {
            options.decision_period_ms = parse_double(arg.substr(14U), "decision period");
            if (options.decision_period_ms <= 0.0) {
                throw std::invalid_argument("--decision-ms must be positive");
            }
        } else if (arg.rfind("--control-ms=", 0) == 0) {
            options.control_period_ms = parse_double(arg.substr(13U), "control period");
            if (options.control_period_ms <= 0.0) {
                throw std::invalid_argument("--control-ms must be positive");
            }
        } else if (arg.rfind("--localization=", 0) == 0) {
            const std::string value = arg.substr(15U);
            if (value == "on") {
                options.localization_enabled = true;
            } else if (value == "off") {
                options.localization_enabled = false;
            } else {
                throw std::invalid_argument("--localization must be on or off");
            }
        } else if (arg.rfind("--localization-fusion=", 0) == 0) {
            const std::string value = arg.substr(22U);
            if (value == "on") {
                options.localization_fusion_enabled = true;
            } else if (value == "off") {
                options.localization_fusion_enabled = false;
            } else {
                throw std::invalid_argument("--localization-fusion must be on or off");
            }
        } else if (arg.rfind("--localization-policy=", 0) == 0) {
            options.localization_policy = arg.substr(22U);
            if (options.localization_policy != "hold" && options.localization_policy != "initial" &&
                options.localization_policy != "invalid" &&
                options.localization_policy != "truth") {
                throw std::invalid_argument(
                    "--localization-policy must be hold, initial, invalid or truth");
            }
        } else if (arg.rfind("--virtual-task-pose=", 0) == 0) {
            options.virtual_task_pose = arg.substr(20U);
            if (options.virtual_task_pose != "ground_truth" &&
                options.virtual_task_pose != "observed") {
                throw std::invalid_argument("--virtual-task-pose must be ground_truth or observed");
            }
        } else if (arg.rfind("--vehicle-model=", 0) == 0) {
            const std::string value = arg.substr(16U);
            if (value == "kinematic_test") {
                options.kinematic_vehicle = true;
            } else if (value == "stub") {
                options.kinematic_vehicle = false;
            } else {
                throw std::invalid_argument("--vehicle-model must be stub or kinematic_test");
            }
        } else if (arg.rfind("--wheelbase-m=", 0) == 0) {
            options.kinematic_wheelbase_m = parse_double(arg.substr(14U), "wheelbase");
            options.vehicle_tuning_given = true;
            if (!(options.kinematic_wheelbase_m > 0.0)) {
                throw std::invalid_argument("--wheelbase-m must be positive");
            }
        } else if (arg.rfind("--max-front-wheel-rad=", 0) == 0) {
            options.kinematic_max_front_wheel_rad =
                parse_double(arg.substr(22U), "max front wheel angle");
            options.vehicle_tuning_given = true;
            if (!(options.kinematic_max_front_wheel_rad > 0.0)) {
                throw std::invalid_argument("--max-front-wheel-rad must be positive");
            }
        } else if (arg.rfind("--max-speed-mps=", 0) == 0) {
            options.kinematic_max_speed_mps = parse_double(arg.substr(16U), "max speed");
            options.vehicle_tuning_given = true;
            if (!(options.kinematic_max_speed_mps > 0.0)) {
                throw std::invalid_argument("--max-speed-mps must be positive");
            }
        } else if (arg.rfind("--servo-to-wheel-rad=", 0) == 0) {
            options.kinematic_servo_to_wheel_rad =
                parse_double(arg.substr(21U), "servo to front wheel mapping");
            options.kinematic_servo_given = true;
            options.vehicle_tuning_given = true;
            if (!(options.kinematic_servo_to_wheel_rad > 0.0)) {
                throw std::invalid_argument("--servo-to-wheel-rad must be positive");
            }
        } else if (arg.rfind("--display-layout=", 0) == 0) {
            const std::string value = arg.substr(17U);
            if (value == "dual") {
                options.dual_view_enabled = true;
            } else if (value == "single") {
                options.dual_view_enabled = false;
            } else {
                throw std::invalid_argument("--display-layout must be single or dual");
            }
        } else if (arg.rfind("--dual-view-corner=", 0) == 0) {
            const std::string value = arg.substr(19U);
            options.dual_view_tuning_given = true;
            if (value == "tl") {
                options.dual_view_corner = fogrescue::core::DualViewCorner::kTopLeft;
            } else if (value == "tr") {
                options.dual_view_corner = fogrescue::core::DualViewCorner::kTopRight;
            } else if (value == "bl") {
                options.dual_view_corner = fogrescue::core::DualViewCorner::kBottomLeft;
            } else if (value == "br") {
                options.dual_view_corner = fogrescue::core::DualViewCorner::kBottomRight;
            } else {
                throw std::invalid_argument("--dual-view-corner must be tr, tl, br or bl");
            }
        } else if (arg.rfind("--dual-view-fraction=", 0) == 0) {
            options.dual_view_fraction = parse_double(arg.substr(21U), "dual-view fraction");
            options.dual_view_tuning_given = true;
            if (!(options.dual_view_fraction > 0.0) || options.dual_view_fraction > 0.8) {
                throw std::invalid_argument("--dual-view-fraction must be in (0, 0.8]");
            }
        } else if (arg.rfind("--dual-view-margin=", 0) == 0) {
            options.dual_view_margin = parse_double(arg.substr(19U), "dual-view margin");
            options.dual_view_tuning_given = true;
            if (options.dual_view_margin < 0.0 || options.dual_view_margin >= 0.25) {
                throw std::invalid_argument("--dual-view-margin must be in [0, 0.25)");
            }
        } else if (arg.rfind("--dual-view-border-px=", 0) == 0) {
            options.dual_view_border_px = parse_int(arg.substr(22U), "dual-view border pixels");
            options.dual_view_tuning_given = true;
            if (options.dual_view_border_px < 0 || options.dual_view_border_px > 32) {
                throw std::invalid_argument("--dual-view-border-px must be in [0, 32]");
            }
        } else if (arg.rfind("--target-service-ms=", 0) == 0) {
            options.target_service_ms = parse_double(arg.substr(20U), "target service time");
            if (options.target_service_ms < 0.0) {
                throw std::invalid_argument("--target-service-ms must be non-negative");
            }
        } else if (arg.rfind("--target-observation-service-ms=", 0) == 0) {
            options.target_observation_service_ms =
                parse_double(arg.substr(32U), "target observation service time");
            if (options.target_observation_service_ms < 0.0) {
                throw std::invalid_argument("--target-observation-service-ms must be non-negative");
            }
        } else if (arg.rfind("--target-decision-service-ms=", 0) == 0) {
            options.target_decision_service_ms =
                parse_double(arg.substr(29U), "target decision service time");
            if (options.target_decision_service_ms < 0.0) {
                throw std::invalid_argument("--target-decision-service-ms must be non-negative");
            }
        } else if (arg.rfind("--target-control-service-ms=", 0) == 0) {
            options.target_control_service_ms =
                parse_double(arg.substr(28U), "target control service time");
            if (options.target_control_service_ms < 0.0) {
                throw std::invalid_argument("--target-control-service-ms must be non-negative");
            }
        } else if (arg.rfind("--target-emergency-service-ms=", 0) == 0) {
            options.target_emergency_service_ms =
                parse_double(arg.substr(30U), "target emergency service time");
            if (options.target_emergency_service_ms < 0.0) {
                throw std::invalid_argument("--target-emergency-service-ms must be non-negative");
            }
        } else if (arg.rfind("--target-late-policy=", 0) == 0) {
            const std::string value = arg.substr(21U);
            if (value != "apply" && value != "drop") {
                throw std::invalid_argument("--target-late-policy must be apply or drop");
            }
            options.target_late_policy = value;
        } else if (arg.rfind("--target-chip=", 0) == 0) {
            options.target_chip = arg.substr(14U);
            if (options.target_chip.empty()) {
                throw std::invalid_argument("--target-chip requires a profile id");
            }
        } else if (arg.rfind("--target-chip-freq-hz=", 0) == 0) {
            options.target_chip_frequency_hz =
                parse_uint64(arg.substr(22U), "target chip frequency");
            if (options.target_chip_frequency_hz == 0U) {
                throw std::invalid_argument("--target-chip-freq-hz must be positive");
            }
        } else if (arg.rfind("--target-service-reference-hz=", 0) == 0) {
            options.target_service_reference_hz =
                parse_uint64(arg.substr(30U), "target service reference frequency");
            if (options.target_service_reference_hz == 0U) {
                throw std::invalid_argument("--target-service-reference-hz must be positive");
            }
        } else if (arg.rfind("--range-fog=", 0) == 0) {
            options.range_fog_extinction = parse_double(arg.substr(12U), "range fog extinction");
            if (options.range_fog_extinction < 0.0) {
                throw std::invalid_argument("--range-fog extinction must be non-negative");
            }
        } else if (arg.rfind("--collisions=", 0) == 0) {
            const std::string value = arg.substr(13U);
            if (value == "on") {
                options.collisions_enabled = true;
            } else if (value == "off") {
                options.collisions_enabled = false;
            } else {
                throw std::invalid_argument("--collisions must be on or off");
            }
        } else if (arg.rfind("--entity-collisions=", 0) == 0) {
            const std::string value = arg.substr(20U);
            if (value == "on") {
                options.entity_collisions_enabled = true;
            } else if (value == "off") {
                options.entity_collisions_enabled = false;
            } else {
                throw std::invalid_argument("--entity-collisions must be on or off");
            }
        } else if (arg.rfind("--mission=", 0) == 0) {
            options.mission_path = arg.substr(10U);
            if (options.mission_path.empty()) {
                throw std::invalid_argument("--mission requires a JSON file path");
            }
        } else if (arg.rfind("--entity-velocity=", 0) == 0) {
            const std::string value = arg.substr(18U);
            const auto equals = value.find('=');
            const auto comma = value.find(',', equals == std::string::npos ? 0U : equals + 1U);
            if (equals == std::string::npos || equals == 0U || comma == std::string::npos ||
                comma == equals + 1U || comma + 1U >= value.size()) {
                throw std::invalid_argument("expected --entity-velocity=<entity_id>=<vx>,<vy>");
            }
            const double vx =
                parse_double(value.substr(equals + 1U, comma - equals - 1U), "entity velocity x");
            const double vy = parse_double(value.substr(comma + 1U), "entity velocity y");
            options.entity_velocities.emplace_back(value.substr(0, equals), std::make_pair(vx, vy));
        } else if (arg.rfind("--entity-path=", 0) == 0) {
            const std::string value = arg.substr(14U);
            const auto equals = value.find('=');
            if (equals == std::string::npos || equals == 0U || equals + 1U >= value.size()) {
                throw std::invalid_argument(
                    "expected --entity-path=<id>=<speed>,<loop|pingpong>,<x1>,<y1>,<x2>,<y2>...");
            }
            fogrescue::core::EntityPathSpec spec;
            spec.entity_id = value.substr(0, equals);
            std::vector<std::string> fields;
            std::size_t start = equals + 1U;
            while (start <= value.size()) {
                const auto comma = value.find(',', start);
                if (comma == std::string::npos) {
                    fields.push_back(value.substr(start));
                    break;
                }
                fields.push_back(value.substr(start, comma - start));
                start = comma + 1U;
            }
            if (fields.size() < 6U || (fields.size() - 2U) % 2U != 0U) {
                throw std::invalid_argument(
                    "--entity-path requires speed, mode and at least two x,y waypoints");
            }
            spec.speed_mps = parse_double(fields[0], "entity path speed");
            if (fields[1] == "loop") {
                spec.mode = fogrescue::core::EntityPathMode::kLoop;
            } else if (fields[1] == "pingpong") {
                spec.mode = fogrescue::core::EntityPathMode::kPingPong;
            } else {
                throw std::invalid_argument("--entity-path mode must be loop or pingpong");
            }
            for (std::size_t idx = 2U; idx + 1U < fields.size(); idx += 2U) {
                const double x = parse_double(fields[idx], "entity path waypoint x");
                const double y = parse_double(fields[idx + 1U], "entity path waypoint y");
                spec.waypoints.push_back(fogrescue::core::Vec3{x, y, 0.0});
            }
            options.entity_paths.push_back(std::move(spec));
        } else if (arg.rfind("--entity-behaviors=", 0) == 0) {
            options.entity_behaviors_path = arg.substr(19U);
            if (options.entity_behaviors_path.empty()) {
                throw std::invalid_argument("--entity-behaviors requires a JSON file path");
            }
        } else if (arg.rfind("--", 0) == 0) {
            throw std::invalid_argument("unknown option: " + arg);
        } else {
            const auto equals = arg.find('=');
            if (equals == std::string::npos || equals == 0U || equals + 1U >= arg.size()) {
                throw std::invalid_argument("expected label=qr.png argument, got: " + arg);
            }
            options.qr_assets[arg.substr(0, equals)] = arg.substr(equals + 1U);
        }
    }
    if (options.obs_delay_ms < 0.0 || options.obs_jitter_ms < 0.0 || options.cmd_delay_ms < 0.0 ||
        options.cmd_jitter_ms < 0.0 || options.speed_sigma < 0.0 || options.steer_sigma < 0.0) {
        throw std::invalid_argument("delays, jitter and noise sigmas must be non-negative");
    }
    if (options.target_realtime && options.target_service_ms <= 0.0) {
        throw std::invalid_argument("--target-realtime requires --target-service-ms>0");
    }
    if ((options.target_observation_service_ms > 0.0 || options.target_decision_service_ms > 0.0 ||
         options.target_control_service_ms > 0.0 || options.target_emergency_service_ms > 0.0) &&
        options.target_service_ms <= 0.0) {
        throw std::invalid_argument("--target-*-service-ms requires --target-service-ms>0");
    }
    if ((!options.target_chip.empty() || options.target_chip_frequency_hz != 0U ||
         options.target_service_reference_hz != 0U) &&
        options.target_service_ms <= 0.0) {
        throw std::invalid_argument("--target-chip options require --target-service-ms>0");
    }
    if (options.range_fog_extinction > 0.0 && !options.sensors_enabled) {
        throw std::invalid_argument("--range-fog requires --sensors=on");
    }
    if (options.sensor_triggered_algorithm && !options.sensors_enabled) {
        throw std::invalid_argument("--sensor-triggered=on requires --sensors=on");
    }
    if (options.dual_view_tuning_given && !options.dual_view_enabled) {
        throw std::invalid_argument("--dual-view-* options require --display-layout=dual");
    }
    if (options.frame_store_tuning_given && !options.frame_store_enabled) {
        throw std::invalid_argument("--frame-store-* options require --frame-store=on");
    }
    if (options.vehicle_tuning_given && !options.kinematic_vehicle) {
        throw std::invalid_argument(
            "--wheelbase-m/--max-front-wheel-rad/--max-speed-mps/--servo-to-wheel-rad require "
            "--vehicle-model=kinematic_test");
    }
    if (options.kinematic_vehicle &&
        (options.kinematic_wheelbase_m <= 0.0 || options.kinematic_max_front_wheel_rad <= 0.0 ||
         options.kinematic_max_speed_mps <= 0.0)) {
        throw std::invalid_argument(
            "--vehicle-model=kinematic_test requires explicit --wheelbase-m, "
            "--max-front-wheel-rad and --max-speed-mps");
    }
    if (options.auto_steps < 0 &&
        (!options.auto_params.empty() || !options.screenshot_path.empty() || options.auto_reset)) {
        throw std::invalid_argument(
            "--auto-param/--auto-reset/--screenshot require --auto-steps=N");
    }
    if (options.auto_steps == 0 && (!options.auto_params.empty() || options.auto_reset)) {
        throw std::invalid_argument("--auto-param/--auto-reset require at least one auto step");
    }
    if (!options.scene_auto_ops.empty() && options.auto_steps <= 0) {
        throw std::invalid_argument("--scene-auto-ops requires --auto-steps>0");
    }
    return options;
}

auto source_name(ObservationSource source) -> char const*
{
    return source == ObservationSource::kScreenCapture ? "screen_capture" : "virtual_camera";
}

auto pixel_format_name(fogrescue::core::PixelFormat format) -> char const*
{
    switch (format) {
        case fogrescue::core::PixelFormat::kRgb8:
            return "rgb8";
        case fogrescue::core::PixelFormat::kBgr8:
            return "bgr8";
        case fogrescue::core::PixelFormat::kGray8:
            return "gray8";
    }
    return "unknown";
}

auto model_task_name(fogrescue::core::ModelTask task) -> char const*
{
    return task == fogrescue::core::ModelTask::kClassification ? "classification" : "detection";
}

auto model_layout_name(fogrescue::core::TensorLayout layout) -> char const*
{
    return layout == fogrescue::core::TensorLayout::kNchw ? "nchw" : "nhwc";
}

auto model_color_name(fogrescue::core::ColorOrder order) -> char const*
{
    return order == fogrescue::core::ColorOrder::kRgb ? "rgb" : "bgr";
}

auto model_resize_name(fogrescue::core::ResizeMode mode) -> char const*
{
    return mode == fogrescue::core::ResizeMode::kNearest ? "nearest" : "bilinear";
}

auto steering_kind_name(fogrescue::core::SteeringKind kind) -> char const*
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

auto trim_to_width(Font font, std::string text, float size, float max_width) -> std::string
{
    if (text_width(font, text, size) <= max_width) {
        return text;
    }
    while (!text.empty() && text_width(font, text + "...", size) > max_width) {
        text.pop_back();
    }
    return text + "...";
}

auto wrap_text(Font font, std::string const& text, float size, float max_width)
    -> std::vector<std::string>
{
    std::vector<std::string> lines;
    if (text.empty()) {
        return lines;
    }
    std::istringstream stream(text);
    std::string word;
    std::string current;
    while (stream >> word) {
        std::string candidate = current;
        if (!candidate.empty()) {
            candidate.push_back(' ');
        }
        candidate += word;
        if (text_width(font, candidate, size) <= max_width) {
            current = candidate;
            continue;
        }
        if (!current.empty()) {
            lines.push_back(current);
            current.clear();
        }
        if (text_width(font, word, size) <= max_width) {
            current = word;
            continue;
        }
        for (char character : word) {
            const std::string next = current + character;
            if (text_width(font, next, size) > max_width && !current.empty()) {
                lines.push_back(current);
                current.assign(1, character);
            } else {
                current = next;
            }
        }
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

auto default_ui_font_candidates() -> std::vector<std::string>
{
    return {
#if defined(_WIN32)
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/arial.ttf",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
#endif
    };
}

auto getenv_path(std::string const& name) -> std::filesystem::path
{
    std::string value;
#if defined(_MSC_VER)
    char* raw = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&raw, &length, name.c_str()) == 0 && raw != nullptr) {
        value = raw;
        // fogre-lint: handled c-alloc: _dupenv_s buffer copied then released immediately
        std::free(raw);
    }
#else
    char const* raw = std::getenv(name.c_str());
    if (raw != nullptr) {
        value = raw;
    }
#endif
    if (value.empty()) {
        return {};
    }
    return std::filesystem::path(value);
}

auto build_model_config(CliOptions const& options) -> ModelWorkspaceConfig
{
    ModelWorkspaceConfig config;
    config.backend_text = options.model_backend;
    if (options.model_backend == "onnx") {
        config.backend = ModelBackend::kOnnx;
    } else if (options.model_backend == "tflite") {
        config.backend = ModelBackend::kTflite;
    } else {
        config.backend = ModelBackend::kNone;
    }
    config.profile_path = options.model_profile_path;
    config.model_path = options.model_path;
    if (config.backend == ModelBackend::kOnnx) {
        config.runtime_library_path = !options.ort_library_path.empty()
                                          ? options.ort_library_path
                                          : getenv_path("FOGRE_ORT_LIBRARY");
    } else if (config.backend == ModelBackend::kTflite) {
        config.runtime_library_path = !options.litert_library_path.empty()
                                          ? options.litert_library_path
                                          : getenv_path("FOGRE_LITERT_LIBRARY");
    }
    config.supplied_any_option = !options.model_backend.empty() ||
                                 !options.model_profile_path.empty() ||
                                 !options.model_path.empty() || !options.ort_library_path.empty() ||
                                 !options.litert_library_path.empty();
    return config;
}

auto build_algorithm_config(CliOptions const& options) -> AlgorithmWorkspaceConfig
{
    AlgorithmWorkspaceConfig config;
    config.plugin_path = options.algorithm_plugin_path;
    config.supplied_any_option = !options.algorithm_plugin_path.empty();
    return config;
}

auto build_replay_config(CliOptions const& options) -> ReplayWorkspaceConfig
{
    ReplayWorkspaceConfig config;
    config.playback_rate = options.replay_rate;
    config.event_kind_filter = options.replay_filter_kind;
    config.event_search = options.replay_search;
    if (options.replay_log_supplied) {
        config.log_path = options.replay_log_path;
        config.supplied_any_option = true;
        return config;
    }
    const std::filesystem::path default_log = options.out_dir / "experiment.json";
    config.log_path = default_log;
    config.supplied_any_option = std::filesystem::exists(default_log);
    return config;
}

auto build_scene_workspace_config(CliOptions const& options) -> SceneWorkspaceConfig
{
    SceneWorkspaceConfig config;
    config.scene_path = options.scene_path;
    config.save_path = options.scene_save_path;
    config.supplied_any_option = true;
    return config;
}

void update_replay_preview_texture(ReplayWorkspace const* workspace, UiState& state,
                                   TextureSlot& replay_tex)
{
    if (workspace == nullptr) {
        if (replay_tex.valid()) {
            replay_tex.clear();
        }
        state.replay_tex_valid = false;
        return;
    }
    const ReplayWorkspaceState& replay_state = workspace->state();
    const auto& frame = replay_state.frame;
    const bool has_frame = !frame.rgb.empty() && frame.width > 0 && frame.height > 0;
    if (!has_frame) {
        if (replay_tex.valid()) {
            replay_tex.clear();
        }
        state.replay_tex_valid = false;
        return;
    }
    const bool changed = !state.replay_tex_valid || state.replay_tex_frame_id != frame.frame_id ||
                         state.replay_tex_generation != frame.generation ||
                         state.replay_tex_width != static_cast<std::uint64_t>(frame.width) ||
                         state.replay_tex_height != static_cast<std::uint64_t>(frame.height) ||
                         state.replay_tex_load_serial != replay_state.load_serial;
    if (changed) {
        replay_tex.update(frame.width, frame.height, frame.rgb.data(), true);
        state.replay_tex_frame_id = frame.frame_id;
        state.replay_tex_generation = frame.generation;
        state.replay_tex_width = static_cast<std::uint64_t>(frame.width);
        state.replay_tex_height = static_cast<std::uint64_t>(frame.height);
        state.replay_tex_load_serial = replay_state.load_serial;
        state.replay_tex_valid = replay_tex.valid();
    }
}

void update_model_preview_texture(ModelWorkspace const* workspace, UiState& state,
                                  TextureSlot& preview_tex)
{
    if (workspace == nullptr) {
        if (preview_tex.valid()) {
            preview_tex.clear();
        }
        state.have_model_preview = false;
        return;
    }
    const ModelWorkspaceState& model_state = workspace->state();
    const bool has_preview = model_state.has_result && model_state.preview.width > 0 &&
                             model_state.preview.height > 0 && !model_state.preview.rgb.empty();
    if (!has_preview) {
        if (preview_tex.valid()) {
            preview_tex.clear();
        }
        state.have_model_preview = false;
        return;
    }
    const bool changed = !state.have_model_preview ||
                         state.model_preview_success_count != model_state.success_count ||
                         state.model_preview_frame_id != model_state.result_frame_id ||
                         state.model_preview_generation != model_state.result_generation;
    if (changed) {
        preview_tex.update(model_state.preview.width, model_state.preview.height,
                           model_state.preview.rgb.data(), true);
        state.model_preview_success_count = model_state.success_count;
        state.model_preview_frame_id = model_state.result_frame_id;
        state.model_preview_generation = model_state.result_generation;
        state.have_model_preview = preview_tex.valid();
    }
}

auto summarize_event(std::string const& kind, std::string const& payload_json) -> std::string
{
    using Json = nlohmann::json;
    Json payload = Json::parse(payload_json, nullptr, false);
    if (payload.is_discarded() || !payload.is_object()) {
        return trim_to_width(GetFontDefault(), payload_json, 12.0f, 240.0f);
    }
    auto string_field = [&](char const* key, char const* fallback = "") -> std::string {
        auto it = payload.find(key);
        if (it == payload.end()) {
            return fallback;
        }
        if (it->is_string()) {
            return it->get<std::string>();
        }
        return it->dump();
    };
    auto number_field = [&](char const* key, double fallback = 0.0) -> double {
        auto it = payload.find(key);
        if (it == payload.end() || !it->is_number()) {
            return fallback;
        }
        return it->get<double>();
    };
    auto unsigned_field = [&](char const* key, std::uint64_t fallback = 0ULL) -> std::uint64_t {
        auto it = payload.find(key);
        if (it == payload.end() || !it->is_number()) {
            return fallback;
        }
        if (it->is_number_unsigned()) {
            return it->get<std::uint64_t>();
        }
        if (it->is_number_integer()) {
            const auto signed_value = it->get<std::int64_t>();
            return signed_value >= 0 ? static_cast<std::uint64_t>(signed_value) : fallback;
        }
        return fallback;
    };
    auto int_field = [&](char const* key, int fallback = 0) -> int {
        const std::uint64_t value = unsigned_field(key, static_cast<std::uint64_t>(fallback));
        if (value > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            return fallback;
        }
        return static_cast<int>(value);
    };
    auto bool_field = [&](char const* key, bool fallback = false) -> bool {
        auto it = payload.find(key);
        if (it == payload.end() || !it->is_boolean()) {
            return fallback;
        }
        return it->get<bool>();
    };
    if (kind == "session_start") {
        return fmt("start generation=%llu",
                   static_cast<unsigned long long>(unsigned_field("generation")));
    }
    if (kind == "session_reset") {
        return fmt("reset gen %llu -> %llu",
                   static_cast<unsigned long long>(unsigned_field("old_generation")),
                   static_cast<unsigned long long>(unsigned_field("new_generation")));
    }
    if (kind == "frame_submit") {
        return fmt("frame #%llu gen=%llu %dx%d %s %s",
                   static_cast<unsigned long long>(unsigned_field("frame_id")),
                   static_cast<unsigned long long>(unsigned_field("session_generation")),
                   int_field("width"), int_field("height"), string_field("pixel_format").c_str(),
                   string_field("result").c_str());
    }
    if (kind == "observation") {
        const double capture = number_field("capture_time_ns");
        const double delivery = number_field("actual_delivery_time_ns");
        return fmt("frame #%llu delivered %.1fms %s %dx%d%s",
                   static_cast<unsigned long long>(unsigned_field("frame_id")),
                   (delivery - capture) / 1.0e6, string_field("source").c_str(), int_field("width"),
                   int_field("height"), bool_field("frame_pixels_recorded") ? " pixels" : "");
    }
    if (kind == "debug_output") {
        const std::size_t texts =
            payload.contains("texts") && payload["texts"].is_array() ? payload["texts"].size() : 0U;
        const std::size_t detections =
            payload.contains("detections") && payload["detections"].is_array()
                ? payload["detections"].size()
                : 0U;
        return fmt("frame #%llu texts=%zu detections=%zu",
                   static_cast<unsigned long long>(unsigned_field("source_frame_id")), texts,
                   detections);
    }
    if (kind == "algorithm_timing") {
        return fmt("frame #%llu wall=%.2fms applied=%s",
                   static_cast<unsigned long long>(unsigned_field("frame_id")),
                   number_field("wall_duration_ns") / 1.0e6, bool_field("applied") ? "yes" : "no");
    }
    if (kind == "effective_command") {
        return fmt("cmd #%llu v=%.3f%+.3f->%.3f steer=%.4f%+.4f->%.4f",
                   static_cast<unsigned long long>(unsigned_field("command_sequence")),
                   number_field("original_speed_mps"), number_field("speed_noise_delta_mps"),
                   number_field("effective_speed_mps"), number_field("original_steering_value"),
                   number_field("steering_noise_delta"), number_field("effective_steering_value"));
    }
    if (kind == "parameter_change") {
        return fmt("%s=%s applied=%s", string_field("name").c_str(), string_field("value").c_str(),
                   bool_field("applied") ? "yes" : "no");
    }
    if (kind == "mission_event") {
        return fmt("rule=%s type=%s label=%s", string_field("rule_id").c_str(),
                   string_field("type").c_str(), string_field("event_label").c_str());
    }
    if (kind == "collision") {
        return fmt("entity=%s interaction=%s penetration=%.3f", string_field("entity_id").c_str(),
                   string_field("interaction").c_str(), number_field("penetration_m"));
    }
    if (kind == "entity_pair_collision") {
        return fmt("a=%s b=%s interaction=%s penetration=%.3f", string_field("entity_a_id").c_str(),
                   string_field("entity_b_id").c_str(), string_field("interaction").c_str(),
                   number_field("penetration_m"));
    }
    if (kind == "error") {
        return string_field("message");
    }
    return payload.dump();
}

void update_timeline(WorkbenchSession& session, UiState& state)
{
    auto const& events = session.events();
    if (!events.empty() && events.back().sequence < state.last_event_sequence) {
        // A fresh recorder restarted its sequence space; drop stale UI entries.
        state.last_event_sequence = 0;
        state.timeline.clear();
    }
    std::vector<fogrescue::core::ExperimentEvent const*> fresh;
    constexpr std::size_t kMaxTimelineEntries = 400U;
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        if (it->sequence <= state.last_event_sequence) {
            break;
        }
        fresh.push_back(&(*it));
        if (fresh.size() >= kMaxTimelineEntries) {
            break;
        }
    }
    for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
        TimelineEntry entry;
        entry.sequence = (*it)->sequence;
        entry.sim_time_ns = (*it)->sim_time_ns;
        entry.generation = (*it)->session_generation;
        entry.kind = (*it)->kind;
        entry.summary = summarize_event((*it)->kind, (*it)->payload_json);
        state.timeline.push_back(std::move(entry));
        state.last_event_sequence = (*it)->sequence;
    }
    while (state.timeline.size() > kMaxTimelineEntries) {
        state.timeline.pop_front();
    }
}

auto tab_to_direct_view(int tab) -> std::optional<ViewKind>
{
    switch (tab) {
        case 0:
            return ViewKind::kDeveloper;
        case 1:
            return ViewKind::kReferee;
        case 3:
            return ViewKind::kVehicleCamera;
        default:
            return std::nullopt;
    }
}

void update_visuals(WorkbenchSession& session, UiState& state, TextureSlot& view_tex,
                    TextureSlot& obs_tex, double now_seconds, bool force_direct)
{
    if (state.page == 0) {
        if (auto kind = tab_to_direct_view(state.active_tab); kind.has_value()) {
            const bool due =
                force_direct || state.force_direct_render || !state.direct_rendered ||
                (now_seconds - state.last_direct_render_seconds) >= kDirectViewIntervalSeconds;
            if (due) {
                RenderedImage const& image = session.render_direct_view(*kind);
                view_tex.update(image.width, image.height, image.pixels.data());
                state.last_direct_render_seconds = now_seconds;
                state.direct_rendered = true;
                state.force_direct_render = false;
            }
        } else if (state.active_tab == 2) {
            if (RenderedImage const* display = session.latest_display_image(); display != nullptr) {
                const ViewKey key{2, session.runtime().generation(),
                                  static_cast<std::uint64_t>(display->world_time_ns)};
                if (!state.have_aux_key || !(key == state.aux_key)) {
                    view_tex.update(display->width, display->height, display->pixels.data());
                    state.aux_key = key;
                    state.have_aux_key = true;
                }
            }
        } else if (state.active_tab == 4) {
            if (Frame const* captured = session.latest_captured_frame(); captured != nullptr) {
                const ViewKey key{4, captured->session_generation(), captured->frame_id()};
                if (!state.have_aux_key || !(key == state.aux_key)) {
                    view_tex.update(captured->width(), captured->height(), captured->data());
                    state.aux_key = key;
                    state.have_aux_key = true;
                }
            }
        }
    }

    const auto observation = session.latest_delivered_observation();
    if (observation.has_value()) {
        const ViewKey key{9, observation->session_generation, observation->frame_id};
        if (!state.have_obs_key || !(key == state.obs_key)) {
            const Frame& frame = observation->frame;
            obs_tex.update(frame.width(), frame.height(), frame.data());
            state.obs_key = key;
            state.have_obs_key = true;
        }
    } else if (state.have_obs_key || obs_tex.valid()) {
        obs_tex.clear();
        state.have_obs_key = false;
    }
}

void draw_badge(Font font, float& x, float y, std::string const& text, Color color)
{
    const float width = text_width(font, text, 13.0f) + 14.0f;
    const Rectangle rect{x, y, width, 26.0f};
    DrawRectangleRounded(rect, 0.25f, 6, Color{26, 30, 38, 255});
    DrawRectangleRoundedLinesEx(rect, 0.25f, 6, 1.0f, color);
    draw_text_centered(font, text, RectF{x, y, width, 26.0f}, 13.0f, color);
    x += width + 8.0f;
}

void draw_view_panel(Font font, WorkbenchSession& session, UiState& state,
                     TextureSlot const& view_tex, RectF rect, bool interactive, UiActions& actions)
{
    RectF const content = draw_panel(font, rect, "WORLD VIEW");
    const float gap = 4.0f;
    const float tab_width =
        (content.w - gap * static_cast<float>(kTabCount - 1)) / static_cast<float>(kTabCount);
    for (int i = 0; i < kTabCount; ++i) {
        const RectF tab_rect{content.x + static_cast<float>(i) * (tab_width + gap), content.y,
                             tab_width, 26.0f};
        if (draw_button(font, tab_rect, kTabNames[i], state.active_tab == i, true, interactive,
                        kColorAccent)) {
            actions.select_tab = i;
        }
    }
    const RectF image_area{content.x, content.y + 32.0f, content.w, content.h - 32.0f};
    const ImagePlacement placement = draw_image_fit(
        view_tex.texture(), view_tex.width(), view_tex.height(), image_area, Color{8, 10, 14, 255});
    if (!placement.valid) {
        draw_text(font, "view not rendered yet", image_area.x + 8.0f, image_area.y + 8.0f, 14.0f,
                  kColorMuted);
        return;
    }
    std::string label;
    Color label_color = kColorAccent;
    if (state.active_tab == 0) {
        label = fmt("DEVELOPER  %dx%d  debug_overlay=ON  algorithm_input=NO", view_tex.width(),
                    view_tex.height());
        label_color = kColorYellow;
    } else if (state.active_tab == 1) {
        label = fmt("REFEREE  %dx%d  debug_overlay=OFF  algorithm_input=NO", view_tex.width(),
                    view_tex.height());
    } else if (state.active_tab == 2) {
        label =
            fmt("COMPETITION DISPLAY  %dx%d  screen source", view_tex.width(), view_tex.height());
    } else if (state.active_tab == 3) {
        label = fmt("VEHICLE CAMERA  %dx%d  direct virtual camera  algorithm_input=YES",
                    view_tex.width(), view_tex.height());
        label_color = kColorGreen;
    } else {
        label = fmt("CAPTURE CAMERA  %dx%d  latest kScreenCapture frame", view_tex.width(),
                    view_tex.height());
        label_color = kColorGreen;
    }
    const float strip_h = 24.0f;
    DrawRectangleRec(Rectangle{placement.image_rect.x, placement.image_rect.bottom() - strip_h,
                               placement.image_rect.w, strip_h},
                     Color{10, 13, 18, 210});
    draw_text(font, trim_to_width(font, label, 13.0f, placement.image_rect.w - 12.0f),
              placement.image_rect.x + 6.0f, placement.image_rect.bottom() - strip_h + 5.0f, 13.0f,
              label_color);
    (void)session;
}

void draw_observation_panel(Font font, WorkbenchSession& session, TextureSlot const& obs_tex,
                            RectF rect)
{
    RectF const content = draw_panel(font, rect, "ALGORITHM OBSERVATION (DELIVERED)");
    const auto observation = session.latest_delivered_observation();
    if (!observation.has_value()) {
        draw_text(font, "waiting for delivered observation...", content.x + 6.0f, content.y + 6.0f,
                  14.0f, kColorMuted);
        draw_text(font,
                  fmt("image delay = %.1f ms",
                      static_cast<double>(session.config().observation_delay_ns) / 1.0e6),
                  content.x + 6.0f, content.y + 26.0f, 13.0f, kColorMuted);
        return;
    }
    const Frame& frame = observation->frame;
    const float info_h = 18.0f;
    const float image_h = std::max(40.0f, content.h * 0.66f);
    const RectF image_area{content.x, content.y, content.w, image_h};
    const ImagePlacement placement = draw_image_fit(
        obs_tex.texture(), obs_tex.width(), obs_tex.height(), image_area, Color{8, 10, 14, 255});
    const fogrescue::core::DebugOutput* debug = session.debug_output_for(frame);
    if (debug != nullptr) {
        draw_detections(font, placement, frame.width(), frame.height(), debug->detections, 12.0f);
    }

    const double age_ms =
        static_cast<double>(session.runtime().now_ns() - frame.capture_time_ns()) / 1.0e6;
    const double latency_ms =
        static_cast<double>(observation->actual_delivery_time_ns - frame.capture_time_ns()) / 1.0e6;
    const std::string info =
        fmt("frame #%llu gen %llu | %s | %dx%d | age %.1f ms latency %.1f ms",
            static_cast<unsigned long long>(frame.frame_id()),
            static_cast<unsigned long long>(frame.session_generation()),
            source_name(frame.source()), frame.width(), frame.height(), age_ms, latency_ms);
    draw_text(font, trim_to_width(font, info, 12.0f, content.w), content.x,
              image_area.bottom() + 2.0f, 12.0f, kColorAccent);

    float y = image_area.bottom() + info_h + 2.0f;
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    if (debug == nullptr) {
        draw_text(font,
                  fmt("debug output: no matching result for frame #%llu (pending/stale)",
                      static_cast<unsigned long long>(frame.frame_id())),
                  content.x, y, 12.0f, kColorYellow);
    } else {
        draw_text(font,
                  fmt("debug output matched frame #%llu (texts=%zu detections=%zu)",
                      static_cast<unsigned long long>(debug->source_frame_id), debug->texts.size(),
                      debug->detections.size()),
                  content.x, y, 12.0f, kColorGreen);
        y += 17.0f;
        for (auto const& text : debug->texts) {
            if (y + 14.0f > content.bottom()) {
                break;
            }
            draw_text(font, trim_to_width(font, "- " + text, 12.0f, content.w), content.x, y, 12.0f,
                      kColorText);
            y += 15.0f;
        }
        for (auto const& detection : debug->detections) {
            if (y + 14.0f > content.bottom()) {
                break;
            }
            draw_text(font,
                      fmt("box %s conf=%.2f (%.0f,%.0f %.0fx%.0f)", detection.label.c_str(),
                          detection.confidence, detection.x_px, detection.y_px, detection.width_px,
                          detection.height_px),
                      content.x, y, 12.0f, kColorGreen);
            y += 15.0f;
        }
    }
    EndScissorMode();
}

void draw_timeline_panel(Font font, UiState& state, RectF rect, bool interactive)
{
    RectF const content = draw_panel(font, rect, "EVENT TIMELINE");
    const std::string count_text = fmt("%zu events", state.timeline.size());
    draw_text(font, count_text, rect.x + rect.w - text_width(font, count_text, 12.0f) - 12.0f,
              rect.y + 6.0f, 12.0f, kColorMuted);
    if (interactive && content.contains(GetMousePosition())) {
        const float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            state.timeline_scroll_lines += static_cast<double>(wheel) * 3.0;
        }
    }
    const float line_h = 15.0f;
    const int max_rows = std::max(1, static_cast<int>(content.h / line_h));
    const int total = static_cast<int>(state.timeline.size());
    const double max_scroll = static_cast<double>(std::max(0, total - max_rows));
    state.timeline_scroll_lines = std::clamp(state.timeline_scroll_lines, 0.0, max_scroll);
    int end_row = total - static_cast<int>(state.timeline_scroll_lines);
    end_row = std::clamp(end_row, 0, total);
    const int start_row = std::max(0, end_row - max_rows);

    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    float y = content.y;
    for (int i = start_row; i < end_row; ++i) {
        auto const& entry = state.timeline[static_cast<std::size_t>(i)];
        const bool is_last = (i == total - 1);
        const Color base = is_last ? kColorText : kColorMuted;
        const std::string prefix =
            fmt("%7.1fms g%llu ", static_cast<double>(entry.sim_time_ns) / 1.0e6,
                static_cast<unsigned long long>(entry.generation));
        const std::string kind = trim_to_width(font, entry.kind, 12.0f, 104.0f);
        draw_text(font, prefix + kind, content.x, y, 12.0f,
                  entry.kind == "error" ? kColorRed : base);
        const float kind_w = text_width(font, prefix + kind + " ", 12.0f);
        const std::string summary =
            trim_to_width(font, entry.summary, 12.0f, std::max(20.0f, content.w - kind_w));
        draw_text(font, summary, content.x + kind_w, y, 12.0f,
                  entry.kind == "error" ? kColorRed : base);
        y += line_h;
    }
    EndScissorMode();
}

void draw_telemetry_panel(Font font, WorkbenchSession& session, RectF rect)
{
    RectF const content = draw_panel(font, rect, "TELEMETRY / INSPECTOR");
    const auto telemetry = session.telemetry();
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    float y = content.y;
    const float line_h = 16.0f;
    auto line = [&](std::string const& text, Color color = kColorText) {
        if (y + 13.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, 13.0f, content.w), content.x, y, 13.0f, color);
        y += line_h;
    };
    line(fmt("sim_time %.1f ms | gen %llu | %s", static_cast<double>(telemetry.sim_time_ns) / 1.0e6,
             static_cast<unsigned long long>(telemetry.generation),
             telemetry.paused ? "PAUSED" : "RUNNING"),
         telemetry.paused ? kColorYellow : kColorGreen);
    line(fmt("healthy=%d errors=%llu history_drop=%llu", telemetry.healthy ? 1 : 0,
             static_cast<unsigned long long>(telemetry.algorithm_errors),
             static_cast<unsigned long long>(telemetry.history_dropped)));
    line(fmt("obs delivered=%llu pending=%zu drop=%llu stale=%llu order_drop=%llu",
             static_cast<unsigned long long>(telemetry.delivered_observations),
             telemetry.observation_pending,
             static_cast<unsigned long long>(telemetry.observation_dropped +
                                             telemetry.observation_rejected_full),
             static_cast<unsigned long long>(telemetry.observation_stale_rejected +
                                             telemetry.observation_stale_discarded),
             static_cast<unsigned long long>(telemetry.observation_out_of_order_dropped)));
    line(fmt("cmd submitted=%llu effective=%llu pending=%zu drop=%llu invalid=%llu",
             static_cast<unsigned long long>(telemetry.submitted_commands),
             static_cast<unsigned long long>(telemetry.effective_commands),
             telemetry.command_pending,
             static_cast<unsigned long long>(telemetry.command_dropped +
                                             telemetry.command_rejected_full),
             static_cast<unsigned long long>(telemetry.command_invalid_rejected)));
    if (telemetry.latest_frame_age_ns.has_value() &&
        telemetry.latest_observation_latency_ns.has_value()) {
        line(fmt("frame_age %.1f ms | latency %.1f ms | lag %.1f ms",
                 static_cast<double>(*telemetry.latest_frame_age_ns) / 1.0e6,
                 static_cast<double>(*telemetry.latest_observation_latency_ns) / 1.0e6,
                 telemetry.latest_observation_lag_ns.has_value()
                     ? static_cast<double>(*telemetry.latest_observation_lag_ns) / 1.0e6
                     : 0.0));
    } else {
        line("frame_age - | latency - | lag -", kColorMuted);
    }
    line(fmt("algo wall=%.2f ms apply=%.1f ms frames=%llu",
             telemetry.last_algorithm_wall_duration_ns.has_value()
                 ? static_cast<double>(*telemetry.last_algorithm_wall_duration_ns) / 1.0e6
                 : 0.0,
             telemetry.last_algorithm_application_time_ns.has_value()
                 ? static_cast<double>(*telemetry.last_algorithm_application_time_ns) / 1.0e6
                 : 0.0,
             static_cast<unsigned long long>(session.algorithm_frames_processed())));
    if (telemetry.target_timing_enabled) {
        line(fmt("target service=%.2f ms completion=%.1f ms miss=%d dropped=%llu",
                 telemetry.last_target_service_time_ns.has_value()
                     ? static_cast<double>(*telemetry.last_target_service_time_ns) / 1.0e6
                     : 0.0,
                 telemetry.last_target_completion_time_ns.has_value()
                     ? static_cast<double>(*telemetry.last_target_completion_time_ns) / 1.0e6
                     : 0.0,
                 telemetry.last_target_deadline_missed ? 1 : 0,
                 static_cast<unsigned long long>(telemetry.target_timing_dropped_jobs)),
             kColorAccent);
    }
    if (!telemetry.target_chip_id.empty()) {
        line(fmt("chip %s max=%.2fGHz eff=%.2fGHz ref=%.2fGHz (vendor specs, not cycle-accurate)",
                 telemetry.target_chip_id.c_str(),
                 static_cast<double>(telemetry.target_chip_max_frequency_hz) / 1.0e9,
                 static_cast<double>(telemetry.target_effective_frequency_hz) / 1.0e9,
                 static_cast<double>(telemetry.target_reference_frequency_hz) / 1.0e9),
             kColorYellow);
    }
    line(fmt("events=%zu/%llu dropped=%d", session.events().size(),
             static_cast<unsigned long long>(telemetry.recorded_events),
             telemetry.dropped_events > 0 ? 1 : 0));
    line(fmt("vehicle %s [%s] calibrated=%d",
             telemetry.vehicle_model_id.empty() ? "none" : telemetry.vehicle_model_id.c_str(),
             telemetry.vehicle_calibration_status.c_str(), telemetry.vehicle_calibrated ? 1 : 0),
         telemetry.vehicle_calibrated ? kColorText : kColorYellow);
    if (!telemetry.mission_id.empty()) {
        line(fmt("mission %s [%s] events=%llu", telemetry.mission_id.c_str(),
                 telemetry.mission_status.c_str(),
                 static_cast<unsigned long long>(telemetry.mission_events_recorded)));
    }
    const auto pose = session.runtime().current_snapshot()->physical.vehicle_pose;
    line(fmt("pose x=%.3f y=%.3f yaw=%.3f rad", pose.x_m, pose.y_m, pose.yaw_rad));
    if (const auto* sensors = session.runtime().latest_sensor_output(); sensors != nullptr) {
        std::size_t detections = 0;
        for (auto const& sample : sensors->range_sensors) {
            detections += sample.detections.size();
        }
        line(fmt("sensors imu=%d enc=%d range_samples=%zu dets=%zu",
                 sensors->imu.has_value() ? 1 : 0, sensors->encoder.has_value() ? 1 : 0,
                 sensors->range_sensors.size(), detections),
             kColorAccent);
    }
    if (session.runtime().collision_event_count() > 0U) {
        std::size_t physical = 0;
        std::size_t virtual_task = 0;
        for (auto const& event : session.runtime().collision_events()) {
            if (event.interaction == fogrescue::core::InteractionKind::kPhysical) {
                ++physical;
            } else {
                ++virtual_task;
            }
        }
        line(fmt("collisions=%llu physical=%zu virtual_task=%zu (uncalibrated)",
                 static_cast<unsigned long long>(session.runtime().collision_event_count()),
                 physical, virtual_task),
             kColorYellow);
    }
    if (const auto* localization = session.runtime().latest_localization();
        localization != nullptr) {
        const double age_ms =
            static_cast<double>(telemetry.sim_time_ns - localization->source_time_ns) / 1.0e6;
        line(fmt("localization valid=%d x=%.3f y=%.3f yaw=%.3f age=%.1f ms",
                 localization->valid ? 1 : 0, localization->x_m, localization->y_m,
                 localization->yaw_rad, age_ms),
             kColorAccent);
    }
    EndScissorMode();
}

void draw_command_panel(Font font, WorkbenchSession& session, RectF rect)
{
    RectF const content = draw_panel(font, rect, "COMMAND PROVENANCE");
    const auto command = session.latest_effective_command();
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    if (!command.has_value()) {
        draw_text(font, "no effective command yet", content.x, content.y, 13.0f, kColorMuted);
        EndScissorMode();
        return;
    }
    float y = content.y;
    auto line = [&](std::string const& text, Color color = kColorText) {
        if (y + 13.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, 13.0f, content.w), content.x, y, 13.0f, color);
        y += 18.0f;
    };
    line(fmt("seq #%llu gen %llu kind %s",
             static_cast<unsigned long long>(command->command_sequence),
             static_cast<unsigned long long>(command->session_generation),
             steering_kind_name(command->steering_kind)));
    line(fmt("speed orig=%.3f delta=%+.3f effective=%.3f m/s", command->original_speed_mps,
             command->speed_noise_delta_mps, command->effective_speed_mps),
         kColorGreen);
    line(fmt("steer orig=%.4f delta=%+.4f effective=%.4f", command->original_steering_value,
             command->steering_noise_delta, command->effective_steering_value),
         kColorAccent);
    line(fmt("issued %.1f ms -> target %.1f ms -> actual %.1f ms",
             static_cast<double>(command->issued_time_ns) / 1.0e6,
             static_cast<double>(command->target_effective_time_ns) / 1.0e6,
             static_cast<double>(command->actual_effective_time_ns) / 1.0e6));
    line(fmt(
        "effective delay %.1f ms",
        static_cast<double>(command->actual_effective_time_ns - command->issued_time_ns) / 1.0e6));
    EndScissorMode();
}

void draw_plots_panel(Font font, WorkbenchSession& session, RectF rect)
{
    RectF const content = draw_panel(font, rect, "TIME-SERIES (same simulation time axis)");
    PlotSeries original{"orig m/s", {}, kColorYellow};
    PlotSeries effective{"eff m/s", {}, kColorGreen};
    auto const& commands = session.runtime().effective_commands();
    const std::size_t cmd_start = commands.size() > 120U ? commands.size() - 120U : 0U;
    for (std::size_t i = cmd_start; i < commands.size(); ++i) {
        auto const& command = commands[i];
        const double x_ms = static_cast<double>(command.actual_effective_time_ns) / 1.0e6;
        original.points.push_back(PlotPoint{x_ms, command.original_speed_mps});
        effective.points.push_back(PlotPoint{x_ms, command.effective_speed_mps});
    }
    PlotSeries latency{"latency ms", {}, kColorAccent};
    PlotSeries lag{"lag ms", {}, kColorOrange};
    auto const& observations = session.runtime().delivered_observations();
    const std::size_t obs_start = observations.size() > 120U ? observations.size() - 120U : 0U;
    for (std::size_t i = obs_start; i < observations.size(); ++i) {
        auto const& observation = observations[i];
        const double x_ms = static_cast<double>(observation.actual_delivery_time_ns) / 1.0e6;
        latency.points.push_back(
            PlotPoint{x_ms, static_cast<double>(observation.actual_delivery_time_ns -
                                                observation.frame.capture_time_ns()) /
                                1.0e6});
        lag.points.push_back(
            PlotPoint{x_ms, static_cast<double>(observation.actual_delivery_time_ns -
                                                observation.target_delivery_time_ns) /
                                1.0e6});
    }
    const float half = content.h * 0.5f;
    const RectF top_plot{content.x, content.y, content.w, half};
    const RectF bottom_plot{content.x, content.y + half, content.w, half};
    draw_plot(font, top_plot, "Command speed", "time ms", "m/s", {original, effective}, 11.0f);
    draw_plot(font, bottom_plot, "Observation timing", "time ms", "ms", {latency, lag}, 11.0f);
}

void draw_controls_panel(Font font, WorkbenchSession& session, UiState& state, RectF rect,
                         bool interactive, UiActions& actions)
{
    RectF const content = draw_panel(font, rect, "CONTROLS");
    float x = content.x;
    const float y = content.y;
    const float h = 26.0f;
    const float gap = 4.0f;
    auto next_button = [&](float width) -> RectF {
        RectF r{x, y, width, h};
        x += width + gap;
        return r;
    };
    if (draw_button(font, next_button(48.0f), state.running ? "Pause" : "Run", state.running, true,
                    interactive, kColorGreen)) {
        actions.toggle_run = true;
    }
    if (draw_button(font, next_button(36.0f), "Step", false, true, interactive, kColorAccent)) {
        actions.step = true;
    }
    if (draw_button(font, next_button(42.0f), "Reset", false, true, interactive, kColorRed)) {
        actions.reset = true;
    }
    if (draw_button(font, next_button(58.0f), fmt("Speed %s", kSpeedLabels[state.speed_index]),
                    false, true, interactive, kColorPurple)) {
        actions.cycle_speed = true;
    }
    if (draw_button(font, next_button(42.0f), "JSON", false, true, interactive)) {
        actions.save_json = true;
    }
    if (draw_button(font, next_button(38.0f), "CSV", false, true, interactive)) {
        actions.save_csv = true;
    }
    if (draw_button(font, next_button(48.0f), "Model", false, true, interactive, kColorOrange)) {
        actions.toggle_page = true;
    }
    if (draw_button(font, next_button(44.0f), "Algo", false, true, interactive, kColorOrange)) {
        actions.algorithm_toggle_page = true;
    }
    if (draw_button(font, next_button(76.0f), "Use Demo", false, true, interactive, kColorGreen)) {
        actions.activate_demo = true;
    }
    if (draw_button(font, next_button(56.0f), "Replay", false, true, interactive, kColorAccent)) {
        actions.replay_toggle_page = true;
    }

    const auto config = session.algorithm_config();
    const float row2_y = content.y + 29.0f;
    const float row3_y = content.y + 54.0f;
    auto param_pair = [&](float row_x, float row_y, std::string const& label,
                          std::string const& name, double value, double step) {
        if (row_y + 22.0f > content.bottom()) {
            return;
        }
        draw_text(font, label, row_x, row_y + 4.0f, 13.0f, kColorText);
        const float button_x = row_x + 138.0f;
        if (draw_button(font, RectF{button_x, row_y, 38.0f, 22.0f}, "-", false, true,
                        interactive)) {
            actions.has_param = true;
            actions.param_name = name;
            actions.param_value = value - step;
        }
        if (draw_button(font, RectF{button_x + 42.0f, row_y, 38.0f, 22.0f}, "+", false, true,
                        interactive)) {
            actions.has_param = true;
            actions.param_name = name;
            actions.param_value = value + step;
        }
    };
    param_pair(content.x, row2_y, fmt("Cruise %.2f m/s", config.cruise_speed_mps),
               "demo_vision.cruise_speed_mps", config.cruise_speed_mps, 0.1);
    param_pair(content.x + content.w * 0.5f, row2_y,
               fmt("Slowed %.2f m/s", config.slowed_speed_mps), "demo_vision.slowed_speed_mps",
               config.slowed_speed_mps, 0.1);
    param_pair(content.x, row3_y, fmt("SteerGain %.2f rad", config.steering_gain_rad),
               "demo_vision.steering_gain_rad", config.steering_gain_rad, 0.05);
}

void draw_model_controls_panel(Font font, ModelWorkspace const* workspace, UiState& state,
                               RectF rect, bool interactive, UiActions& actions)
{
    RectF const content = draw_panel(font, rect, "MODEL WORKSPACE");
    float x = content.x;
    const float y = content.y;
    const float h = 26.0f;
    auto next_button = [&](float width) -> RectF {
        RectF r{x, y, width, h};
        x += width + 5.0f;
        return r;
    };
    if (draw_button(font, next_button(62.0f), "Main", false, true, interactive, kColorAccent)) {
        actions.go_main = true;
    }
    if (draw_button(font, next_button(76.0f), "Reload", false, true, interactive, kColorYellow)) {
        actions.model_reload = true;
    }
    const bool ready = workspace != nullptr && workspace->state().status == "ready";
    if (draw_button(font, next_button(56.0f), "Run", false, ready, interactive, kColorGreen)) {
        actions.model_run = true;
    }
    if (draw_button(font, next_button(96.0f), state.model_auto_run ? "Auto: ON" : "Auto: OFF",
                    state.model_auto_run, true, interactive, kColorPurple)) {
        actions.model_toggle_auto = true;
    }
    if (draw_button(font, next_button(88.0f), "Use Active", false, ready, interactive,
                    kColorOrange)) {
        actions.activate_model = true;
    }
    if (draw_button(font, next_button(84.0f), "Use Demo", false, true, interactive, kColorGreen)) {
        actions.activate_demo = true;
    }
    draw_text(font,
              trim_to_width(font,
                            "F7 Run | F8 Reload | M Main/Model | Use Active switches runtime "
                            "algorithm",
                            11.0f, content.w),
              content.x, content.y + 32.0f, 11.0f, kColorMuted);
}

void draw_model_source_panel(Font font, WorkbenchSession& session, ModelWorkspace const* workspace,
                             TextureSlot const& obs_tex, RectF rect)
{
    RectF const content =
        draw_panel(font, rect, "MODEL INPUT FRAME (latest delivered observation)");
    const auto observation = session.latest_delivered_observation();
    if (!observation.has_value()) {
        draw_text(font, "waiting for delivered observation...", content.x + 6.0f, content.y + 6.0f,
                  14.0f, kColorMuted);
        return;
    }
    const Frame& frame = observation->frame;
    const float info_h = 20.0f;
    const RectF image_area{content.x, content.y, content.w, std::max(40.0f, content.h - info_h)};
    const ImagePlacement placement = draw_image_fit(
        obs_tex.texture(), obs_tex.width(), obs_tex.height(), image_area, Color{8, 10, 14, 255});
    const ModelWorkspaceState* model_state = workspace != nullptr ? &workspace->state() : nullptr;
    bool matched = false;
    bool stale = false;
    if (model_state != nullptr && model_state->has_result) {
        matched = model_state->result_frame_id == frame.frame_id() &&
                  model_state->result_generation == frame.session_generation();
        stale = !matched;
        if (matched) {
            draw_detections(font, placement, frame.width(), frame.height(), model_state->detections,
                            12.0f);
        }
    }
    const std::string info =
        fmt("frame #%llu gen %llu | %s | %dx%d", static_cast<unsigned long long>(frame.frame_id()),
            static_cast<unsigned long long>(frame.session_generation()),
            source_name(frame.source()), frame.width(), frame.height());
    draw_text(font, trim_to_width(font, info, 12.0f, content.w), content.x,
              image_area.bottom() + 3.0f, 12.0f, kColorAccent);
    if (placement.valid) {
        std::string status;
        Color status_color = kColorMuted;
        if (matched) {
            status = "overlay: model detections matched to this frame";
            status_color = kColorGreen;
        } else if (stale && model_state != nullptr) {
            status = fmt("stale: result bound to frame #%llu gen %llu (not overlaid)",
                         static_cast<unsigned long long>(model_state->result_frame_id),
                         static_cast<unsigned long long>(model_state->result_generation));
            status_color = kColorYellow;
        } else {
            status = "no matching model result for this frame";
        }
        const float strip_h = 22.0f;
        DrawRectangleRec(Rectangle{placement.image_rect.x, placement.image_rect.bottom() - strip_h,
                                   placement.image_rect.w, strip_h},
                         Color{10, 13, 18, 215});
        draw_text(font, trim_to_width(font, status, 12.0f, placement.image_rect.w - 10.0f),
                  placement.image_rect.x + 5.0f, placement.image_rect.bottom() - strip_h + 5.0f,
                  12.0f, status_color);
    }
}

void draw_model_preview_panel(Font font, ModelWorkspace const* workspace, UiState const& state,
                              TextureSlot const& preview_tex, RectF rect)
{
    RectF const content =
        draw_panel(font, rect, "PREPROCESSED INPUT TENSOR (actual tensor preview)");
    const ModelWorkspaceState* model_state = workspace != nullptr ? &workspace->state() : nullptr;
    if (model_state == nullptr || !model_state->has_result || !state.have_model_preview ||
        !preview_tex.valid()) {
        std::string note = "no inference preview yet";
        if (model_state != nullptr) {
            if (!model_state->preview_note.empty()) {
                note = model_state->preview_note;
            } else if (!model_state->run_error.empty()) {
                note = "run error: " + model_state->run_error;
            }
        }
        const auto lines = wrap_text(font, note, 13.0f, content.w);
        float y = content.y;
        for (auto const& line_text : lines) {
            if (y + 14.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x, y, 13.0f, kColorMuted);
            y += 16.0f;
        }
        return;
    }
    const float info_h = 18.0f;
    const RectF image_area{content.x, content.y, content.w, std::max(40.0f, content.h - info_h)};
    (void)draw_image_fit(preview_tex.texture(), preview_tex.width(), preview_tex.height(),
                         image_area, Color{8, 10, 14, 255});
    const auto& profile = model_state->profile;
    const std::string info =
        fmt("%dx%d | layout=%s color=%s resize=%s scale=%.6g | not source image",
            preview_tex.width(), preview_tex.height(), model_layout_name(profile.layout),
            model_color_name(profile.color_order), model_resize_name(profile.resize),
            profile.normalize.scale);
    draw_text(font, trim_to_width(font, info, 12.0f, content.w), content.x,
              image_area.bottom() + 3.0f, 12.0f, kColorMuted);
}

void draw_model_info_panel(Font font, ModelWorkspace const* workspace,
                           std::string const& active_algorithm_id, RectF rect)
{
    RectF const content = draw_panel(font, rect, "MODEL INFO / STATUS");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    const ModelWorkspaceState* model_state = workspace != nullptr ? &workspace->state() : nullptr;
    float y = content.y;
    const float line_h = 16.0f;
    auto draw_line = [&](std::string const& text, Color color = kColorText, float size = 13.0f) {
        if (y + size + 1.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, size, content.w), content.x, y, size, color);
        y += line_h;
    };
    auto draw_wrapped = [&](std::string const& text, Color color, float size = 12.0f) {
        for (auto const& line_text : wrap_text(font, text, size, content.w)) {
            if (y + size + 1.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x, y, size, color);
            y += size + 3.0f;
        }
    };
    if (model_state == nullptr) {
        draw_line("model workspace unavailable", kColorMuted);
        EndScissorMode();
        return;
    }
    if (model_state->status == "ready") {
        draw_line("STATUS: READY  (real backend loaded)", kColorGreen);
    } else if (model_state->status == "error") {
        draw_line("STATUS: ERROR  (model not runnable)", kColorRed);
    } else {
        draw_line("STATUS: NOT CONFIGURED", kColorYellow);
    }
    draw_line(fmt("inspection panel; runtime active algorithm: %s", active_algorithm_id.c_str()),
              kColorMuted, 11.0f);
    if (model_state->configured) {
        draw_line(
            fmt("backend: %s | runtime: %s", model_state->backend_name.c_str(),
                model_state->runtime_version.empty() ? "-" : model_state->runtime_version.c_str()));
        draw_line(fmt("profile: %s",
                      model_state->profile_file.empty() ? "-" : model_state->profile_file.c_str()),
                  kColorMuted);
        draw_line(fmt("model: %s",
                      model_state->model_file.empty() ? "-" : model_state->model_file.c_str()),
                  kColorMuted);
        if (model_state->has_profile) {
            const auto& profile = model_state->profile;
            draw_line(fmt("id: %s [%s] schema v%d", profile.id.c_str(),
                          model_task_name(profile.task), profile.schema_version));
            std::string shape_text = "[";
            for (std::size_t i = 0; i < profile.input_shape.size(); ++i) {
                if (i != 0U) {
                    shape_text += ", ";
                }
                shape_text += std::to_string(profile.input_shape[static_cast<std::size_t>(i)]);
            }
            shape_text += "]";
            draw_line(fmt("input: %s %s %s/%s/%s", shape_text.c_str(),
                          model_layout_name(profile.layout), model_color_name(profile.color_order),
                          model_resize_name(profile.resize),
                          profile.letterbox.enabled ? "letterbox" : "stretch"));
            std::string labels;
            for (std::size_t i = 0; i < profile.labels.size() && i < 12U; ++i) {
                if (i != 0U) {
                    labels += ", ";
                }
                labels += profile.labels[i];
            }
            if (profile.labels.size() > 12U) {
                labels += ", ...";
            }
            draw_line(fmt("labels(%zu): %s", profile.labels.size(), labels.c_str()));
            draw_line(fmt("threshold=%.2f letterbox=%d pad=%d", profile.confidence_threshold,
                          profile.letterbox.enabled ? 1 : 0, profile.letterbox.pad_value));
            if (profile.task == fogrescue::core::ModelTask::kDetection) {
                draw_line(
                    fmt("yolo_grid anchors=%zu obj=%.2f nms=%.2f max=%d",
                        profile.detection.anchors.size(), profile.detection.objectness_threshold,
                        profile.detection.nms_iou_threshold, profile.detection.max_detections));
            }
        }
        for (auto const& tensor_line : model_state->tensor_info_lines) {
            draw_line(tensor_line, kColorMuted, 12.0f);
        }
        draw_line(fmt("reloads=%llu attempts=%llu successes=%llu",
                      static_cast<unsigned long long>(model_state->reload_count),
                      static_cast<unsigned long long>(model_state->attempt_count),
                      static_cast<unsigned long long>(model_state->success_count)),
                  kColorMuted, 12.0f);
        draw_line(fmt("worker=async busy=%d replaced=%llu", model_state->async_busy ? 1 : 0,
                      static_cast<unsigned long long>(model_state->replaced_count)),
                  kColorMuted, 12.0f);
    }
    if (!model_state->error_message.empty()) {
        y += 2.0f;
        draw_wrapped("LOAD ERROR: " + model_state->error_message, kColorRed, 12.0f);
    }
    if (model_state->status == "not_configured") {
        draw_wrapped(
            "No model configured. Pass --model-backend=onnx|tflite --model-profile=<json> "
            "--model-path=<model> [--ort-library=... | --litert-library=...].",
            kColorMuted, 12.0f);
    }
    EndScissorMode();
}

void draw_model_result_panel(Font font, WorkbenchSession& session, ModelWorkspace const* workspace,
                             RectF rect)
{
    RectF const content = draw_panel(font, rect, "MODEL RESULT");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    const ModelWorkspaceState* model_state = workspace != nullptr ? &workspace->state() : nullptr;
    float y = content.y;
    auto draw_line = [&](std::string const& text, Color color = kColorText, float size = 13.0f) {
        if (y + size + 1.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, size, content.w), content.x, y, size, color);
        y += size + 4.0f;
    };
    auto draw_wrapped = [&](std::string const& text, Color color, float size = 12.0f) {
        for (auto const& line_text : wrap_text(font, text, size, content.w)) {
            if (y + size + 1.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x, y, size, color);
            y += size + 3.0f;
        }
    };
    if (model_state == nullptr) {
        draw_line("model workspace unavailable", kColorMuted);
        EndScissorMode();
        return;
    }
    if (!model_state->run_error.empty()) {
        draw_wrapped("RUN ERROR: " + model_state->run_error, kColorRed, 12.0f);
        y += 2.0f;
    }
    if (!model_state->has_result) {
        if (model_state->status == "error") {
            draw_line("model load failed; no inference result available", kColorRed);
        } else if (model_state->status == "not_configured") {
            draw_line("no model configured", kColorMuted);
        } else if (model_state->run_error.empty()) {
            draw_line("no successful inference yet (press Run / F7)", kColorMuted);
        }
        EndScissorMode();
        return;
    }
    const auto observation = session.latest_delivered_observation();
    const bool stale = workspace->is_result_stale(
        observation.has_value(), observation.has_value() ? observation->frame_id : 0U,
        observation.has_value() ? observation->session_generation : 0U);
    draw_line(fmt("result frame #%llu gen %llu | wall %.3f ms (PC) | stale=%s",
                  static_cast<unsigned long long>(model_state->result_frame_id),
                  static_cast<unsigned long long>(model_state->result_generation),
                  model_state->wall_ms, stale ? "YES" : "NO"),
              stale ? kColorYellow : kColorGreen);
    for (auto const& text : model_state->texts) {
        draw_wrapped("- " + text, kColorText, 12.0f);
    }
    if (model_state->has_probabilities) {
        draw_line("probabilities (real softmax):", kColorAccent, 12.0f);
        for (auto const& item : model_state->probabilities) {
            if (y + 16.0f > content.bottom()) {
                break;
            }
            const float bar_x = content.x + 190.0f;
            const float bar_w = std::max(20.0f, content.w - 260.0f);
            const float fill = bar_w * static_cast<float>(std::clamp(item.second, 0.0, 1.0));
            DrawRectangleRec(Rectangle{bar_x, y + 2.0f, bar_w, 10.0f}, Color{36, 42, 54, 255});
            DrawRectangleRec(Rectangle{bar_x, y + 2.0f, fill, 10.0f}, kColorAccent);
            draw_text(font, fmt("%s %.4f", item.first.c_str(), item.second), content.x, y, 12.0f,
                      kColorText);
            y += 16.0f;
        }
    }
    if (!model_state->detections.empty()) {
        draw_line(fmt("detections (%zu):", model_state->detections.size()), kColorAccent, 12.0f);
        for (auto const& detection : model_state->detections) {
            draw_line(fmt("box %s conf=%.3f (%.1f,%.1f %.1fx%.1f)", detection.label.c_str(),
                          detection.confidence, detection.x_px, detection.y_px, detection.width_px,
                          detection.height_px),
                      kColorGreen, 12.0f);
        }
    }
    if (!model_state->preview_note.empty()) {
        draw_wrapped(model_state->preview_note, kColorMuted, 11.0f);
    }
    EndScissorMode();
}

void draw_algorithm_controls_panel(Font font, AlgorithmWorkspace const* workspace, UiState& state,
                                   RectF rect, bool interactive, UiActions& actions)
{
    RectF const content = draw_panel(font, rect, "ALGORITHM WORKSPACE (C ABI v1/v2)");
    float x = content.x;
    const float y = content.y;
    const float h = 26.0f;
    auto next_button = [&](float width) -> RectF {
        RectF r{x, y, width, h};
        x += width + 5.0f;
        return r;
    };
    if (draw_button(font, next_button(62.0f), "Main", false, true, interactive, kColorAccent)) {
        actions.go_main = true;
    }
    if (draw_button(font, next_button(76.0f), "Reload", false, true, interactive, kColorYellow)) {
        actions.algorithm_reload = true;
    }
    const bool ready = workspace != nullptr && workspace->state().status == "ready";
    if (draw_button(font, next_button(56.0f), "Run", false, ready, interactive, kColorGreen)) {
        actions.algorithm_run = true;
    }
    if (draw_button(font, next_button(96.0f), state.algorithm_auto_run ? "Auto: ON" : "Auto: OFF",
                    state.algorithm_auto_run, true, interactive, kColorPurple)) {
        actions.algorithm_toggle_auto = true;
    }
    if (draw_button(font, next_button(88.0f), "Use Active", false, ready, interactive,
                    kColorOrange)) {
        actions.activate_algorithm = true;
    }
    if (draw_button(font, next_button(84.0f), "Use Demo", false, true, interactive, kColorGreen)) {
        actions.activate_demo = true;
    }
    draw_text(font,
              trim_to_width(font,
                            "F7 Run | F8 Reload | A Main/Algorithm | Use Active switches runtime "
                            "algorithm",
                            11.0f, content.w),
              content.x, content.y + 32.0f, 11.0f, kColorMuted);
}

void draw_algorithm_source_panel(Font font, WorkbenchSession& session,
                                 AlgorithmWorkspace const* workspace, TextureSlot const& obs_tex,
                                 RectF rect)
{
    RectF const content =
        draw_panel(font, rect, "ALGORITHM INPUT FRAME (latest delivered observation)");
    const auto observation = session.latest_delivered_observation();
    if (!observation.has_value()) {
        draw_text(font, "waiting for delivered observation...", content.x + 6.0f, content.y + 6.0f,
                  14.0f, kColorMuted);
        return;
    }
    const Frame& frame = observation->frame;
    const float info_h = 20.0f;
    const RectF image_area{content.x, content.y, content.w, std::max(40.0f, content.h - info_h)};
    const ImagePlacement placement = draw_image_fit(
        obs_tex.texture(), obs_tex.width(), obs_tex.height(), image_area, Color{8, 10, 14, 255});
    const AlgorithmWorkspaceState* algo_state =
        workspace != nullptr ? &workspace->state() : nullptr;
    bool matched = false;
    bool stale = false;
    if (algo_state != nullptr && algo_state->has_result) {
        matched = algo_state->result_frame_id == frame.frame_id() &&
                  algo_state->result_generation == frame.session_generation();
        stale = !matched;
        if (matched) {
            draw_detections(font, placement, frame.width(), frame.height(), algo_state->detections,
                            12.0f);
        }
    }
    const std::string info =
        fmt("frame #%llu gen %llu | %s | %dx%d", static_cast<unsigned long long>(frame.frame_id()),
            static_cast<unsigned long long>(frame.session_generation()),
            source_name(frame.source()), frame.width(), frame.height());
    draw_text(font, trim_to_width(font, info, 12.0f, content.w), content.x,
              image_area.bottom() + 3.0f, 12.0f, kColorAccent);
    if (placement.valid) {
        std::string status;
        Color status_color = kColorMuted;
        if (matched) {
            status = "overlay: plugin DebugOutput detections matched to this frame";
            status_color = kColorGreen;
        } else if (stale && algo_state != nullptr) {
            status = fmt("stale: plugin result bound to frame #%llu gen %llu (not overlaid)",
                         static_cast<unsigned long long>(algo_state->result_frame_id),
                         static_cast<unsigned long long>(algo_state->result_generation));
            status_color = kColorYellow;
        } else {
            status = "no matching plugin result for this frame";
        }
        const float strip_h = 22.0f;
        DrawRectangleRec(Rectangle{placement.image_rect.x, placement.image_rect.bottom() - strip_h,
                                   placement.image_rect.w, strip_h},
                         Color{10, 13, 18, 215});
        draw_text(font, trim_to_width(font, status, 12.0f, placement.image_rect.w - 10.0f),
                  placement.image_rect.x + 5.0f, placement.image_rect.bottom() - strip_h + 5.0f,
                  12.0f, status_color);
    }
}

void draw_algorithm_info_panel(Font font, AlgorithmWorkspace const* workspace,
                               std::string const& active_algorithm_id, RectF rect)
{
    RectF const content = draw_panel(font, rect, "ALGORITHM INFO / STATUS");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    const AlgorithmWorkspaceState* algo_state =
        workspace != nullptr ? &workspace->state() : nullptr;
    float y = content.y;
    const float line_h = 16.0f;
    auto draw_line = [&](std::string const& text, Color color = kColorText, float size = 13.0f) {
        if (y + size + 1.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, size, content.w), content.x, y, size, color);
        y += line_h;
    };
    auto draw_wrapped = [&](std::string const& text, Color color, float size = 12.0f) {
        for (auto const& line_text : wrap_text(font, text, size, content.w)) {
            if (y + size + 1.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x, y, size, color);
            y += size + 3.0f;
        }
    };
    if (algo_state == nullptr) {
        draw_line("algorithm workspace unavailable", kColorMuted);
        EndScissorMode();
        return;
    }
    if (algo_state->status == "ready") {
        draw_line("STATUS: READY  (C ABI v1/v2 plugin loaded)", kColorGreen);
    } else if (algo_state->status == "error") {
        draw_line("STATUS: ERROR  (plugin not runnable)", kColorRed);
    } else {
        draw_line("STATUS: NOT CONFIGURED", kColorYellow);
    }
    draw_line(fmt("inspection panel; runtime active algorithm: %s", active_algorithm_id.c_str()),
              kColorMuted, 11.0f);
    draw_line("ABI: C ABI v1/v2 (prefers fogre_algorithm_get_ops_v2; falls back to v1)");
    if (algo_state->configured) {
        draw_line(fmt("plugin: %s",
                      algo_state->plugin_file.empty() ? "-" : algo_state->plugin_file.c_str()),
                  kColorMuted);
        draw_line(fmt("reloads=%llu attempts=%llu successes=%llu",
                      static_cast<unsigned long long>(algo_state->reload_count),
                      static_cast<unsigned long long>(algo_state->attempt_count),
                      static_cast<unsigned long long>(algo_state->success_count)),
                  kColorMuted, 12.0f);
        draw_line(fmt("worker=async busy=%d replaced=%llu", algo_state->async_busy ? 1 : 0,
                      static_cast<unsigned long long>(algo_state->replaced_count)),
                  kColorMuted, 12.0f);
        if (!algo_state->reload_error.empty()) {
            y += 2.0f;
            draw_wrapped("RELOAD: " + algo_state->reload_error, kColorYellow, 12.0f);
        }
    }
    if (!algo_state->error_message.empty()) {
        y += 2.0f;
        draw_wrapped("LOAD ERROR: " + algo_state->error_message, kColorRed, 12.0f);
    }
    if (algo_state->status == "not_configured") {
        draw_wrapped("No algorithm plugin configured. Pass --algorithm-plugin=<shared-library>.",
                     kColorMuted, 12.0f);
    }
    EndScissorMode();
}

void draw_algorithm_result_panel(Font font, WorkbenchSession& session,
                                 AlgorithmWorkspace const* workspace, RectF rect)
{
    RectF const content = draw_panel(font, rect, "PLUGIN RESULT (COMMAND / DEBUG OUTPUT)");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    const AlgorithmWorkspaceState* algo_state =
        workspace != nullptr ? &workspace->state() : nullptr;
    float y = content.y;
    auto draw_line = [&](std::string const& text, Color color = kColorText, float size = 13.0f) {
        if (y + size + 1.0f > content.bottom()) {
            return;
        }
        draw_text(font, trim_to_width(font, text, size, content.w), content.x, y, size, color);
        y += size + 4.0f;
    };
    auto draw_wrapped = [&](std::string const& text, Color color, float size = 12.0f) {
        for (auto const& line_text : wrap_text(font, text, size, content.w)) {
            if (y + size + 1.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x, y, size, color);
            y += size + 3.0f;
        }
    };
    if (algo_state == nullptr) {
        draw_line("algorithm workspace unavailable", kColorMuted);
        EndScissorMode();
        return;
    }
    if (!algo_state->run_error.empty()) {
        draw_wrapped("RUN ERROR: " + algo_state->run_error, kColorRed, 12.0f);
        y += 2.0f;
    }
    if (!algo_state->has_result) {
        if (algo_state->status == "error") {
            draw_line("plugin load failed; no plugin result available", kColorRed);
        } else if (algo_state->status == "not_configured") {
            draw_line("no algorithm plugin configured", kColorMuted);
        } else if (algo_state->run_error.empty()) {
            draw_line("no successful plugin run yet (press Run / F7)", kColorMuted);
        }
        EndScissorMode();
        return;
    }
    const auto observation = session.latest_delivered_observation();
    const bool stale = workspace->is_result_stale(
        observation.has_value(), observation.has_value() ? observation->frame_id : 0U,
        observation.has_value() ? observation->session_generation : 0U);
    draw_line(fmt("result frame #%llu gen %llu | wall %.3f ms (PC) | stale=%s",
                  static_cast<unsigned long long>(algo_state->result_frame_id),
                  static_cast<unsigned long long>(algo_state->result_generation),
                  algo_state->wall_ms, stale ? "YES" : "NO"),
              stale ? kColorYellow : kColorGreen);
    if (algo_state->has_command) {
        draw_line(fmt("command: speed=%.4f m/s  steering_kind=%s  value=%.5f",
                      algo_state->command_speed_mps, algo_state->steering_kind.c_str(),
                      algo_state->command_steering_value),
                  kColorAccent);
    } else {
        draw_line("command: none", kColorMuted);
    }
    if (!algo_state->texts.empty()) {
        draw_line(fmt("debug texts (%zu):", algo_state->texts.size()), kColorAccent, 12.0f);
        for (auto const& text : algo_state->texts) {
            draw_wrapped("- " + text, kColorText, 12.0f);
        }
    }
    if (!algo_state->detections.empty()) {
        draw_line(fmt("detections (%zu):", algo_state->detections.size()), kColorAccent, 12.0f);
        for (auto const& detection : algo_state->detections) {
            draw_line(fmt("box %s conf=%.3f (%.1f,%.1f %.1fx%.1f)", detection.label.c_str(),
                          detection.confidence, detection.x_px, detection.y_px, detection.width_px,
                          detection.height_px),
                      kColorGreen, 12.0f);
        }
    }
    EndScissorMode();
}

void draw_algorithm_page(Font font, WorkbenchSession& session, AlgorithmWorkspace const* workspace,
                         UiState& state, TextureSlot const& obs_tex, float width, float height,
                         float top_h, float bottom_h, float margin, bool interactive,
                         UiActions& actions)
{
    const float content_y = top_h + margin;
    const float content_h = height - top_h - bottom_h - margin * 2.0f;
    const float usable_w = width - margin * 3.0f;
    const float left_w = usable_w * 0.62f;
    const float right_w_col = usable_w - left_w;
    const float left_x = margin;
    const float right_x = margin * 2.0f + left_w;
    if (content_h < 120.0f || usable_w < 320.0f) {
        draw_text(font, "window too small", margin, content_y, 14.0f, kColorRed);
        return;
    }
    draw_algorithm_source_panel(font, session, workspace, obs_tex,
                                RectF{left_x, content_y, left_w, content_h});
    const float controls_h = 86.0f;
    const float info_h = content_h * 0.36f;
    const float result_h = std::max(70.0f, content_h - controls_h - info_h - margin * 2.0f);
    float ry = content_y;
    draw_algorithm_controls_panel(
        font, workspace, state, RectF{right_x, ry, right_w_col, controls_h}, interactive, actions);
    ry += controls_h + margin;
    draw_algorithm_info_panel(font, workspace, session.active_algorithm_id(),
                              RectF{right_x, ry, right_w_col, info_h});
    ry += info_h + margin;
    draw_algorithm_result_panel(font, session, workspace,
                                RectF{right_x, ry, right_w_col, result_h});
}

void draw_replay_preview_panel(Font font, ReplayWorkspace const* workspace,
                               TextureSlot const& preview_tex, RectF rect)
{
    RectF const content = draw_panel(font, rect, "REPLAY OBSERVATION FRAME (recorded pixels)");
    if (workspace == nullptr) {
        draw_text(font, "replay workspace unavailable", content.x + 6.0f, content.y + 6.0f, 13.0f,
                  kColorMuted);
        return;
    }
    const auto& rs = workspace->state();
    if (rs.status == "not_configured") {
        draw_text(font, "no replay log loaded", content.x + 6.0f, content.y + 6.0f, 13.0f,
                  kColorMuted);
        draw_text(font, "use --replay-log=<experiment.json> or save JSON then Reload",
                  content.x + 6.0f, content.y + 24.0f, 12.0f, kColorMuted);
        return;
    }
    if (rs.status == "error") {
        draw_text(font, trim_to_width(font, "replay error: " + rs.error, 13.0f, content.w),
                  content.x + 6.0f, content.y + 6.0f, 13.0f, kColorRed);
        return;
    }
    const auto& frame = rs.frame;
    if (!frame.rgb.empty() && frame.width > 0 && frame.height > 0 && preview_tex.valid()) {
        const ImagePlacement placement =
            draw_image_fit(preview_tex.texture(), preview_tex.width(), preview_tex.height(),
                           content, kColorBackground);
        if (placement.valid) {
            const float strip_h = 22.0f;
            DrawRectangleRec(
                Rectangle{placement.image_rect.x, placement.image_rect.bottom() - strip_h,
                          placement.image_rect.w, strip_h},
                Color{10, 13, 18, 215});
            const std::string caption =
                fmt("REPLAY frame #%llu gen %llu capture %.1f ms%s (offline evidence, not live)",
                    static_cast<unsigned long long>(frame.frame_id),
                    static_cast<unsigned long long>(frame.generation),
                    static_cast<double>(frame.capture_time_ns) / 1.0e6,
                    frame.from_frame_store ? " [binary sidecar]" : "");
            draw_text(font, trim_to_width(font, caption, 12.0f, placement.image_rect.w - 10.0f),
                      placement.image_rect.x + 5.0f, placement.image_rect.bottom() - strip_h + 5.0f,
                      12.0f, kColorAccent);
        }
        return;
    }
    const std::string note = frame.note.empty() ? "no recorded frame at cursor" : frame.note;
    draw_text(font, trim_to_width(font, note, 13.0f, content.w), content.x + 6.0f, content.y + 6.0f,
              13.0f, kColorMuted);
    draw_text(font,
              fmt("log: %s | frames with pixels: %llu", rs.log_file.c_str(),
                  static_cast<unsigned long long>(rs.frames_with_pixels)),
              content.x + 6.0f, content.y + 28.0f, 12.0f, kColorMuted);
}

void draw_replay_events_panel(Font font, ReplayWorkspace const* workspace, RectF rect)
{
    if (workspace == nullptr) {
        draw_panel(font, rect, "REPLAY EVENTS");
        return;
    }
    const auto& rs = workspace->state();
    RectF const content =
        draw_panel(font, rect,
                   fmt("REPLAY EVENTS (prefix %zu / total %zu, match %zu)", rs.cursor_event_count,
                       rs.event_count_in_generation, rs.matching_event_count));
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    if (rs.status != "loaded" || rs.event_count_in_generation == 0) {
        draw_text(font,
                  rs.status == "not_configured" ? "no replay log loaded"
                                                : (rs.error.empty() ? "no events" : rs.error),
                  content.x + 4.0f, content.y + 4.0f, 13.0f, kColorMuted);
        EndScissorMode();
        return;
    }
    auto const& events = workspace->generation_events();
    const float line_h = 17.0f;
    const int max_rows = std::max(1, static_cast<int>((content.h - 4.0f) / line_h));
    const std::size_t selected = rs.has_selected_event ? rs.selected_event_index : 0U;
    const std::size_t total = events.size();
    const std::size_t window_start =
        total > static_cast<std::size_t>(max_rows) &&
                selected + 3U > static_cast<std::size_t>(max_rows)
            ? std::min(selected + 3U - static_cast<std::size_t>(max_rows),
                       total - static_cast<std::size_t>(max_rows))
            : 0U;
    const std::size_t window_end =
        std::min(total, window_start + static_cast<std::size_t>(max_rows));
    float y = content.y;
    for (std::size_t i = window_start; i < window_end; ++i) {
        const auto& event = events[i];
        const bool is_selected = rs.has_selected_event && i == selected;
        const bool is_future = event.sim_time_ns > rs.cursor_time_ns;
        if (is_selected) {
            DrawRectangleRec(Rectangle{content.x, y - 1.0f, content.w, line_h - 1.0f},
                             Color{42, 58, 82, 255});
        }
        const Color color = is_selected ? kColorAccent : (is_future ? kColorMuted : kColorText);
        const std::string line =
            fmt("%5llu  %8.1fms g%llu %-16s %s", static_cast<unsigned long long>(event.sequence),
                static_cast<double>(event.sim_time_ns) / 1.0e6,
                static_cast<unsigned long long>(event.session_generation), event.kind.c_str(),
                summarize_event(event.kind, event.payload_json).c_str());
        draw_text(font, trim_to_width(font, line, 11.5f, content.w - 4.0f), content.x + 2.0f, y,
                  11.5f, color);
        y += line_h;
        if (y + 12.0f > content.bottom()) {
            break;
        }
    }
    EndScissorMode();
}

void draw_replay_controls_panel(Font font, ReplayWorkspace const* workspace, RectF rect,
                                bool interactive, UiActions& actions)
{
    RectF const content = draw_panel(font, rect, "REPLAY CONTROLS");
    const ReplayWorkspaceState* rs = workspace != nullptr ? &workspace->state() : nullptr;
    const bool loaded = rs != nullptr && rs->loaded && rs->event_count_in_generation > 0;
    float x = content.x;
    const float row1 = content.y;
    const float row2 = content.y + 31.0f;
    const float row3 = content.y + 62.0f;
    const float h = 26.0f;
    const float gap = 5.0f;
    auto next = [&](float y, float width) -> RectF {
        RectF r{x, y, width, h};
        x += width + gap;
        return r;
    };
    if (draw_button(font, next(row1, 54.0f), "Main", false, true, interactive, kColorAccent)) {
        actions.go_main = true;
    }
    if (draw_button(font, next(row1, 64.0f), "Reload", false, true, interactive, kColorYellow)) {
        actions.replay_reload = true;
    }
    const std::string gen_label =
        rs != nullptr && !rs->generations.empty()
            ? fmt("Gen %llu", static_cast<unsigned long long>(rs->selected_generation))
            : "Gen -";
    if (draw_button(font, next(row1, 88.0f), gen_label, false, loaded, interactive, kColorPurple)) {
        actions.replay_cycle_generation = true;
    }
    if (draw_button(font, next(row1, 64.0f), rs != nullptr && rs->playing ? "Pause" : "Play",
                    rs != nullptr && rs->playing, loaded, interactive, kColorGreen)) {
        actions.replay_toggle_play = true;
    }
    if (draw_button(font, next(row1, 52.0f), "Spd-", false, loaded, interactive)) {
        actions.replay_speed_down = true;
    }
    if (draw_button(font, next(row1, 52.0f), "Spd+", false, loaded, interactive)) {
        actions.replay_speed_up = true;
    }
    x = content.x;
    if (draw_button(font, next(row2, 48.0f), "Prev", false, loaded, interactive)) {
        actions.replay_step_prev = true;
    }
    if (draw_button(font, next(row2, 48.0f), "Next", false, loaded, interactive)) {
        actions.replay_step_next = true;
    }
    if (draw_button(font, next(row2, 62.0f), "-100ms", false, loaded, interactive)) {
        actions.replay_back_100ms = true;
    }
    if (draw_button(font, next(row2, 62.0f), "+100ms", false, loaded, interactive)) {
        actions.replay_forward_100ms = true;
    }
    if (draw_button(font, next(row2, 48.0f), "Start", false, loaded, interactive)) {
        actions.replay_seek_start = true;
    }
    if (draw_button(font, next(row2, 40.0f), "End", false, loaded, interactive)) {
        actions.replay_seek_end = true;
    }
    x = content.x;
    const bool has_recorded_frames = rs != nullptr && rs->recorded_frame_events > 0;
    const bool has_matches = rs != nullptr && rs->matching_event_count > 0;
    if (draw_button(font, next(row3, 62.0f), "Frame<", false, loaded && has_recorded_frames,
                    interactive)) {
        actions.replay_frame_prev = true;
    }
    if (draw_button(font, next(row3, 62.0f), "Frame>", false, loaded && has_recorded_frames,
                    interactive)) {
        actions.replay_frame_next = true;
    }
    if (draw_button(font, next(row3, 62.0f), "Match<", false, loaded && has_matches, interactive)) {
        actions.replay_match_prev = true;
    }
    if (draw_button(font, next(row3, 62.0f), "Match>", false, loaded && has_matches, interactive)) {
        actions.replay_match_next = true;
    }
    const std::string kind_label =
        rs != nullptr && !rs->event_kind_filter.empty() ? rs->event_kind_filter : "all";
    if (draw_button(
            font,
            next(row3, std::max(110.0f, 30.0f + static_cast<float>(kind_label.size()) * 7.0f)),
            "Kind: " + kind_label, !(rs != nullptr && rs->event_kind_filter.empty()), loaded,
            interactive)) {
        actions.replay_filter_cycle = true;
    }

    const float track_y = content.y + 96.0f;
    if (track_y + 14.0f > content.bottom()) {
        return;
    }
    const RectF track{content.x, track_y, content.w, 12.0f};
    DrawRectangleRounded(Rectangle{track.x, track.y, track.w, track.h}, 0.5f, 4,
                         Color{42, 49, 62, 255});
    if (loaded && rs != nullptr) {
        const fogrescue::core::TimeNs span = rs->end_time_ns - rs->start_time_ns;
        const double fraction = span > 0
                                    ? static_cast<double>(rs->cursor_time_ns - rs->start_time_ns) /
                                          static_cast<double>(span)
                                    : 0.0;
        const float fill = std::clamp(static_cast<float>(fraction), 0.0f, 1.0f) * track.w;
        DrawRectangleRounded(Rectangle{track.x, track.y, std::max(fill, 2.0f), track.h}, 0.5f, 4,
                             kColorAccent);
        if (interactive) {
            const Vector2 mouse = GetMousePosition();
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && track.contains(mouse)) {
                actions.replay_seek_fraction =
                    std::clamp(static_cast<double>((mouse.x - track.x) / track.w), 0.0, 1.0);
            }
        }
        draw_text(
            font,
            trim_to_width(
                font,
                fmt("cursor %.1f / %.1f ms (%.1f%%) | rate x%.2f | frames %zu/%zu | matches %zu",
                    static_cast<double>(rs->cursor_time_ns) / 1.0e6,
                    static_cast<double>(rs->end_time_ns) / 1.0e6, fraction * 100.0,
                    rs->playback_rate, rs->frame_step_index, rs->recorded_frame_events,
                    rs->matching_event_count),
                11.0f, track.w),
            content.x, track_y + 14.0f, 11.0f, kColorMuted);
    }
}

void draw_replay_info_panel(Font font, ReplayWorkspace const* workspace, RectF rect)
{
    RectF const content = draw_panel(font, rect, "REPLAY INFO / EXPERIMENT MANIFEST");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    float y = content.y;
    if (workspace == nullptr) {
        draw_text(font, "replay workspace unavailable", content.x + 4.0f, y, 13.0f, kColorMuted);
        EndScissorMode();
        return;
    }
    const auto& rs = workspace->state();
    if (rs.status == "error") {
        for (auto const& line_text : wrap_text(font, "ERROR: " + rs.error, 12.0f, content.w)) {
            if (y + 16.0f > content.bottom()) {
                break;
            }
            draw_text(font, line_text, content.x + 4.0f, y, 12.0f, kColorRed);
            y += 16.0f;
        }
        EndScissorMode();
        return;
    }
    const std::string log_line =
        fmt("replay log: %s | events retained=%llu dropped=%llu | frames_with_pixels=%llu",
            rs.log_file.c_str(), static_cast<unsigned long long>(rs.total_events),
            static_cast<unsigned long long>(rs.dropped_events),
            static_cast<unsigned long long>(rs.frames_with_pixels));
    for (auto const& line_text : wrap_text(font, log_line, 12.0f, content.w - 4.0f)) {
        if (y + 16.0f > content.bottom()) {
            EndScissorMode();
            return;
        }
        draw_text(font, line_text, content.x + 4.0f, y, 12.0f, kColorAccent);
        y += 16.0f;
    }
    if (!rs.frame_store_file.empty() || !rs.frame_store_error.empty()) {
        std::string fs_line = fmt("frame_store: %s | loaded=%d records=%llu",
                                  rs.frame_store_file.empty() ? "-" : rs.frame_store_file.c_str(),
                                  rs.frame_store_loaded ? 1 : 0,
                                  static_cast<unsigned long long>(rs.frame_store_records));
        if (!rs.frame_store_error.empty()) {
            fs_line += " | error: " + rs.frame_store_error;
        }
        const Color fs_color = rs.frame_store_error.empty()
                                   ? (rs.frame_store_loaded ? kColorGreen : kColorYellow)
                                   : kColorRed;
        for (auto const& line_text : wrap_text(font, fs_line, 12.0f, content.w - 4.0f)) {
            if (y + 16.0f > content.bottom()) {
                EndScissorMode();
                return;
            }
            draw_text(font, line_text, content.x + 4.0f, y, 12.0f, fs_color);
            y += 16.0f;
        }
    }
    for (auto const& line_text : rs.metadata_lines) {
        for (auto const& wrapped : wrap_text(font, line_text, 12.0f, content.w - 4.0f)) {
            if (y + 16.0f > content.bottom()) {
                EndScissorMode();
                return;
            }
            draw_text(font, wrapped, content.x + 4.0f, y, 12.0f, kColorText);
            y += 16.0f;
        }
    }
    if (rs.status == "loaded" && !rs.generations.empty()) {
        std::string gens = "generations:";
        for (auto generation : rs.generations) {
            gens += " " + std::to_string(generation);
        }
        gens += fmt(" | selected=%llu", static_cast<unsigned long long>(rs.selected_generation));
        if (y + 16.0f <= content.bottom()) {
            draw_text(font, trim_to_width(font, gens, 12.0f, content.w - 4.0f), content.x + 4.0f, y,
                      12.0f, kColorAccent);
        }
    }
    EndScissorMode();
}

auto replay_payload_preview(std::string const& payload_json) -> std::string
{
    using Json = nlohmann::json;
    Json payload = Json::parse(payload_json, nullptr, false);
    if (payload.is_discarded() || !payload.is_object()) {
        return payload_json;
    }
    auto it = payload.find("frame_pixels_base64");
    if (it != payload.end() && it->is_string()) {
        const std::size_t chars = it->get<std::string>().size();
        *it = fmt("<base64 omitted: %zu chars>", chars);
    }
    return payload.dump(2);
}

void draw_replay_detail_panel(Font font, ReplayWorkspace const* workspace, RectF rect)
{
    RectF const content = draw_panel(font, rect, "SELECTED EVENT / PAYLOAD");
    BeginScissorMode(static_cast<int>(content.x), static_cast<int>(content.y),
                     static_cast<int>(content.w), static_cast<int>(content.h));
    if (workspace == nullptr) {
        EndScissorMode();
        return;
    }
    const auto& rs = workspace->state();
    if (!rs.has_selected_event) {
        draw_text(font, "no event at cursor", content.x + 4.0f, content.y, 13.0f, kColorMuted);
        EndScissorMode();
        return;
    }
    float y = content.y;
    draw_text(font,
              trim_to_width(font,
                            fmt("seq #%llu gen %llu t=%.1f ms kind=%s",
                                static_cast<unsigned long long>(rs.selected_event_sequence),
                                static_cast<unsigned long long>(rs.selected_event_generation),
                                static_cast<double>(rs.selected_event_time_ns) / 1.0e6,
                                rs.selected_event_kind.c_str()),
                            12.0f, content.w - 4.0f),
              content.x + 4.0f, y, 12.0f, kColorAccent);
    y += 17.0f;
    const std::string pretty = replay_payload_preview(rs.selected_event_payload_json);
    std::istringstream stream(pretty);
    std::string line_text;
    while (std::getline(stream, line_text)) {
        if (y + 15.0f > content.bottom()) {
            draw_text(font, "... (truncated)", content.x + 4.0f, y, 11.0f, kColorMuted);
            break;
        }
        draw_text(font, trim_to_width(font, line_text, 11.0f, content.w - 4.0f), content.x + 4.0f,
                  y, 11.0f, kColorText);
        y += 15.0f;
    }
    EndScissorMode();
}

void draw_replay_page(Font font, WorkbenchSession& session, UiState& state,
                      ReplayWorkspace const* workspace, TextureSlot const& preview_tex, float width,
                      float height, float top_h, float bottom_h, float margin, bool interactive,
                      UiActions& actions)
{
    (void)session;
    (void)state;
    const float content_y = top_h + margin;
    const float content_h = height - top_h - bottom_h - margin * 2.0f;
    const float usable_w = width - margin * 3.0f;
    const float left_w = usable_w * 0.62f;
    const float right_w_col = usable_w - left_w;
    const float left_x = margin;
    const float right_x = margin * 2.0f + left_w;
    if (content_h < 120.0f || usable_w < 320.0f) {
        draw_text(font, "window too small", margin, content_y, 14.0f, kColorRed);
        return;
    }
    const float left_top_h = content_h * 0.52f;
    const float lower_y = content_y + left_top_h + margin;
    const float lower_h = content_h - left_top_h - margin;
    draw_replay_preview_panel(font, workspace, preview_tex,
                              RectF{left_x, content_y, left_w, left_top_h});
    draw_replay_events_panel(font, workspace, RectF{left_x, lower_y, left_w, lower_h});

    const float controls_h = 168.0f;
    const float info_h = content_h * 0.26f;
    const float detail_h = std::max(80.0f, content_h - controls_h - info_h - margin * 2.0f);
    float ry = content_y;
    draw_replay_controls_panel(font, workspace, RectF{right_x, ry, right_w_col, controls_h},
                               interactive, actions);
    ry += controls_h + margin;
    draw_replay_info_panel(font, workspace, RectF{right_x, ry, right_w_col, info_h});
    ry += info_h + margin;
    draw_replay_detail_panel(font, workspace, RectF{right_x, ry, right_w_col, detail_h});
}

auto scene_kind_color(std::string const& kind) -> Color
{
    if (kind == "road") {
        return Color{210, 214, 220, 190};
    }
    if (kind == "boundary") {
        return kColorYellow;
    }
    if (kind == "real_obstacle") {
        return Color{160, 166, 178, 230};
    }
    if (kind == "virtual_entity") {
        return kColorRed;
    }
    if (kind == "qr_marker") {
        return Color{245, 245, 245, 230};
    }
    if (kind == "sign") {
        return kColorGreen;
    }
    if (kind == "fog_zone") {
        return Color{150, 200, 245, 110};
    }
    return kColorAccent;
}

void draw_scene_map(Font font, SceneWorkspace const* workspace, RectF rect, bool interactive,
                    SceneMapInteraction* interaction, UiActions& actions)
{
    const RectF content =
        draw_panel(font, rect, "SCENE MAP (top-down, wheel zoom, RMB pan, drag entity)");
    const SceneWorkspaceState* sw = workspace != nullptr ? &workspace->state() : nullptr;
    const bool loaded = sw != nullptr && sw->loaded;
    if (!loaded) {
        draw_text(font, "no scene map", content.x + 4.0f, content.y + 4.0f, 12.0f, kColorMuted);
        return;
    }
    if (sw->arena_width_m <= 0.0 || sw->arena_height_m <= 0.0 || content.w < 40.0f ||
        content.h < 40.0f) {
        draw_text(font, "invalid arena/map bounds", content.x + 4.0f, content.y + 4.0f, 12.0f,
                  kColorRed);
        return;
    }
    SceneMapInteraction local_interaction;
    SceneMapInteraction& map = interaction != nullptr ? *interaction : local_interaction;
    map.ensure(sw->arena_width_m, sw->arena_height_m);
    const RectF map_rect{content.x, content.y, content.w, std::max(1.0f, content.h - 16.0f)};
    if (map_rect.w < 40.0f || map_rect.h < 40.0f) {
        draw_text(font, "map area too small", content.x + 4.0f, content.y + 4.0f, 12.0f, kColorRed);
        return;
    }
    const double pad = 8.0;
    SceneMapTransform transform =
        SceneMapTransform::fitted(map_rect.x + pad, map_rect.y + pad, map_rect.w - pad * 2.0,
                                  map_rect.h - pad * 2.0, sw->arena_width_m, sw->arena_height_m);
    transform.zoom = map.zoom;
    transform.center_x_m = map.center_x_m;
    transform.center_y_m = map.center_y_m;
    auto sync_view = [&]() {
        map.zoom = transform.zoom;
        map.center_x_m = transform.center_x_m;
        map.center_y_m = transform.center_y_m;
    };

    const Vector2 mouse = GetMousePosition();
    const bool mouse_in_map = interactive && map_rect.contains(mouse);
    if (interactive) {
        if (mouse_in_map) {
            const float wheel = GetMouseWheelMove();
            if (wheel != 0.0f) {
                transform.zoom_at(mouse.x, mouse.y, std::pow(1.15, static_cast<double>(wheel)));
                sync_view();
            }
        }
        if (mouse_in_map && (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) ||
                             IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE))) {
            map.panning = true;
            map.pan_last_screen_x = mouse.x;
            map.pan_last_screen_y = mouse.y;
        }
        if (map.panning) {
            if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT) || IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
                const double dx = static_cast<double>(mouse.x) - map.pan_last_screen_x;
                const double dy = static_cast<double>(mouse.y) - map.pan_last_screen_y;
                if (dx != 0.0 || dy != 0.0) {
                    transform.pan(dx, dy);
                    sync_view();
                }
                map.pan_last_screen_x = mouse.x;
                map.pan_last_screen_y = mouse.y;
            } else {
                map.panning = false;
            }
        }
        if (!map.dragging && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && mouse_in_map) {
            const auto world = transform.to_world(mouse.x, mouse.y);
            for (std::size_t index = sw->entities.size(); index-- > 0U;) {
                if (scene_entity_contains(sw->entities[index], world.first, world.second)) {
                    actions.scene_select_index = static_cast<int>(index);
                    map.dragging = true;
                    map.drag_entity_index = static_cast<int>(index);
                    map.drag_start_screen_x = mouse.x;
                    map.drag_start_screen_y = mouse.y;
                    map.drag_origin_x_m = sw->entities[index].x_m;
                    map.drag_origin_y_m = sw->entities[index].y_m;
                    map.drag_preview_x_m = map.drag_origin_x_m;
                    map.drag_preview_y_m = map.drag_origin_y_m;
                    map.drag_moved = false;
                    break;
                }
            }
        }
        if (map.dragging) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                const double dx = static_cast<double>(mouse.x) - map.drag_start_screen_x;
                const double dy = static_cast<double>(mouse.y) - map.drag_start_screen_y;
                if (std::fabs(dx) > 3.0 || std::fabs(dy) > 3.0) {
                    map.drag_moved = true;
                }
                const double scale = transform.scale_px_per_m();
                if (map.drag_moved && scale > 0.0) {
                    map.drag_preview_x_m = map.drag_origin_x_m + dx / scale;
                    map.drag_preview_y_m = map.drag_origin_y_m - dy / scale;
                }
            }
            if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
                if (map.drag_moved) {
                    actions.scene_move_active = true;
                    actions.scene_move_x_m = map.drag_preview_x_m;
                    actions.scene_move_y_m = map.drag_preview_y_m;
                }
                map.dragging = false;
                map.drag_entity_index = -1;
                map.drag_moved = false;
            } else if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                // Focus/context loss: cancel the drag without committing.
                map.dragging = false;
                map.drag_entity_index = -1;
                map.drag_moved = false;
            }
        }
    }

    const double scale = transform.scale_px_per_m();
    BeginScissorMode(static_cast<int>(map_rect.x), static_cast<int>(map_rect.y),
                     static_cast<int>(map_rect.w), static_cast<int>(map_rect.h));
    DrawRectangleRec(Rectangle{map_rect.x, map_rect.y, map_rect.w, map_rect.h},
                     Color{12, 15, 21, 255});
    const auto arena_min = transform.to_screen(0.0, 0.0);
    const auto arena_max = transform.to_screen(sw->arena_width_m, sw->arena_height_m);
    const Rectangle arena_rect{static_cast<float>(arena_min.first),
                               static_cast<float>(arena_max.second),
                               static_cast<float>(arena_max.first - arena_min.first),
                               static_cast<float>(arena_min.second - arena_max.second)};
    DrawRectangleRec(arena_rect, Color{20, 24, 32, 255});
    const double grid_step = std::max(sw->arena_width_m, sw->arena_height_m) <= 6.0 ? 0.5 : 1.0;
    for (double gx = grid_step; gx < sw->arena_width_m; gx += grid_step) {
        const auto top = transform.to_screen(gx, sw->arena_height_m);
        const auto bottom = transform.to_screen(gx, 0.0);
        DrawLineEx(Vector2{static_cast<float>(top.first), static_cast<float>(top.second)},
                   Vector2{static_cast<float>(bottom.first), static_cast<float>(bottom.second)},
                   1.0f, Color{36, 42, 54, 255});
    }
    for (double gy = grid_step; gy < sw->arena_height_m; gy += grid_step) {
        const auto left = transform.to_screen(0.0, gy);
        const auto right = transform.to_screen(sw->arena_width_m, gy);
        DrawLineEx(Vector2{static_cast<float>(left.first), static_cast<float>(left.second)},
                   Vector2{static_cast<float>(right.first), static_cast<float>(right.second)}, 1.0f,
                   Color{36, 42, 54, 255});
    }
    DrawRectangleLinesEx(arena_rect, 1.5f, kColorAccent);

    constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
    const float scale_px = static_cast<float>(scale);
    for (std::size_t index = 0; index < sw->entities.size(); ++index) {
        const SceneEntityInfo& entity = sw->entities[index];
        const bool is_drag_entity =
            map.dragging && static_cast<int>(index) == map.drag_entity_index;
        const double ex = is_drag_entity && map.drag_moved ? map.drag_preview_x_m : entity.x_m;
        const double ey = is_drag_entity && map.drag_moved ? map.drag_preview_y_m : entity.y_m;
        const auto center_pair = transform.to_screen(ex, ey);
        const Vector2 center{static_cast<float>(center_pair.first),
                             static_cast<float>(center_pair.second)};
        Color color = scene_kind_color(entity.kind);
        if (!entity.visible) {
            color = Color{96, 102, 116, 150};
        }
        const bool selected = index == sw->selected_index || is_drag_entity;
        if (entity.shape == "cylinder") {
            const float radius =
                std::max(2.0f, static_cast<float>(entity.extent_x_m * 0.5) * scale_px);
            if (selected) {
                DrawCircleV(center, radius + 3.0f, kColorAccent);
            }
            DrawCircleV(center, radius, color);
        } else {
            const float w = std::max(2.0f, static_cast<float>(entity.extent_x_m) * scale_px);
            const float h = std::max(2.0f, static_cast<float>(entity.extent_y_m) * scale_px);
            const float angle_deg = static_cast<float>(-entity.yaw_rad * kRadToDeg);
            // DrawRectanglePro treats rec.x/rec.y as the pivot and origin as the
            // vector from the rectangle's top-left to that pivot.
            if (selected) {
                DrawRectanglePro(Rectangle{center.x, center.y, w + 4.0f, h + 4.0f},
                                 Vector2{(w + 4.0f) * 0.5f, (h + 4.0f) * 0.5f}, angle_deg,
                                 kColorAccent);
            }
            DrawRectanglePro(Rectangle{center.x, center.y, w, h}, Vector2{w * 0.5f, h * 0.5f},
                             angle_deg, color);
        }
    }
    EndScissorMode();

    std::string footer;
    if (map.dragging && map.drag_moved && map.drag_entity_index >= 0 &&
        static_cast<std::size_t>(map.drag_entity_index) < sw->entities.size()) {
        footer = fmt("drag %s -> (%.2f, %.2f) m (release to commit)",
                     sw->entities[static_cast<std::size_t>(map.drag_entity_index)].id.c_str(),
                     map.drag_preview_x_m, map.drag_preview_y_m);
    } else {
        footer =
            fmt("arena %.2fx%.2f m | zoom x%.2f (%.1f px/m) | wheel zoom | RMB pan | drag entity",
                sw->arena_width_m, sw->arena_height_m, map.zoom, scale);
    }
    draw_text(font, trim_to_width(font, footer, 11.0f, content.w), content.x,
              content.bottom() - 13.0f, 11.0f, kColorMuted);
}

void draw_scene_page(Font font, SceneWorkspace const* workspace, float width, float height,
                     float top_h, float bottom_h, float margin, bool interactive,
                     SceneMapInteraction* scene_map, UiActions& actions)
{
    const float content_y = top_h + margin;
    const float content_h = height - top_h - bottom_h - margin * 2.0f;
    const float usable_w = width - margin * 3.0f;
    const float list_w = usable_w * 0.38f;
    const float right_w = usable_w - list_w;
    const float left_x = margin;
    const float right_x = margin * 2.0f + list_w;
    if (content_h < 120.0f || usable_w < 320.0f) {
        draw_text(font, "window too small", margin, content_y, 14.0f, kColorRed);
        return;
    }
    const SceneWorkspaceState* sw = workspace != nullptr ? &workspace->state() : nullptr;
    const bool loaded = sw != nullptr && sw->loaded;

    // Left: scene entity list with click selection above a top-down map preview.
    const bool show_map = content_h >= 260.0f;
    const float map_h = show_map ? std::max(110.0f, content_h * 0.38f) : 0.0f;
    const float list_h = show_map ? content_h - map_h - margin : content_h;
    RectF const list_title_rect{left_x, content_y, list_w, list_h};
    RectF const list_content =
        draw_panel(font, list_title_rect,
                   fmt("SCENE ENTITIES (%zu) %s", sw != nullptr ? sw->entities.size() : 0U,
                       sw != nullptr ? sw->scene_file.c_str() : ""));
    BeginScissorMode(static_cast<int>(list_content.x), static_cast<int>(list_content.y),
                     static_cast<int>(list_content.w), static_cast<int>(list_content.h));
    if (!loaded) {
        draw_text(font,
                  sw == nullptr ? "scene workspace unavailable"
                                : (sw->status == "not_configured" ? "no scene loaded"
                                                                  : "scene error: " + sw->error),
                  list_content.x + 4.0f, list_content.y + 4.0f, 13.0f, kColorMuted);
        EndScissorMode();
    } else {
        const float line_h = 22.0f;
        const int max_rows = std::max(1, static_cast<int>((list_content.h - 4.0f) / line_h));
        const std::size_t selected = sw->selected_index;
        const std::size_t total = sw->entities.size();
        const std::size_t start = total > static_cast<std::size_t>(max_rows) &&
                                          selected >= static_cast<std::size_t>(max_rows)
                                      ? std::min(selected - static_cast<std::size_t>(max_rows) + 1U,
                                                 total - static_cast<std::size_t>(max_rows))
                                      : 0U;
        const std::size_t end = std::min(total, start + static_cast<std::size_t>(max_rows));
        float y = list_content.y;
        const Vector2 mouse = GetMousePosition();
        for (std::size_t i = start; i < end; ++i) {
            const auto& entity = sw->entities[i];
            const RectF row{list_content.x, y - 1.0f, list_content.w, line_h - 1.0f};
            const bool is_selected = i == selected;
            if (is_selected) {
                DrawRectangleRec(Rectangle{row.x, row.y, row.w, row.h}, Color{42, 58, 82, 255});
            } else if (interactive && row.contains(mouse) &&
                       IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                DrawRectangleRec(Rectangle{row.x, row.y, row.w, row.h}, Color{34, 42, 56, 255});
            }
            if (interactive && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && row.contains(mouse)) {
                actions.scene_select_index = static_cast<int>(i);
            }
            const std::string line =
                fmt("%s [%s/%s/%s]%s", entity.id.c_str(), entity.kind.c_str(), entity.layer.c_str(),
                    entity.shape.c_str(), entity.visible ? "" : " hidden");
            draw_text(font, trim_to_width(font, line, 12.0f, row.w - 4.0f), list_content.x + 2.0f,
                      y, 12.0f, is_selected ? kColorAccent : kColorText);
            y += line_h;
        }
        EndScissorMode();
    }
    if (show_map) {
        draw_scene_map(font, workspace, RectF{left_x, content_y + list_h + margin, list_w, map_h},
                       interactive, scene_map, actions);
    }

    // Right: selected entity parameters and flags.
    RectF const detail = draw_panel(font, RectF{right_x, content_y, right_w, content_h},
                                    "SCENE PARAMETERS (offline edit, experimental)");
    float y = detail.y;
    const float row_gap = 26.0f;
    if (sw == nullptr) {
        draw_text(font, "scene workspace unavailable", detail.x, y, 13.0f, kColorMuted);
        return;
    }
    draw_text(font,
              trim_to_width(font,
                            fmt("scene=%s status=%s arena=%.2fx%.2f edits=%zu dirty=%d",
                                sw->scene_id.c_str(), sw->scene_status.c_str(), sw->arena_width_m,
                                sw->arena_height_m, sw->edit_count, sw->dirty ? 1 : 0),
                            13.0f, detail.w),
              detail.x, y, 13.0f, kColorText);
    y += 20.0f;
    draw_text(font,
              trim_to_width(font,
                            fmt("validation=%s layout_warnings=%zu save=%s",
                                sw->validation_ok ? "VALID" : "INVALID", sw->layout_warnings.size(),
                                sw->save_file.empty() ? "(not configured)" : sw->save_file.c_str()),
                            12.0f, detail.w),
              detail.x, y, 12.0f, sw->validation_ok ? kColorGreen : kColorRed);
    if (!sw->validation_error.empty()) {
        y += 18.0f;
        draw_text(font,
                  trim_to_width(font, "validation error: " + sw->validation_error, 12.0f, detail.w),
                  detail.x, y, 12.0f, kColorRed);
    }
    if (!sw->layout_warnings.empty()) {
        y += 18.0f;
        std::string warning = "layout: " + sw->layout_warnings.front().message;
        if (sw->layout_warnings.size() > 1U) {
            warning += fmt(" (+%zu more)", sw->layout_warnings.size() - 1U);
        }
        draw_text(font, trim_to_width(font, warning, 12.0f, detail.w), detail.x, y, 12.0f,
                  kColorYellow);
    }
    y += 20.0f;
    if (!sw->error.empty()) {
        draw_text(font, trim_to_width(font, "last error: " + sw->error, 12.0f, detail.w), detail.x,
                  y, 12.0f, kColorRed);
        y += 18.0f;
    }
    if (!sw->save_error.empty()) {
        draw_text(font, trim_to_width(font, "save error: " + sw->save_error, 12.0f, detail.w),
                  detail.x, y, 12.0f, kColorRed);
        y += 18.0f;
    }
    if (!loaded) {
        draw_text(font, "no scene loaded; edits unavailable", detail.x, y, 13.0f, kColorMuted);
        return;
    }
    if (const auto* selected = workspace->state().selected_index < sw->entities.size()
                                   ? &sw->entities[sw->selected_index]
                                   : nullptr;
        selected != nullptr) {
        float bx = detail.x;
        if (draw_button(font, RectF{bx, y, 54.0f, 24.0f}, "Prev", false, true, interactive)) {
            actions.scene_select_delta = -1;
        }
        bx += 59.0f;
        if (draw_button(font, RectF{bx, y, 54.0f, 24.0f}, "Next", false, true, interactive)) {
            actions.scene_select_delta = 1;
        }
        bx += 64.0f;
        draw_text(
            font,
            trim_to_width(font,
                          fmt("#%zu %s [%s/%s/%s] label=%s", sw->selected_index,
                              selected->id.c_str(), selected->kind.c_str(), selected->layer.c_str(),
                              selected->shape.c_str(), selected->label.c_str()),
                          13.0f, detail.right() - bx),
            bx, y + 5.0f, 13.0f, kColorYellow);
        y += 30.0f;
        if (y + 28.0f <= detail.bottom() - 30.0f) {
            float op_x = detail.x;
            if (draw_button(font, RectF{op_x, y, 58.0f, 24.0f}, "Dup", false, true, interactive)) {
                actions.scene_entity_op = "duplicate";
            }
            op_x += 64.0f;
            if (draw_button(font, RectF{op_x, y, 58.0f, 24.0f}, "Del", false, true, interactive,
                            kColorRed)) {
                actions.scene_entity_op = "delete";
            }
            op_x += 64.0f;
            if (draw_button(font, RectF{op_x, y, 74.0f, 24.0f}, "AddObs", false, true, interactive,
                            kColorGreen)) {
                actions.scene_entity_op = "add_obstacle";
            }
            op_x += 80.0f;
            draw_text(font,
                      trim_to_width(font, "entity ops are offline validated edits", 11.0f,
                                    detail.right() - op_x),
                      op_x, y + 5.0f, 11.0f, kColorMuted);
            y += 30.0f;
        }

        auto numeric_row = [&](char const* label, double value, char const* edit_key, double step) {
            if (y + row_gap > detail.bottom() - 60.0f) {
                return;
            }
            draw_text(font, fmt("%s = %.3f", label, value), detail.x, y + 4.0f, 12.5f, kColorText);
            const RectF minus_rect{detail.right() - 112.0f, y, 48.0f, 23.0f};
            const RectF plus_rect{detail.right() - 56.0f, y, 48.0f, 23.0f};
            if (draw_button(font, minus_rect, "-", false, true, interactive)) {
                actions.scene_edit = edit_key;
                actions.scene_delta = -step;
            }
            if (draw_button(font, plus_rect, "+", false, true, interactive)) {
                actions.scene_edit = edit_key;
                actions.scene_delta = step;
            }
            y += row_gap;
        };
        numeric_row("position.x_m", selected->x_m, "pos_x", 0.05);
        numeric_row("position.y_m", selected->y_m, "pos_y", 0.05);
        numeric_row("position.z_m", selected->z_m, "pos_z", 0.05);
        numeric_row("yaw_rad", selected->yaw_rad, "yaw", 0.05);
        numeric_row("extent_x_m", selected->extent_x_m, "extent_x", 0.05);
        numeric_row("extent_y_m", selected->extent_y_m, "extent_y", 0.05);
        numeric_row("extent_z_m", selected->extent_z_m, "extent_z", 0.05);
        numeric_row("range_reflectivity", selected->range_reflectivity, "reflectivity", 0.1);
        numeric_row("arena.width_m", sw->arena_width_m, "arena_w", 0.1);
        numeric_row("arena.height_m", sw->arena_height_m, "arena_h", 0.1);

        auto flag_button = [&](char const* label, bool active, char const* toggle_key, float bx_in,
                               float by) {
            if (draw_button(font, RectF{bx_in, by, 118.0f, 24.0f},
                            fmt("%s %s", label, active ? "ON" : "OFF"), active, true, interactive,
                            active ? kColorGreen : kColorMuted)) {
                actions.scene_toggle = toggle_key;
            }
        };
        if (y + 30.0f <= detail.bottom() - 40.0f) {
            flag_button("Visible", selected->visible, "visible", detail.x, y);
            flag_button("ObsVisible", selected->observation_visible, "obs_visible",
                        detail.x + 124.0f, y);
            flag_button("SensorVisible", selected->sensor_visible, "sensor_visible",
                        detail.x + 248.0f, y);
            if (detail.w >= 520.0f) {
                flag_button("Collidable", selected->collidable, "collidable", detail.x + 372.0f, y);
            }
            y += 30.0f;
        }
        if (y + 30.0f <= detail.bottom() - 34.0f) {
            flag_button("VirtualCollidable", selected->virtual_collidable, "virtual_collidable",
                        detail.x, y);
            y += 30.0f;
        }
    } else {
        draw_text(font, "scene has no entities", detail.x, y, 13.0f, kColorMuted);
        y += 24.0f;
        if (draw_button(font, RectF{detail.x, y, 74.0f, 24.0f}, "AddObs", false, true, interactive,
                        kColorGreen)) {
            actions.scene_entity_op = "add_obstacle";
        }
        y += 30.0f;
    }
    y += 4.0f;
    if (y + 28.0f <= detail.bottom()) {
        float bx = detail.x;
        if (draw_button(font, RectF{bx, y, 60.0f, 25.0f}, "Undo", false, sw->undo_depth > 0U,
                        interactive)) {
            actions.scene_undo = true;
        }
        bx += 66.0f;
        if (draw_button(font, RectF{bx, y, 60.0f, 25.0f}, "Redo", false, sw->redo_depth > 0U,
                        interactive)) {
            actions.scene_redo = true;
        }
        bx += 66.0f;
        if (draw_button(font, RectF{bx, y, 68.0f, 25.0f}, "Reset", false, true, interactive)) {
            actions.scene_reset = true;
        }
        bx += 74.0f;
        if (draw_button(font, RectF{bx, y, 74.0f, 25.0f}, "Validate", false, true, interactive)) {
            actions.scene_validate = true;
        }
        bx += 80.0f;
        if (draw_button(font, RectF{bx, y, 64.0f, 25.0f}, "Save", false, true, interactive,
                        kColorYellow)) {
            actions.scene_save = true;
        }
        bx += 70.0f;
        if (draw_button(font, RectF{bx, y, 68.0f, 25.0f}, "Reload", false, true, interactive)) {
            actions.scene_reload = true;
        }
        y += 32.0f;
    }
    if (y + 16.0f <= detail.bottom()) {
        draw_text(
            font,
            trim_to_width(font,
                          "Offline editing: source file is authoritative; Save writes a new "
                          "validated scene JSON (--scene-save) applied on next scene load/run.",
                          11.5f, detail.w),
            detail.x, y, 11.5f, kColorMuted);
    }
}

void draw_model_page(Font font, WorkbenchSession& session, ModelWorkspace const* workspace,
                     UiState& state, TextureSlot const& obs_tex, TextureSlot const& preview_tex,
                     float width, float height, float top_h, float bottom_h, float margin,
                     bool interactive, UiActions& actions)
{
    const float content_y = top_h + margin;
    const float content_h = height - top_h - bottom_h - margin * 2.0f;
    const float usable_w = width - margin * 3.0f;
    const float left_w = usable_w * 0.62f;
    const float right_w_col = usable_w - left_w;
    const float left_x = margin;
    const float right_x = margin * 2.0f + left_w;
    if (content_h < 120.0f || usable_w < 320.0f) {
        draw_text(font, "window too small", margin, content_y, 14.0f, kColorRed);
        return;
    }
    const float left_top_h = content_h * 0.55f;
    const float lower_y = content_y + left_top_h + margin;
    const float lower_h = content_h - left_top_h - margin;
    draw_model_source_panel(font, session, workspace, obs_tex,
                            RectF{left_x, content_y, left_w, left_top_h});
    draw_model_preview_panel(font, workspace, state, preview_tex,
                             RectF{left_x, lower_y, left_w, lower_h});

    const float controls_h = 86.0f;
    const float info_h = content_h * 0.46f;
    const float result_h = std::max(70.0f, content_h - controls_h - info_h - margin * 2.0f);
    float ry = content_y;
    draw_model_controls_panel(font, workspace, state, RectF{right_x, ry, right_w_col, controls_h},
                              interactive, actions);
    ry += controls_h + margin;
    draw_model_info_panel(font, workspace, session.active_algorithm_id(),
                          RectF{right_x, ry, right_w_col, info_h});
    ry += info_h + margin;
    draw_model_result_panel(font, session, workspace, RectF{right_x, ry, right_w_col, result_h});
}

void draw_workbench(FontHandle const& font_handle, WorkbenchSession& session, UiState& state,
                    TextureSlot const& view_tex, TextureSlot const& obs_tex,
                    TextureSlot const& model_preview_tex, TextureSlot const& replay_tex,
                    ModelWorkspace const* model_workspace,
                    AlgorithmWorkspace const* algorithm_workspace,
                    ReplayWorkspace const* replay_workspace, SceneWorkspace const* scene_workspace,
                    int width, int height, bool interactive, UiActions& actions)
{
    const Font font = font_handle.get();
    const float top_h = 46.0f;
    const float bottom_h = 28.0f;
    const float margin = 8.0f;

    DrawRectangleRec(Rectangle{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                     kColorBackground);
    DrawRectangleRec(Rectangle{0.0f, 0.0f, static_cast<float>(width), top_h}, kColorPanelAlt);
    DrawLineEx(Vector2{0.0f, top_h}, Vector2{static_cast<float>(width), top_h}, 1.0f, kColorBorder);

    const auto telemetry = session.telemetry();
    float bx = margin;
    const float badge_y = 10.0f;
    draw_badge(font, bx, badge_y, "SYNTHETIC", kColorAccent);
    const auto& scene = session.scene();
    const bool compact_top = width < 1500;
    draw_badge(font, bx, badge_y,
               compact_top ? fmt("SCENE %s", scene.id.c_str())
                           : fmt("SCENE %s [%s]", scene.id.c_str(), scene.status.c_str()),
               kColorYellow);
    const std::string vehicle_badge_id =
        telemetry.vehicle_model_id == "ExperimentalKinematicVehicleModel"
            ? "KinematicTestModel"
            : (telemetry.vehicle_model_id.empty() ? "none" : telemetry.vehicle_model_id);
    draw_badge(font, bx, badge_y,
               fmt("VEHICLE %s %s", vehicle_badge_id.c_str(),
                   telemetry.vehicle_calibrated ? "CALIBRATED" : "UNCALIBRATED"),
               telemetry.vehicle_calibrated ? kColorGreen : kColorRed);
    draw_badge(font, bx, badge_y, "OPTICS UNCALIBRATED", kColorYellow);
    if (session.config().display_dual_view.enabled) {
        draw_badge(font, bx, badge_y,
                   fmt("DISPLAY DUAL-VIEW EXP %s", fogrescue::core::dual_view_corner_name(
                                                       session.config().display_dual_view.corner)),
                   kColorOrange);
    }
    const std::string active_algo_short =
        trim_to_width(font, session.active_algorithm_id(), 13.0f, 210.0f);
    draw_badge(font, bx, badge_y,
               fmt("ALGO %s %s", active_algo_short.c_str(), state.running ? "RUNNING" : "PAUSED"),
               state.running ? kColorGreen : kColorYellow);
    const std::string right_status =
        compact_top
            ? fmt("sim %.1fms g%llu %s", static_cast<double>(telemetry.sim_time_ns) / 1.0e6,
                  static_cast<unsigned long long>(telemetry.generation),
                  telemetry.healthy ? "ok" : "ERR")
            : fmt("sim %.1f ms | gen %llu | healthy=%d",
                  static_cast<double>(telemetry.sim_time_ns) / 1.0e6,
                  static_cast<unsigned long long>(telemetry.generation), telemetry.healthy ? 1 : 0);
    const float right_w = text_width(font, right_status, 13.0f);
    draw_text(font, right_status, static_cast<float>(width) - right_w - margin, 14.0f, 13.0f,
              telemetry.healthy ? kColorText : kColorRed);

    const float content_y = top_h + margin;
    const float content_h = static_cast<float>(height) - top_h - bottom_h - margin * 2.0f;
    const float usable_w = static_cast<float>(width) - margin * 3.0f;
    const float left_w = usable_w * 0.62f;
    const float right_w_col = usable_w - left_w;
    const float left_x = margin;
    const float right_x = margin * 2.0f + left_w;
    if (content_h < 120.0f || usable_w < 320.0f) {
        draw_text(font, "window too small", margin, content_y, 14.0f, kColorRed);
        return;
    }

    if (state.page == 1) {
        draw_model_page(font, session, model_workspace, state, obs_tex, model_preview_tex,
                        static_cast<float>(width), static_cast<float>(height), top_h, bottom_h,
                        margin, interactive, actions);
    } else if (state.page == 2) {
        draw_algorithm_page(font, session, algorithm_workspace, state, obs_tex,
                            static_cast<float>(width), static_cast<float>(height), top_h, bottom_h,
                            margin, interactive, actions);
    } else if (state.page == 3) {
        draw_replay_page(font, session, state, replay_workspace, replay_tex,
                         static_cast<float>(width), static_cast<float>(height), top_h, bottom_h,
                         margin, interactive, actions);
    } else if (state.page == 4) {
        draw_scene_page(font, scene_workspace, static_cast<float>(width),
                        static_cast<float>(height), top_h, bottom_h, margin, interactive,
                        &state.scene_map, actions);
    } else {
        const float left_top_h = content_h * 0.58f;
        const float lower_y = content_y + left_top_h + margin;
        const float lower_h = content_h - left_top_h - margin;
        const float obs_w = left_w * 0.57f;
        const float timeline_w = left_w - obs_w - margin;

        draw_view_panel(font, session, state, view_tex,
                        RectF{left_x, content_y, left_w, left_top_h}, interactive, actions);
        draw_observation_panel(font, session, obs_tex, RectF{left_x, lower_y, obs_w, lower_h});
        draw_timeline_panel(
            font, state, RectF{left_x + obs_w + margin, lower_y, timeline_w, lower_h}, interactive);

        const float controls_h = std::min(118.0f, content_h * 0.20f);
        const float telemetry_h = content_h * 0.34f;
        const float command_h = content_h * 0.14f;
        const float plots_h =
            std::max(60.0f, content_h - controls_h - telemetry_h - command_h - margin * 3.0f);
        float ry = content_y;
        draw_controls_panel(font, session, state, RectF{right_x, ry, right_w_col, controls_h},
                            interactive, actions);
        ry += controls_h + margin;
        draw_telemetry_panel(font, session, RectF{right_x, ry, right_w_col, telemetry_h});
        ry += telemetry_h + margin;
        draw_command_panel(font, session, RectF{right_x, ry, right_w_col, command_h});
        ry += command_h + margin;
        draw_plots_panel(font, session, RectF{right_x, ry, right_w_col, plots_h});
    }

    DrawRectangleRec(
        Rectangle{0.0f, static_cast<float>(height) - bottom_h, static_cast<float>(width), bottom_h},
        kColorPanelAlt);
    DrawLineEx(Vector2{0.0f, static_cast<float>(height) - bottom_h},
               Vector2{static_cast<float>(width), static_cast<float>(height) - bottom_h}, 1.0f,
               kColorBorder);
    draw_text(font, state.status_message, margin, static_cast<float>(height) - bottom_h + 7.0f,
              13.0f, state.status_error ? kColorRed : kColorText);
    const std::string hint =
        state.page == 1   ? "M Main  F7 Run  F8 Reload  Space Run/Pause  F5/F6 Save  Esc Quit"
        : state.page == 2 ? "A Main  F7 Run  F8 Reload  Space Run/Pause  F5/F6 Save  Esc Quit"
        : state.page == 3
            ? "P Main  Space Play/Pause  [ ] Speed  , . Frame  F Filter  Drag timeline  Esc Quit"
        : state.page == 4
            ? "C Main  Map: drag entity/wheel/RMB pan  Ctrl+Z/Y Undo/Redo  +/- Edit  Save  Esc"
            : "Space Run/Pause  S Step  R Reset  1-5/Tab View  F5/F6 Save  M Model  A Algo  "
              "P Replay  C Scene  Esc Quit";
    const float hint_w = text_width(font, hint, 12.0f);
    draw_text(font, hint, static_cast<float>(width) - hint_w - margin,
              static_cast<float>(height) - bottom_h + 8.0f, 12.0f, kColorMuted);
}

auto save_experiments(WorkbenchSession& session, CliOptions const& options, bool json, bool csv)
    -> std::string
{
    try {
        std::filesystem::create_directories(options.out_dir);
        if (json) {
            session.save_experiment_json(options.out_dir / "experiment.json");
        }
        if (csv) {
            session.save_experiment_csv(options.out_dir / "experiment.csv");
        }
    } catch (std::exception const& error) {
        return error.what();
    }
    return {};
}

void apply_actions(WorkbenchSession& session, UiState& state, UiActions const& actions,
                   CliOptions const& options, ModelWorkspace* model_workspace,
                   AlgorithmWorkspace* algorithm_workspace, ReplayWorkspace* replay_workspace,
                   SceneWorkspace* scene_workspace)
{
    if (actions.select_tab >= 0 && actions.select_tab < kTabCount &&
        actions.select_tab != state.active_tab) {
        state.active_tab = actions.select_tab;
        state.direct_rendered = false;
        state.have_aux_key = false;
        state.force_direct_render = true;
        state.status_message = fmt("View: %s", kTabNames[state.active_tab]);
        state.status_error = false;
    }
    if (actions.go_main) {
        state.page = 0;
        state.direct_rendered = false;
        state.force_direct_render = true;
        state.status_message = "Main workspace";
        state.status_error = false;
    }
    if (actions.toggle_page) {
        state.page = state.page == 1 ? 0 : 1;
        if (state.page == 0) {
            state.direct_rendered = false;
            state.force_direct_render = true;
        }
        state.status_message =
            state.page == 1 ? "Model workspace (inspection only)" : "Main workspace";
        state.status_error = false;
    }
    if (actions.algorithm_toggle_page) {
        state.page = state.page == 2 ? 0 : 2;
        if (state.page == 0) {
            state.direct_rendered = false;
            state.force_direct_render = true;
        }
        state.status_message =
            state.page == 2 ? "Algorithm workspace (inspection only)" : "Main workspace";
        state.status_error = false;
    }
    if (actions.replay_toggle_page) {
        state.page = state.page == 3 ? 0 : 3;
        if (state.page == 0) {
            state.direct_rendered = false;
            state.force_direct_render = true;
        }
        if (replay_workspace != nullptr && state.page == 3 &&
            replay_workspace->state().status != "loaded" &&
            !replay_workspace->config().log_path.empty()) {
            (void)replay_workspace->reload();
        }
        state.status_message =
            state.page == 3 ? "Replay workspace (offline experiment log)" : "Main workspace";
        state.status_error = false;
    }
    if (actions.replay_reload && replay_workspace != nullptr) {
        const bool ok = replay_workspace->reload();
        const auto& rs = replay_workspace->state();
        if (ok && rs.loaded) {
            state.status_message =
                fmt("Replay loaded: %s (%llu events, gen %llu)", rs.log_file.c_str(),
                    static_cast<unsigned long long>(rs.total_events),
                    static_cast<unsigned long long>(rs.selected_generation));
            state.status_error = false;
        } else if (rs.status == "not_configured") {
            state.status_message =
                "Replay not configured: save JSON or pass --replay-log=<experiment.json>";
            state.status_error = false;
        } else {
            state.status_message = "Replay load error: " + rs.error;
            state.status_error = true;
        }
    }
    if (replay_workspace != nullptr) {
        if (actions.replay_toggle_play) {
            replay_workspace->toggle_playing();
        }
        if (actions.replay_step_prev) {
            replay_workspace->step_event(-1);
        }
        if (actions.replay_step_next) {
            replay_workspace->step_event(1);
        }
        if (actions.replay_back_100ms) {
            replay_workspace->seek_relative(-100'000'000);
        }
        if (actions.replay_forward_100ms) {
            replay_workspace->seek_relative(100'000'000);
        }
        if (actions.replay_seek_start) {
            replay_workspace->seek_start();
        }
        if (actions.replay_seek_end) {
            replay_workspace->seek_end();
        }
        if (actions.replay_cycle_generation) {
            replay_workspace->cycle_generation();
        }
        if (actions.replay_speed_down || actions.replay_speed_up) {
            const double current = replay_workspace->state().playback_rate;
            const double updated = actions.replay_speed_up ? current * 1.25 : current / 1.25;
            try {
                replay_workspace->set_playback_rate(std::clamp(updated, 0.25, 8.0));
            } catch (std::exception const&) {
                // Value is clamped into the valid range above; ignore defensive failure.
            }
        }
        if (actions.replay_frame_prev) {
            replay_workspace->step_frame(-1);
        }
        if (actions.replay_frame_next) {
            replay_workspace->step_frame(1);
        }
        if (actions.replay_match_prev) {
            replay_workspace->step_matching_event(-1);
        }
        if (actions.replay_match_next) {
            replay_workspace->step_matching_event(1);
        }
        if (actions.replay_filter_cycle) {
            replay_workspace->cycle_event_kind_filter();
        }
        if (actions.replay_seek_fraction >= 0.0) {
            const auto& rs = replay_workspace->state();
            if (rs.loaded) {
                const fogrescue::core::TimeNs span = rs.end_time_ns - rs.start_time_ns;
                const fogrescue::core::TimeNs target =
                    rs.start_time_ns +
                    static_cast<fogrescue::core::TimeNs>(static_cast<double>(span) *
                                                         actions.replay_seek_fraction);
                replay_workspace->set_cursor_time(target);
            }
        }
    }
    if (actions.scene_toggle_page) {
        state.page = state.page == 4 ? 0 : 4;
        if (state.page == 0) {
            state.direct_rendered = false;
            state.force_direct_render = true;
        }
        if (scene_workspace != nullptr && state.page == 4 &&
            scene_workspace->state().status != "loaded") {
            (void)scene_workspace->reload();
        }
        state.status_message =
            state.page == 4 ? "Scene workspace (offline parameter editing)" : "Main workspace";
        state.status_error = false;
    }
    if (scene_workspace != nullptr) {
        if (actions.scene_reload) {
            const bool ok = scene_workspace->reload();
            state.status_message = ok ? fmt("Scene reloaded: %s (%zu entities)",
                                            scene_workspace->state().scene_file.c_str(),
                                            scene_workspace->state().entities.size())
                                      : "Scene reload error: " + scene_workspace->state().error;
            state.status_error = !ok;
        }
        if (actions.scene_select_index >= 0) {
            scene_workspace->select_index(static_cast<std::size_t>(actions.scene_select_index));
        }
        if (actions.scene_select_delta != 0) {
            scene_workspace->select_delta(actions.scene_select_delta);
        }
        if (!actions.scene_edit.empty()) {
            bool ok = false;
            const double delta = actions.scene_delta;
            if (actions.scene_edit == "pos_x") {
                ok = scene_workspace->adjust_position(0, delta);
            } else if (actions.scene_edit == "pos_y") {
                ok = scene_workspace->adjust_position(1, delta);
            } else if (actions.scene_edit == "pos_z") {
                ok = scene_workspace->adjust_position(2, delta);
            } else if (actions.scene_edit == "yaw") {
                ok = scene_workspace->adjust_yaw(delta);
            } else if (actions.scene_edit == "extent_x") {
                ok = scene_workspace->adjust_extent(0, delta);
            } else if (actions.scene_edit == "extent_y") {
                ok = scene_workspace->adjust_extent(1, delta);
            } else if (actions.scene_edit == "extent_z") {
                ok = scene_workspace->adjust_extent(2, delta);
            } else if (actions.scene_edit == "reflectivity") {
                ok = scene_workspace->adjust_reflectivity(delta);
            } else if (actions.scene_edit == "arena_w") {
                ok = scene_workspace->adjust_arena(0, delta);
            } else if (actions.scene_edit == "arena_h") {
                ok = scene_workspace->adjust_arena(1, delta);
            }
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene edit %s %+.3f (edits=%zu)", actions.scene_edit.c_str(), delta,
                         scene_workspace->state().edit_count)
                   : "Scene edit rejected: " + scene_workspace->state().error;
        }
        if (!actions.scene_toggle.empty()) {
            bool ok = false;
            if (actions.scene_toggle == "visible") {
                ok = scene_workspace->toggle_visible();
            } else if (actions.scene_toggle == "obs_visible") {
                ok = scene_workspace->toggle_observation_visible();
            } else if (actions.scene_toggle == "sensor_visible") {
                ok = scene_workspace->toggle_sensor_visible();
            } else if (actions.scene_toggle == "collidable") {
                ok = scene_workspace->toggle_collidable();
            } else if (actions.scene_toggle == "virtual_collidable") {
                ok = scene_workspace->toggle_virtual_collidable();
            }
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene flag %s toggled (edits=%zu)", actions.scene_toggle.c_str(),
                         scene_workspace->state().edit_count)
                   : "Scene toggle rejected: " + scene_workspace->state().error;
        }
        if (!actions.scene_entity_op.empty()) {
            bool ok = false;
            if (actions.scene_entity_op == "duplicate") {
                ok = scene_workspace->duplicate_selected();
            } else if (actions.scene_entity_op == "delete") {
                ok = scene_workspace->remove_selected();
            } else if (actions.scene_entity_op == "add_obstacle") {
                ok = scene_workspace->add_obstacle();
            }
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene %s ok (entities=%zu edits=%zu)", actions.scene_entity_op.c_str(),
                         scene_workspace->state().entities.size(),
                         scene_workspace->state().edit_count)
                   : "Scene " + actions.scene_entity_op +
                         " rejected: " + scene_workspace->state().error;
        }
        if (actions.scene_undo) {
            const bool ok = scene_workspace->undo();
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene undo (edits=%zu undo=%zu redo=%zu)",
                         scene_workspace->state().edit_count, scene_workspace->state().undo_depth,
                         scene_workspace->state().redo_depth)
                   : "Scene undo unavailable: " + scene_workspace->state().error;
        }
        if (actions.scene_redo) {
            const bool ok = scene_workspace->redo();
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene redo (edits=%zu undo=%zu redo=%zu)",
                         scene_workspace->state().edit_count, scene_workspace->state().undo_depth,
                         scene_workspace->state().redo_depth)
                   : "Scene redo unavailable: " + scene_workspace->state().error;
        }
        if (actions.scene_move_active) {
            const bool ok =
                scene_workspace->move_selected_to(actions.scene_move_x_m, actions.scene_move_y_m);
            state.status_error = !ok;
            state.status_message =
                ok ? fmt("Scene moved entity to (%.2f, %.2f) m (edits=%zu)", actions.scene_move_x_m,
                         actions.scene_move_y_m, scene_workspace->state().edit_count)
                   : "Scene move rejected: " + scene_workspace->state().error;
        }
        if (actions.scene_reset) {
            const bool ok = scene_workspace->reset_edits();
            state.status_message = ok ? "Scene edits reset to loaded file"
                                      : "Scene reset failed: " + scene_workspace->state().error;
            state.status_error = !ok;
        }
        if (actions.scene_validate) {
            const bool ok = scene_workspace->validate();
            state.status_message =
                ok ? "Scene validation PASS (strict round-trip)"
                   : "Scene validation FAIL: " + scene_workspace->state().validation_error;
            state.status_error = !ok;
        }
        if (actions.scene_save) {
            const bool ok = scene_workspace->save();
            state.status_message =
                ok ? fmt("Scene saved (validated): %s", scene_workspace->state().save_file.c_str())
                   : "Scene save failed: " + scene_workspace->state().save_error;
            state.status_error = !ok;
        }
    }
    if (actions.algorithm_reload && algorithm_workspace != nullptr) {
        state.algorithm_manual_pending = false;
        (void)algorithm_workspace->reload();
        const auto& algo_state = algorithm_workspace->state();
        if (algo_state.status == "ready") {
            if (!algo_state.reload_error.empty()) {
                state.status_message = "Algorithm reload failed: " + algo_state.reload_error;
                state.status_error = true;
            } else {
                state.status_message =
                    fmt("Algorithm plugin refreshed: %s", algo_state.plugin_file.c_str());
                state.status_error = false;
            }
        } else if (algo_state.status == "not_configured") {
            state.status_message = "Algorithm plugin not configured";
            state.status_error = false;
        } else {
            state.status_message = "Algorithm load error: " + algo_state.error_message;
            state.status_error = true;
        }
    }
    if (actions.algorithm_run && algorithm_workspace != nullptr) {
        const auto observation = session.latest_delivered_observation();
        if (!observation.has_value()) {
            state.status_message = "Algorithm run failed: no delivered observation frame yet";
            state.status_error = true;
        } else if (algorithm_workspace->submit_frame(observation->frame)) {
            state.algorithm_manual_pending = true;
            state.status_message = fmt("Algorithm plugin queued frame #%llu (async worker)",
                                       static_cast<unsigned long long>(observation->frame_id));
            state.status_error = false;
        } else {
            state.status_message = "Algorithm run error: " + algorithm_workspace->state().run_error;
            state.status_error = true;
        }
    }
    if (actions.algorithm_toggle_auto) {
        state.algorithm_auto_run = !state.algorithm_auto_run;
        state.status_message =
            state.algorithm_auto_run ? "Algorithm Auto-run enabled" : "Algorithm Auto-run disabled";
        state.status_error = false;
    }
    if (actions.activate_demo) {
        const std::string error = session.set_active_demo_algorithm();
        if (error.empty()) {
            state.status_message =
                fmt("Active algorithm switched: %s", session.active_algorithm_id().c_str());
            state.status_error = false;
        } else {
            state.status_message = "Use Demo failed: " + error;
            state.status_error = true;
        }
    }
    if (actions.activate_model && model_workspace != nullptr) {
        const auto& mc = model_workspace->config();
        if (mc.backend != ModelBackend::kOnnx && mc.backend != ModelBackend::kTflite) {
            state.status_message = "Use Active failed: model backend is not configured";
            state.status_error = true;
        } else {
            ActiveModelAlgorithmConfig active;
            active.backend = mc.backend == ModelBackend::kOnnx ? ActiveModelBackend::kOnnx
                                                               : ActiveModelBackend::kTflite;
            active.profile_path = mc.profile_path;
            active.model_path = mc.model_path;
            active.runtime_library_path = mc.runtime_library_path;
            const std::string error = session.set_active_model(active);
            if (error.empty()) {
                state.status_message =
                    fmt("Active algorithm switched: %s", session.active_algorithm_id().c_str());
                state.status_error = false;
            } else {
                state.status_message = "Use Active failed: " + error;
                state.status_error = true;
            }
        }
    }
    if (actions.activate_algorithm && algorithm_workspace != nullptr) {
        const std::string error =
            session.set_active_plugin(algorithm_workspace->config().plugin_path);
        if (error.empty()) {
            state.status_message =
                fmt("Active algorithm switched: %s", session.active_algorithm_id().c_str());
            state.status_error = false;
        } else {
            state.status_message = "Use Active failed: " + error;
            state.status_error = true;
        }
    }
    if (actions.model_reload && model_workspace != nullptr) {
        state.model_manual_pending = false;
        model_workspace->reload();
        state.have_model_preview = false;
        const auto& model_state = model_workspace->state();
        if (model_state.status == "ready") {
            state.status_message = fmt("Model reloaded: %s [%s]", model_state.profile.id.c_str(),
                                       model_state.backend_name.c_str());
            state.status_error = false;
        } else if (model_state.status == "not_configured") {
            state.status_message = "Model not configured";
            state.status_error = false;
        } else {
            state.status_message = "Model reload error: " + model_state.error_message;
            state.status_error = true;
        }
    }
    if (actions.model_run && model_workspace != nullptr) {
        const auto observation = session.latest_delivered_observation();
        if (!observation.has_value()) {
            state.status_message = "Model run failed: no delivered observation frame yet";
            state.status_error = true;
        } else if (model_workspace->submit_frame(observation->frame)) {
            state.model_manual_pending = true;
            state.status_message = fmt("Model inference queued frame #%llu (async worker)",
                                       static_cast<unsigned long long>(observation->frame_id));
            state.status_error = false;
        } else {
            state.status_message = "Model run error: " + model_workspace->state().run_error;
            state.status_error = true;
        }
    }
    if (actions.model_toggle_auto) {
        state.model_auto_run = !state.model_auto_run;
        state.status_message =
            state.model_auto_run ? "Model Auto-run enabled" : "Model Auto-run disabled";
        state.status_error = false;
    }
    if (actions.toggle_run) {
        state.running = !state.running;
        session.set_paused(!state.running);
        state.status_message = state.running ? "Running" : "Paused";
        state.status_error = false;
    }
    if (actions.step) {
        if (state.running) {
            state.running = false;
        }
        session.set_paused(true);
        const bool stepped = session.step_once();
        state.force_direct_render = true;
        state.status_message = stepped ? "Stepped one physics step (paused)" : "Step failed";
        state.status_error = !stepped;
    }
    if (actions.reset) {
        session.reset_session();
        state.step_accumulator_seconds = 0.0;
        state.direct_rendered = false;
        state.have_aux_key = false;
        state.have_obs_key = false;
        state.force_direct_render = true;
        state.status_message = "Session reset: new generation, timeline retained";
        state.status_error = false;
    }
    if (actions.cycle_speed) {
        state.speed_index = (state.speed_index + 1) % 3;
        state.status_message = fmt("Simulation speed %s", kSpeedLabels[state.speed_index]);
        state.status_error = false;
    }
    if (actions.save_json) {
        const std::string error = save_experiments(session, options, true, false);
        state.status_message =
            error.empty() ? fmt("Saved %s", (options.out_dir / "experiment.json").string().c_str())
                          : "Save JSON failed: " + error;
        state.status_error = !error.empty();
    }
    if (actions.save_csv) {
        const std::string error = save_experiments(session, options, false, true);
        state.status_message =
            error.empty() ? fmt("Saved %s", (options.out_dir / "experiment.csv").string().c_str())
                          : "Save CSV failed: " + error;
        state.status_error = !error.empty();
    }
    if (actions.has_param) {
        const std::string error =
            session.apply_algorithm_parameter(actions.param_name, actions.param_value);
        if (error.empty()) {
            state.status_message = fmt("parameter_change %s=%g recorded",
                                       actions.param_name.c_str(), actions.param_value);
            state.status_error = false;
        } else {
            state.status_message = "Parameter rejected: " + error;
            state.status_error = true;
        }
    }
}

void poll_workspaces(ModelWorkspace* model_workspace, AlgorithmWorkspace* algorithm_workspace,
                     UiState& state)
{
    if (model_workspace != nullptr && model_workspace->poll_async()) {
        const auto& ms = model_workspace->state();
        if (!ms.run_error.empty()) {
            state.status_message = "Model async error: " + ms.run_error;
            state.status_error = true;
            state.model_manual_pending = false;
        } else if (state.model_manual_pending) {
            state.model_manual_pending = false;
            state.status_message =
                fmt("Model inference frame #%llu: %.3f ms (PC, async worker)",
                    static_cast<unsigned long long>(ms.result_frame_id), ms.wall_ms);
            state.status_error = false;
        }
    }
    if (algorithm_workspace != nullptr && algorithm_workspace->poll_async()) {
        const auto& as = algorithm_workspace->state();
        if (!as.run_error.empty()) {
            state.status_message = "Algorithm async error: " + as.run_error;
            state.status_error = true;
            state.algorithm_manual_pending = false;
        } else if (state.algorithm_manual_pending) {
            state.algorithm_manual_pending = false;
            state.status_message =
                fmt("Algorithm plugin frame #%llu: %.3f ms (PC, async worker)",
                    static_cast<unsigned long long>(as.result_frame_id), as.wall_ms);
            state.status_error = false;
        }
    }
}

auto read_file_text(std::filesystem::path const& path) -> std::string
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

auto build_session_config(CliOptions const& options,
                          std::shared_ptr<fogrescue::core::SceneDefinition> scene,
                          std::string scene_json) -> WorkbenchSessionConfig
{
    WorkbenchSessionConfig config;
    config.scene_path = options.scene_path;
    config.scene_json = std::move(scene_json);
    config.scene = std::move(scene);
    config.output_dir = options.out_dir;
    config.qr_assets = options.qr_assets;
    config.seed = options.seed;
    config.observation_delay_ns =
        static_cast<fogrescue::core::DurationNs>(std::llround(options.obs_delay_ms * 1.0e6));
    config.observation_jitter_ns =
        static_cast<fogrescue::core::DurationNs>(std::llround(options.obs_jitter_ms * 1.0e6));
    config.command_delay_ns =
        static_cast<fogrescue::core::DurationNs>(std::llround(options.cmd_delay_ms * 1.0e6));
    config.command_jitter_ns =
        static_cast<fogrescue::core::DurationNs>(std::llround(options.cmd_jitter_ms * 1.0e6));
    config.speed_noise_sigma_mps = options.speed_sigma;
    config.steering_noise_sigma_rad = options.steer_sigma;
    config.initial_vehicle_pose =
        fogrescue::core::Pose2D{config.scene ? config.scene->arena_width_m * 0.046875 : 0.15,
                                config.scene ? config.scene->arena_height_m * 0.5 : 1.2, 0.0};
    if (options.active_algorithm == "plugin") {
        config.active_algorithm = ActiveAlgorithmKind::kPlugin;
    } else if (options.active_algorithm == "model") {
        config.active_algorithm = ActiveAlgorithmKind::kModel;
    } else {
        config.active_algorithm = ActiveAlgorithmKind::kDemo;
    }
    config.active_plugin_path = options.algorithm_plugin_path;
    if (config.active_algorithm == ActiveAlgorithmKind::kModel) {
        const ModelWorkspaceConfig model = build_model_config(options);
        if (model.backend == ModelBackend::kOnnx || model.backend == ModelBackend::kTflite) {
            ActiveModelAlgorithmConfig active_model;
            active_model.backend = model.backend == ModelBackend::kOnnx
                                       ? ActiveModelBackend::kOnnx
                                       : ActiveModelBackend::kTflite;
            active_model.profile_path = model.profile_path;
            active_model.model_path = model.model_path;
            active_model.runtime_library_path = model.runtime_library_path;
            config.active_model = active_model;
        }
    }
    config.algorithm_mode =
        options.algorithm_mode == "async"
            ? fogrescue::core::AlgorithmExecutionMode::kAsynchronousWorker
            : fogrescue::core::AlgorithmExecutionMode::kDeterministicSynchronous;
    // Workbench demo: stop instead of holding the last command when the camera
    // loses the road (blank/off-road frames produce an explicit zero command).
    config.algorithm.stop_when_road_lost = true;
    if (!options.entity_velocities.empty() || !options.entity_paths.empty() ||
        !options.entity_behaviors_path.empty()) {
        fogrescue::core::EntityDynamicsConfig dynamics;
        for (auto const& item : options.entity_velocities) {
            fogrescue::core::EntityMotionSpec spec;
            spec.entity_id = item.first;
            spec.velocity_mps = fogrescue::core::Vec3{item.second.first, item.second.second, 0.0};
            dynamics.motions.push_back(std::move(spec));
        }
        dynamics.paths = options.entity_paths;
        if (!options.entity_behaviors_path.empty()) {
            dynamics.behaviors =
                fogrescue::core::load_entity_behaviors_from_file(options.entity_behaviors_path);
        }
        config.entity_dynamics = std::move(dynamics);
    }
    config.sensor_triggered_algorithm = options.sensor_triggered_algorithm;
    if (options.multirate_enabled) {
        fogrescue::core::MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.decision_period_ms * 1.0e6));
        schedule.control_enabled = true;
        schedule.control_period_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.control_period_ms * 1.0e6));
        config.multirate = schedule;
    }
    config.record_frame_pixels = options.record_frame_pixels;
    config.record_frame_budget_bytes =
        static_cast<std::size_t>(options.record_frame_budget_mb) * 1024U * 1024U;
    config.frame_store_enabled = options.frame_store_enabled;
    config.frame_store_budget_bytes =
        static_cast<std::uint64_t>(options.frame_store_budget_mb) * 1024ULL * 1024ULL;
    config.frame_store_stride = static_cast<std::uint32_t>(options.frame_store_stride);
    config.frame_store_overflow = options.frame_store_overflow == "drop_new"
                                      ? fogrescue::core::FrameStoreOverflow::kDropNew
                                      : fogrescue::core::FrameStoreOverflow::kDropOldest;
    if (options.frame_store_compression == "raw") {
        config.frame_store_compression = fogrescue::core::FrameStoreCompression::kRawOnly;
    } else if (options.frame_store_compression == "auto_frsq") {
        config.frame_store_compression = fogrescue::core::FrameStoreCompression::kAutoFrsq;
    } else {
        config.frame_store_compression = fogrescue::core::FrameStoreCompression::kAutoFrsqInter;
    }
    config.frame_store_max_inter_frames =
        static_cast<std::uint32_t>(options.frame_store_max_inter_frames);
    if (options.target_service_ms > 0.0) {
        fogrescue::core::TargetTimingConfig target_timing;
        target_timing.enabled = true;
        target_timing.service_time_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.target_service_ms * 1.0e6));
        if (target_timing.service_time_ns <= 0) {
            throw std::invalid_argument("--target-service-ms too small");
        }
        target_timing.realtime = options.target_realtime;
        target_timing.observation_service_time_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.target_observation_service_ms * 1.0e6));
        target_timing.decision_service_time_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.target_decision_service_ms * 1.0e6));
        target_timing.control_service_time_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.target_control_service_ms * 1.0e6));
        target_timing.emergency_service_time_ns = static_cast<fogrescue::core::DurationNs>(
            std::llround(options.target_emergency_service_ms * 1.0e6));
        target_timing.late_result_policy = options.target_late_policy == "drop"
                                               ? fogrescue::core::TargetLateResultPolicy::kDrop
                                               : fogrescue::core::TargetLateResultPolicy::kApply;
        target_timing.target_chip = options.target_chip;
        target_timing.effective_frequency_hz = options.target_chip_frequency_hz;
        target_timing.reference_frequency_hz = options.target_service_reference_hz;
        config.target_timing = target_timing;
    }
    if (options.collisions_enabled || options.entity_collisions_enabled) {
        fogrescue::core::CollisionConfig collisions;
        collisions.enabled = true;
        collisions.vehicle_radius_m = 0.15;  // uncalibrated experimental envelope
        collisions.detect_entity_pairs = options.entity_collisions_enabled;
        config.collisions = collisions;
    }
    if (options.localization_enabled || options.localization_fusion_enabled) {
        fogrescue::core::LocalizationConfig localization;
        localization.enabled = true;
        localization.period_ns = 20'000'000;
        localization.latency_ns = 40'000'000;
        localization.position_noise_sigma_m = 0.01;
        localization.yaw_noise_sigma_rad = 0.005;
        localization.position_drift_ou_sigma_m = 0.005;
        localization.yaw_drift_ou_sigma_rad = 0.002;
        localization.drift_ou_tau_s = 5.0;
        localization.dropout_probability = 0.02;
        config.localization = localization;
    }
    if (options.localization_fusion_enabled) {
        fogrescue::core::LocalizationFusionConfig fusion;
        fusion.enabled = true;
        fusion.position_gain = 0.3;
        fusion.yaw_gain = 0.3;
        fusion.max_extrapolation_ns = 200'000'000;
        config.localization_fusion = fusion;
    }
    if (options.localization_policy == "initial") {
        config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kInitialPose;
    } else if (options.localization_policy == "invalid") {
        config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kInvalidDisplay;
    } else if (options.localization_policy == "truth") {
        config.localization_pose_policy =
            fogrescue::core::LocalizationPosePolicy::kGroundTruthFallback;
    } else {
        config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kHoldLast;
    }
    config.virtual_task_pose_source =
        options.virtual_task_pose == "observed"
            ? fogrescue::core::VirtualTaskPoseSource::kVirtualObservedPose
            : fogrescue::core::VirtualTaskPoseSource::kVirtualGroundTruth;
    if (options.kinematic_vehicle) {
        config.experimental_kinematic_vehicle = true;
        config.kinematic_vehicle.wheelbase_m = options.kinematic_wheelbase_m;
        config.kinematic_vehicle.max_front_wheel_rad = options.kinematic_max_front_wheel_rad;
        config.kinematic_vehicle.max_speed_mps = options.kinematic_max_speed_mps;
        if (options.kinematic_servo_given) {
            config.kinematic_vehicle.servo_shaft_to_front_wheel_rad =
                options.kinematic_servo_to_wheel_rad;
        }
    }
    config.display_dual_view.enabled = options.dual_view_enabled;
    config.display_dual_view.corner = options.dual_view_corner;
    config.display_dual_view.inset_fraction = options.dual_view_fraction;
    config.display_dual_view.margin_fraction = options.dual_view_margin;
    config.display_dual_view.border_px = options.dual_view_border_px;
    if (options.sensors_enabled) {
        fogrescue::core::SensorSuiteConfig sensors;
        sensors.imu.enabled = true;
        sensors.imu.period_ns = 10'000'000;
        sensors.imu.accel_noise_sigma_mps2 = 0.05;
        sensors.imu.gyro_noise_sigma_radps = 0.002;
        sensors.imu.gyro_bias_radps = 0.01;
        sensors.imu.gyro_bias_ou_sigma_radps = 0.01;
        sensors.imu.gyro_bias_ou_tau_s = 2.0;
        sensors.encoder.enabled = true;
        sensors.encoder.period_ns = 5'000'000;
        sensors.encoder.ticks_per_meter = 1000.0;
        sensors.encoder.track_width_m = 0.0;  // uncalibrated: symmetric wheels
        sensors.encoder.speed_noise_sigma_mps = 0.02;
        fogrescue::core::RangeSensorConfig tof;
        tof.enabled = true;
        tof.id = "tof_front";
        tof.kind = fogrescue::core::RangeSensorKind::kTof;
        tof.mount_forward_m = 0.15;
        tof.mount_height_m = 0.2;
        tof.max_range_m = 4.0;
        tof.period_ns = 20'000'000;
        tof.range_noise_sigma_m = 0.01;
        tof.bearing_noise_sigma_rad = 0.005;
        tof.dropout_probability = 0.02;
        sensors.range_sensors.push_back(tof);
        fogrescue::core::RangeSensorConfig radar;
        radar.enabled = true;
        radar.id = "radar_front";
        radar.kind = fogrescue::core::RangeSensorKind::kRadar;
        radar.mount_forward_m = 0.15;
        radar.mount_height_m = 0.2;
        radar.fov_rad = 0.35;
        radar.beam_count = 5;
        radar.max_range_m = 8.0;
        radar.period_ns = 50'000'000;
        radar.range_noise_sigma_m = 0.05;
        radar.bearing_noise_sigma_rad = 0.01;
        radar.dropout_probability = 0.05;
        sensors.range_sensors.push_back(radar);
        if (options.range_fog_extinction > 0.0) {
            sensors.atmospheric_fog.enabled = true;
            sensors.atmospheric_fog.extinction_per_m = options.range_fog_extinction;
        }
        config.sensors = std::move(sensors);
    }
    if (!options.mission_path.empty()) {
        config.mission =
            fogrescue::core::load_mission_from_file(options.mission_path, config.scene.get());
    }
    return config;
}

auto run_auto_mode(WorkbenchSession& session, UiState& state, FontHandle const& fonts,
                   TextureSlot& view_tex, TextureSlot& obs_tex, TextureSlot& model_preview_tex,
                   TextureSlot& replay_tex, ModelWorkspace& model_workspace,
                   AlgorithmWorkspace& algorithm_workspace, ReplayWorkspace& replay_workspace,
                   SceneWorkspace& scene_workspace, CliOptions const& options) -> int
{
    session.set_paused(false);
    state.running = false;
    state.active_tab = options.initial_tab;
    state.page = options.page == "model"       ? 1
                 : options.page == "algorithm" ? 2
                 : options.page == "replay"    ? 3
                 : options.page == "scene"     ? 4
                                               : 0;
    const int param_step = options.auto_steps > 0 ? options.auto_steps / 2 : 0;
    for (int step = 0; step < options.auto_steps; ++step) {
        if (step == param_step) {
            for (auto const& param : options.auto_params) {
                const std::string error =
                    session.apply_algorithm_parameter(param.first, param.second);
                if (!error.empty()) {
                    std::cerr << "auto parameter error: " << param.first << ": " << error << '\n';
                    return 1;
                }
            }
            if (options.auto_reset) {
                session.reset_session();
            }
        }
        if (!session.advance_one_physics_step()) {
            std::cerr << "auto step failed at step " << step << '\n';
            return 1;
        }
    }
    session.set_paused(true);
    state.running = false;
    update_timeline(session, state);
    update_visuals(session, state, view_tex, obs_tex, 0.0, true);
    if (state.page == 1) {
        // Exercise the reload path, then run real inference on the latest delivered frame
        // through the background latest-wins worker (deterministic wait for auto mode).
        model_workspace.reload();
        const auto observation = session.latest_delivered_observation();
        if (model_workspace.state().status == "ready" && observation.has_value() &&
            model_workspace.submit_frame(observation->frame)) {
            model_workspace.wait_async_idle();
            (void)model_workspace.poll_async();
        }
    } else if (state.page == 2) {
        // Exercise hot reload, then run the plugin on the latest delivered frame
        // through the background latest-wins worker (deterministic wait for auto mode).
        (void)algorithm_workspace.reload();
        const auto observation = session.latest_delivered_observation();
        if (algorithm_workspace.state().status == "ready" && observation.has_value() &&
            algorithm_workspace.submit_frame(observation->frame)) {
            algorithm_workspace.wait_async_idle();
            (void)algorithm_workspace.poll_async();
        }
    }
    update_model_preview_texture(&model_workspace, state, model_preview_tex);
    if (state.page == 3) {
        if (replay_workspace.state().status != "loaded") {
            (void)replay_workspace.reload();
        }
        replay_workspace.seek_end();
    }
    update_replay_preview_texture(&replay_workspace, state, replay_tex);
    if (state.page == 4) {
        if (scene_workspace.state().status != "loaded") {
            (void)scene_workspace.reload();
        }
        if (scene_workspace.state().loaded && !options.scene_save_path.empty()) {
            // Deterministic auto-mode edit + validated save for verification runs.
            scene_workspace.select_index(4);
            (void)scene_workspace.adjust_position(0, 0.05);
            if (options.scene_auto_ops == "entities") {
                (void)scene_workspace.duplicate_selected();
                (void)scene_workspace.add_obstacle();
                (void)scene_workspace.remove_selected();
                // Exercise undo/redo round-trip; final document is unchanged.
                (void)scene_workspace.undo();
                (void)scene_workspace.redo();
            }
            (void)scene_workspace.validate();
            (void)scene_workspace.save();
        }
    }

    const int width = options.window_width;
    const int height = options.window_height;
    RenderTexture2D target = LoadRenderTexture(width, height);
    if (target.texture.id == 0U) {
        std::cerr << "failed to create offscreen UI render target\n";
        return 1;
    }
    UiActions actions;
    BeginTextureMode(target);
    ClearBackground(kColorBackground);
    draw_workbench(fonts, session, state, view_tex, obs_tex, model_preview_tex, replay_tex,
                   &model_workspace, &algorithm_workspace, &replay_workspace, &scene_workspace,
                   width, height, false, actions);
    EndTextureMode();

    Image image = LoadImageFromTexture(target.texture);
    if (image.data == nullptr || image.width != width || image.height != height) {
        if (image.data != nullptr) {
            UnloadImage(image);
        }
        UnloadRenderTexture(target);
        std::cerr << "failed to read back offscreen UI frame\n";
        return 1;
    }
    ImageFlipVertical(&image);
    std::vector<std::uint8_t> rgb;
    rgb.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color pixel = GetImageColor(image, x, y);
            rgb.push_back(pixel.r);
            rgb.push_back(pixel.g);
            rgb.push_back(pixel.b);
        }
    }
    UnloadImage(image);
    UnloadRenderTexture(target);

    const std::filesystem::path screenshot_path =
        options.screenshot_path.empty() ? (options.out_dir / "workbench_screenshot.png")
                                        : std::filesystem::path(options.screenshot_path);
    try {
        if (!screenshot_path.parent_path().empty()) {
            std::filesystem::create_directories(screenshot_path.parent_path());
        }
        fogrescue::render::WorldRenderer::write_rgb8_png(
            screenshot_path, width, height, std::span<std::uint8_t const>(rgb.data(), rgb.size()));
        std::filesystem::create_directories(options.out_dir);
        {
            std::ofstream state_file(options.out_dir / "workbench_state.json");
            state_file << session.export_state_json() << '\n';
            if (!state_file) {
                throw std::runtime_error("failed to write workbench_state.json");
            }
        }
        {
            const auto latest_observation = session.latest_delivered_observation();
            const bool has_latest = latest_observation.has_value();
            const std::uint64_t latest_frame_id = has_latest ? latest_observation->frame_id : 0U;
            const std::uint64_t latest_generation =
                has_latest ? latest_observation->session_generation : 0U;
            std::ofstream model_file(options.out_dir / "model_state.json");
            model_file << model_workspace.state_json(has_latest, latest_frame_id, latest_generation)
                       << '\n';
            if (!model_file) {
                throw std::runtime_error("failed to write model_state.json");
            }
            std::ofstream algorithm_file(options.out_dir / "algorithm_state.json");
            algorithm_file << algorithm_workspace.state_json(has_latest, latest_frame_id,
                                                             latest_generation)
                           << '\n';
            if (!algorithm_file) {
                throw std::runtime_error("failed to write algorithm_state.json");
            }
            std::ofstream replay_file(options.out_dir / "replay_state.json");
            replay_file << replay_workspace.state_json() << '\n';
            if (!replay_file) {
                throw std::runtime_error("failed to write replay_state.json");
            }
            std::ofstream scene_file(options.out_dir / "scene_state.json");
            scene_file << scene_workspace.state_json() << '\n';
            if (!scene_file) {
                throw std::runtime_error("failed to write scene_state.json");
            }
        }
        const std::string save_error = save_experiments(session, options, true, true);
        if (!save_error.empty()) {
            throw std::runtime_error("failed to save experiment: " + save_error);
        }
    } catch (std::exception const& error) {
        std::cerr << "auto output error: " << error.what() << '\n';
        return 1;
    }

    const auto telemetry = session.telemetry();
    std::cout << "workbench_gui auto scene=" << session.scene().id
              << " steps=" << options.auto_steps
              << " sim_time_ms=" << static_cast<double>(telemetry.sim_time_ns) / 1.0e6
              << " observations=" << telemetry.delivered_observations
              << " commands=" << telemetry.effective_commands
              << " events=" << session.events().size() << " screenshot=" << screenshot_path.string()
              << " state_json=" << (options.out_dir / "workbench_state.json").string()
              << " model_state=" << (options.out_dir / "model_state.json").string()
              << " model_status=" << model_workspace.state().status
              << " algorithm_state=" << (options.out_dir / "algorithm_state.json").string()
              << " algorithm_status=" << algorithm_workspace.state().status
              << " replay_state=" << (options.out_dir / "replay_state.json").string()
              << " replay_status=" << replay_workspace.state().status
              << " scene_state=" << (options.out_dir / "scene_state.json").string()
              << " scene_status=" << scene_workspace.state().status
              << " calibrated=0 optics_calibrated=0\n";
    return 0;
}

}  // namespace

auto run_application(int argc, char** argv) -> int
{
    CliOptions options;
    try {
        options = parse_args(argc, argv);
    } catch (std::exception const& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }

    std::shared_ptr<fogrescue::core::SceneDefinition> scene;
    std::string scene_json;
    try {
        scene_json = read_file_text(options.scene_path);
        scene = std::make_shared<fogrescue::core::SceneDefinition>(
            fogrescue::core::load_scene_from_json(scene_json));
        for (auto const& entity : scene->entities) {
            if (entity.kind == EntityKind::kQrMarker &&
                options.qr_assets.find(entity.label) == options.qr_assets.end()) {
                throw std::invalid_argument("missing QR asset for entity '" + entity.id +
                                            "' label '" + entity.label + "' (pass label=qr.png)");
            }
        }
    } catch (std::exception const& error) {
        std::cerr << "scene load error: " << error.what() << '\n';
        return 1;
    }

    const bool auto_mode = options.auto_steps >= 0;
    SetTraceLogLevel(LOG_WARNING);
    if (auto_mode && options.hidden) {
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
    } else if (!auto_mode) {
        SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    }
    InitWindow(options.window_width, options.window_height,
               "FogRescue Workbench - SYNTHETIC / UNCALIBRATED");
    if (!IsWindowReady()) {
        std::cerr << "failed to initialize raylib window\n";
        return 1;
    }
    if (!auto_mode) {
        SetTargetFPS(60);
    }

    FontHandle fonts;
    if (!options.font_path.empty()) {
        if (!fonts.load(options.font_path)) {
            std::cerr << "warning: failed to load font '" << options.font_path
                      << "', trying system UI fonts\n";
        }
    }
    if (!fonts.is_custom()) {
        for (auto const& candidate : default_ui_font_candidates()) {
            if (std::filesystem::exists(candidate) && fonts.load(candidate)) {
                break;
            }
        }
    }

    TextureSlot view_tex;
    TextureSlot obs_tex;
    TextureSlot model_preview_tex;
    TextureSlot replay_tex;
    std::unique_ptr<WorkbenchSession> session;
    try {
        session =
            std::make_unique<WorkbenchSession>(build_session_config(options, scene, scene_json));
    } catch (std::exception const& error) {
        std::cerr << "workbench session error: " << error.what() << '\n';
        view_tex.clear();
        obs_tex.clear();
        model_preview_tex.clear();
        replay_tex.clear();
        fonts.unload();
        CloseWindow();
        return 1;
    }
    std::unique_ptr<ModelWorkspace> model_workspace;
    std::unique_ptr<AlgorithmWorkspace> algorithm_workspace;
    std::unique_ptr<ReplayWorkspace> replay_workspace;
    std::unique_ptr<SceneWorkspace> scene_workspace;
    try {
        model_workspace = std::make_unique<ModelWorkspace>(build_model_config(options));
        algorithm_workspace = std::make_unique<AlgorithmWorkspace>(build_algorithm_config(options));
        replay_workspace = std::make_unique<ReplayWorkspace>(build_replay_config(options));
        scene_workspace = std::make_unique<SceneWorkspace>(build_scene_workspace_config(options));
    } catch (std::exception const& error) {
        std::cerr << "workspace init error: " << error.what() << '\n';
        view_tex.clear();
        obs_tex.clear();
        model_preview_tex.clear();
        replay_tex.clear();
        fonts.unload();
        scene_workspace.reset();
        replay_workspace.reset();
        algorithm_workspace.reset();
        model_workspace.reset();
        session.reset();
        CloseWindow();
        return 1;
    }

    UiState state;
    state.active_tab = options.initial_tab;
    state.page = options.page == "model"       ? 1
                 : options.page == "algorithm" ? 2
                 : options.page == "replay"    ? 3
                 : options.page == "scene"     ? 4
                                               : 0;
    state.running = false;
    session->set_paused(true);

    int exit_code = 0;
    if (auto_mode) {
        exit_code = run_auto_mode(*session, state, fonts, view_tex, obs_tex, model_preview_tex,
                                  replay_tex, *model_workspace, *algorithm_workspace,
                                  *replay_workspace, *scene_workspace, options);
    } else {
        auto last_wall = std::chrono::steady_clock::now();
        while (!WindowShouldClose()) {
            const auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - last_wall).count();
            last_wall = now;
            if (dt < 0.0) {
                dt = 0.0;
            }
            if (dt > kMaxWallDeltaSeconds) {
                dt = kMaxWallDeltaSeconds;
            }

            UiActions actions;
            if (IsKeyPressed(KEY_SPACE)) {
                if (state.page == 3) {
                    actions.replay_toggle_play = true;
                } else {
                    actions.toggle_run = true;
                }
            }
            if (IsKeyPressed(KEY_S)) {
                actions.step = true;
            }
            if (IsKeyPressed(KEY_R)) {
                actions.reset = true;
            }
            if (IsKeyPressed(KEY_ONE)) {
                actions.select_tab = 0;
            }
            if (IsKeyPressed(KEY_TWO)) {
                actions.select_tab = 1;
            }
            if (IsKeyPressed(KEY_THREE)) {
                actions.select_tab = 2;
            }
            if (IsKeyPressed(KEY_FOUR)) {
                actions.select_tab = 3;
            }
            if (IsKeyPressed(KEY_FIVE)) {
                actions.select_tab = 4;
            }
            if (IsKeyPressed(KEY_TAB)) {
                actions.select_tab = (state.active_tab + 1) % kTabCount;
            }
            if (IsKeyPressed(KEY_F5)) {
                actions.save_json = true;
            }
            if (IsKeyPressed(KEY_F6)) {
                actions.save_csv = true;
            }
            if (IsKeyPressed(KEY_M)) {
                actions.toggle_page = true;
            }
            if (IsKeyPressed(KEY_A)) {
                actions.algorithm_toggle_page = true;
            }
            if (IsKeyPressed(KEY_P)) {
                actions.replay_toggle_page = true;
            }
            if (IsKeyPressed(KEY_C)) {
                actions.scene_toggle_page = true;
            }
            if (state.page == 4 && IsKeyDown(KEY_LEFT_CONTROL)) {
                if (IsKeyPressed(KEY_Z)) {
                    actions.scene_undo = true;
                }
                if (IsKeyPressed(KEY_Y)) {
                    actions.scene_redo = true;
                }
            }
            if (state.page == 3) {
                if (IsKeyPressed(KEY_LEFT_BRACKET)) {
                    actions.replay_speed_down = true;
                }
                if (IsKeyPressed(KEY_RIGHT_BRACKET)) {
                    actions.replay_speed_up = true;
                }
                if (IsKeyPressed(KEY_COMMA)) {
                    actions.replay_frame_prev = true;
                }
                if (IsKeyPressed(KEY_PERIOD)) {
                    actions.replay_frame_next = true;
                }
                if (IsKeyPressed(KEY_F)) {
                    actions.replay_filter_cycle = true;
                }
            }
            if (IsKeyPressed(KEY_F7)) {
                if (state.page == 2) {
                    actions.algorithm_run = true;
                } else {
                    actions.model_run = true;
                }
            }
            if (IsKeyPressed(KEY_F8)) {
                if (state.page == 2) {
                    actions.algorithm_reload = true;
                } else {
                    actions.model_reload = true;
                }
            }
            apply_actions(*session, state, actions, options, model_workspace.get(),
                          algorithm_workspace.get(), replay_workspace.get(), scene_workspace.get());
            poll_workspaces(model_workspace.get(), algorithm_workspace.get(), state);
            if (state.page == 3) {
                replay_workspace->advance_playback(
                    static_cast<fogrescue::core::DurationNs>(dt * 1.0e9));
            }

            if (state.running && !session->is_paused()) {
                const double step_seconds =
                    static_cast<double>(session->config().physics_step_ns) / 1.0e9;
                state.step_accumulator_seconds += dt * kSpeedMultipliers[state.speed_index];
                int steps = 0;
                while (state.step_accumulator_seconds >= step_seconds &&
                       steps < kMaxStepsPerUiFrame) {
                    if (!session->advance_one_physics_step()) {
                        break;
                    }
                    state.step_accumulator_seconds -= step_seconds;
                    ++steps;
                }
                if (steps == kMaxStepsPerUiFrame) {
                    state.step_accumulator_seconds =
                        std::min(state.step_accumulator_seconds, step_seconds);
                }
            }

            if (state.model_auto_run && model_workspace->state().status == "ready") {
                const auto observation = session->latest_delivered_observation();
                if (observation.has_value() &&
                    (observation->frame_id != state.model_auto_frame_id ||
                     observation->session_generation != state.model_auto_generation)) {
                    state.model_auto_frame_id = observation->frame_id;
                    state.model_auto_generation = observation->session_generation;
                    if (!model_workspace->submit_frame(observation->frame)) {
                        state.status_message =
                            "Model auto-run error: " + model_workspace->state().run_error;
                        state.status_error = true;
                    }
                }
            }
            if (state.algorithm_auto_run && algorithm_workspace->state().status == "ready") {
                const auto observation = session->latest_delivered_observation();
                if (observation.has_value() &&
                    (observation->frame_id != state.algorithm_auto_frame_id ||
                     observation->session_generation != state.algorithm_auto_generation)) {
                    state.algorithm_auto_frame_id = observation->frame_id;
                    state.algorithm_auto_generation = observation->session_generation;
                    if (!algorithm_workspace->submit_frame(observation->frame)) {
                        state.status_message =
                            "Algorithm auto-run error: " + algorithm_workspace->state().run_error;
                        state.status_error = true;
                    }
                }
            }
            poll_workspaces(model_workspace.get(), algorithm_workspace.get(), state);

            update_timeline(*session, state);
            const double now_seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            update_visuals(*session, state, view_tex, obs_tex, now_seconds, false);
            update_model_preview_texture(model_workspace.get(), state, model_preview_tex);
            update_replay_preview_texture(replay_workspace.get(), state, replay_tex);

            const int screen_w = GetScreenWidth();
            const int screen_h = GetScreenHeight();
            UiActions mouse_actions;
            BeginDrawing();
            ClearBackground(kColorBackground);
            draw_workbench(fonts, *session, state, view_tex, obs_tex, model_preview_tex, replay_tex,
                           model_workspace.get(), algorithm_workspace.get(), replay_workspace.get(),
                           scene_workspace.get(), screen_w, screen_h, true, mouse_actions);
            EndDrawing();
            apply_actions(*session, state, mouse_actions, options, model_workspace.get(),
                          algorithm_workspace.get(), replay_workspace.get(), scene_workspace.get());
        }
    }

    view_tex.clear();
    obs_tex.clear();
    model_preview_tex.clear();
    replay_tex.clear();
    fonts.unload();
    scene_workspace.reset();
    replay_workspace.reset();
    algorithm_workspace.reset();
    model_workspace.reset();
    session.reset();
    CloseWindow();
    return exit_code;
}

int main(int argc, char** argv)  // NOLINT(bugprone-exception-escape)
{
    try {
        return run_application(argc, argv);
    } catch (std::exception const& error) {
        if (IsWindowReady()) {
            CloseWindow();
        }
        std::cerr << "fatal error: " << error.what() << '\n';
        return 1;
    } catch (...) {
        if (IsWindowReady()) {
            CloseWindow();
        }
        std::cerr << "fatal error: unknown exception\n";
        return 1;
    }
}
