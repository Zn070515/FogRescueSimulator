// WorkbenchController + binary frame sidecar integration: stride sampling,
// compact event references, metadata identity, legacy inline precedence, budget
// behavior and saved-log/sidecar roundtrip.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/workbench.hpp"

using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::ExperimentLog;
using fogrescue::core::Frame;
using fogrescue::core::FrameStoreReader;
using fogrescue::core::IAlgorithm;
using fogrescue::core::load_experiment_log_from_file;
using fogrescue::core::load_experiment_log_from_json;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::SceneDefinition;
using fogrescue::core::TimeNs;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;

namespace {

using Json = nlohmann::json;

class QuietAlgorithm : public IAlgorithm
{
   public:
    auto on_init() -> AlgorithmStatus override
    {
        return AlgorithmStatus::kOk;
    }

    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        AlgorithmResult result;
        if (observation.frame) {
            result.debug = fogrescue::core::make_debug_output(*observation.frame);
            result.debug.texts.push_back("quiet step");
        }
        fogrescue::core::AlgorithmCommandIntent intent;
        intent.speed_mps = 0.4;
        intent.steering_kind = fogrescue::core::SteeringKind::kFrontWheelRad;
        intent.steering_value = 0.0;
        result.command = intent;
        return result;
    }

    auto on_reset() -> void override {}

    auto on_shutdown() -> void override {}
};

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture_time_ns) -> Frame
{
    constexpr int kWidth = 4;
    constexpr int kHeight = 3;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3));
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<std::uint8_t>((i * 5U + frame_id * 17U) % 256U);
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
    config.metadata.scenario_id = scene.id;
    config.metadata.algorithm_id = "quiet_algorithm";
    config.metadata.model_id = "none";
    return config;
}

std::vector<Json> observation_payloads(WorkbenchController const& controller)
{
    std::vector<Json> payloads;
    for (auto const& event : controller.recorder().events()) {
        if (event.kind == "observation") {
            payloads.push_back(Json::parse(event.payload_json));
        }
    }
    return payloads;
}

}  // namespace

int main()
{
    SceneDefinition scene;
    scene.schema_version = 1;
    scene.id = "framestore_test_scene";
    scene.status = "experimental_not_official";

    const auto temp_dir =
        std::filesystem::temp_directory_path() / "fogrescue_workbench_frame_store_test";
    std::error_code ignored;
    std::filesystem::remove_all(temp_dir, ignored);
    std::filesystem::create_directories(temp_dir);

    // Stride sampling, sidecar precedence over inline base64, manifest identity.
    {
        WorkbenchConfig config = base_config(scene);
        config.record_frame_pixels = true;  // ignored for pixels while frame store active
        config.max_recorded_frame_bytes = 36;
        config.frame_store.enabled = true;
        config.frame_store.path = temp_dir / "experiment.frames.bin";
        config.frame_store.max_bytes = 1024U * 1024U;
        config.frame_store.frame_stride = 2U;
        QuietAlgorithm algorithm;
        WorkbenchController controller(config, algorithm);
        std::vector<Frame> frames;
        for (std::uint64_t i = 1; i <= 4U; ++i) {
            const TimeNs now = controller.runtime().now_ns();
            frames.push_back(make_frame(i, controller.runtime().generation(), now));
            FOGRE_CHECK(controller.submit_frame(frames.back()) ==
                        fogrescue::core::FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(controller.advance_to(now + 20'000'000) > 0);
        }
        const auto payloads = observation_payloads(controller);
        FOGRE_CHECK(payloads.size() == 4U);
        if (payloads.size() == 4U) {
            // Async enqueue is queued, not yet persisted (FRS-57).
            FOGRE_CHECK(!payloads[0].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[0].at("frame_store_state") == "queued");
            FOGRE_CHECK(payloads[0].contains("frame_store"));
            FOGRE_CHECK(!payloads[0].contains("frame_pixels_base64"));
            FOGRE_CHECK(payloads[0].at("frame_store").at("record_index") == 0U);
            FOGRE_CHECK(payloads[0].at("frame_store").at("file") == "experiment.frames.bin");
            FOGRE_CHECK(!payloads[1].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[1].at("frame_pixels_omitted_reason") == "frame_store_stride");
            FOGRE_CHECK(!payloads[2].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[2].at("frame_store_state") == "queued");
            FOGRE_CHECK(payloads[2].at("frame_store").at("record_index") == 1U);
            FOGRE_CHECK(!payloads[3].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[3].at("frame_pixels_omitted_reason") == "frame_store_stride");
        }
        const auto pre_stats = controller.frame_store_stats();
        FOGRE_CHECK(pre_stats.enabled);
        FOGRE_CHECK(pre_stats.healthy);
        FOGRE_CHECK(pre_stats.frames_stored + pre_stats.frames_queued == 2U);
        FOGRE_CHECK(pre_stats.frames_dropped_budget == 0U);
        controller.refresh_frame_store_integrity();
        const auto synced_telemetry = controller.telemetry();
        FOGRE_CHECK(synced_telemetry.frame_store_flush_ok);
        FOGRE_CHECK(synced_telemetry.frame_store_committed_frames == 2U);
        FOGRE_CHECK(synced_telemetry.frame_store_failed_frames == 0U);
        FOGRE_CHECK(synced_telemetry.frame_store_evicted_frames == 0U);
        FOGRE_CHECK(!synced_telemetry.resimulation_capable);
        const auto log_path = temp_dir / "experiment.json";
        controller.save_experiment_json(log_path);
        const auto stats = controller.frame_store_stats();
        FOGRE_CHECK(stats.frames_stored == 2U);
        FOGRE_CHECK(stats.frames_queued == 0U);
        const ExperimentLog saved = load_experiment_log_from_file(log_path);
        const Json saved_metadata = Json::parse(saved.metadata_json);
        const Json integrity = Json::parse(saved.integrity_json);
        FOGRE_CHECK(integrity.at("flush_ok").get<bool>());
        FOGRE_CHECK(integrity.at("committed_frames") == 2U);
        FOGRE_CHECK(integrity.at("failed_frames") == 0U);
        FOGRE_CHECK(integrity.at("resimulation_capable").get<bool>() == false);
        for (const auto& event : saved.events) {
            if (event.kind != "observation") {
                continue;
            }
            const Json payload = Json::parse(event.payload_json);
            if (payload.value("frame_store", Json::object()).contains("record_index")) {
                FOGRE_CHECK(payload.at("frame_store_state") == "committed");
                FOGRE_CHECK(payload.at("frame_pixels_recorded").get<bool>());
            }
        }
        const Json metadata = saved_metadata;
        FOGRE_CHECK(metadata.at("manifest_version") == 4);
        const Json frame_store_meta = metadata.at("recording").at("frame_store");
        FOGRE_CHECK(frame_store_meta.at("enabled").get<bool>());
        FOGRE_CHECK(frame_store_meta.at("format") == "FGFS");
        FOGRE_CHECK(frame_store_meta.at("format_version") == 3);
        FOGRE_CHECK(frame_store_meta.at("compression") == "auto_frsq_inter");
        FOGRE_CHECK(frame_store_meta.at("max_inter_frames") == 30U);
        FOGRE_CHECK(frame_store_meta.at("file") == "experiment.frames.bin");
        FOGRE_CHECK(frame_store_meta.at("frame_stride") == 2U);
        FOGRE_CHECK(frame_store_meta.at("max_bytes") == 1024U * 1024U);
        FOGRE_CHECK(frame_store_meta.at("overflow") == "drop_oldest");

        FrameStoreReader reader(config.frame_store.path);
        FOGRE_CHECK(reader.record_count() == 2U);
        const auto* first = reader.find_record(0);
        const auto* second = reader.find_record(1);
        FOGRE_CHECK(first != nullptr && second != nullptr);
        if (first != nullptr) {
            FOGRE_CHECK(first->frame_id == 1U);
            const auto payload = reader.read_payload(*first);
            FOGRE_CHECK(payload == std::vector<std::uint8_t>(
                                       frames[0].data(), frames[0].data() + frames[0].byte_size()));
        }
        if (second != nullptr) {
            FOGRE_CHECK(second->frame_id == 3U);
            const auto payload = reader.read_payload(*second);
            FOGRE_CHECK(payload == std::vector<std::uint8_t>(
                                       frames[2].data(), frames[2].data() + frames[2].byte_size()));
        }
    }

    // Budget exhaustion under drop_new emits an explicit omission reason and
    // does not call the legacy inline Base64 path.
    {
        WorkbenchConfig config = base_config(scene);
        config.frame_store.enabled = true;
        config.frame_store.path = temp_dir / "budget.frames.bin";
        config.frame_store.overflow = fogrescue::core::FrameStoreOverflow::kDropNew;
        config.frame_store.compression = fogrescue::core::FrameStoreCompression::kRawOnly;
        config.frame_store.max_bytes = 16U + 112U + 36U;  // exactly one 4x3 RGB8 record
        QuietAlgorithm algorithm;
        WorkbenchController controller(config, algorithm);
        for (std::uint64_t i = 1; i <= 2U; ++i) {
            const TimeNs now = controller.runtime().now_ns();
            const Frame frame = make_frame(i, controller.runtime().generation(), now);
            FOGRE_CHECK(controller.submit_frame(frame) ==
                        fogrescue::core::FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(controller.advance_to(now + 20'000'000) > 0);
        }
        const std::string exported = controller.export_json();
        FOGRE_CHECK(exported.find("frame_pixels_base64") == std::string::npos);
        const auto payloads = observation_payloads(controller);
        FOGRE_CHECK(payloads.size() == 2U);
        if (payloads.size() == 2U) {
            FOGRE_CHECK(payloads[0].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[0].at("frame_store_state") == "committed");
            FOGRE_CHECK(!payloads[1].at("frame_pixels_recorded").get<bool>());
            FOGRE_CHECK(payloads[1].at("frame_store_state") == "dropped_budget");
            FOGRE_CHECK(payloads[1].at("frame_pixels_omitted_reason") == "frame_store_budget");
        }
        const auto budget_stats = controller.frame_store_stats();
        FOGRE_CHECK(budget_stats.frames_dropped_budget == 1U);
        FOGRE_CHECK(budget_stats.frames_stored == 1U);
        const Json budget_log = Json::parse(exported);
        const Json budget_integrity = budget_log.at("integrity");
        FOGRE_CHECK(budget_integrity.at("committed_frames") == 1U);
        FOGRE_CHECK(budget_integrity.at("failed_frames") == 1U);
        FOGRE_CHECK(budget_integrity.at("resimulation_capable").get<bool>() == false);
    }

    // FRS-58: export surfaces flush failure / dropped frames explicitly instead
    // of silently saving an apparently complete experiment log.
    {
        const auto invalid_target = temp_dir / "failed_store_target";
        std::error_code dir_ignored;
        std::filesystem::create_directories(invalid_target, dir_ignored);
        WorkbenchConfig config = base_config(scene);
        config.frame_store.enabled = true;
        config.frame_store.path = invalid_target;  // directory target -> open fails
        config.frame_store.max_bytes = 1024U * 1024U;
        QuietAlgorithm algorithm;
        WorkbenchController controller(config, algorithm);
        FOGRE_CHECK(!controller.frame_store_stats().healthy);
        const TimeNs now = controller.runtime().now_ns();
        const Frame frame = make_frame(1, controller.runtime().generation(), now);
        FOGRE_CHECK(controller.submit_frame(frame) ==
                    fogrescue::core::FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(controller.advance_to(now + 20'000'000) > 0);
        const std::string exported = controller.export_json();
        const Json log = Json::parse(exported);
        const Json integrity = log.at("integrity");
        FOGRE_CHECK(integrity.at("flush_ok").get<bool>() == false);
        FOGRE_CHECK(integrity.at("failed_frames").get<std::uint64_t>() >= 1U);
        FOGRE_CHECK(integrity.at("resimulation_capable").get<bool>() == false);
        bool saw_failed_observation = false;
        for (const auto& event : log.at("events")) {
            if (event.at("kind") == "observation") {
                const Json payload = event.at("payload");
                FOGRE_CHECK(payload.at("frame_pixels_recorded").get<bool>() == false);
                FOGRE_CHECK(payload.at("frame_store_state") == "dropped_io");
                saw_failed_observation = true;
            }
        }
        FOGRE_CHECK(saw_failed_observation);
        const Json telemetry_log = Json::parse(controller.export_json());
        (void)telemetry_log;
    }

    // Invalid stride is rejected up front; disabled store has default stats.    // Invalid stride
    // is rejected up front; disabled store has default stats.
    {
        WorkbenchConfig config = base_config(scene);
        config.frame_store.enabled = true;
        config.frame_store.path = temp_dir / "invalid_stride.frames.bin";
        config.frame_store.frame_stride = 0U;
        QuietAlgorithm algorithm;
        bool threw = false;
        try {
            WorkbenchController controller(config, algorithm);
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);

        WorkbenchConfig disabled = base_config(scene);
        QuietAlgorithm algorithm2;
        WorkbenchController controller(disabled, algorithm2);
        const auto stats = controller.frame_store_stats();
        FOGRE_CHECK(!stats.enabled);
        FOGRE_CHECK(stats.frames_stored == 0U);
        const auto payload = controller.export_json();
        const Json metadata = Json::parse(load_experiment_log_from_json(payload).metadata_json);
        FOGRE_CHECK(!metadata.at("recording").at("frame_store").at("enabled").get<bool>());
    }

    std::filesystem::remove_all(temp_dir, ignored);
    return fogrescue::test::summary("test_workbench_frame_store");
}
