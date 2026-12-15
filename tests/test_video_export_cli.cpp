// Process-level video export checks: generation/frame-reference isolation
// (FRS-48), HTML playback timeline/speed controls (FRS-49), compressed PNG
// output size (FRS-50) and FFmpeg failure/output lifecycle safety (FRS-52).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_store.hpp"

#ifndef _WIN32
#include <sys/wait.h>
#endif

#ifndef FOGRE_SKIP_SUBPROCESS_TESTS
namespace {

using Json = nlohmann::json;
using fogrescue::core::ExperimentFrameStore;
using fogrescue::core::ExperimentLog;
using fogrescue::core::ExperimentRecorder;
using fogrescue::core::ExperimentRecorderConfig;
using fogrescue::core::Frame;
using fogrescue::core::frame_store_crc32;
using fogrescue::core::FrameStoreCompression;
using fogrescue::core::FrameStoreConfig;
using fogrescue::core::FrameStoreReader;
using fogrescue::core::load_experiment_log_from_file;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;

auto read_text(std::filesystem::path const& path) -> std::string
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(std::filesystem::path const& path, std::string const& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, std::int64_t capture_ns,
                std::uint8_t shift) -> Frame
{
    constexpr int kWidth = 64;
    constexpr int kHeight = 48;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3));
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 3U;
            pixels[offset] = static_cast<std::uint8_t>((40 + x / 4 + shift) & 0xFF);
            pixels[offset + 1U] = static_cast<std::uint8_t>((50 + y / 3 + shift) & 0xFF);
            pixels[offset + 2U] = static_cast<std::uint8_t>((60 + (x + y) / 6) & 0xFF);
        }
    }
    return Frame(1, frame_id, generation, capture_ns, capture_ns, ObservationSource::kScreenCapture,
                 kWidth, kHeight, PixelFormat::kRgb8, std::move(pixels));
}

auto quote_path(std::filesystem::path const& path) -> std::string
{
    std::string text = path.string();
#ifdef _WIN32
    std::replace(text.begin(), text.end(), '/', '\\');
#endif
    return "\"" + text + "\"";
}

int run_command(std::string const& command)
{
#ifdef _WIN32
    // cmd.exe strips the outer quotes when a command starts with a quoted path;
    // wrap the whole command so the quoted executable path survives.
    return std::system(("\"" + command + "\"").c_str());
#else
    const int status = std::system(command.c_str());
    if (status == -1) {
        return -1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 128;
#endif
}

void set_fake_ffmpeg_mode(char const* mode)
{
#ifdef _WIN32
    (void)_putenv_s("FOGRE_FAKE_FFMPEG_MODE", mode);
#else
    (void)setenv("FOGRE_FAKE_FFMPEG_MODE", mode, 1);
#endif
}

struct Fixture
{
    std::filesystem::path dir;
    std::filesystem::path sidecar;
    std::filesystem::path log;
    std::uint64_t raw_total_bytes = 0;
};

auto make_fixture(std::filesystem::path const& dir) -> Fixture
{
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    Fixture fixture;
    fixture.dir = dir;
    fixture.sidecar = dir / "frames.bin";
    fixture.log = dir / "experiment.json";

    const std::vector<Frame> frames = {
        make_frame(1, 1, 0, 0),
        make_frame(2, 1, 10'000'000, 10),
        make_frame(3, 2, 100'000'000, 20),
        make_frame(4, 2, 130'000'000, 30),
    };
    FrameStoreConfig store_config;
    store_config.path = fixture.sidecar;
    store_config.max_bytes = 1024U * 1024U;
    store_config.compression = FrameStoreCompression::kRawOnly;
    {
        ExperimentFrameStore store(store_config);
        for (const auto& frame : frames) {
            FOGRE_CHECK(store.store(frame).status ==
                        fogrescue::core::FrameStoreStoreStatus::kStored);
        }
        store.close();
    }

    FrameStoreReader reader(fixture.sidecar);
    FOGRE_CHECK(reader.record_count() == 4U);
    Json metadata = {
        {"manifest_version", 4},
        {"scenario_id", "video_export_cli_test"},
        {"algorithm_id", "TestAlgorithm"},
        {"model_id", "none"},
        {"recording", {{"frame_store", {{"enabled", true}, {"file", "frames.bin"}}}}},
    };
    ExperimentRecorderConfig log_config;
    log_config.max_events = 64U;
    ExperimentRecorder recorder(log_config, metadata.dump());
    auto record_observation = [&](std::uint64_t frame_id, std::uint64_t generation,
                                  std::int64_t sim_time_ns, std::uint64_t record_index) {
        const auto* info = reader.find_record(record_index);
        FOGRE_CHECK(info != nullptr);
        Json payload = {
            {"frame_id", frame_id},
            {"session_generation", generation},
            {"capture_time_ns", info != nullptr ? info->capture_time_ns : 0},
            {"width", info != nullptr ? info->width : 0},
            {"height", info != nullptr ? info->height : 0},
            {"pixel_format", "rgb8"},
            {"channels", 3},
            {"stride", info != nullptr ? (info->width * 3) : 0},
            {"byte_size", info != nullptr ? info->payload_bytes : 0},
            {"frame_pixels_recorded", true},
            {"frame_store",
             {{"file", "frames.bin"},
              {"record_index", record_index},
              {"payload_bytes", info != nullptr ? info->payload_bytes : 0},
              {"crc32", info != nullptr ? info->payload_crc32 : 0}}},
        };
        FOGRE_CHECK(recorder.record(sim_time_ns, "observation", payload.dump(), generation) != 0U);
    };
    record_observation(1, 1, 0, 0);
    record_observation(2, 1, 10'000'000, 1);
    record_observation(3, 2, 100'000'000, 2);
    record_observation(4, 2, 130'000'000, 3);
    recorder.save_json(fixture.log);
    for (const auto& frame : frames) {
        fixture.raw_total_bytes += frame.byte_size();
    }
    return fixture;
}

}  // namespace
#endif

int main()
{
#ifdef FOGRE_SKIP_SUBPROCESS_TESTS
    std::printf("SKIP test_video_export_cli (cross emulator cannot spawn target subprocesses)\n");
    return 77;
#else
    const std::filesystem::path exporter = FOGRE_VIDEO_EXPORT_PATH;
    const std::filesystem::path fake_ffmpeg = FOGRE_FAKE_FFMPEG_PATH;
    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path() / "fogrescue_video_export_cli_test";
    const Fixture fixture = make_fixture(temp_dir / "input");

    // Experiment log export defaults to latest generation and uses exact log refs.
    {
        const auto out_dir = temp_dir / "exp_latest";
        const int status =
            run_command(quote_path(exporter) + " " + quote_path(fixture.log) +
                        " --out-dir=" + quote_path(out_dir) + " --no-mp4 --html-max-frames=10");
        FOGRE_CHECK(status == 0);
        const Json summary = Json::parse(read_text(out_dir / "video_export.json"));
        FOGRE_CHECK(summary.at("selection_source") == "experiment_log");
        FOGRE_CHECK(summary.at("generation") == 2);
        FOGRE_CHECK(summary.at("frame_count") == 2U);
        FOGRE_CHECK(summary.at("html_frames") == 2U);
        FOGRE_CHECK(summary.at("html_bytes").get<std::uint64_t>() < fixture.raw_total_bytes);
        const std::string html = read_text(out_dir / "preview.html");
        FOGRE_CHECK(html.find("const times=[0.000,30.000]") != std::string::npos);
        FOGRE_CHECK(html.find("id=\"speed\"") != std::string::npos);
        FOGRE_CHECK(html.find("speedEl.addEventListener") != std::string::npos);
        FOGRE_CHECK(html.find("frameAt(") != std::string::npos);
        FOGRE_CHECK(html.find("const interval=1000/fps") == std::string::npos);
        FOGRE_CHECK(html.find("generation 2") != std::string::npos);
        FOGRE_CHECK(std::filesystem::is_regular_file(out_dir / "poster.png"));
    }

    // Explicit generation selection on experiment log.
    {
        const auto out_dir = temp_dir / "exp_gen1";
        const int status = run_command(quote_path(exporter) + " " + quote_path(fixture.log) +
                                       " --generation=1 --out-dir=" + quote_path(out_dir) +
                                       " --no-mp4 --html-max-frames=10");
        FOGRE_CHECK(status == 0);
        const Json summary = Json::parse(read_text(out_dir / "video_export.json"));
        FOGRE_CHECK(summary.at("generation") == 1);
        FOGRE_CHECK(summary.at("frame_count") == 2U);
        const std::string html = read_text(out_dir / "preview.html");
        FOGRE_CHECK(html.find("const times=[0.000,10.000]") != std::string::npos);
    }

    // Direct sidecar export can filter by generation; no filter exports all records.
    {
        const auto out_dir = temp_dir / "side_gen2";
        const int status = run_command(quote_path(exporter) + " " + quote_path(fixture.sidecar) +
                                       " --generation=2 --out-dir=" + quote_path(out_dir) +
                                       " --no-mp4 --html-max-frames=10");
        FOGRE_CHECK(status == 0);
        const Json summary = Json::parse(read_text(out_dir / "video_export.json"));
        FOGRE_CHECK(summary.at("selection_source") == "sidecar");
        FOGRE_CHECK(summary.at("generation") == 2);
        FOGRE_CHECK(summary.at("frame_count") == 2U);
        const std::string html = read_text(out_dir / "preview.html");
        FOGRE_CHECK(html.find("const times=[0.000,30.000]") != std::string::npos);

        const auto all_dir = temp_dir / "side_all";
        const int all_status =
            run_command(quote_path(exporter) + " " + quote_path(fixture.sidecar) +
                        " --out-dir=" + quote_path(all_dir) + " --no-mp4 --html-max-frames=10");
        FOGRE_CHECK(all_status == 0);
        const Json all_summary = Json::parse(read_text(all_dir / "video_export.json"));
        FOGRE_CHECK(all_summary.at("frame_count") == 4U);
    }

    // Failed ffmpeg runs (early exit, timeout, empty output) must not delete an
    // existing video.mp4 or leave temp files behind.
    for (char const* mode : {"exit-early", "hang", "empty"}) {
        const auto out_dir = temp_dir / (std::string("fail_") + mode);
        std::error_code ignored;
        std::filesystem::create_directories(out_dir, ignored);
        write_text(out_dir / "video.mp4", "ORIGINAL-VIDEO");
        set_fake_ffmpeg_mode(mode);
        const int status = run_command(quote_path(exporter) + " " + quote_path(fixture.log) +
                                       " --out-dir=" + quote_path(out_dir) +
                                       " --ffmpeg=" + quote_path(fake_ffmpeg) +
                                       " --ffmpeg-timeout-ms=300 --html-max-frames=10");
        FOGRE_CHECK(status != 0);
        FOGRE_CHECK(read_text(out_dir / "video.mp4") == "ORIGINAL-VIDEO");
        FOGRE_CHECK(!std::filesystem::exists(out_dir / "video.mp4.tmp"));
    }

    // Successful fake ffmpeg replaces the existing mp4 atomically.
    {
        const auto out_dir = temp_dir / "mp4_ok";
        std::error_code ignored;
        std::filesystem::create_directories(out_dir, ignored);
        write_text(out_dir / "video.mp4", "OLD-VIDEO");
        set_fake_ffmpeg_mode("ok");
        const int status = run_command(quote_path(exporter) + " " + quote_path(fixture.log) +
                                       " --out-dir=" + quote_path(out_dir) +
                                       " --ffmpeg=" + quote_path(fake_ffmpeg) +
                                       " --ffmpeg-timeout-ms=5000 --html-max-frames=2");
        FOGRE_CHECK(status == 0);
        FOGRE_CHECK(read_text(out_dir / "video.mp4") == "fake-mp4-output");
        const Json summary = Json::parse(read_text(out_dir / "video_export.json"));
        FOGRE_CHECK(summary.at("mp4_written").get<bool>());
        FOGRE_CHECK(!std::filesystem::exists(out_dir / "video.mp4.tmp"));
    }

    set_fake_ffmpeg_mode("ok");
    std::error_code ignored;
    std::filesystem::remove_all(temp_dir, ignored);
    return fogrescue::test::summary("test_video_export_cli");
#endif
}
