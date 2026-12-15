// Export recorded FGFS observation frames to browser-ready HTML and MP4.
// Usage: fogrescue_video_export <experiment.json|frames.bin> --out-dir=<dir>
//        [--fps=<F>] [--stride=<N>] [--ffmpeg=<path>] [--no-mp4]
//        [--html-max-frames=<N>] [--title=<text>] [--crf=<0..51>]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/file_replace.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/observation.hpp"
#include "h264_pipe.hpp"
#include "png_writer.hpp"

namespace {

using Json = nlohmann::json;
using fogrescue::core::FrameStoreReader;
using fogrescue::core::FrameStoreRecordInfo;
using fogrescue::core::PixelFormat;

struct Options
{
    std::filesystem::path input;
    std::filesystem::path out_dir;
    double fps = 0.0;
    std::size_t stride = 1U;
    /// 0 = embed all frames; default caps long recordings to keep preview.html practical.
    std::size_t html_max_frames = 30U;
    int crf = 18;
    bool no_mp4 = false;
    std::filesystem::path ffmpeg;
    std::string title;
    std::optional<std::uint64_t> generation;
    std::size_t ffmpeg_timeout_ms = 30'000U;
};

void print_usage()
{
    std::fprintf(stderr,
                 "usage: fogrescue_video_export <experiment.json|frames.bin> --out-dir=<dir>\n"
                 "       [--generation=<N>] [--fps=<F>] [--stride=<N>] [--ffmpeg=<path>]\n"
                 "       [--ffmpeg-timeout-ms=<N>] [--no-mp4] [--html-max-frames=<N>]\n"
                 "       [--title=<text>] [--crf=<0..51>]\n");
}

auto parse_positive_size(std::string const& value, char const* name) -> std::size_t
{
    std::size_t consumed = 0U;
    unsigned long long parsed = 0ULL;
    try {
        parsed = std::stoull(value, &consumed, 10);
    } catch (std::exception const&) {
        throw std::invalid_argument(std::string(name) + " must be a positive integer");
    }
    if (consumed != value.size() || parsed == 0ULL) {
        throw std::invalid_argument(std::string(name) + " must be a positive integer");
    }
    return static_cast<std::size_t>(parsed);
}

auto parse_options(int argc, char** argv) -> Options
{
    if (argc < 2) {
        print_usage();
        throw std::invalid_argument("missing input file");
    }
    Options options;
    options.input = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage();
            std::exit(0);
        } else if (arg.rfind("--out-dir=", 0) == 0) {
            options.out_dir = arg.substr(10U);
        } else if (arg.rfind("--fps=", 0) == 0) {
            const std::string value = arg.substr(6U);
            std::size_t consumed = 0U;
            try {
                options.fps = std::stod(value, &consumed);
            } catch (std::exception const&) {
                throw std::invalid_argument("--fps must be a number");
            }
            if (consumed != value.size() || !std::isfinite(options.fps) || !(options.fps > 0.0) ||
                !(options.fps <= 240.0)) {
                throw std::invalid_argument("--fps must be finite and in (0, 240]");
            }
        } else if (arg.rfind("--stride=", 0) == 0) {
            options.stride = parse_positive_size(arg.substr(9U), "--stride");
        } else if (arg.rfind("--generation=", 0) == 0) {
            options.generation =
                static_cast<std::uint64_t>(parse_positive_size(arg.substr(13U), "--generation"));
        } else if (arg.rfind("--html-max-frames=", 0) == 0) {
            options.html_max_frames = parse_positive_size(arg.substr(18U), "--html-max-frames");
        } else if (arg.rfind("--ffmpeg=", 0) == 0) {
            options.ffmpeg = arg.substr(9U);
        } else if (arg.rfind("--ffmpeg-timeout-ms=", 0) == 0) {
            options.ffmpeg_timeout_ms = parse_positive_size(arg.substr(20U), "--ffmpeg-timeout-ms");
        } else if (arg.rfind("--title=", 0) == 0) {
            options.title = arg.substr(8U);
        } else if (arg.rfind("--crf=", 0) == 0) {
            const std::string value = arg.substr(6U);
            std::size_t consumed = 0U;
            int crf = -1;
            try {
                crf = std::stoi(value, &consumed, 10);
            } catch (std::exception const&) {
                throw std::invalid_argument("--crf must be an integer in [0, 51]");
            }
            if (consumed != value.size() || crf < 0 || crf > 51) {
                throw std::invalid_argument("--crf must be an integer in [0, 51]");
            }
            options.crf = crf;
        } else if (arg == "--no-mp4") {
            options.no_mp4 = true;
        } else {
            print_usage();
            throw std::invalid_argument("unknown argument: " + arg);
        }
    }
    if (options.out_dir.empty()) {
        throw std::invalid_argument("--out-dir is required");
    }
    return options;
}

auto safe_sidecar_filename(std::string const& file) -> bool
{
    if (file.empty() || file == "." || file == ".." || file.find('/') != std::string::npos ||
        file.find('\\') != std::string::npos || file.find(':') != std::string::npos) {
        return false;
    }
    return std::filesystem::path(file).filename().string() == file;
}

struct ResolvedInput
{
    std::filesystem::path sidecar_path;
    std::string title;
    bool from_experiment_log = false;
    std::optional<std::uint64_t> generation;
    struct ReferencedRecord
    {
        std::uint64_t record_index = 0;
        std::optional<std::uint64_t> frame_id;
    };
    std::vector<ReferencedRecord> referenced_records;
};

auto json_u64_or(Json const& object, char const* key, std::uint64_t fallback) -> std::uint64_t
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer() || it->is_number_float()) {
        return fallback;
    }
    if (it->is_number_unsigned()) {
        return it->get<std::uint64_t>();
    }
    const auto value = it->get<std::int64_t>();
    return value >= 0 ? static_cast<std::uint64_t>(value) : fallback;
}

auto resolve_input(std::filesystem::path const& input, Options const& options) -> ResolvedInput
{
    std::ifstream probe(input, std::ios::binary);
    if (!probe.is_open()) {
        throw std::runtime_error("failed to open input: " + input.string());
    }
    char magic[4]{};
    probe.read(magic, 4);
    if (probe.gcount() == 4 && std::memcmp(magic, "FGFS", 4) == 0) {
        ResolvedInput resolved;
        resolved.sidecar_path = input;
        resolved.title = input.stem().string();
        resolved.from_experiment_log = false;
        resolved.generation = options.generation;
        return resolved;
    }
    probe.close();

    fogrescue::core::ExperimentLog log;
    try {
        log = fogrescue::core::load_experiment_log_from_file(input);
    } catch (std::exception const& error) {
        throw std::runtime_error("input is neither FGFS sidecar nor valid experiment JSON: " +
                                 std::string(error.what()));
    }
    std::vector<std::uint64_t> generations;
    for (auto const& event : log.events) {
        if (std::find(generations.begin(), generations.end(), event.session_generation) ==
            generations.end()) {
            generations.push_back(event.session_generation);
        }
    }
    if (generations.empty()) {
        throw std::runtime_error("experiment log contains no events");
    }
    std::sort(generations.begin(), generations.end());
    const std::uint64_t target_generation =
        options.generation.has_value() ? *options.generation : generations.back();
    if (std::find(generations.begin(), generations.end(), target_generation) == generations.end()) {
        throw std::runtime_error("requested generation " + std::to_string(target_generation) +
                                 " is not present in the experiment log");
    }
    std::string manifest_text = log.metadata_json;
    if (const auto it = log.generation_manifests.find(target_generation);
        it != log.generation_manifests.end()) {
        manifest_text = it->second;
    }
    Json metadata;
    try {
        metadata = Json::parse(manifest_text);
    } catch (std::exception const& error) {
        throw std::runtime_error("experiment manifest is invalid JSON: " +
                                 std::string(error.what()));
    }
    std::string file;
    if (metadata.is_object() && metadata.contains("recording") &&
        metadata.at("recording").is_object() && metadata.at("recording").contains("frame_store") &&
        metadata.at("recording").at("frame_store").is_object()) {
        const Json& fs = metadata.at("recording").at("frame_store");
        if (fs.value("enabled", false) && fs.contains("file") && fs.at("file").is_string()) {
            file = fs.at("file").get<std::string>();
        }
    }
    auto maybe_payload = [](fogrescue::core::ExperimentEvent const& event) -> Json {
        try {
            Json payload = Json::parse(event.payload_json);
            return payload.is_object() ? payload : Json::object();
        } catch (std::exception const&) {
            return Json::object();
        }
    };
    if (file.empty()) {
        for (const auto& event : log.events) {
            if (event.kind != "observation") {
                continue;
            }
            const Json payload = maybe_payload(event);
            if (!payload.contains("frame_store") || !payload.at("frame_store").is_object()) {
                continue;
            }
            const Json& ref = payload.at("frame_store");
            if (ref.contains("file") && ref.at("file").is_string() &&
                !ref.at("file").get<std::string>().empty()) {
                file = ref.at("file").get<std::string>();
                break;
            }
        }
    }
    if (file.empty()) {
        throw std::runtime_error(
            "experiment JSON has no frame_store sidecar reference (enable --frame-store=on)");
    }
    if (!safe_sidecar_filename(file)) {
        throw std::runtime_error("invalid frame_store sidecar filename in manifest: " + file);
    }
    ResolvedInput resolved;
    resolved.sidecar_path = input.parent_path() / file;
    resolved.from_experiment_log = true;
    resolved.generation = target_generation;
    if (!std::filesystem::is_regular_file(resolved.sidecar_path)) {
        throw std::runtime_error("frame sidecar not found: " + resolved.sidecar_path.string());
    }
    if (metadata.is_object()) {
        if (metadata.contains("scenario_id") && metadata.at("scenario_id").is_string() &&
            !metadata.at("scenario_id").get<std::string>().empty()) {
            resolved.title = metadata.at("scenario_id").get<std::string>();
        } else if (metadata.contains("algorithm_id") && metadata.at("algorithm_id").is_string() &&
                   !metadata.at("algorithm_id").get<std::string>().empty()) {
            resolved.title = metadata.at("algorithm_id").get<std::string>();
        }
    }
    if (resolved.title.empty()) {
        resolved.title = input.stem().string();
    }
    // Experiment-log export uses the log's exact recorded frame references for
    // the selected generation (FRS-48), in chronological event order.
    std::vector<fogrescue::core::ExperimentEvent const*> selected_events;
    for (const auto& event : log.events) {
        if (event.session_generation == target_generation && event.kind == "observation") {
            selected_events.push_back(&event);
        }
    }
    std::stable_sort(selected_events.begin(), selected_events.end(),
                     [](auto const* left, auto const* right) {
                         if (left->sim_time_ns != right->sim_time_ns) {
                             return left->sim_time_ns < right->sim_time_ns;
                         }
                         return left->sequence < right->sequence;
                     });
    for (auto const* event : selected_events) {
        const Json payload = maybe_payload(*event);
        if (!payload.contains("frame_store") || !payload.at("frame_store").is_object()) {
            continue;
        }
        const Json& ref = payload.at("frame_store");
        const std::uint64_t record_index = json_u64_or(ref, "record_index", UINT64_MAX);
        if (record_index == UINT64_MAX) {
            throw std::runtime_error("observation frame_store.record_index is invalid in log");
        }
        ResolvedInput::ReferencedRecord entry;
        entry.record_index = record_index;
        if (payload.contains("frame_id") && payload.at("frame_id").is_number_integer()) {
            entry.frame_id = json_u64_or(payload, "frame_id", 0);
        }
        resolved.referenced_records.push_back(entry);
    }
    if (resolved.referenced_records.empty()) {
        throw std::runtime_error("selected generation has no recorded frame_store references");
    }
    return resolved;
}

auto html_escape(std::string const& text) -> std::string
{
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&#39;";
                break;
            default:
                out.push_back(ch);
                break;
        }
    }
    return out;
}

auto format_fps(double fps) -> std::string
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3) << fps;
    std::string value = stream.str();
    while (value.size() > 2U && value.back() == '0') {
        value.pop_back();
    }
    if (!value.empty() && value.back() == '.') {
        value.pop_back();
    }
    return value;
}

auto format_number(double value) -> std::string
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3) << value;
    return stream.str();
}

auto convert_to_rgb(FrameStoreRecordInfo const& record, std::vector<std::uint8_t> const& raw,
                    std::vector<std::uint8_t>& rgb) -> void
{
    const std::size_t pixels =
        static_cast<std::size_t>(record.width) * static_cast<std::size_t>(record.height);
    rgb.resize(pixels * 3U);
    if (record.pixel_format == PixelFormat::kGray8) {
        if (raw.size() != pixels) {
            throw std::runtime_error("gray frame payload size mismatch");
        }
        for (std::size_t i = 0; i < pixels; ++i) {
            rgb[i * 3U] = raw[i];
            rgb[i * 3U + 1U] = raw[i];
            rgb[i * 3U + 2U] = raw[i];
        }
        return;
    }
    if (raw.size() != pixels * 3U) {
        throw std::runtime_error("color frame payload size mismatch");
    }
    if (record.pixel_format == PixelFormat::kRgb8) {
        rgb = raw;
        return;
    }
    if (record.pixel_format == PixelFormat::kBgr8) {
        for (std::size_t i = 0; i < pixels; ++i) {
            rgb[i * 3U] = raw[i * 3U + 2U];
            rgb[i * 3U + 1U] = raw[i * 3U + 1U];
            rgb[i * 3U + 2U] = raw[i * 3U];
        }
        return;
    }
    throw std::runtime_error("unsupported pixel format in sidecar record");
}

auto find_ffmpeg_in_path() -> std::filesystem::path
{
#ifdef _WIN32
    char* path_env = nullptr;
    std::size_t path_env_size = 0U;
    if (_dupenv_s(&path_env, &path_env_size, "PATH") != 0 || path_env == nullptr) {
        return {};
    }
    const std::string path_list(path_env);
    // fogre-lint: handled c-alloc: copied to std::string then freed
    std::free(path_env);
    constexpr char kSeparator = ';';
    constexpr char const* kNames[] = {"ffmpeg.exe", "ffmpeg"};
#else
    const char* path_env = std::getenv("PATH");
    if (path_env == nullptr) {
        return {};
    }
    const std::string path_list(path_env);
    constexpr char kSeparator = ':';
    constexpr char const* kNames[] = {"ffmpeg"};
#endif
    std::size_t start = 0U;
    while (start <= path_list.size()) {
        const std::size_t end = path_list.find(kSeparator, start);
        const std::string directory = end == std::string::npos
                                          ? path_list.substr(start)
                                          : path_list.substr(start, end - start);
        if (!directory.empty()) {
            for (const char* name : kNames) {
                std::error_code ignored;
                const auto candidate = std::filesystem::path(directory) / name;
                if (std::filesystem::is_regular_file(candidate, ignored)) {
                    return candidate;
                }
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1U;
    }
    return {};
}

void write_padded_frame(fogrescue::video_export::H264Pipe* pipe,
                        std::vector<std::uint8_t> const& rgb, int width, int height,
                        int padded_width, int padded_height, bool& write_ok)
{
    if (pipe == nullptr || !write_ok) {
        return;
    }
    if (padded_width == width && padded_height == height) {
        if (!pipe->write(rgb)) {
            write_ok = false;
        }
        return;
    }
    std::vector<std::uint8_t> padded(
        static_cast<std::size_t>(padded_width) * static_cast<std::size_t>(padded_height) * 3U, 0U);
    const std::size_t src_row = static_cast<std::size_t>(width) * 3U;
    const std::size_t dst_row = static_cast<std::size_t>(padded_width) * 3U;
    for (int y = 0; y < height; ++y) {
        std::memcpy(padded.data() + static_cast<std::size_t>(y) * dst_row,
                    rgb.data() + static_cast<std::size_t>(y) * src_row, src_row);
    }
    if (!pipe->write(padded)) {
        write_ok = false;
    }
}

auto all_equal_dimensions(std::vector<FrameStoreRecordInfo const*> const& selected) -> bool
{
    if (selected.empty()) {
        return true;
    }
    const int width = selected.front()->width;
    const int height = selected.front()->height;
    for (const auto* record : selected) {
        if (record->width != width || record->height != height) {
            return false;
        }
    }
    return true;
}

auto compute_default_fps(std::vector<FrameStoreRecordInfo const*> const& selected) -> double
{
    if (selected.size() < 2U) {
        return 25.0;
    }
    std::vector<double> deltas;
    deltas.reserve(selected.size() - 1U);
    for (std::size_t i = 1U; i < selected.size(); ++i) {
        const double delta_ms =
            static_cast<double>(selected[i]->capture_time_ns - selected[i - 1U]->capture_time_ns) /
            1.0e6;
        if (delta_ms > 0.01 && delta_ms < 10000.0) {
            deltas.push_back(delta_ms);
        }
    }
    if (deltas.empty()) {
        return 25.0;
    }
    std::sort(deltas.begin(), deltas.end());
    const double median_ms = deltas[deltas.size() / 2U];
    double fps = 1000.0 / median_ms;
    if (!std::isfinite(fps) || !(fps >= 1.0)) {
        fps = 1.0;
    }
    if (fps > 120.0) {
        fps = 120.0;
    }
    return fps;
}

auto snapshot_html_positions(std::size_t total, std::size_t max_frames) -> std::vector<std::size_t>
{
    std::vector<std::size_t> positions;
    if (max_frames == 0U || max_frames >= total) {
        positions.resize(total);
        for (std::size_t i = 0; i < total; ++i) {
            positions[i] = i;
        }
        return positions;
    }
    if (max_frames == 1U || total <= 1U) {
        positions.push_back(0U);
        return positions;
    }
    for (std::size_t k = 0; k < max_frames; ++k) {
        const std::size_t index = (k * (total - 1U)) / (max_frames - 1U);
        if (positions.empty() || positions.back() != index) {
            positions.push_back(index);
        }
    }
    return positions;
}

void write_file_bytes(std::filesystem::path const& path, std::span<const std::uint8_t> bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        throw std::runtime_error("failed to open output file: " + path.string());
    }
    out.write(reinterpret_cast<char const*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        throw std::runtime_error("failed to write output file: " + path.string());
    }
}

struct TempPathGuard
{
    std::filesystem::path path;
    bool committed = false;

    ~TempPathGuard()
    {
        if (!committed && !path.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }
};

auto temp_output_path(std::filesystem::path const& final_path) -> std::filesystem::path
{
    std::filesystem::path temp = final_path;
    temp += ".tmp";
    return temp;
}

void finalize_temp_file(std::filesystem::path const& temp_path,
                        std::filesystem::path const& final_path, char const* what)
{
    std::error_code error;
    if (!fogrescue::core::replace_file_safely(temp_path, final_path, error)) {
        throw std::runtime_error(std::string("failed to finalize ") + what + ": " +
                                 error.message());
    }
}

}  // namespace

int main(int argc, char** argv)
{
    try {
        Options const options = parse_options(argc, argv);
        const ResolvedInput input = resolve_input(options.input, options);
        FrameStoreReader reader(input.sidecar_path);
        const auto& records = reader.records();
        if (records.empty()) {
            throw std::runtime_error("frame sidecar contains no records");
        }
        std::vector<FrameStoreRecordInfo const*> selected;
        if (input.from_experiment_log) {
            selected.reserve(input.referenced_records.size());
            for (const auto& ref : input.referenced_records) {
                const FrameStoreRecordInfo* info = reader.find_record(ref.record_index);
                if (info == nullptr) {
                    throw std::runtime_error(
                        "frame store record " + std::to_string(ref.record_index) +
                        " referenced by the selected experiment generation is missing "
                        "(evicted or unavailable)");
                }
                if (input.generation.has_value() && info->session_generation != *input.generation) {
                    throw std::runtime_error("frame store record " +
                                             std::to_string(ref.record_index) +
                                             " generation mismatch: record belongs to generation " +
                                             std::to_string(info->session_generation) +
                                             ", expected " + std::to_string(*input.generation));
                }
                if (ref.frame_id.has_value() && info->frame_id != *ref.frame_id) {
                    throw std::runtime_error("frame store record " +
                                             std::to_string(ref.record_index) +
                                             " frame_id mismatch with experiment log reference");
                }
                selected.push_back(info);
            }
        } else {
            for (const auto& record : records) {
                if (input.generation.has_value() &&
                    record.session_generation != *input.generation) {
                    continue;
                }
                selected.push_back(&record);
            }
        }
        if (options.stride > 1U && !selected.empty()) {
            std::vector<FrameStoreRecordInfo const*> strided;
            for (std::size_t i = 0; i < selected.size(); i += options.stride) {
                strided.push_back(selected[i]);
            }
            selected = std::move(strided);
        }
        if (selected.empty()) {
            if (input.generation.has_value()) {
                throw std::runtime_error("no frames selected for generation " +
                                         std::to_string(*input.generation));
            }
            throw std::runtime_error("no frames selected for export");
        }
        if (!all_equal_dimensions(selected)) {
            throw std::runtime_error(
                "selected frames have differing dimensions; cannot export one video");
        }
        const int width = selected.front()->width;
        const int height = selected.front()->height;
        const double fps = options.fps > 0.0 ? options.fps : compute_default_fps(selected);
        const int mp4_width = width % 2 == 0 ? width : width + 1;
        const int mp4_height = height % 2 == 0 ? height : height + 1;
        const auto html_positions =
            snapshot_html_positions(selected.size(), options.html_max_frames);

        std::error_code dir_error;
        std::filesystem::create_directories(options.out_dir, dir_error);
        if (dir_error) {
            throw std::runtime_error("failed to create output directory: " + dir_error.message());
        }
        const auto html_path = options.out_dir / "preview.html";
        const auto mp4_path = options.out_dir / "video.mp4";
        const auto poster_path = options.out_dir / "poster.png";
        const auto summary_path = options.out_dir / "video_export.json";
        const auto temp_mp4_path = temp_output_path(mp4_path);
        const auto temp_html_path = temp_output_path(html_path);
        const auto temp_poster_path = temp_output_path(poster_path);
        const auto temp_summary_path = temp_output_path(summary_path);
        std::error_code ignored;
        std::filesystem::remove(temp_mp4_path, ignored);
        TempPathGuard mp4_guard{temp_mp4_path};
        TempPathGuard html_guard{temp_html_path};
        TempPathGuard poster_guard{temp_poster_path};
        TempPathGuard summary_guard{temp_summary_path};

        const std::string title = options.title.empty() ? input.title : options.title;
        const std::string escaped_title = html_escape(title);
        const bool sampled_html = html_positions.size() < selected.size();
        const std::string fps_text = format_fps(fps);
        const double timeline_duration_ms =
            selected.size() > 1U &&
                    selected.back()->capture_time_ns > selected.front()->capture_time_ns
                ? static_cast<double>(selected.back()->capture_time_ns -
                                      selected.front()->capture_time_ns) /
                      1.0e6
                : 0.0;

        // Resolve ffmpeg before opening pipes.
        std::vector<std::string> warnings;
        std::filesystem::path ffmpeg;
        bool mp4_enabled = !options.no_mp4;
        if (mp4_enabled) {
            if (!options.ffmpeg.empty()) {
                if (!std::filesystem::is_regular_file(options.ffmpeg)) {
                    throw std::runtime_error("ffmpeg executable not found: " +
                                             options.ffmpeg.string());
                }
                ffmpeg = options.ffmpeg;
            } else {
                ffmpeg = find_ffmpeg_in_path();
                if (ffmpeg.empty()) {
                    mp4_enabled = false;
                    warnings.emplace_back(
                        "ffmpeg not found in PATH; MP4 skipped (preview.html is browser-ready)");
                }
            }
        }
        std::optional<fogrescue::video_export::H264Pipe> pipe;
        bool mp4_write_ok = false;
        if (mp4_enabled) {
            pipe.emplace(fogrescue::video_export::H264Pipe::start(
                ffmpeg, mp4_width, mp4_height, fps, options.crf, temp_mp4_path,
                std::chrono::milliseconds(options.ffmpeg_timeout_ms)));
            mp4_write_ok = true;
        }

        std::ofstream html(temp_html_path, std::ios::binary | std::ios::trunc);
        if (!html.is_open()) {
            if (pipe.has_value()) {
                (void)pipe->finish();
            }
            throw std::runtime_error("failed to open output HTML: " + temp_html_path.string());
        }
        html
            << "<!doctype html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"utf-8\">\n"
               "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n<title>"
            << escaped_title
            << " - FogRescueSimulator</title>\n<style>\n"
               "html,body{margin:0;background:#0d1117;color:#e6edf3;font-family:system-ui,-apple-"
               "system,"
               "'Segoe UI',sans-serif;}main{max-width:1100px;margin:0 auto;padding:18px;}"
               "h1{font-size:19px;margin:0 0 6px;font-weight:600;}"
               "#meta{color:#8b949e;font-size:13px;margin-bottom:12px;}"
               ".stage{background:#000;border:1px solid #30363d;border-radius:8px;overflow:hidden;"
               "display:flex;justify-content:center;align-items:center;min-height:220px;}"
               "#frame{display:block;max-width:100%;height:auto;image-rendering:auto;}"
               ".controls{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin-top:12px;}"
               "button{background:#21262d;color:#e6edf3;border:1px solid #30363d;border-radius:6px;"
               "padding:7px 12px;cursor:pointer;font-size:13px;}button:hover{background:#30363d;}"
               "input[type=range]{flex:1 1 260px;min-width:180px;accent-color:#2f81f7;}"
               "#status{font-variant-numeric:tabular-nums;color:#8b949e;font-size:13px;}"
               "label{font-size:13px;color:#8b949e;display:flex;gap:5px;align-items:center;}"
               "a{color:#58a6ff;font-size:13px;}@media(max-width:600px){main{padding:10px;}}"
               "</style>\n</head>\n<body>\n<main>\n<h1>"
            << escaped_title << "</h1>\n<div id=\"meta\">FogRescueSimulator 实验回放 · " << width
            << "×" << height << " · " << fps_text << " fps · " << selected.size() << " 帧";
        if (input.from_experiment_log && input.generation.has_value()) {
            html << " · generation " << *input.generation;
        } else if (input.generation.has_value()) {
            html << " · generation " << *input.generation;
        }
        html << " · 原时间轴 " << format_number(timeline_duration_ms / 1000.0) << " s";
        if (sampled_html) {
            html << " · HTML 预览抽样 " << html_positions.size() << " 帧（按原始时间间隔播放）";
        }
        if (mp4_enabled) {
            html << " · <a href=\"video.mp4\">下载/打开 video.mp4</a>";
        }
        html << "</div>\n<div class=\"stage\"><img id=\"frame\" alt=\"recorded frame\"></div>\n"
                "<div class=\"controls\">\n"
                "<button id=\"play\" type=\"button\">▶ 播放</button>\n"
                "<button id=\"prev\" type=\"button\">◀ 上一帧</button>\n"
                "<button id=\"next\" type=\"button\">下一帧 ▶</button>\n"
                "<label>速度 <select id=\"speed\">"
                "<option value=\"0.25\">0.25×</option>"
                "<option value=\"0.5\">0.5×</option>"
                "<option value=\"1\" selected>1×</option>"
                "<option value=\"2\">2×</option>"
                "</select></label>\n"
                "<input id=\"seek\" type=\"range\" min=\"0\" max=\""
             << (html_positions.size() > 0U ? html_positions.size() - 1U : 0U)
             << "\" value=\"0\" step=\"1\">\n"
                "<label><input id=\"loop\" type=\"checkbox\" checked>循环</label>\n"
                "<span id=\"status\"></span>\n</div>\n</main>\n<script>\nconst frames=[\n";
        bool first_html_frame = true;
        std::vector<double> html_times_ms;
        std::size_t html_cursor = 0U;
        const fogrescue::core::TimeNs first_capture_ns = selected.front()->capture_time_ns;
        bool poster_written = false;
        for (std::size_t k = 0; k < selected.size(); ++k) {
            const auto& record = *selected[k];
            const std::vector<std::uint8_t> raw = reader.read_payload(record);
            std::vector<std::uint8_t> rgb;
            convert_to_rgb(record, raw, rgb);
            if (pipe.has_value()) {
                write_padded_frame(&(*pipe), rgb, width, height, mp4_width, mp4_height,
                                   mp4_write_ok);
            }
            if (html_cursor < html_positions.size() && html_positions[html_cursor] == k) {
                const std::vector<std::uint8_t> png =
                    fogrescue::video_export::encode_rgb8_png(width, height, rgb);
                if (!poster_written) {
                    write_file_bytes(temp_poster_path, png);
                    poster_written = true;
                }
                if (!first_html_frame) {
                    html << ",\n";
                }
                first_html_frame = false;
                html << "\"data:image/png;base64," << fogrescue::video_export::base64_encode(png)
                     << "\"";
                const double offset_ms =
                    static_cast<double>(record.capture_time_ns - first_capture_ns) / 1.0e6;
                html_times_ms.push_back(std::max(0.0, offset_ms));
                ++html_cursor;
            }
        }
        html << "\n];\nconst times=[";
        for (std::size_t i = 0; i < html_times_ms.size(); ++i) {
            if (i > 0U) {
                html << ",";
            }
            html << format_number(html_times_ms[i]);
        }
        html << "];\nconst fps=" << fps_text << ";\nconst totalFrames=" << selected.size()
             << ";\nconst sampled=" << (sampled_html ? "true" : "false")
             << ";\nconst frameEl=document.getElementById('frame');"
                "\nconst seekEl=document.getElementById('seek');"
                "\nconst statusEl=document.getElementById('status');"
                "\nconst playEl=document.getElementById('play');"
                "\nconst loopEl=document.getElementById('loop');"
                "\nconst speedEl=document.getElementById('speed');"
                "\nconst startMs=times.length?times[0]:0;"
                "\nconst endMs=times.length?times[times.length-1]:0;"
                "\nlet idx=0,playing=false,lastTs=0,playheadMs=startMs,speed=1;"
                "\nfunction frameAt(ms){"
                "let lo=0,hi=times.length-1;"
                "while(lo<hi){const mid=Math.ceil((lo+hi)/2);"
                "if(times[mid]<=ms){lo=mid;}else{hi=mid-1;}}"
                "return lo;}"
                "\nfunction render(){"
                "frameEl.src=frames[idx];"
                "seekEl.value=String(idx);"
                "statusEl.textContent=(idx+1)+' / '+frames.length+'  ·  "
                "t='+times[idx].toFixed(1)+' ms / '+endMs.toFixed(1)+' ms'"
                "+((endMs>startMs)?'  ·  '+speed+'×':'');}"
                "\nfunction "
                "setIdx(next){idx=((next%frames.length)+frames.length)%frames.length;"
                "playheadMs=times[idx];render();}"
                "\nfunction "
                "toggle(){playing=!playing;lastTs=0;"
                "if(playing&&endMs>startMs&&playheadMs>=endMs){playheadMs=startMs;idx=0;render();}"
                "playEl.textContent=playing?'⏸ 暂停':'▶ 播放';"
                "if(playing){requestAnimationFrame(tick);}}"
                "\nfunction tick(ts){"
                "if(!playing){return;}"
                "if(!lastTs){lastTs=ts;}"
                "const dt=Math.max(0,ts-lastTs);lastTs=ts;"
                "if(endMs<=startMs){playing=false;playEl.textContent='▶ 播放';return;}"
                "playheadMs+=dt*speed;"
                "if(playheadMs>=endMs){"
                "if(loopEl.checked){"
                "const span=Math.max(1,endMs-startMs);"
                "playheadMs=startMs+((playheadMs-startMs)%span);"
                "}else{"
                "playheadMs=endMs;idx=frames.length-1;render();"
                "playing=false;playEl.textContent='▶ 播放';return;}}"
                "const nextIdx=frameAt(playheadMs);"
                "if(nextIdx!==idx){idx=nextIdx;render();}"
                "if(playing){requestAnimationFrame(tick);}}"
                "\nspeedEl.addEventListener('change',()=>{speed=Number(speedEl.value)||1;render();}"
                ");"
                "\nplayEl.addEventListener('click',toggle);"
                "\ndocument.getElementById('prev').addEventListener('click',()=>{if(playing)toggle("
                ");setIdx(idx-1);});"
                "\ndocument.getElementById('next').addEventListener('click',()=>{if(playing)toggle("
                ");setIdx(idx+1);});"
                "\nseekEl.addEventListener('input',()=>{if(playing)toggle();setIdx(Number(seekEl."
                "value));});"
                "\ndocument.addEventListener('keydown',(e)=>{"
                "if(e.code==='Space'){e.preventDefault();toggle();}"
                "else if(e.code==='ArrowLeft'){if(playing)toggle();setIdx(idx-1);}"
                "else if(e.code==='ArrowRight'){if(playing)toggle();setIdx(idx+1);}});"
                "\nrender();\n</script>\n</body>\n</html>\n";
        html.flush();
        const bool html_ok = static_cast<bool>(html);
        html.close();
        if (!html_ok) {
            if (pipe.has_value()) {
                (void)pipe->finish();
            }
            throw std::runtime_error("failed to write output HTML: " + temp_html_path.string());
        }

        bool mp4_written = false;
        std::string mp4_error;
        if (pipe.has_value()) {
            const int status = pipe->finish(std::chrono::milliseconds(options.ffmpeg_timeout_ms));
            pipe.reset();
            const bool exit_ok = status == 0;
            if (!mp4_write_ok || !exit_ok) {
                mp4_error =
                    "ffmpeg failed while encoding MP4 (exit=" + std::to_string(status) + ")";
            } else {
                std::error_code size_error;
                const auto size = std::filesystem::file_size(temp_mp4_path, size_error);
                if (size_error || size == 0U) {
                    mp4_error = "ffmpeg produced an empty video.mp4";
                } else {
                    std::error_code rename_error;
                    if (!fogrescue::core::replace_file_safely(temp_mp4_path, mp4_path,
                                                              rename_error)) {
                        mp4_error = "failed to finalize video.mp4: " + rename_error.message();
                    } else {
                        mp4_written = true;
                        mp4_guard.committed = true;
                    }
                }
            }
            if (!mp4_written) {
                std::filesystem::remove(temp_mp4_path, ignored);
            }
        }
        finalize_temp_file(temp_html_path, html_path, "preview.html");
        html_guard.committed = true;
        if (poster_written) {
            finalize_temp_file(temp_poster_path, poster_path, "poster.png");
            poster_guard.committed = true;
        }

        std::uint64_t html_bytes = 0U;
        {
            std::error_code size_error;
            html_bytes = std::filesystem::file_size(html_path, size_error);
        }
        std::uint64_t mp4_bytes = 0U;
        if (mp4_written) {
            std::error_code size_error;
            mp4_bytes = std::filesystem::file_size(mp4_path, size_error);
        }

        Json summary = {
            {"tool", "fogrescue_video_export"},
            {"schema_version", 1},
            {"source_file", options.input.filename().string()},
            {"sidecar_file", input.sidecar_path.filename().string()},
            {"selection_source", input.from_experiment_log ? "experiment_log" : "sidecar"},
            {"generation", input.generation.has_value() ? Json(*input.generation) : Json(nullptr)},
            {"title", title},
            {"frame_count", selected.size()},
            {"stride", options.stride},
            {"width", width},
            {"height", height},
            {"fps", fps},
            {"timeline_duration_ms", timeline_duration_ms},
            {"html_file", "preview.html"},
            {"html_frames", html_positions.size()},
            {"html_bytes", html_bytes},
            {"html_sampled", sampled_html},
            {"poster_file", "poster.png"},
            {"mp4_file", mp4_written ? "video.mp4" : ""},
            {"mp4_written", mp4_written},
            {"mp4_bytes", mp4_bytes},
            {"mp4_width", mp4_width},
            {"mp4_height", mp4_height},
            {"warnings", warnings},
        };
        if (!mp4_error.empty()) {
            summary["mp4_error"] = mp4_error;
        }
        {
            const std::string summary_text = summary.dump(2) + "\n";
            std::ofstream out(temp_summary_path, std::ios::binary | std::ios::trunc);
            out.write(summary_text.data(), static_cast<std::streamsize>(summary_text.size()));
            if (!out) {
                throw std::runtime_error("failed to write video_export.json");
            }
            out.close();
            if (!out) {
                throw std::runtime_error("failed to write video_export.json");
            }
        }
        finalize_temp_file(temp_summary_path, summary_path, "video_export.json");
        summary_guard.committed = true;

        std::printf("exported frames=%zu fps=%s size=%dx%d\n", selected.size(), fps_text.c_str(),
                    width, height);
        std::printf("html=preview.html frames=%zu bytes=%llu poster=poster.png\n",
                    html_positions.size(), static_cast<unsigned long long>(html_bytes));
        if (mp4_written) {
            std::printf("mp4=video.mp4 bytes=%llu size=%dx%d codec=h264/yuv420p\n",
                        static_cast<unsigned long long>(mp4_bytes), mp4_width, mp4_height);
        } else if (!mp4_error.empty()) {
            std::fprintf(stderr, "error: %s\n", mp4_error.c_str());
        } else {
            for (const auto& warning : warnings) {
                std::fprintf(stderr, "warning: %s\n", warning.c_str());
            }
            std::printf("mp4=skipped\n");
        }
        return mp4_error.empty() ? 0 : 1;
    } catch (std::exception const& error) {
        std::fprintf(stderr, "error: %s\n", error.what());
        return 1;
    }
}
