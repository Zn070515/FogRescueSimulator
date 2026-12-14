#include "algorithm_workspace.hpp"

#include <chrono>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <utility>

namespace fogrescue::workbench_ui {
namespace {

using Json = nlohmann::json;

auto steering_kind_name(fogrescue::core::SteeringKind kind) -> char const*
{
    switch (kind) {
        case fogrescue::core::SteeringKind::kFrontWheelRad:
            return "front_wheel_rad";
        case fogrescue::core::SteeringKind::kYawRateRadPerS:
            return "yaw_rate_rad_s";
        case fogrescue::core::SteeringKind::kServoShafRad:
            return "servo_shaft_rad";
    }
    return "unknown";
}

auto elapsed_ms(std::chrono::steady_clock::time_point start,
                std::chrono::steady_clock::time_point end) noexcept -> double
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

}  // namespace

AlgorithmWorkspace::AlgorithmWorkspace(AlgorithmWorkspaceConfig config) : config_(std::move(config))
{
    state_.configured = config_.supplied_any_option;
    state_.plugin_file = config_.plugin_path.filename().string();
    if (config_.supplied_any_option) {
        (void)reload();
    }
}

AlgorithmWorkspace::~AlgorithmWorkspace()
{
    if (algorithm_) {
        algorithm_->on_shutdown();
        algorithm_.reset();
    }
}

auto AlgorithmWorkspace::config() const noexcept -> AlgorithmWorkspaceConfig const&
{
    return config_;
}

auto AlgorithmWorkspace::state() const noexcept -> AlgorithmWorkspaceState const&
{
    return state_;
}

void AlgorithmWorkspace::clear_results()
{
    state_.has_result = false;
    state_.result_frame_id = 0;
    state_.result_generation = 0;
    state_.wall_ms = 0.0;
    state_.has_command = false;
    state_.command_speed_mps = 0.0;
    state_.steering_kind.clear();
    state_.command_steering_value = 0.0;
    state_.texts.clear();
    state_.detections.clear();
    state_.run_error.clear();
}

auto AlgorithmWorkspace::reload() -> bool
{
    ++state_.reload_count;
    state_.reload_error.clear();
    clear_results();
    if (!config_.supplied_any_option) {
        state_.configured = false;
        state_.status = "not_configured";
        state_.error_message.clear();
        return false;
    }
    state_.configured = true;
    if (config_.plugin_path.empty()) {
        state_.status = "error";
        state_.error_message = "missing --algorithm-plugin=<shared-library>";
        return false;
    }
    if (algorithm_) {
        if (!algorithm_->reload(config_.plugin_path)) {
            // DynamicAlgorithm::reload keeps the previous plugin active on failure.
            state_.status = "ready";
            state_.error_message.clear();
            state_.reload_error =
                "hot reload failed for '" + state_.plugin_file +
                "'; previous plugin remains active (check build output/ABI compatibility)";
            return false;
        }
        state_.status = "ready";
        state_.error_message.clear();
        state_.attempt_count = 0;
        state_.success_count = 0;
        return true;
    }
    try {
        auto candidate = std::make_unique<fogrescue::core::DynamicAlgorithm>(config_.plugin_path);
        if (candidate->on_init() != fogrescue::core::AlgorithmStatus::kOk) {
            candidate->on_shutdown();
            state_.status = "error";
            state_.error_message = "algorithm plugin initialization failed: " + state_.plugin_file;
            return false;
        }
        algorithm_ = std::move(candidate);
        state_.status = "ready";
        state_.error_message.clear();
        state_.attempt_count = 0;
        state_.success_count = 0;
        return true;
    } catch (std::exception const& error) {
        state_.status = "error";
        state_.error_message = error.what();
        return false;
    }
}

auto AlgorithmWorkspace::run_on_frame(fogrescue::core::Frame const& frame) -> bool
{
    clear_results();
    if (state_.status != "ready" || !algorithm_) {
        state_.run_error = "algorithm plugin is not ready (status=" + state_.status + ")";
        return false;
    }
    ++state_.attempt_count;
    fogrescue::core::ObservationBundle bundle;
    bundle.session_generation = frame.session_generation();
    bundle.frame = frame;
    fogrescue::core::AlgorithmResult result;
    const auto started = std::chrono::steady_clock::now();
    try {
        result = algorithm_->on_step(bundle, frame.capture_time_ns());
    } catch (std::exception const& error) {
        state_.run_error = std::string("algorithm exception: ") + error.what();
        return false;
    } catch (...) {
        state_.run_error = "algorithm exception: unknown";
        return false;
    }
    const auto finished = std::chrono::steady_clock::now();
    state_.wall_ms = elapsed_ms(started, finished);
    if (result.status != fogrescue::core::AlgorithmStatus::kOk) {
        std::string message = "algorithm returned error";
        if (!result.debug.texts.empty()) {
            message = result.debug.texts.back();
        }
        state_.run_error = message;
        return false;
    }
    state_.has_result = true;
    ++state_.success_count;
    state_.result_frame_id = frame.frame_id();
    state_.result_generation = frame.session_generation();
    state_.texts = result.debug.texts;
    state_.detections = result.debug.detections;
    if (result.command.has_value()) {
        state_.has_command = true;
        state_.command_speed_mps = result.command->speed_mps;
        state_.steering_kind = steering_kind_name(result.command->steering_kind);
        state_.command_steering_value = result.command->steering_value;
    }
    return true;
}

auto AlgorithmWorkspace::is_result_stale(bool has_latest, std::uint64_t latest_frame_id,
                                         std::uint64_t latest_generation) const noexcept -> bool
{
    if (!state_.has_result) {
        return false;
    }
    if (!has_latest) {
        return true;
    }
    return state_.result_frame_id != latest_frame_id ||
           state_.result_generation != latest_generation;
}

auto AlgorithmWorkspace::state_json(bool has_latest, std::uint64_t latest_frame_id,
                                    std::uint64_t latest_generation) const -> std::string
{
    Json root = Json::object();
    root["configured"] = state_.configured;
    root["status"] = state_.status;
    root["error"] = state_.error_message;
    root["reload_error"] = state_.reload_error;
    root["run_error"] = state_.run_error;
    root["abi_version"] = 1;
    root["plugin_file"] = state_.plugin_file;
    root["plugin_path_configured"] = !config_.plugin_path.empty();
    root["reload_count"] = state_.reload_count;
    root["attempt_count"] = state_.attempt_count;
    root["success_count"] = state_.success_count;
    root["has_result"] = state_.has_result;
    root["result_frame_id"] = state_.result_frame_id;
    root["result_generation"] = state_.result_generation;
    root["result_stale"] = is_result_stale(has_latest, latest_frame_id, latest_generation);
    root["latest_has_observation"] = has_latest;
    root["latest_frame_id"] = has_latest ? latest_frame_id : 0;
    root["latest_generation"] = has_latest ? latest_generation : 0;
    root["wall_ms"] = state_.wall_ms;
    root["has_command"] = state_.has_command;
    if (state_.has_command) {
        Json cmd = Json::object();
        cmd["speed_mps"] = state_.command_speed_mps;
        cmd["steering_kind"] = state_.steering_kind;
        cmd["steering_value"] = state_.command_steering_value;
        root["command"] = std::move(cmd);
    } else {
        root["command"] = nullptr;
    }
    root["texts"] = state_.texts;
    Json detections = Json::array();
    for (auto const& detection : state_.detections) {
        Json item = Json::object();
        item["label"] = detection.label;
        item["confidence"] = detection.confidence;
        item["x_px"] = detection.x_px;
        item["y_px"] = detection.y_px;
        item["width_px"] = detection.width_px;
        item["height_px"] = detection.height_px;
        detections.push_back(std::move(item));
    }
    root["detections"] = std::move(detections);
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
