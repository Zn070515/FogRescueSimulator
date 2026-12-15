#include "replay_workspace.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <utility>

namespace fogrescue::workbench_ui {
namespace {

using Json = nlohmann::json;

auto string_or(Json const& object, char const* key, std::string const& fallback = "-")
    -> std::string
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

auto bool_or(Json const& object, char const* key, bool fallback = false) -> bool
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

auto int_or(Json const& object, char const* key, std::int64_t fallback = 0) -> std::int64_t
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    return it->get<std::int64_t>();
}

auto parse_payload(std::string const& text) -> Json
{
    try {
        return Json::parse(text);
    } catch (Json::exception const&) {
        return Json::object();
    }
}

auto format_lines(Json const& metadata) -> std::vector<std::string>
{
    std::vector<std::string> lines;
    if (!metadata.is_object()) {
        lines.emplace_back("metadata: unavailable");
        return lines;
    }
    const Json run = metadata.value("run_config", Json::object());
    const Json vehicle = metadata.value("vehicle", Json::object());
    const Json mission = metadata.value("mission", Json::object());
    const Json recording = metadata.value("recording", Json::object());
    const Json sensors = run.value("sensors", Json::object());
    const Json localization = run.value("localization", Json::object());
    const Json collisions = run.value("collisions", Json::object());
    const Json timing = run.value("target_timing", Json::object());
    lines.push_back("scenario: " + string_or(metadata, "scenario_id") + " [" +
                    (run.is_object() ? string_or(run, "scene_status") : "-") + "]");
    lines.push_back("algorithm: " + string_or(metadata, "algorithm_id") +
                    " model: " + string_or(metadata, "model_id"));
    lines.push_back("build: " + string_or(metadata, "build_version") + " manifest_v" +
                    std::to_string(int_or(metadata, "manifest_version", 1)));
    lines.push_back("vehicle: " + string_or(vehicle, "model_id") + " [" +
                    string_or(vehicle, "calibration_status") +
                    "] calibrated=" + (bool_or(vehicle, "calibrated") ? "1" : "0"));
    lines.push_back("mission: " + string_or(mission, "id") + " [" + string_or(mission, "status") +
                    "] rules=" + std::to_string(int_or(mission, "rule_count", 0)));
    lines.push_back("mode: " + (run.is_object() ? string_or(run, "algorithm_mode") : "-") +
                    " sensor_triggered=" +
                    (run.is_object() && bool_or(run, "sensor_triggered_algorithm") ? "1" : "0"));
    lines.push_back(
        "sensors: " +
        std::string(sensors.is_object() && bool_or(sensors, "configured") ? "on" : "off") +
        " localization: " +
        (localization.is_object() && bool_or(localization, "configured") ? "on" : "off") +
        " collisions: " +
        (collisions.is_object() && bool_or(collisions, "enabled") ? "on" : "off") +
        " target_timing: " + (timing.is_object() && bool_or(timing, "enabled") ? "on" : "off"));
    lines.push_back("recording: frame_pixels=" +
                    std::string(recording.is_object() && bool_or(recording, "record_frame_pixels")
                                    ? "on"
                                    : "off") +
                    " max_events=" + std::to_string(int_or(recording, "max_events", 0)) +
                    " overflow=" + string_or(recording, "overflow", "-"));
    lines.push_back("determinism: " + string_or(metadata, "determinism"));
    return lines;
}

}  // namespace

ReplayWorkspace::ReplayWorkspace(ReplayWorkspaceConfig config) : config_(std::move(config))
{
    state_.configured = config_.supplied_any_option;
    state_.log_file = config_.log_path.filename().string();
    if (config_.supplied_any_option) {
        (void)reload();
    }
}

auto ReplayWorkspace::config() const noexcept -> ReplayWorkspaceConfig const&
{
    return config_;
}

auto ReplayWorkspace::state() const noexcept -> ReplayWorkspaceState const&
{
    return state_;
}

auto ReplayWorkspace::reload() -> bool
{
    ++state_.load_serial;
    state_.loaded = false;
    state_.playing = false;
    state_.error.clear();
    state_.generations.clear();
    state_.metadata_lines.clear();
    state_.frame = ReplayFramePreview{};
    state_.has_selected_event = false;
    state_.total_events = 0;
    state_.dropped_events = 0;
    generation_events_.clear();
    event_times_.clear();
    cached_frame_id_ = 0;
    has_cached_frame_ = false;
    if (config_.log_path.empty()) {
        state_.status = state_.configured ? "error" : "not_configured";
        if (state_.configured) {
            state_.error = "missing replay experiment path (use --replay-log=<experiment.json>)";
        }
        return false;
    }
    try {
        log_ = fogrescue::core::load_experiment_log_from_file(config_.log_path);
    } catch (std::exception const& error) {
        state_.status = "error";
        state_.error = error.what();
        return false;
    }
    state_.status = "loaded";
    state_.loaded = true;
    state_.total_events = log_.events.size();
    state_.dropped_events = log_.dropped_events;
    std::vector<std::uint64_t> generations;
    for (auto const& event : log_.events) {
        if (std::find(generations.begin(), generations.end(), event.session_generation) ==
            generations.end()) {
            generations.push_back(event.session_generation);
        }
    }
    std::sort(generations.begin(), generations.end());
    state_.generations = std::move(generations);
    const Json metadata = parse_payload(log_.metadata_json);
    state_.metadata_lines = format_lines(metadata);
    state_.generation_index = state_.generations.empty() ? 0U : state_.generations.size() - 1U;
    rebuild_generation(false);
    return true;
}

void ReplayWorkspace::rebuild_generation(bool preserve_time)
{
    const fogrescue::core::TimeNs previous_time = state_.cursor_time_ns;
    generation_events_.clear();
    event_times_.clear();
    state_.frame = ReplayFramePreview{};
    state_.has_selected_event = false;
    state_.frames_with_pixels = 0;
    cached_frame_id_ = 0;
    has_cached_frame_ = false;
    if (state_.generations.empty()) {
        state_.selected_generation = 0;
        state_.start_time_ns = 0;
        state_.end_time_ns = 0;
        state_.cursor_time_ns = 0;
        state_.event_count_in_generation = 0;
        state_.cursor_event_count = 0;
        state_.frame.note = "no events in replay log";
        return;
    }
    state_.generation_index = std::min(state_.generation_index, state_.generations.size() - 1U);
    state_.selected_generation = state_.generations[state_.generation_index];
    for (auto const& event : log_.events) {
        if (event.session_generation != state_.selected_generation) {
            continue;
        }
        generation_events_.push_back(event);
        if (event.kind == "observation" &&
            event.payload_json.find("frame_pixels_base64") != std::string::npos) {
            ++state_.frames_with_pixels;
        }
    }
    // FRS-34: build a chronological replay index by (sim_time_ns, sequence)
    // independent of raw log order; ties preserve recording sequence.
    std::stable_sort(generation_events_.begin(), generation_events_.end(),
                     [](fogrescue::core::ExperimentEvent const& left,
                        fogrescue::core::ExperimentEvent const& right) {
                         if (left.sim_time_ns != right.sim_time_ns) {
                             return left.sim_time_ns < right.sim_time_ns;
                         }
                         return left.sequence < right.sequence;
                     });
    event_times_.reserve(generation_events_.size());
    for (auto const& event : generation_events_) {
        event_times_.push_back(event.sim_time_ns);
    }
    state_.event_count_in_generation = generation_events_.size();
    if (generation_events_.empty()) {
        state_.start_time_ns = 0;
        state_.end_time_ns = 0;
        state_.cursor_time_ns = 0;
        state_.frame.note = "no events in selected generation";
        update_cursor_state();
        return;
    }
    const auto [min_it, max_it] = std::minmax_element(event_times_.begin(), event_times_.end());
    state_.start_time_ns = *min_it;
    state_.end_time_ns = *max_it;
    if (preserve_time) {
        state_.cursor_time_ns = std::clamp(previous_time, state_.start_time_ns, state_.end_time_ns);
    } else {
        state_.cursor_time_ns = state_.start_time_ns;
    }
    update_cursor_state();
}

void ReplayWorkspace::select_generation(std::size_t index)
{
    if (!state_.loaded || index >= state_.generations.size()) {
        return;
    }
    state_.playing = false;
    state_.generation_index = index;
    rebuild_generation(false);
}

void ReplayWorkspace::cycle_generation()
{
    if (!state_.loaded || state_.generations.empty()) {
        return;
    }
    state_.playing = false;
    state_.generation_index = (state_.generation_index + 1U) % state_.generations.size();
    rebuild_generation(false);
}

void ReplayWorkspace::set_cursor_time(fogrescue::core::TimeNs time_ns)
{
    if (!state_.loaded) {
        return;
    }
    state_.cursor_time_ns = std::clamp(time_ns, state_.start_time_ns, state_.end_time_ns);
    update_cursor_state();
}

void ReplayWorkspace::seek_relative(fogrescue::core::DurationNs delta_ns)
{
    if (!state_.loaded) {
        return;
    }
    state_.playing = false;
    const fogrescue::core::TimeNs target = state_.cursor_time_ns + delta_ns;
    state_.cursor_time_ns = std::clamp(target, state_.start_time_ns, state_.end_time_ns);
    update_cursor_state();
}

void ReplayWorkspace::seek_start()
{
    if (!state_.loaded) {
        return;
    }
    state_.playing = false;
    state_.cursor_time_ns = state_.start_time_ns;
    update_cursor_state();
}

void ReplayWorkspace::seek_end()
{
    if (!state_.loaded) {
        return;
    }
    state_.playing = false;
    state_.cursor_time_ns = state_.end_time_ns;
    update_cursor_state();
}

void ReplayWorkspace::step_event(int direction)
{
    if (!state_.loaded || generation_events_.empty() || direction == 0) {
        return;
    }
    state_.playing = false;
    if (direction > 0) {
        auto it = std::upper_bound(event_times_.begin(), event_times_.end(), state_.cursor_time_ns);
        if (it != event_times_.end()) {
            state_.cursor_time_ns = *it;
        } else {
            state_.cursor_time_ns = state_.end_time_ns;
        }
    } else {
        auto it = std::lower_bound(event_times_.begin(), event_times_.end(), state_.cursor_time_ns);
        if (it != event_times_.begin()) {
            --it;
            state_.cursor_time_ns = *it;
        } else {
            state_.cursor_time_ns = state_.start_time_ns;
        }
    }
    update_cursor_state();
}

void ReplayWorkspace::toggle_playing()
{
    if (!state_.loaded || generation_events_.empty()) {
        return;
    }
    if (state_.playing) {
        state_.playing = false;
        return;
    }
    if (state_.cursor_time_ns >= state_.end_time_ns) {
        state_.cursor_time_ns = state_.start_time_ns;
    }
    state_.playing = true;
    update_cursor_state();
}

void ReplayWorkspace::pause()
{
    state_.playing = false;
}

void ReplayWorkspace::advance_playback(fogrescue::core::DurationNs wall_delta_ns)
{
    if (!state_.playing || !state_.loaded || wall_delta_ns <= 0) {
        return;
    }
    const fogrescue::core::TimeNs remaining = state_.end_time_ns - state_.cursor_time_ns;
    if (remaining <= wall_delta_ns) {
        state_.cursor_time_ns = state_.end_time_ns;
        state_.playing = false;
    } else {
        state_.cursor_time_ns += wall_delta_ns;
    }
    update_cursor_state();
}

void ReplayWorkspace::update_cursor_state()
{
    state_.cursor_event_count = 0;
    state_.selected_event_index = 0;
    state_.has_selected_event = false;
    for (std::size_t i = 0; i < generation_events_.size(); ++i) {
        if (generation_events_[i].sim_time_ns <= state_.cursor_time_ns) {
            ++state_.cursor_event_count;
            state_.selected_event_index = i;
            state_.has_selected_event = true;
        }
    }
    if (state_.has_selected_event) {
        const auto& event = generation_events_[state_.selected_event_index];
        state_.selected_event_kind = event.kind;
        state_.selected_event_time_ns = event.sim_time_ns;
        state_.selected_event_generation = event.session_generation;
        state_.selected_event_sequence = event.sequence;
        state_.selected_event_payload_json = event.payload_json;
    } else {
        state_.selected_event_kind.clear();
        state_.selected_event_time_ns = 0;
        state_.selected_event_generation = 0;
        state_.selected_event_sequence = 0;
        state_.selected_event_payload_json.clear();
    }
    update_frame_preview();
}

void ReplayWorkspace::update_frame_preview()
{
    constexpr std::size_t kMaxSearchEvents = 512U;
    ReplayFramePreview preview;
    if (!state_.loaded) {
        preview.note = "no replay log loaded";
        state_.frame = std::move(preview);
        return;
    }
    if (state_.cursor_event_count == 0) {
        preview.note = "cursor before first event";
        state_.frame = std::move(preview);
        return;
    }
    const std::size_t search_limit = std::min(state_.cursor_event_count, kMaxSearchEvents);
    for (std::size_t offset = 0; offset < search_limit; ++offset) {
        const auto& event = generation_events_[state_.cursor_event_count - 1U - offset];
        if (event.kind != "observation") {
            continue;
        }
        const Json payload = parse_payload(event.payload_json);
        if (!payload.is_object() || !bool_or(payload, "frame_pixels_recorded")) {
            continue;
        }
        const auto pixels_it = payload.find("frame_pixels_base64");
        if (pixels_it == payload.end() || !pixels_it->is_string()) {
            continue;
        }
        const auto frame_id = static_cast<std::uint64_t>(int_or(payload, "frame_id", 0));
        if (has_cached_frame_ && frame_id == cached_frame_id_ && !state_.frame.rgb.empty()) {
            preview = state_.frame;
            preview.note.clear();
            state_.frame = std::move(preview);
            return;
        }
        const int width = static_cast<int>(int_or(payload, "width", 0));
        const int height = static_cast<int>(int_or(payload, "height", 0));
        const std::string format = string_or(payload, "pixel_format", "rgb8");
        if (width <= 0 || height <= 0) {
            preview.note = "recorded frame metadata invalid";
            state_.frame = std::move(preview);
            return;
        }
        std::vector<std::uint8_t> bytes;
        try {
            bytes = fogrescue::core::base64_decode(pixels_it->get<std::string>());
        } catch (std::exception const& error) {
            preview.note = std::string("recorded frame decode error: ") + error.what();
            state_.frame = std::move(preview);
            return;
        }
        const std::size_t pixel_count =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        preview.width = width;
        preview.height = height;
        preview.frame_id = frame_id;
        preview.generation = static_cast<std::uint64_t>(int_or(
            payload, "session_generation", static_cast<std::int64_t>(event.session_generation)));
        preview.capture_time_ns =
            static_cast<fogrescue::core::TimeNs>(int_or(payload, "capture_time_ns", 0));
        if (format == "rgb8" && bytes.size() == pixel_count * 3U) {
            preview.rgb = std::move(bytes);
        } else if (format == "bgr8" && bytes.size() == pixel_count * 3U) {
            preview.rgb.resize(bytes.size());
            for (std::size_t p = 0; p < pixel_count; ++p) {
                preview.rgb[p * 3U] = bytes[p * 3U + 2U];
                preview.rgb[p * 3U + 1U] = bytes[p * 3U + 1U];
                preview.rgb[p * 3U + 2U] = bytes[p * 3U];
            }
        } else if (format == "gray8" && bytes.size() == pixel_count) {
            preview.rgb.resize(pixel_count * 3U);
            for (std::size_t p = 0; p < pixel_count; ++p) {
                preview.rgb[p * 3U] = bytes[p];
                preview.rgb[p * 3U + 1U] = bytes[p];
                preview.rgb[p * 3U + 2U] = bytes[p];
            }
        } else {
            preview = ReplayFramePreview{};
            preview.note = "unsupported or mismatched recorded frame payload";
            state_.frame = std::move(preview);
            return;
        }
        preview.note.clear();
        cached_frame_id_ = frame_id;
        has_cached_frame_ = true;
        state_.frame = std::move(preview);
        return;
    }
    preview.note =
        "no recorded frame pixels at cursor (enable --record-frame-pixels=on while recording)";
    state_.frame = std::move(preview);
}

auto ReplayWorkspace::generation_events() const noexcept
    -> std::vector<fogrescue::core::ExperimentEvent> const&
{
    return generation_events_;
}

auto ReplayWorkspace::state_json() const -> std::string
{
    Json root = Json::object();
    root["configured"] = state_.configured;
    root["loaded"] = state_.loaded;
    root["status"] = state_.status;
    root["log_file"] = state_.log_file;
    root["error"] = state_.error;
    root["total_events"] = state_.total_events;
    root["dropped_events"] = state_.dropped_events;
    root["load_serial"] = state_.load_serial;
    root["generations"] = state_.generations;
    root["generation_index"] = state_.generation_index;
    root["selected_generation"] = state_.selected_generation;
    root["start_time_ns"] = state_.start_time_ns;
    root["end_time_ns"] = state_.end_time_ns;
    root["cursor_time_ns"] = state_.cursor_time_ns;
    root["playing"] = state_.playing;
    root["event_count_in_generation"] = state_.event_count_in_generation;
    root["cursor_event_count"] = state_.cursor_event_count;
    if (state_.has_selected_event) {
        root["selected_event"] = {{"sequence", state_.selected_event_sequence},
                                  {"kind", state_.selected_event_kind},
                                  {"sim_time_ns", state_.selected_event_time_ns},
                                  {"session_generation", state_.selected_event_generation},
                                  {"payload", parse_payload(state_.selected_event_payload_json)}};
    } else {
        root["selected_event"] = nullptr;
    }
    root["frames_with_pixels"] = state_.frames_with_pixels;
    root["has_frame"] = !state_.frame.rgb.empty();
    root["frame"] = {{"width", state_.frame.width},
                     {"height", state_.frame.height},
                     {"frame_id", state_.frame.frame_id},
                     {"generation", state_.frame.generation},
                     {"note", state_.frame.note}};
    root["metadata_lines"] = state_.metadata_lines;
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
