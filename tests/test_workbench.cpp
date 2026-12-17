#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/sha256.hpp"
#include "fogrescue/core/workbench.hpp"

using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::AppliedCommand;
using fogrescue::core::ExperimentLogError;
using fogrescue::core::ExperimentLogOverflow;
using fogrescue::core::ExperimentRecorder;
using fogrescue::core::ExperimentRecorderConfig;
using fogrescue::core::ExperimentReplay;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::load_experiment_log_from_file;
using fogrescue::core::load_experiment_log_from_json;
using fogrescue::core::load_mission_from_file;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::Pose2D;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SteeringKind;
using fogrescue::core::TestPoseProvider;
using fogrescue::core::TimeNs;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;

namespace {

using Json = nlohmann::json;

class ScriptedAlgorithm : public IAlgorithm
{
   public:
    double gain = 1.0;
    bool fail_next = false;
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;

    auto on_init() -> AlgorithmStatus override
    {
        ++init_count;
        return AlgorithmStatus::kOk;
    }

    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        AlgorithmResult result;
        if (!observation.frame) {
            result.debug.texts.push_back("no_frame");
            return result;
        }
        result.debug = fogrescue::core::make_debug_output(*observation.frame);
        if (fail_next) {
            fail_next = false;
            result.status = AlgorithmStatus::kError;
            result.debug.texts.push_back("scripted failure");
            return result;
        }
        result.debug.texts.push_back("scripted step");
        fogrescue::core::DebugDetection detection;
        detection.label = "scripted_box";
        detection.confidence = 0.9;
        detection.x_px = 1.0;
        detection.y_px = 2.0;
        detection.width_px = 3.0;
        detection.height_px = 4.0;
        result.debug.detections.push_back(detection);

        fogrescue::core::AlgorithmCommandIntent intent;
        intent.speed_mps = 0.5 * gain;
        intent.steering_kind = SteeringKind::kFrontWheelRad;
        intent.steering_value = 0.1 * gain;
        result.command = intent;
        return result;
    }

    auto on_reset() -> void override
    {
        ++reset_count;
    }

    auto on_shutdown() -> void override
    {
        ++shutdown_count;
    }
};

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture_time_ns) -> Frame
{
    constexpr int kWidth = 4;
    constexpr int kHeight = 3;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3));
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<std::uint8_t>((i * 7U + frame_id * 3U) % 256U);
    }
    return Frame(1, frame_id, generation, capture_time_ns, capture_time_ns,
                 ObservationSource::kVirtualCamera, kWidth, kHeight, PixelFormat::kRgb8,
                 std::move(pixels));
}

auto base_config(SceneDefinition const& scene) -> WorkbenchConfig
{
    WorkbenchConfig config;
    config.runtime.session.scene = std::make_shared<SceneDefinition>(scene);
    config.runtime.session.master_seed = 42;
    config.runtime.session.physics_step_ns = 5'000'000;
    config.runtime.observation.base_delay_ns = 10'000'000;
    config.runtime.observation.capacity = 8;
    config.runtime.command.base_delay_ns = 10'000'000;
    config.runtime.command.capacity = 8;
    config.log.max_events = 1000;
    config.record_frame_pixels = true;
    config.max_recorded_frame_bytes = 36;  // exactly one 4x3 RGB frame
    config.metadata.scenario_id = scene.id;
    config.metadata.scenario_json = "{\"id\":\"demo_fog_rescue\"}";
    config.metadata.algorithm_id = "scripted_algorithm";
    config.metadata.algorithm_version = "1.0";
    config.metadata.model_id = "none";
    return config;
}

auto count_events(WorkbenchController const& controller, std::string const& kind) -> std::size_t
{
    std::size_t count = 0;
    for (auto const& event : controller.recorder().events()) {
        if (event.kind == kind) {
            ++count;
        }
    }
    return count;
}

auto find_first_event(WorkbenchController const& controller, std::string const& kind)
    -> fogrescue::core::ExperimentEvent const*
{
    for (auto const& event : controller.recorder().events()) {
        if (event.kind == kind) {
            return &event;
        }
    }
    return nullptr;
}

template <typename Fn>
bool throws_log_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (ExperimentLogError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

void test_recorder_and_replay()
{
    // SHA-256 asset fingerprint primitives (NIST vectors).
    {
        FOGRE_CHECK(fogrescue::core::sha256_hex(std::string_view{}) ==
                    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        FOGRE_CHECK(fogrescue::core::sha256_hex(std::string_view{"abc"}) ==
                    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        const auto temp_path = std::filesystem::temp_directory_path() / "fogrescue_sha256_test.bin";
        {
            std::ofstream out(temp_path, std::ios::binary);
            const std::string content(1000U, 'x');
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        const auto file_sha = fogrescue::core::sha256_file_hex(temp_path);
        FOGRE_CHECK(file_sha.has_value());
        if (file_sha.has_value()) {
            const std::string content(1000U, 'x');
            FOGRE_CHECK(*file_sha == fogrescue::core::sha256_hex(content));
        }
        std::error_code ignored;
        std::filesystem::remove(temp_path, ignored);
    }

    ExperimentRecorderConfig config;
    config.max_events = 3;
    ExperimentRecorder recorder(config, "{\"scenario_id\":\"unit\",\"seed\":7}");
    for (int i = 0; i < 5; ++i) {
        Json payload = Json::object();
        payload["value"] = i;
        recorder.record(static_cast<TimeNs>(i) * 1000, "tick", payload.dump());
    }
    FOGRE_CHECK(recorder.events().size() == 3);
    FOGRE_CHECK(recorder.dropped_events() == 2);

    const std::string json = recorder.export_json();
    const auto log = load_experiment_log_from_json(json);
    FOGRE_CHECK(log.schema_version == 1);
    FOGRE_CHECK(log.dropped_events == 2);
    FOGRE_CHECK(log.events.size() == 3);
    FOGRE_CHECK(log.events[0].sequence == 1);
    FOGRE_CHECK(log.events[2].sequence == 3);
    FOGRE_CHECK(log.events[2].sim_time_ns == 2000);

    const std::string csv = recorder.export_csv();
    FOGRE_CHECK(csv.rfind("sequence,sim_time_ns,session_generation,kind,payload_json\n", 0) == 0);
    FOGRE_CHECK(std::count(csv.begin(), csv.end(), '\n') == 4);

    // Ring-buffer policy keeps the newest events and preserves monotonic sequence.
    {
        ExperimentRecorderConfig ring_config;
        ring_config.max_events = 3;
        ring_config.overflow = ExperimentLogOverflow::kDropOldest;
        ExperimentRecorder ring(ring_config, "{}");
        for (int i = 0; i < 5; ++i) {
            Json payload = Json::object();
            payload["value"] = i;
            ring.record(static_cast<TimeNs>(i) * 1000, "tick", payload.dump());
        }
        FOGRE_CHECK(ring.events().size() == 3U);
        FOGRE_CHECK(ring.dropped_events() == 2U);
        if (ring.events().size() == 3U) {
            FOGRE_CHECK(ring.events()[0].sequence == 3U);
            FOGRE_CHECK(ring.events()[1].sequence == 4U);
            FOGRE_CHECK(ring.events()[2].sequence == 5U);
            FOGRE_CHECK(ring.events()[2].sim_time_ns == 4000);
        }
    }

    ExperimentReplay replay(log);
    FOGRE_CHECK(replay.remaining() == 3);
    FOGRE_CHECK(replay.next_time_ns().has_value());
    FOGRE_CHECK(*replay.next_time_ns() == 0);
    const auto early = replay.pop_until(1000);
    FOGRE_CHECK(early.size() == 2);
    FOGRE_CHECK(early[0].sequence == 1);
    FOGRE_CHECK(early[1].sequence == 2);
    FOGRE_CHECK(replay.remaining() == 1);
    const auto last = replay.pop_next();
    FOGRE_CHECK(last.has_value());
    FOGRE_CHECK(last->sequence == 3);
    FOGRE_CHECK(!replay.pop_next().has_value());
    replay.reset();
    FOGRE_CHECK(replay.remaining() == 3);

    // Session-generation aware replay: per-session simulation time is distinct
    // from global record order, so reset/rewind does not block session selection.
    {
        ExperimentRecorderConfig session_config;
        session_config.max_events = 16;
        ExperimentRecorder recorder2(session_config, "{}");
        recorder2.record(0, "start", "{}", 1);
        recorder2.record(5'000'000'000, "tick", "{}", 1);
        recorder2.record(10'000'000'000, "tick", "{}", 1);
        recorder2.record(0, "reset", "{}", 2);
        recorder2.record(1'000'000'000, "tick", "{}", 2);
        const auto session_log = load_experiment_log_from_json(recorder2.export_json());
        FOGRE_CHECK(session_log.events.size() == 5);
        FOGRE_CHECK(session_log.events[0].session_generation == 1);
        FOGRE_CHECK(session_log.events[3].session_generation == 2);
        ExperimentReplay global_replay(session_log);
        const auto global_early = global_replay.pop_until(1'000'000'000);
        FOGRE_CHECK(global_early.size() == 1);
        FOGRE_CHECK(global_early[0].sequence == 1);
        ExperimentReplay session2 = global_replay.for_generation(2);
        const auto session2_early = session2.pop_until(1'000'000'000);
        FOGRE_CHECK(session2_early.size() == 2);
        if (session2_early.size() == 2) {
            FOGRE_CHECK(session2_early[0].session_generation == 2);
            FOGRE_CHECK(session2_early[0].sim_time_ns == 0);
            FOGRE_CHECK(session2_early[1].sim_time_ns == 1'000'000'000);
        }
        FOGRE_CHECK(!session2.next_time_ns().has_value());
        ExperimentReplay order_replay(session_log);
        std::uint64_t expected_sequence = 1;
        while (auto event = order_replay.pop_next()) {
            FOGRE_CHECK(event->sequence == expected_sequence);
            ++expected_sequence;
        }
    }

    // Base64 roundtrip and invalid encodings.
    FOGRE_CHECK(fogrescue::core::base64_encode(std::vector<std::uint8_t>{}) == "");
    FOGRE_CHECK(fogrescue::core::base64_encode(
                    std::vector<std::uint8_t>{'h', 'e', 'l', 'l', 'o'}) == "aGVsbG8=");
    for (std::size_t length = 0; length < 12; ++length) {
        std::vector<std::uint8_t> bytes(length);
        for (std::size_t i = 0; i < length; ++i) {
            bytes[i] = static_cast<std::uint8_t>(i * 37U + 11U);
        }
        const std::string encoded = fogrescue::core::base64_encode(bytes);
        const auto decoded = fogrescue::core::base64_decode(encoded);
        FOGRE_CHECK(decoded == bytes);
    }
    FOGRE_CHECK(throws_log_error([&] { (void)fogrescue::core::base64_decode("abc"); }));
    FOGRE_CHECK(throws_log_error([&] { (void)fogrescue::core::base64_decode("ab!d"); }));

    // Malformed logs rejected with context.
    FOGRE_CHECK(throws_log_error([&] { (void)load_experiment_log_from_json("{"); }));
    FOGRE_CHECK(throws_log_error([&] {
        (void)load_experiment_log_from_json(
            "{\"schema_version\":2,\"metadata\":{},\"dropped_events\":0,\"events\":[]}");
    }));
    FOGRE_CHECK(throws_log_error([&] {
        (void)load_experiment_log_from_json(
            "{\"schema_version\":1,\"metadata\":{},\"dropped_events\":0,\"events\":[] ,\"x\":1}");
    }));
    FOGRE_CHECK(throws_log_error([&] {
        (void)load_experiment_log_from_json(
            "{\"schema_version\":1,\"metadata\":{},\"dropped_events\":0,\"events\":["
            "{\"sequence\":2,\"sim_time_ns\":0,\"kind\":\"a\",\"payload\":{}},"
            "{\"sequence\":2,\"sim_time_ns\":1,\"kind\":\"b\",\"payload\":{}}]}");
    }));
    FOGRE_CHECK(throws_log_error([&] { ExperimentRecorder bad(config, "not-json"); }));
    FOGRE_CHECK(throws_log_error([&] { ExperimentRecorder bad(config, "[]"); }));
}

void test_workbench_controls_and_export(SceneDefinition const& scene)
{
    ScriptedAlgorithm algorithm;
    WorkbenchController controller(base_config(scene), algorithm);
    FOGRE_CHECK(algorithm.init_count == 1);
    FOGRE_CHECK(controller.telemetry().healthy);
    FOGRE_CHECK(controller.telemetry().generation == 1);
    FOGRE_CHECK(controller.recorder().events().size() == 1);
    FOGRE_CHECK(controller.recorder().events()[0].kind == "session_start");

    // Pause blocks run_step/advance_to; manual step_once advances one step while paused.
    controller.pause();
    FOGRE_CHECK(controller.is_paused());
    FOGRE_CHECK(!controller.run_step());
    FOGRE_CHECK(controller.runtime().now_ns() == 0);
    FOGRE_CHECK(controller.step_once());
    FOGRE_CHECK(controller.runtime().now_ns() == 5'000'000);
    FOGRE_CHECK(controller.is_paused());
    FOGRE_CHECK(controller.advance_to(20'000'000) == 0);
    FOGRE_CHECK(controller.runtime().now_ns() == 5'000'000);
    controller.resume();
    FOGRE_CHECK(!controller.is_paused());
    FOGRE_CHECK(controller.advance_to(30'000'000) == 5);
    FOGRE_CHECK(controller.runtime().now_ns() == 30'000'000);

    // Submit frame 1 at t=30ms; delivered at 40ms; command effective at 50ms.
    const TimeNs capture1 = controller.runtime().now_ns();
    const Frame frame1 = make_frame(1, controller.runtime().generation(), capture1);
    FOGRE_CHECK(controller.submit_frame(frame1) == FrameSubmissionResult::kAccepted);
    auto telemetry = controller.telemetry();
    FOGRE_CHECK(telemetry.observation_pending == 1);
    FOGRE_CHECK(controller.advance_to(40'000'000) == 2);
    telemetry = controller.telemetry();
    FOGRE_CHECK(telemetry.observation_pending == 0);
    FOGRE_CHECK(telemetry.delivered_observations == 1);
    FOGRE_CHECK(telemetry.submitted_commands == 1);
    FOGRE_CHECK(telemetry.command_pending == 1);
    FOGRE_CHECK(telemetry.effective_commands == 0);
    FOGRE_CHECK(controller.advance_to(50'000'000) == 2);
    telemetry = controller.telemetry();
    FOGRE_CHECK(telemetry.effective_commands == 1);
    FOGRE_CHECK(telemetry.command_pending == 0);
    FOGRE_CHECK(telemetry.latest_frame_age_ns.has_value());
    FOGRE_CHECK(*telemetry.latest_frame_age_ns == 20'000'000);
    FOGRE_CHECK(telemetry.latest_observation_latency_ns.has_value());
    FOGRE_CHECK(*telemetry.latest_observation_latency_ns == 10'000'000);
    FOGRE_CHECK(telemetry.latest_observation_lag_ns.has_value());
    FOGRE_CHECK(*telemetry.latest_observation_lag_ns == 0);
    FOGRE_CHECK(telemetry.last_algorithm_wall_duration_ns.has_value());
    FOGRE_CHECK(telemetry.last_algorithm_application_time_ns.has_value());
    FOGRE_CHECK(*telemetry.last_algorithm_application_time_ns == 40'000'000);

    const auto& commands = controller.runtime().effective_commands();
    FOGRE_CHECK(commands.size() == 1);
    FOGRE_CHECK(commands[0].command_sequence == 1);
    FOGRE_CHECK_NEAR(commands[0].original_speed_mps, 0.5, 1e-12);
    FOGRE_CHECK_NEAR(commands[0].effective_speed_mps, 0.5, 1e-12);
    FOGRE_CHECK(commands[0].target_effective_time_ns == 50'000'000);
    FOGRE_CHECK(commands[0].actual_effective_time_ns == 50'000'000);

    // Parameter change is applied and logged; next command reflects new gain.
    controller.apply_parameter_change("gain", "2.0", [&] { algorithm.gain = 2.0; });
    const auto* param_event = find_first_event(controller, "parameter_change");
    FOGRE_CHECK(param_event != nullptr);
    if (param_event != nullptr) {
        const Json payload = Json::parse(param_event->payload_json);
        FOGRE_CHECK(payload.at("name") == "gain");
        FOGRE_CHECK_NEAR(payload.at("value").get<double>(), 2.0, 1e-12);
        FOGRE_CHECK(payload.at("applied").get<bool>());
        FOGRE_CHECK(param_event->sim_time_ns == 50'000'000);
    }
    FOGRE_CHECK(throws_log_error([&] { controller.apply_parameter_change("bad", "{", nullptr); }));
    FOGRE_CHECK(throws_log_error([&] { controller.apply_parameter_change("", "1", nullptr); }));

    const Frame frame2 =
        make_frame(2, controller.runtime().generation(), controller.runtime().now_ns());
    FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
    FOGRE_CHECK(controller.advance_to(70'000'000) == 4);
    FOGRE_CHECK(controller.runtime().effective_commands().size() == 2);
    FOGRE_CHECK_NEAR(controller.runtime().effective_commands()[1].original_speed_mps, 1.0, 1e-12);
    FOGRE_CHECK(controller.runtime().effective_commands()[1].command_sequence == 2);

    // Frame pixels: frame 1 recorded and decodable; frame 2 omitted due byte budget.
    std::size_t observation_events = 0;
    bool frame1_checked = false;
    bool frame2_checked = false;
    for (auto const& event : controller.recorder().events()) {
        if (event.kind != "observation") {
            continue;
        }
        const Json payload = Json::parse(event.payload_json);
        if (observation_events == 0) {
            FOGRE_CHECK(payload.at("frame_pixels_recorded").get<bool>());
            const auto decoded = fogrescue::core::base64_decode(
                payload.at("frame_pixels_base64").get<std::string>());
            const std::vector<std::uint8_t> expected_frame1(frame1.data(),
                                                            frame1.data() + frame1.byte_size());
            FOGRE_CHECK(decoded == expected_frame1);
            frame1_checked = true;
        } else if (observation_events == 1) {
            FOGRE_CHECK(!payload.at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payload.at("frame_pixels_omitted_reason") == "byte_budget");
            frame2_checked = true;
        }
        ++observation_events;
    }
    FOGRE_CHECK(observation_events == 2);
    FOGRE_CHECK(frame1_checked);
    FOGRE_CHECK(frame2_checked);
    FOGRE_CHECK(controller.telemetry().frame_pixels_truncated);
    FOGRE_CHECK(count_events(controller, "debug_output") == 2);
    FOGRE_CHECK(count_events(controller, "algorithm_timing") == 2);
    FOGRE_CHECK(count_events(controller, "effective_command") == 2);

    // No noise configured -> original and effective identical; timing fields present.
    FOGRE_CHECK(controller.runtime().effective_commands()[1].speed_noise_delta_mps == 0.0);

    // Export JSON/CSV, reload, inspect metadata and replay ordering.
    const std::string exported = controller.export_json();
    const auto loaded = load_experiment_log_from_json(exported);
    FOGRE_CHECK(loaded.events.size() == controller.recorder().events().size());
    const Json metadata = Json::parse(loaded.metadata_json);
    FOGRE_CHECK(metadata.at("scenario_id") == "demo_fog_rescue");
    FOGRE_CHECK(metadata.at("algorithm_id") == "scripted_algorithm");
    FOGRE_CHECK(metadata.at("scenario_json") == "{\"id\":\"demo_fog_rescue\"}");
    FOGRE_CHECK(metadata.at("run_config").at("master_seed") == 42);
    FOGRE_CHECK(metadata.at("run_config").at("algorithm_mode") == "deterministic_synchronous");
    FOGRE_CHECK(metadata.at("run_config").at("scene_id") == "demo_fog_rescue");
    FOGRE_CHECK(metadata.at("recording").at("record_frame_pixels").get<bool>());
    FOGRE_CHECK(metadata.at("manifest_version") == 4);
    FOGRE_CHECK(metadata.contains("assets"));
    FOGRE_CHECK(metadata.at("run_config").contains("virtual_frame_transform"));
    FOGRE_CHECK(metadata.at("run_config").contains("virtual_task_pose_source"));
    FOGRE_CHECK(metadata.at("run_config").contains("sensors"));
    FOGRE_CHECK(metadata.at("run_config").contains("localization"));
    FOGRE_CHECK(metadata.at("run_config").contains("target_timing"));
    FOGRE_CHECK(metadata.at("run_config").contains("entity_dynamics"));
    FOGRE_CHECK(metadata.at("run_config").contains("renderer"));
    FOGRE_CHECK(metadata.at("run_config").contains("algorithm_config"));
    FOGRE_CHECK(metadata.at("mission").contains("rules"));
    FOGRE_CHECK(metadata.at("recording").at("overflow") == "drop_new");
    FOGRE_CHECK(!metadata.at("build_version").get<std::string>().empty());
    FOGRE_CHECK(!metadata.at("determinism").get<std::string>().empty());

    const std::filesystem::path out_dir =
        std::filesystem::temp_directory_path() / "fogrescue_workbench_test";
    std::filesystem::create_directories(out_dir);
    const auto json_path = out_dir / "experiment.json";
    const auto csv_path = out_dir / "experiment.csv";
    controller.save_experiment_json(json_path);
    controller.save_experiment_csv(csv_path);
    const auto file_log = load_experiment_log_from_file(json_path);
    FOGRE_CHECK(file_log.events.size() == loaded.events.size());
    std::ifstream csv_input(csv_path, std::ios::binary);
    std::string csv_text((std::istreambuf_iterator<char>(csv_input)),
                         std::istreambuf_iterator<char>());
    FOGRE_CHECK(csv_text.rfind("sequence,sim_time_ns,session_generation,kind,payload_json\n", 0) ==
                0);
    std::error_code ignored;
    std::filesystem::remove_all(out_dir, ignored);

    ExperimentReplay replay(file_log);
    TimeNs previous = -1;
    std::size_t replayed = 0;
    while (auto event = replay.pop_next()) {
        FOGRE_CHECK(event->sim_time_ns >= previous);
        previous = event->sim_time_ns;
        ++replayed;
    }
    FOGRE_CHECK(replayed == file_log.events.size());
    FOGRE_CHECK(replay.remaining() == 0);

    // Determinism: identical sync run with same seed/frames gives identical
    // non-timing events.
    ScriptedAlgorithm algorithm2;
    WorkbenchController controller2(base_config(scene), algorithm2);
    controller2.advance_to(30'000'000);
    const Frame frame1b = make_frame(1, controller2.runtime().generation(), 30'000'000);
    controller2.submit_frame(frame1b);
    controller2.advance_to(50'000'000);
    controller2.apply_parameter_change("gain", "2.0", [&] { algorithm2.gain = 2.0; });
    const Frame frame2b = make_frame(2, controller2.runtime().generation(), 50'000'000);
    controller2.submit_frame(frame2b);
    controller2.advance_to(70'000'000);
    const auto& first_commands = controller.runtime().effective_commands();
    const auto& second_commands = controller2.runtime().effective_commands();
    FOGRE_CHECK(first_commands.size() == second_commands.size());
    for (std::size_t i = 0; i < first_commands.size(); ++i) {
        FOGRE_CHECK(first_commands[i].command_sequence == second_commands[i].command_sequence);
        FOGRE_CHECK(first_commands[i].target_effective_time_ns ==
                    second_commands[i].target_effective_time_ns);
        FOGRE_CHECK(first_commands[i].original_speed_mps == second_commands[i].original_speed_mps);
        FOGRE_CHECK(first_commands[i].effective_steering_value ==
                    second_commands[i].effective_steering_value);
    }
    std::vector<std::string> first_events;
    std::vector<std::string> second_events;
    for (auto const& event : controller.recorder().events()) {
        if (event.kind != "algorithm_timing") {
            first_events.push_back(event.kind + ":" + std::to_string(event.sim_time_ns) + ":" +
                                   event.payload_json);
        }
    }
    for (auto const& event : controller2.recorder().events()) {
        if (event.kind != "algorithm_timing") {
            second_events.push_back(event.kind + ":" + std::to_string(event.sim_time_ns) + ":" +
                                    event.payload_json);
        }
    }
    FOGRE_CHECK(first_events == second_events);

    // Reset: new generation, counters cleared, old-generation frames rejected,
    // log keeps prior events and records session_reset.
    const std::size_t events_before_reset = controller.recorder().events().size();
    controller.reset(1'000'000);
    FOGRE_CHECK(algorithm.reset_count >= 1);
    auto reset_telemetry = controller.telemetry();
    FOGRE_CHECK(reset_telemetry.generation == 2);
    FOGRE_CHECK(reset_telemetry.sim_time_ns == 1'000'000);
    FOGRE_CHECK(reset_telemetry.delivered_observations == 0);
    FOGRE_CHECK(reset_telemetry.effective_commands == 0);
    FOGRE_CHECK(reset_telemetry.submitted_commands == 0);
    FOGRE_CHECK(reset_telemetry.recorded_events == events_before_reset + 1);
    FOGRE_CHECK(controller.recorder().events().back().kind == "session_reset");
    const Json reset_payload = Json::parse(controller.recorder().events().back().payload_json);
    FOGRE_CHECK(reset_payload.at("old_generation") == 1);
    FOGRE_CHECK(reset_payload.at("new_generation") == 2);

    const Frame stale_frame = make_frame(3, 1, 1'000'000);
    FOGRE_CHECK(controller.submit_frame(stale_frame) == FrameSubmissionResult::kStaleGeneration);
    FOGRE_CHECK(controller.telemetry().observation_stale_rejected == 1);
    FOGRE_CHECK(controller.recorder().events().back().kind == "frame_submit");
    const Json stale_payload = Json::parse(controller.recorder().events().back().payload_json);
    FOGRE_CHECK(stale_payload.at("result") == "stale_generation");

    const Frame new_frame = make_frame(4, 2, controller.runtime().now_ns());
    FOGRE_CHECK(controller.submit_frame(new_frame) == FrameSubmissionResult::kAccepted);
    FOGRE_CHECK(controller.advance_to(31'000'000) == 6);
    FOGRE_CHECK(controller.runtime().effective_commands().size() == 1);
    const AppliedCommand& new_command = controller.runtime().effective_commands()[0];
    FOGRE_CHECK(new_command.session_generation == 2);
    FOGRE_CHECK(new_command.command_sequence == 1);

    // Even after a full ring-buffer log, reset must still record session_reset.
    {
        WorkbenchConfig small_log = base_config(scene);
        small_log.log.max_events = 1;
        small_log.log.overflow = ExperimentLogOverflow::kDropOldest;
        ScriptedAlgorithm small_algorithm;
        WorkbenchController small_controller(small_log, small_algorithm);
        FOGRE_CHECK(small_controller.recorder().events().size() == 1U);
        small_controller.reset(5'000'000);
        FOGRE_CHECK(small_controller.recorder().events().size() == 1U);
        FOGRE_CHECK(small_controller.recorder().events().back().kind == "session_reset");
        FOGRE_CHECK(small_controller.recorder().dropped_events() == 1U);
    }
}

void test_bounded_runtime_history(SceneDefinition const& scene)
{
    WorkbenchConfig config = base_config(scene);
    config.runtime.history.max_observations = 1;
    config.runtime.history.max_debug_outputs = 1;
    config.runtime.history.max_effective_commands = 1;
    config.runtime.history.max_algorithm_timings = 1;
    config.runtime.history.max_errors = 1;
    ScriptedAlgorithm algorithm;
    WorkbenchController controller(std::move(config), algorithm);

    const Frame frame1 = make_frame(1, controller.runtime().generation(), 0);
    FOGRE_CHECK(controller.submit_frame(frame1) == FrameSubmissionResult::kAccepted);
    FOGRE_CHECK(controller.advance_to(50'000'000) == 10);
    const Frame frame2 =
        make_frame(2, controller.runtime().generation(), controller.runtime().now_ns());
    FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
    FOGRE_CHECK(controller.advance_to(100'000'000) == 10);

    const auto& runtime = controller.runtime();
    FOGRE_CHECK(runtime.delivered_observations().size() == 1);
    FOGRE_CHECK(runtime.debug_outputs().size() == 1);
    FOGRE_CHECK(runtime.effective_commands().size() == 1);
    FOGRE_CHECK(runtime.algorithm_timings().size() == 1);
    FOGRE_CHECK(runtime.delivered_observation_count() == 2);
    FOGRE_CHECK(runtime.debug_output_count() == 2);
    FOGRE_CHECK(runtime.effective_command_count() == 2);
    FOGRE_CHECK(runtime.algorithm_timing_count() == 2);
    FOGRE_CHECK(runtime.history_dropped_count() == 4);

    // Workbench callbacks still saw every event despite bounded runtime retention.
    FOGRE_CHECK(count_events(controller, "observation") == 2);
    FOGRE_CHECK(count_events(controller, "debug_output") == 2);
    FOGRE_CHECK(count_events(controller, "algorithm_timing") == 2);
    FOGRE_CHECK(count_events(controller, "effective_command") == 2);
    const auto telemetry = controller.telemetry();
    FOGRE_CHECK(telemetry.delivered_observations == 2);
    FOGRE_CHECK(telemetry.effective_commands == 2);
    FOGRE_CHECK(telemetry.history_dropped == 4);
}

void test_observation_byte_budget(SceneDefinition const& scene)
{
    // Byte budget evicts old observation frames before retaining a new one.
    {
        WorkbenchConfig config = base_config(scene);
        config.runtime.history.max_observations = 10;
        config.runtime.history.max_observation_bytes = 40;  // one 36-byte frame fits
        ScriptedAlgorithm algorithm;
        WorkbenchController controller(std::move(config), algorithm);
        FOGRE_CHECK(controller.submit_frame(make_frame(1, controller.runtime().generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(50'000'000) == 10);
        const Frame frame2 =
            make_frame(2, controller.runtime().generation(), controller.runtime().now_ns());
        FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(100'000'000) == 10);
        const auto& runtime = controller.runtime();
        FOGRE_CHECK(runtime.delivered_observations().size() == 1);
        if (!runtime.delivered_observations().empty()) {
            FOGRE_CHECK(runtime.delivered_observations()[0].frame_id == 2);
        }
        FOGRE_CHECK(runtime.delivered_observation_count() == 2);
        FOGRE_CHECK(runtime.history_dropped_count() == 1);
    }
    // A frame larger than the entire byte budget is not retained (counted as dropped).
    {
        WorkbenchConfig config = base_config(scene);
        config.runtime.history.max_observation_bytes = 10;
        ScriptedAlgorithm algorithm;
        WorkbenchController controller(std::move(config), algorithm);
        FOGRE_CHECK(controller.submit_frame(make_frame(1, controller.runtime().generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(50'000'000) == 10);
        FOGRE_CHECK(controller.runtime().delivered_observations().empty());
        FOGRE_CHECK(controller.runtime().delivered_observation_count() == 1);
        FOGRE_CHECK(controller.runtime().history_dropped_count() == 1);
    }
    // FRS-29: when the ring buffer evicts an observation event carrying pixels,
    // its pixel budget is reclaimed so later observations can record pixels too.
    {
        WorkbenchConfig config = base_config(scene);
        config.record_frame_pixels = true;
        config.max_recorded_frame_bytes = 36;  // exactly one 4x3 RGB frame
        config.log.max_events = 6;
        config.log.overflow = ExperimentLogOverflow::kDropOldest;
        ScriptedAlgorithm algorithm;
        WorkbenchController controller(std::move(config), algorithm);
        FOGRE_CHECK(controller.submit_frame(make_frame(1, controller.runtime().generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(50'000'000) == 10);
        // Push more events so the first observation event is evicted by the ring.
        for (int i = 0; i < 4; ++i) {
            controller.apply_parameter_change("pad" + std::to_string(i), "1");
        }
        const Frame frame2 =
            make_frame(2, controller.runtime().generation(), controller.runtime().now_ns());
        FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(100'000'000) == 10);
        bool saw_frame2_pixels = false;
        for (auto const& event : controller.recorder().events()) {
            if (event.kind == "observation" &&
                event.payload_json.find("\"frame_id\":2") != std::string::npos &&
                event.payload_json.find("\"frame_pixels_recorded\":true") != std::string::npos) {
                saw_frame2_pixels = true;
            }
        }
        FOGRE_CHECK(saw_frame2_pixels);
    }
}

void test_world_mission_integration(SceneDefinition const& scene)
{
    const auto mission = load_mission_from_file(
        std::string(FOGRE_SOURCE_DIR) + "/config/missions/demo_fog_rescue_experimental.json",
        &scene);
    WorkbenchConfig config = base_config(scene);
    config.runtime.session.physics_step_ns = 100'000'000;
    config.runtime.mission = mission;
    TestPoseProvider provider(Pose2D{0.0, 0.0, 0.0});
    provider.add_waypoint(100'000'000, Pose2D{2.0, 1.2, 0.0});
    provider.add_waypoint(600'000'000, Pose2D{2.0, 1.2, 0.0});
    provider.add_waypoint(700'000'000, Pose2D{0.0, 0.0, 0.0});
    config.runtime.vehicle = &provider;
    ScriptedAlgorithm algorithm;
    WorkbenchController controller(std::move(config), algorithm);

    FOGRE_CHECK(controller.advance_to(100'000'000) == 1);
    FOGRE_CHECK(controller.runtime().mission_events_recorded() == 1);
    FOGRE_CHECK(controller.runtime().mission_engine() != nullptr);
    FOGRE_CHECK(controller.runtime().mission_engine()->events().size() == 1);
    FOGRE_CHECK(controller.telemetry().mission_events_recorded == 1);
    FOGRE_CHECK(controller.telemetry().mission_id == "demo_fog_rescue_experimental");
    FOGRE_CHECK(controller.telemetry().mission_status == "experimental_not_official");

    FOGRE_CHECK(controller.advance_to(600'000'000) == 5);
    FOGRE_CHECK(controller.runtime().mission_events_recorded() == 2);
    FOGRE_CHECK(controller.runtime().current_snapshot()->virtual_world.mission_events_recorded ==
                2);

    FOGRE_CHECK(controller.advance_to(700'000'000) == 1);
    FOGRE_CHECK(controller.runtime().mission_events_recorded() == 3);
    FOGRE_CHECK(count_events(controller, "mission_event") == 3);
    const auto& mission_events = controller.recorder().events();
    bool saw_exit = false;
    for (auto const& event : mission_events) {
        if (event.kind == "mission_event" &&
            event.payload_json.find("exit_zone") != std::string::npos) {
            saw_exit = true;
        }
    }
    FOGRE_CHECK(saw_exit);

    const Json root = Json::parse(controller.export_json());
    const Json& mission_meta = root.at("metadata").at("mission");
    FOGRE_CHECK(mission_meta.at("id") == "demo_fog_rescue_experimental");
    FOGRE_CHECK(mission_meta.at("status") == "experimental_not_official");
    FOGRE_CHECK(mission_meta.at("rule_count") == 5);

    controller.reset(0);
    FOGRE_CHECK(controller.runtime().mission_events_recorded() == 0);
    FOGRE_CHECK(controller.runtime().mission_engine()->events().empty());
    FOGRE_CHECK(controller.telemetry().mission_events_recorded == 0);
}

void test_generation_manifests(SceneDefinition const& scene)
{
    WorkbenchConfig config = base_config(scene);
    ScriptedAlgorithm algorithm;
    WorkbenchController controller(std::move(config), algorithm);
    {
        const auto loaded = load_experiment_log_from_json(controller.export_json());
        FOGRE_CHECK(loaded.generation_manifests.size() == 1U);
        const auto it = loaded.generation_manifests.find(1U);
        FOGRE_CHECK(it != loaded.generation_manifests.end());
        if (it != loaded.generation_manifests.end()) {
            FOGRE_CHECK(Json::parse(it->second).at("algorithm_id") == "scripted_algorithm");
        }
    }
    controller.reset(0);
    fogrescue::core::WorkbenchMetadata metadata = controller.metadata();
    metadata.algorithm_id = "second_algorithm";
    metadata.model_id = "test-model";
    controller.update_metadata(std::move(metadata));
    const auto loaded = load_experiment_log_from_json(controller.export_json());
    FOGRE_CHECK(loaded.generation_manifests.size() == 2U);
    const auto first = loaded.generation_manifests.find(1U);
    const auto second = loaded.generation_manifests.find(2U);
    FOGRE_CHECK(first != loaded.generation_manifests.end());
    FOGRE_CHECK(second != loaded.generation_manifests.end());
    if (first != loaded.generation_manifests.end()) {
        FOGRE_CHECK(Json::parse(first->second).at("algorithm_id") == "scripted_algorithm");
    }
    if (second != loaded.generation_manifests.end()) {
        // Generation initial manifest is immutable; mid-generation changes are
        // recorded as manifest_epoch events rather than overwriting it (FRS-41).
        const Json second_meta = Json::parse(second->second);
        FOGRE_CHECK(second_meta.at("algorithm_id") == "scripted_algorithm");
    }
    const Json latest = Json::parse(loaded.metadata_json);
    FOGRE_CHECK(latest.at("algorithm_id") == "second_algorithm");
    FOGRE_CHECK(latest.at("model_id") == "test-model");
    bool saw_epoch = false;
    for (const auto& event : loaded.events) {
        if (event.kind == "manifest_epoch") {
            const Json payload = Json::parse(event.payload_json);
            if (payload.at("metadata").at("algorithm_id") == "second_algorithm" &&
                payload.at("metadata").at("model_id") == "test-model") {
                saw_epoch = true;
            }
        }
    }
    FOGRE_CHECK(saw_epoch);
}

void test_atomic_log_save()
{
    const auto dir = std::filesystem::temp_directory_path() / "fogrescue_atomic_log_test";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    ExperimentRecorder recorder(ExperimentRecorderConfig{16U, ExperimentLogOverflow::kDropNew},
                                R"({"scenario_id":"atomic_test"})");
    FOGRE_CHECK(recorder.record(0, "session_start", R"({"start":0})", 1) != 0U);
    const auto json_path = dir / "experiment.json";
    const auto csv_path = dir / "experiment.csv";
    recorder.save_json(json_path);
    recorder.save_csv(csv_path);
    FOGRE_CHECK(load_experiment_log_from_file(json_path).events.size() == 1U);
    FOGRE_CHECK(!std::filesystem::exists(json_path.string() + ".tmp"));
    FOGRE_CHECK(!std::filesystem::exists(csv_path.string() + ".tmp"));
    // Saving over an existing directory must fail without truncating it and
    // without leaving temp artifacts (FRS-59).
    const auto directory_target = dir / "directory_target";
    std::filesystem::create_directories(directory_target);
    bool json_threw = false;
    try {
        recorder.save_json(directory_target);
    } catch (const ExperimentLogError&) {
        json_threw = true;
    }
    FOGRE_CHECK(json_threw);
    FOGRE_CHECK(std::filesystem::is_directory(directory_target));
    FOGRE_CHECK(!std::filesystem::exists(directory_target.string() + ".tmp"));
    bool csv_threw = false;
    try {
        recorder.save_csv(directory_target);
    } catch (const ExperimentLogError&) {
        csv_threw = true;
    }
    FOGRE_CHECK(csv_threw);
    FOGRE_CHECK(std::filesystem::is_directory(directory_target));
    FOGRE_CHECK(!std::filesystem::exists(directory_target.string() + ".tmp"));
    std::filesystem::remove_all(dir, ignored);
}

void test_cross_line_workbench_integration(SceneDefinition const& scene)
{
    fogrescue::core::MissionDefinition mission;
    mission.schema_version = 1;
    mission.id = "cross_line_wb";
    mission.status = "experimental_not_official";
    fogrescue::core::MissionRule rule;
    rule.id = "cross_line_rule";
    rule.type = fogrescue::core::MissionRuleType::kCrossLine;
    rule.line_start_x_m = 0.0;
    rule.line_start_y_m = 1.0;
    rule.line_end_x_m = 2.0;
    rule.line_end_y_m = 1.0;
    rule.event_label = "crossed_line";
    mission.rules.push_back(rule);

    WorkbenchConfig config = base_config(scene);
    config.runtime.session.physics_step_ns = 100'000'000;
    config.runtime.mission = mission;
    TestPoseProvider provider(Pose2D{1.0, 0.0, 0.0});
    // The first step anchors the side below the line; the second crosses it.
    provider.add_waypoint(100'000'000, Pose2D{1.0, 0.0, 0.0});
    provider.add_waypoint(200'000'000, Pose2D{1.0, 2.0, 0.0});
    config.runtime.vehicle = &provider;
    ScriptedAlgorithm algorithm;
    WorkbenchController controller(std::move(config), algorithm);

    FOGRE_CHECK(controller.advance_to(200'000'000) == 2);
    FOGRE_CHECK(controller.runtime().mission_events_recorded() == 1);
    FOGRE_CHECK(count_events(controller, "mission_event") == 1);
    const auto* event = find_first_event(controller, "mission_event");
    FOGRE_CHECK(event != nullptr);
    if (event != nullptr) {
        const Json payload = Json::parse(event->payload_json);
        FOGRE_CHECK(payload.at("type") == "cross_line");
        FOGRE_CHECK(payload.at("rule_id") == "cross_line_rule");
        FOGRE_CHECK(payload.at("event_label") == "crossed_line");
    }
    const Json root = Json::parse(controller.export_json());
    const Json& rules = root.at("metadata").at("mission").at("rules");
    FOGRE_CHECK(rules.size() == 1U);
    FOGRE_CHECK(rules.at(0).at("type") == "cross_line");
    FOGRE_CHECK(rules.at(0).at("line_start_m") == Json::array({0.0, 1.0}));
    FOGRE_CHECK(rules.at(0).at("line_end_m") == Json::array({2.0, 1.0}));
}

}  // namespace

int main()
{
    const SceneDefinition scene =
        load_scene_from_file(std::string(FOGRE_SOURCE_DIR) + "/config/scenes/demo_fog_rescue.json");
    test_recorder_and_replay();
    test_workbench_controls_and_export(scene);
    test_bounded_runtime_history(scene);
    test_observation_byte_budget(scene);
    test_world_mission_integration(scene);
    test_cross_line_workbench_integration(scene);
    test_generation_manifests(scene);
    test_atomic_log_save();
    return fogrescue::test::summary("test_workbench");
}
