#include "replay_workspace.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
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
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (!std::isfinite(value) ||
            value < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
            value > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
            return fallback;
        }
        return static_cast<std::int64_t>(value);
    }
    return fallback;
}

auto object_or(Json const& object, char const* key) -> Json
{
    if (!object.is_object()) {
        return Json::object();
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_object()) {
        return Json::object();
    }
    return *it;
}

auto parse_payload(std::string const& text) -> Json
{
    try {
        return Json::parse(text);
    } catch (Json::exception const&) {
        return Json::object();
    }
}

auto lower_ascii(char ch) noexcept -> char
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

auto contains_case_insensitive(std::string const& haystack, std::string const& needle) -> bool
{
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (std::size_t start = 0; start + needle.size() <= haystack.size(); ++start) {
        bool equal = true;
        for (std::size_t i = 0; i < needle.size(); ++i) {
            if (lower_ascii(haystack[start + i]) != lower_ascii(needle[i])) {
                equal = false;
                break;
            }
        }
        if (equal) {
            return true;
        }
    }
    return false;
}

auto has_recorded_frame_marker(std::string const& payload) -> bool
{
    return payload.find("\"frame_store\"") != std::string::npos ||
           payload.find("\"frame_pixels_base64\"") != std::string::npos ||
           payload.find("\"frame_pixels_recorded\":true") != std::string::npos ||
           payload.find("\"frame_pixels_recorded\": true") != std::string::npos;
}

auto json_number_matches_u64(Json const& object, char const* key, std::uint64_t expected) -> bool
{
    if (!object.is_object() || !object.contains(key)) {
        return true;
    }
    const Json& value = object.at(key);
    if (!value.is_number()) {
        return false;
    }
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>() == expected;
    }
    if (value.is_number_integer()) {
        const auto signed_value = value.get<std::int64_t>();
        return signed_value >= 0 && static_cast<std::uint64_t>(signed_value) == expected;
    }
    return false;
}

auto decode_frame_rgb(std::vector<std::uint8_t> bytes, int width, int height,
                      std::string const& format, std::vector<std::uint8_t>& rgb) -> bool
{
    if (width <= 0 || height <= 0 || width > 65536 || height > 65536) {
        return false;
    }
    const std::size_t pixel_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (format == "rgb8" && bytes.size() == pixel_count * 3U) {
        rgb = std::move(bytes);
        return true;
    }
    if (format == "bgr8" && bytes.size() == pixel_count * 3U) {
        rgb.resize(bytes.size());
        for (std::size_t p = 0; p < pixel_count; ++p) {
            rgb[p * 3U] = bytes[p * 3U + 2U];
            rgb[p * 3U + 1U] = bytes[p * 3U + 1U];
            rgb[p * 3U + 2U] = bytes[p * 3U];
        }
        return true;
    }
    if (format == "gray8" && bytes.size() == pixel_count) {
        rgb.resize(pixel_count * 3U);
        for (std::size_t p = 0; p < pixel_count; ++p) {
            rgb[p * 3U] = bytes[p];
            rgb[p * 3U + 1U] = bytes[p];
            rgb[p * 3U + 2U] = bytes[p];
        }
        return true;
    }
    return false;
}

auto format_lines(Json const& metadata) -> std::vector<std::string>
{
    std::vector<std::string> lines;
    if (!metadata.is_object()) {
        lines.emplace_back("metadata: unavailable");
        return lines;
    }
    const Json run = object_or(metadata, "run_config");
    const Json vehicle = object_or(metadata, "vehicle");
    const Json mission = object_or(metadata, "mission");
    const Json recording = object_or(metadata, "recording");
    const Json sensors = object_or(run, "sensors");
    const Json localization = object_or(run, "localization");
    const Json collisions = object_or(run, "collisions");
    const Json timing = object_or(run, "target_timing");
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
    const Json frame_store = recording.is_object() && recording.contains("frame_store") &&
                                     recording.at("frame_store").is_object()
                                 ? recording.at("frame_store")
                                 : Json::object();
    lines.push_back("frame_store: " + std::string(bool_or(frame_store, "enabled") ? "on" : "off") +
                    " file=" + string_or(frame_store, "file", "-") +
                    " format=" + string_or(frame_store, "format", "-") + "v" +
                    std::to_string(int_or(frame_store, "format_version", 0)) +
                    " compression=" + string_or(frame_store, "compression", "-") +
                    " stride=" + std::to_string(int_or(frame_store, "frame_stride", 1)));
    lines.push_back("determinism: " + string_or(metadata, "determinism"));
    return lines;
}

}  // namespace

ReplayWorkspace::ReplayWorkspace(ReplayWorkspaceConfig config) : config_(std::move(config))
{
    state_.configured = config_.supplied_any_option;
    state_.log_file = config_.log_path.filename().string();
    set_playback_rate(config_.playback_rate);
    state_.event_kind_filter = config_.event_kind_filter;
    state_.event_search = config_.event_search;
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
    state_.frame_store_file.clear();
    state_.frame_store_loaded = false;
    state_.frame_store_records = 0;
    state_.frame_store_error.clear();
    frame_store_reader_.reset();
    state_.has_selected_event = false;
    state_.total_events = 0;
    state_.dropped_events = 0;
    state_.frames_with_pixels = 0;
    state_.matching_event_count = 0;
    state_.event_kinds.clear();
    state_.recorded_frame_events = 0;
    state_.frame_step_index = 0;
    generation_events_.clear();
    event_times_.clear();
    matching_event_times_.clear();
    recorded_frame_times_.clear();
    cached_frame_id_ = 0;
    cached_generation_ = 0;
    cached_record_index_ = -1;
    cached_from_store_ = false;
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
    try {
        state_.metadata_lines = format_lines(metadata);
    } catch (std::exception const&) {
        state_.metadata_lines = {"metadata: unavailable"};
    }
    load_frame_store_sidecar();
    state_.generation_index = state_.generations.empty() ? 0U : state_.generations.size() - 1U;
    rebuild_generation(false);
    return true;
}

void ReplayWorkspace::load_frame_store_sidecar()
{
    state_.frame_store_file.clear();
    state_.frame_store_loaded = false;
    state_.frame_store_records = 0;
    state_.frame_store_error.clear();
    frame_store_reader_.reset();

    std::string file;
    const Json metadata = parse_payload(log_.metadata_json);
    bool manifest_enabled = false;
    if (metadata.is_object() && metadata.contains("recording") &&
        metadata.at("recording").is_object() && metadata.at("recording").contains("frame_store") &&
        metadata.at("recording").at("frame_store").is_object()) {
        const Json& fs = metadata.at("recording").at("frame_store");
        manifest_enabled = bool_or(fs, "enabled");
        file = string_or(fs, "file", "");
        if (file == "-") {
            file.clear();
        }
    }
    if (file.empty()) {
        for (auto const& event : log_.events) {
            if (event.kind != "observation" ||
                event.payload_json.find("\"frame_store\"") == std::string::npos) {
                continue;
            }
            const Json payload = parse_payload(event.payload_json);
            if (!payload.is_object() || !payload.contains("frame_store") ||
                !payload.at("frame_store").is_object()) {
                continue;
            }
            const std::string candidate = string_or(payload.at("frame_store"), "file", "");
            if (!candidate.empty() && candidate != "-") {
                file = candidate;
                break;
            }
        }
    }
    if (file.empty()) {
        if (manifest_enabled) {
            state_.frame_store_error = "manifest enables frame store but has no file name";
        }
        return;
    }
    state_.frame_store_file = file;
    const std::filesystem::path candidate(file);
    if (file.find('/') != std::string::npos || file.find('\\') != std::string::npos ||
        file.find(':') != std::string::npos || file == "." || file == ".." ||
        candidate.filename().string() != file) {
        state_.frame_store_error = "invalid frame store filename in manifest";
        return;
    }
    const std::filesystem::path sidecar_path = config_.log_path.parent_path() / file;
    try {
        frame_store_reader_ = std::make_unique<fogrescue::core::FrameStoreReader>(sidecar_path);
        state_.frame_store_loaded = true;
        state_.frame_store_records =
            static_cast<std::uint64_t>(frame_store_reader_->record_count());
    } catch (std::exception const& error) {
        state_.frame_store_error = error.what();
        frame_store_reader_.reset();
    }
}

void ReplayWorkspace::rebuild_generation(bool preserve_time)
{
    const fogrescue::core::TimeNs previous_time = state_.cursor_time_ns;
    generation_events_.clear();
    event_times_.clear();
    matching_event_times_.clear();
    recorded_frame_times_.clear();
    state_.event_kinds.clear();
    state_.frame = ReplayFramePreview{};
    state_.has_selected_event = false;
    state_.frames_with_pixels = 0;
    state_.matching_event_count = 0;
    state_.recorded_frame_events = 0;
    state_.frame_step_index = 0;
    cached_frame_id_ = 0;
    cached_generation_ = 0;
    cached_record_index_ = -1;
    cached_from_store_ = false;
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
        if (std::find(state_.event_kinds.begin(), state_.event_kinds.end(), event.kind) ==
            state_.event_kinds.end()) {
            state_.event_kinds.push_back(event.kind);
        }
        if (event.kind == "observation" && has_recorded_frame_marker(event.payload_json)) {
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
        if (event.kind == "observation" && has_recorded_frame_marker(event.payload_json)) {
            recorded_frame_times_.push_back(event.sim_time_ns);
        }
    }
    state_.event_count_in_generation = generation_events_.size();
    rebuild_event_filter();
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

void ReplayWorkspace::rebuild_event_filter()
{
    matching_event_times_.clear();
    state_.matching_event_count = 0;
    for (auto const& event : generation_events_) {
        if (!event_matches_filter(event)) {
            continue;
        }
        matching_event_times_.push_back(event.sim_time_ns);
        ++state_.matching_event_count;
    }
}

auto ReplayWorkspace::event_matches_filter(fogrescue::core::ExperimentEvent const& event) const
    -> bool
{
    if (!state_.event_kind_filter.empty() && event.kind != state_.event_kind_filter) {
        return false;
    }
    if (state_.event_search.empty()) {
        return true;
    }
    return contains_case_insensitive(event.kind, state_.event_search) ||
           contains_case_insensitive(event.payload_json, state_.event_search);
}

void ReplayWorkspace::set_event_filter(std::string kind_filter, std::string search_text)
{
    state_.event_kind_filter = std::move(kind_filter);
    state_.event_search = std::move(search_text);
    rebuild_event_filter();
}

void ReplayWorkspace::cycle_event_kind_filter()
{
    if (state_.event_kind_filter.empty()) {
        if (!state_.event_kinds.empty()) {
            set_event_filter(state_.event_kinds.front(), state_.event_search);
        }
        return;
    }
    const auto it =
        std::find(state_.event_kinds.begin(), state_.event_kinds.end(), state_.event_kind_filter);
    if (it == state_.event_kinds.end() || std::next(it) == state_.event_kinds.end()) {
        set_event_filter({}, state_.event_search);
    } else {
        set_event_filter(*(std::next(it)), state_.event_search);
    }
}

void ReplayWorkspace::set_playback_rate(double rate)
{
    if (!std::isfinite(rate) || rate < 0.25 || rate > 8.0) {
        throw std::invalid_argument("replay playback rate must be finite and in [0.25, 8.0]");
    }
    state_.playback_rate = rate;
}

void ReplayWorkspace::step_frame(int direction)
{
    if (!state_.loaded || recorded_frame_times_.empty() || direction == 0) {
        return;
    }
    state_.playing = false;
    if (direction > 0) {
        auto it = std::upper_bound(recorded_frame_times_.begin(), recorded_frame_times_.end(),
                                   state_.cursor_time_ns);
        if (it != recorded_frame_times_.end()) {
            state_.cursor_time_ns = *it;
        }
    } else {
        auto it = std::lower_bound(recorded_frame_times_.begin(), recorded_frame_times_.end(),
                                   state_.cursor_time_ns);
        if (it != recorded_frame_times_.begin()) {
            --it;
            state_.cursor_time_ns = *it;
        }
    }
    update_cursor_state();
}

void ReplayWorkspace::step_matching_event(int direction)
{
    if (!state_.loaded || matching_event_times_.empty() || direction == 0) {
        return;
    }
    state_.playing = false;
    if (direction > 0) {
        auto it = std::upper_bound(matching_event_times_.begin(), matching_event_times_.end(),
                                   state_.cursor_time_ns);
        if (it != matching_event_times_.end()) {
            state_.cursor_time_ns = *it;
        } else {
            state_.cursor_time_ns = state_.end_time_ns;
        }
    } else {
        auto it = std::lower_bound(matching_event_times_.begin(), matching_event_times_.end(),
                                   state_.cursor_time_ns);
        if (it != matching_event_times_.begin()) {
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
    const long double scaled =
        static_cast<long double>(wall_delta_ns) * static_cast<long double>(state_.playback_rate);
    if (scaled >= static_cast<long double>(remaining)) {
        state_.cursor_time_ns = state_.end_time_ns;
        state_.playing = false;
    } else if (scaled > 0.0L) {
        state_.cursor_time_ns += static_cast<fogrescue::core::TimeNs>(scaled);
    }
    update_cursor_state();
}

void ReplayWorkspace::update_cursor_state()
{
    state_.cursor_event_count = 0;
    state_.selected_event_index = 0;
    state_.has_selected_event = false;
    state_.recorded_frame_events = recorded_frame_times_.size();
    state_.frame_step_index = static_cast<std::size_t>(
        std::upper_bound(recorded_frame_times_.begin(), recorded_frame_times_.end(),
                         state_.cursor_time_ns) -
        recorded_frame_times_.begin());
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
        if (!payload.is_object()) {
            continue;
        }
        const bool has_store_ref =
            payload.contains("frame_store") && payload.at("frame_store").is_object();
        if (!bool_or(payload, "frame_pixels_recorded") && !has_store_ref) {
            continue;
        }
        const std::int64_t width_raw = int_or(payload, "width", 0);
        const std::int64_t height_raw = int_or(payload, "height", 0);
        const std::string format = string_or(payload, "pixel_format", "rgb8");
        if (width_raw <= 0 || height_raw <= 0 || width_raw > 65536 || height_raw > 65536) {
            preview.note = "recorded frame metadata invalid";
            state_.frame = std::move(preview);
            return;
        }
        const int width = static_cast<int>(width_raw);
        const int height = static_cast<int>(height_raw);
        const auto frame_id = static_cast<std::uint64_t>(int_or(payload, "frame_id", 0));
        const auto generation = static_cast<std::uint64_t>(int_or(
            payload, "session_generation", static_cast<std::int64_t>(event.session_generation)));
        preview.width = width;
        preview.height = height;
        preview.frame_id = frame_id;
        preview.generation = generation;
        preview.capture_time_ns =
            static_cast<fogrescue::core::TimeNs>(int_or(payload, "capture_time_ns", 0));

        if (has_store_ref) {
            const Json& ref = payload.at("frame_store");
            const auto record_index_raw = int_or(ref, "record_index", -1);
            if (record_index_raw < 0) {
                preview = ReplayFramePreview{};
                preview.note = "frame store reference invalid";
                state_.frame = std::move(preview);
                return;
            }
            const auto record_index = static_cast<std::uint64_t>(record_index_raw);
            const std::string ref_file = string_or(ref, "file", "");
            if (!state_.frame_store_loaded || !frame_store_reader_) {
                preview.note = state_.frame_store_error.empty()
                                   ? "frame store sidecar not loaded for this experiment"
                                   : "frame store sidecar unavailable: " + state_.frame_store_error;
                state_.frame = std::move(preview);
                return;
            }
            if (!ref_file.empty() && ref_file != "-" &&
                ref_file != frame_store_reader_->file_name()) {
                preview = ReplayFramePreview{};
                preview.note = "frame store reference file mismatch";
                state_.frame = std::move(preview);
                return;
            }
            if (has_cached_frame_ && cached_from_store_ && frame_id == cached_frame_id_ &&
                generation == cached_generation_ &&
                record_index == static_cast<std::uint64_t>(cached_record_index_) &&
                state_.frame.frame_id == cached_frame_id_ &&
                state_.frame.generation == cached_generation_ && state_.frame.from_frame_store &&
                !state_.frame.rgb.empty()) {
                preview = state_.frame;
                preview.note.clear();
                state_.frame = std::move(preview);
                return;
            }
            const fogrescue::core::FrameStoreRecordInfo* info =
                frame_store_reader_->find_record(record_index);
            if (info == nullptr) {
                preview = ReplayFramePreview{};
                preview.note = "frame store record " + std::to_string(record_index) +
                               " not found (evicted or missing)";
                state_.frame = std::move(preview);
                return;
            }
            if (info->frame_id != frame_id || info->session_generation != generation ||
                info->width != width || info->height != height) {
                preview = ReplayFramePreview{};
                preview.note = "frame store record metadata mismatch";
                state_.frame = std::move(preview);
                return;
            }
            if (!json_number_matches_u64(ref, "payload_bytes", info->payload_bytes)) {
                preview = ReplayFramePreview{};
                preview.note = "frame store reference payload size mismatch";
                state_.frame = std::move(preview);
                return;
            }
            if (!json_number_matches_u64(ref, "crc32", info->payload_crc32)) {
                preview = ReplayFramePreview{};
                preview.note = "frame store reference CRC mismatch";
                state_.frame = std::move(preview);
                return;
            }
            std::vector<std::uint8_t> bytes;
            try {
                bytes = frame_store_reader_->read_payload(*info);
            } catch (std::exception const& error) {
                preview = ReplayFramePreview{};
                preview.note = std::string("frame store read error: ") + error.what();
                state_.frame = std::move(preview);
                return;
            }
            if (!decode_frame_rgb(std::move(bytes), width, height, format, preview.rgb)) {
                preview = ReplayFramePreview{};
                preview.note = "unsupported or mismatched recorded frame payload";
                state_.frame = std::move(preview);
                return;
            }
            preview.from_frame_store = true;
            preview.note.clear();
            cached_frame_id_ = frame_id;
            cached_generation_ = generation;
            cached_record_index_ = static_cast<std::int64_t>(record_index);
            cached_from_store_ = true;
            has_cached_frame_ = true;
            state_.frame = std::move(preview);
            return;
        }

        if (!bool_or(payload, "frame_pixels_recorded")) {
            continue;
        }
        const auto pixels_it = payload.find("frame_pixels_base64");
        if (pixels_it == payload.end() || !pixels_it->is_string()) {
            preview.note = "recorded frame payload missing";
            state_.frame = std::move(preview);
            return;
        }
        if (has_cached_frame_ && !cached_from_store_ && frame_id == cached_frame_id_ &&
            generation == cached_generation_ && state_.frame.frame_id == cached_frame_id_ &&
            state_.frame.generation == cached_generation_ && !state_.frame.from_frame_store &&
            !state_.frame.rgb.empty()) {
            preview = state_.frame;
            preview.note.clear();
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
        if (!decode_frame_rgb(std::move(bytes), width, height, format, preview.rgb)) {
            preview = ReplayFramePreview{};
            preview.note = "unsupported or mismatched recorded frame payload";
            state_.frame = std::move(preview);
            return;
        }
        preview.from_frame_store = false;
        preview.note.clear();
        cached_frame_id_ = frame_id;
        cached_generation_ = generation;
        cached_record_index_ = -1;
        cached_from_store_ = false;
        has_cached_frame_ = true;
        state_.frame = std::move(preview);
        return;
    }
    preview.note =
        "no recorded frame pixels at cursor (enable --record-frame-pixels=on or "
        "--frame-store=on while recording)";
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
    root["playback_rate"] = state_.playback_rate;
    root["event_kind_filter"] = state_.event_kind_filter;
    root["event_search"] = state_.event_search;
    root["matching_event_count"] = state_.matching_event_count;
    root["event_kinds"] = state_.event_kinds;
    root["recorded_frame_events"] = state_.recorded_frame_events;
    root["frame_step_index"] = state_.frame_step_index;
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
    root["frame_store"] = {{"file", state_.frame_store_file},
                           {"loaded", state_.frame_store_loaded},
                           {"records", state_.frame_store_records},
                           {"error", state_.frame_store_error}};
    root["has_frame"] = !state_.frame.rgb.empty();
    root["frame"] = {{"width", state_.frame.width},
                     {"height", state_.frame.height},
                     {"frame_id", state_.frame.frame_id},
                     {"generation", state_.frame.generation},
                     {"from_frame_store", state_.frame.from_frame_store},
                     {"note", state_.frame.note}};
    root["metadata_lines"] = state_.metadata_lines;
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
