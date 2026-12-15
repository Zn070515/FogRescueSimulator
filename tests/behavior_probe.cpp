// Cross-architecture deterministic behavior probe.
// Emits a canonical JSON snapshot of core math, parsing, algorithms, C ABI and
// a closed-loop runtime scenario; tools/check_arch_behavior.py compares the
// native and LoongArch/QEMU outputs with strict structural equality plus
// bounded numeric tolerances.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/c_algorithm_adapter.hpp"
#include "fogrescue/core/command_channel.hpp"
#include "fogrescue/core/delay_queue.hpp"
#include "fogrescue/core/detection.hpp"
#include "fogrescue/core/entity_dynamics.hpp"
#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/fog.hpp"
#include "fogrescue/core/image_preprocess.hpp"
#include "fogrescue/core/localization.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/workbench.hpp"

namespace {

using Json = nlohmann::json;
using namespace fogrescue::core;
namespace algorithms = fogrescue::algorithms;

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs time_ns, int width,
                int height) -> Frame
{
    std::vector<std::uint8_t> pixels;
    pixels.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::uint8_t r = 20;
            std::uint8_t g = 20;
            std::uint8_t b = 30;
            if (y >= (height * 3) / 4) {
                r = 220;
                g = 220;
                b = 220;
            }
            if (x >= width / 3 && x < (width * 2) / 3 && y >= height / 3 && y < (height * 2) / 3) {
                r = 230;
                g = 30;
                b = 30;
            }
            pixels.push_back(r);
            pixels.push_back(g);
            pixels.push_back(b);
        }
    }
    return Frame(1, frame_id, generation, time_ns, time_ns, ObservationSource::kVirtualCamera,
                 width, height, PixelFormat::kRgb8, std::move(pixels));
}

EntityDefinition make_entity(std::string id, WorldLayer layer, EntityKind kind, Vec3 position,
                             Vec3 extent)
{
    EntityDefinition entity;
    entity.id = std::move(id);
    entity.layer = layer;
    entity.kind = kind;
    entity.shape = EntityShape::kBox;
    entity.placement.position_m = position;
    entity.extent_x_m = extent.x;
    entity.extent_y_m = extent.y;
    entity.extent_z_m = extent.z;
    entity.visible = true;
    entity.observation_visible = true;
    entity.sensor_visible = layer == WorldLayer::kPhysical;
    entity.collidable = layer == WorldLayer::kPhysical;
    entity.virtual_collidable = false;
    return entity;
}

auto probe_time() -> Json
{
    Json out = Json::object();
    Json periodic = Json::array();
    for (int i = 0; i < 6; ++i) {
        periodic.push_back(periodic_time_ns(1000, i, RationalRate{50, 1}));
    }
    out["periodic_50hz"] = std::move(periodic);
    Json ntsc = Json::array();
    for (int i = 0; i < 4; ++i) {
        ntsc.push_back(periodic_time_ns(0, i, RationalRate{30000, 1001}));
    }
    out["periodic_2997hz"] = std::move(ntsc);
    SimClock clock(2'500'000);
    const std::int64_t advanced = clock.advance_to(10'000'000);
    out["clock_advanced"] = advanced;
    out["clock_now_ns"] = clock.now_ns();
    out["clock_steps"] = clock.step_count();
    return out;
}

auto probe_delay_queue() -> Json
{
    DelayQueue<int> queue(8, OverflowPolicy::kRejectNew);
    Json out = Json::object();
    out["enqueue1"] = static_cast<int>(queue.enqueue(0, 20, 5, 1));
    out["enqueue2"] = static_cast<int>(queue.enqueue(0, 10, 0, 2));
    out["enqueue3"] = static_cast<int>(queue.enqueue(0, 5, 0, 3));
    Json due = Json::array();
    for (auto const& item : queue.pop_due(15)) {
        Json entry = Json::object();
        entry["payload"] = item.payload;
        entry["ready"] = item.ready_at_ns;
        entry["sequence"] = item.sequence;
        due.push_back(std::move(entry));
    }
    out["due"] = std::move(due);
    out["remaining"] = queue.size();
    return out;
}

auto probe_random() -> Json
{
    RandomStream stream(123456789ULL);
    Json out = Json::object();
    Json integers = Json::array();
    for (int i = 0; i < 4; ++i) {
        integers.push_back(stream.next_u64());
    }
    out["u64"] = std::move(integers);
    Json normals = Json::array();
    for (int i = 0; i < 4; ++i) {
        normals.push_back(stream.next_standard_normal());
    }
    out["normals"] = std::move(normals);
    Json uniforms = Json::array();
    for (int i = 0; i < 4; ++i) {
        uniforms.push_back(stream.next_uniform01());
    }
    out["uniforms"] = std::move(uniforms);
    return out;
}

auto probe_fog() -> Json
{
    SceneDefinition scene;
    EntityDefinition zone = make_entity("fog_zone", WorldLayer::kVirtual, EntityKind::kFogZone,
                                        Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 2.0, 2.0});
    scene.entities.push_back(zone);
    FogOpticalConfig config;
    config.density_per_m = 0.5;
    const FogAttenuation attenuation =
        compute_fog_attenuation(Vec3{-1.0, 1.0, 1.0}, Vec3{3.0, 1.0, 1.0}, scene, config);
    Json out = Json::object();
    out["geometric_path"] = fog_zone_path_length(Vec3{-1.0, 1.0, 1.0}, Vec3{3.0, 1.0, 1.0}, scene);
    out["optical_path_m"] = attenuation.optical_path_m;
    out["optical_depth"] = attenuation.optical_depth;
    out["transmittance"] = attenuation.transmittance;
    out["obscured"] = attenuation.obscured;
    return out;
}

auto probe_parsers() -> Json
{
    Json out = Json::object();
    const std::string profile_json = R"json({
      "schema_version": 1, "id": "probe_profile", "task": "classification",
      "input_name": "in", "output_name": "out", "input_shape": [1, 3, 8, 8],
      "layout": "nchw", "color_order": "rgb", "resize": "nearest",
      "normalize": {"scale": 0.00392156862745098, "mean": [0, 0, 0], "std": [1, 1, 1]},
      "labels": ["blue", "red"], "confidence_threshold": 0.5
    })json";
    const ModelProfile profile = load_model_profile_from_json(profile_json);
    Json p = Json::object();
    p["id"] = profile.id;
    p["height"] = profile.input_height();
    p["width"] = profile.input_width();
    p["channels"] = profile.input_channels();
    p["labels"] = profile.labels;
    out["model_profile"] = std::move(p);

    const std::string scene_json = R"json({
      "schema_version": 1, "id": "probe_scene", "status": "experimental",
      "arena": {"width_m": 4.0, "height_m": 2.4},
      "entities": [
        {"id":"road_1","layer":"virtual","kind":"road","shape":"plane",
         "position_m":[2,1.2,0],"extent_m":[4,2.4,0.01],"observation_visible":true,
         "virtual_collidable":false,"label":"road"},
        {"id":"barrel_1","layer":"physical","kind":"real_obstacle","shape":"box",
         "position_m":[2,1.2,0],"extent_m":[0.4,0.4,0.5],"collidable":true}
      ]
    })json";
    const SceneDefinition scene = load_scene_from_json(scene_json);
    Json s = Json::object();
    s["id"] = scene.id;
    s["entities"] = scene.entities.size();
    s["barrel_radius"] =
        scene.find_entity("barrel_1") != nullptr ? scene.find_entity("barrel_1")->extent_x_m : 0.0;
    out["scene"] = std::move(s);

    const std::string mission_json = R"json({
      "schema_version": 1, "id": "probe_mission", "status": "experimental_not_official",
      "rules": [
        {"id":"hit_barrel","type":"collision","target_entity_id":"barrel_1",
         "event_label":"barrel_contact"}
      ]
    })json";
    const MissionDefinition mission = load_mission_from_json(mission_json, &scene);
    Json m = Json::object();
    m["id"] = mission.id;
    m["rules"] = mission.rules.size();
    out["mission"] = std::move(m);

    const std::string log_json = R"json({
      "schema_version": 1, "metadata": {"scenario_id": "probe"},
      "dropped_events": 0,
      "events": [
        {"sequence": 1, "sim_time_ns": 1000000, "session_generation": 1,
         "kind": "session_start", "payload": {"generation": 1}},
        {"sequence": 2, "sim_time_ns": 2000000, "session_generation": 1,
         "kind": "observation", "payload": {"frame_id": 1}}
      ]
    })json";
    const ExperimentLog log = load_experiment_log_from_json(log_json);
    Json l = Json::object();
    l["events"] = log.events.size();
    l["first_kind"] = log.events.empty() ? "" : log.events.front().kind;
    out["experiment_log"] = std::move(l);
    return out;
}

auto probe_detection() -> Json
{
    const std::vector<float> raw = {
        0.2F, 0.3F, 0.1F,  -0.2F, 2.0F, 3.0F,  -1.0F, 0.4F, 0.2F, 0.3F, 0.0F, -2.0F, -2.5F, 2.5F,
        0.1F, 0.2F, -0.1F, 0.3F,  1.5F, -1.0F, 1.0F,  0.3F, 0.2F, 0.1F, 0.0F, 1.5F,  0.5F,  -0.5F,
    };
    YoloGridDecodeConfig config;
    config.grid_height = 2;
    config.grid_width = 2;
    config.num_classes = 2;
    config.anchors = {{1.5, 2.0}};
    config.objectness_threshold = 0.25;
    config.score_threshold = 0.25;
    config.nms_iou_threshold = 0.5;
    config.max_detections = 4;
    config.min_box_size_px = 0.5;
    const LetterboxTransform transform = compute_letterbox_transform(640, 480, 160, 160, true);
    const std::vector<DetectedObject> detections =
        decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
    Json out = Json::array();
    for (auto const& detection : detections) {
        Json item = Json::object();
        item["class"] = detection.class_index;
        item["score"] = detection.score;
        item["x"] = detection.x_px;
        item["y"] = detection.y_px;
        item["w"] = detection.width_px;
        item["h"] = detection.height_px;
        out.push_back(std::move(item));
    }
    return out;
}

struct ProbeAbiState
{
    int init_count = 0;
};

fogre_status_t probe_on_init(void* user_data)
{
    ++static_cast<ProbeAbiState*>(user_data)->init_count;
    return FOGRE_ALG_OK;
}

fogre_status_t probe_on_step(void* user_data, fogre_observation_view_t const* observation,
                             std::int64_t sim_time_ns, fogre_command_t* out_command,
                             fogre_debug_sink_t* debug_sink)
{
    (void)user_data;
    (void)observation;
    out_command->has_command = 1;
    out_command->speed_mps = 0.25;
    out_command->steering_kind = FOGRE_STEERING_YAW_RATE_RAD_S;
    out_command->steering_value = -0.1;
    if (debug_sink != nullptr && debug_sink->emit_text != nullptr) {
        debug_sink->emit_text(debug_sink->user_data, "probe_c");
    }
    if (debug_sink != nullptr && debug_sink->emit_detection != nullptr) {
        debug_sink->emit_detection(debug_sink->user_data, "probe_obj", 0.75,
                                   static_cast<double>(sim_time_ns) / 1.0e9, 1.5, 2.0, 3.0);
    }
    return FOGRE_ALG_OK;
}

auto probe_c_abi() -> Json
{
    ProbeAbiState state;
    fogre_algorithm_ops_t ops{};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    ops.user_data = &state;
    ops.on_init = probe_on_init;
    ops.on_step = probe_on_step;
    CAlgorithmAdapter adapter(ops);
    ObservationBundle bundle;
    bundle.session_generation = 3;
    bundle.frame = make_frame(7, 3, 1234567, 4, 3);
    const auto result = adapter.on_step(bundle, 1234567);
    Json out = Json::object();
    out["status"] = static_cast<int>(result.status);
    out["init_count"] = state.init_count;
    out["has_command"] = result.command.has_value();
    if (result.command.has_value()) {
        out["speed"] = result.command->speed_mps;
        out["steering_kind"] = static_cast<int>(result.command->steering_kind);
        out["steering"] = result.command->steering_value;
    }
    out["texts"] = result.debug.texts;
    out["detections"] = result.debug.detections.size();
    return out;
}

auto probe_demo_vision() -> Json
{
    algorithms::DemoVisionAlgorithm algorithm;
    ObservationBundle bundle;
    bundle.session_generation = 1;
    bundle.frame = make_frame(1, 1, 0, 16, 12);
    const auto result = algorithm.on_step(bundle, 1000);
    Json out = Json::object();
    out["status"] = static_cast<int>(result.status);
    out["has_command"] = result.command.has_value();
    if (result.command.has_value()) {
        out["speed"] = result.command->speed_mps;
        out["steering_kind"] = static_cast<int>(result.command->steering_kind);
        out["steering"] = result.command->steering_value;
    }
    out["texts"] = result.debug.texts;
    out["detections"] = result.debug.detections.size();
    return out;
}

auto probe_target_timing() -> Json
{
    TargetTimingConfig config;
    config.enabled = true;
    config.service_time_ns = 25'000'000;
    config.mode = TargetTimingMode::kResultLatency;
    TargetTimingScheduler scheduler(config);
    Json out = Json::object();
    Json submits = Json::array();
    for (const TimeNs arrival : {TimeNs{0}, TimeNs{5'000'000}, TimeNs{10'000'000}}) {
        const TargetTimingSubmitResult result = scheduler.submit(arrival);
        submits.push_back(Json{{"id", result.job_id},
                               {"replaced", result.replaced_pending},
                               {"dropped_id", result.dropped_job_id},
                               {"start_ns", result.target_start_ns},
                               {"finish_ns", result.target_finish_ns}});
    }
    out["submits"] = std::move(submits);
    Json polls = Json::array();
    for (const TimeNs now :
         {TimeNs{15'000'000}, TimeNs{25'000'000}, TimeNs{40'000'000}, TimeNs{65'000'000}}) {
        Json completions = Json::array();
        for (auto const& completion : scheduler.poll(now)) {
            completions.push_back(Json{{"id", completion.job_id},
                                       {"start_ns", completion.target_start_ns},
                                       {"finish_ns", completion.target_finish_ns}});
        }
        polls.push_back(Json{{"now_ns", now}, {"completions", std::move(completions)}});
    }
    out["polls"] = std::move(polls);
    out["dropped_jobs"] = scheduler.dropped_jobs();
    return out;
}

auto probe_runtime() -> Json
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "probe_runtime";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 3.0;
    scene->entities.push_back(make_entity("road_1", WorldLayer::kVirtual, EntityKind::kRoad,
                                          Vec3{2.0, 1.2, 0.0}, Vec3{4.0, 2.4, 0.01}));
    scene->entities.push_back(make_entity("barrel_1", WorldLayer::kPhysical,
                                          EntityKind::kRealObstacle, Vec3{1.253, 1.2, 0.0},
                                          Vec3{0.4, 0.4, 0.5}));
    scene->entities.push_back(make_entity("pedestrian_1", WorldLayer::kVirtual,
                                          EntityKind::kVirtualEntity, Vec3{2.0, 2.0, 0.0},
                                          Vec3{0.25, 0.25, 0.6}));
    scene->entities.push_back(make_entity("fog_zone_1", WorldLayer::kVirtual, EntityKind::kFogZone,
                                          Vec3{1.8, 1.2, 0.0}, Vec3{0.5, 2.0, 1.5}));
    scene->entities.push_back(make_entity("zone_1", WorldLayer::kVirtual, EntityKind::kFogZone,
                                          Vec3{1.0, 1.2, 0.0}, Vec3{0.4, 0.4, 1.0}));

    MissionDefinition mission;
    mission.schema_version = 1;
    mission.id = "probe_runtime_mission";
    mission.status = "experimental_not_official";
    MissionRule enter_rule;
    enter_rule.id = "enter_zone";
    enter_rule.type = MissionRuleType::kEnterZone;
    enter_rule.zone_entity_id = "zone_1";
    enter_rule.event_label = "entered_zone";
    mission.rules.push_back(enter_rule);
    MissionRule collision_rule;
    collision_rule.id = "hit_barrel";
    collision_rule.type = MissionRuleType::kCollision;
    collision_rule.target_entity_id = "barrel_1";
    collision_rule.event_label = "barrel_contact";
    mission.rules.push_back(collision_rule);

    EntityDynamicsConfig dynamics;
    EntityPathSpec path;
    path.entity_id = "pedestrian_1";
    path.waypoints = {Vec3{2.0, 2.0, 0.0}, Vec3{2.6, 2.0, 0.0}, Vec3{2.6, 2.4, 0.0}};
    path.speed_mps = 0.4;
    path.mode = EntityPathMode::kPingPong;
    dynamics.paths.push_back(path);

    SensorSuiteConfig sensors;
    sensors.imu.enabled = true;
    sensors.imu.period_ns = 10'000'000;
    sensors.imu.accel_noise_sigma_mps2 = 0.01;
    sensors.imu.gyro_noise_sigma_radps = 0.001;
    sensors.imu.gyro_bias_radps = 0.005;
    sensors.imu.gyro_bias_ou_sigma_radps = 0.002;
    sensors.imu.gyro_bias_ou_tau_s = 1.0;
    sensors.encoder.enabled = true;
    sensors.encoder.period_ns = 10'000'000;
    sensors.encoder.ticks_per_meter = 500.0;
    sensors.encoder.speed_noise_sigma_mps = 0.01;
    RangeSensorConfig tof;
    tof.enabled = true;
    tof.id = "tof_front";
    tof.kind = RangeSensorKind::kTof;
    tof.mount_forward_m = 0.15;
    tof.mount_height_m = 0.2;
    tof.max_range_m = 4.0;
    tof.period_ns = 10'000'000;
    tof.range_noise_sigma_m = 0.005;
    tof.bearing_noise_sigma_rad = 0.001;
    sensors.range_sensors.push_back(tof);
    sensors.atmospheric_fog = AtmosphericFogConfig{false, 0.0};

    LocalizationConfig localization;
    localization.enabled = true;
    localization.period_ns = 10'000'000;
    localization.latency_ns = 20'000'000;
    localization.position_noise_sigma_m = 0.005;
    localization.yaw_noise_sigma_rad = 0.001;
    localization.position_bias_x_m = 0.002;
    localization.yaw_bias_rad = -0.001;
    localization.position_drift_ou_sigma_m = 0.001;
    localization.yaw_drift_ou_sigma_rad = 0.0005;
    localization.drift_ou_tau_s = 2.0;

    CollisionConfig collisions;
    collisions.enabled = true;
    collisions.vehicle_radius_m = 0.15;

    TestVehicleStub vehicle(TestVehicleStubConfig{1.0}, Pose2D{0.5, 1.2, 0.0});

    WorkbenchConfig config;
    config.runtime.session.scene = scene;
    config.runtime.session.master_seed = 20261215;
    config.runtime.session.physics_step_ns = 10'000'000;
    config.runtime.observation.base_delay_ns = 0;
    config.runtime.observation.max_jitter_ns = 0;
    config.runtime.command.base_delay_ns = 0;
    config.runtime.command.max_jitter_ns = 0;
    config.runtime.command.noise = CommandNoiseConfig{0.0, 0.0};
    config.runtime.vehicle = &vehicle;
    config.runtime.mission = mission;
    config.runtime.entity_dynamics = dynamics;
    config.runtime.sensors = sensors;
    config.runtime.localization = localization;
    config.runtime.collisions = collisions;

    algorithms::DemoVisionAlgorithm algorithm;
    WorkbenchController controller(config, algorithm);
    std::uint64_t frame_id = 1;
    for (int step = 0; step < 120; ++step) {
        if (step % 2 == 0) {
            const auto frame = make_frame(frame_id++, 1, controller.runtime().now_ns(), 16, 12);
            (void)controller.submit_frame(frame);
        }
        if (!controller.run_step()) {
            break;
        }
    }

    const auto telemetry = controller.telemetry();
    Json out = Json::object();
    out["sim_time_ns"] = telemetry.sim_time_ns;
    out["generation"] = telemetry.generation;
    out["delivered_observations"] = telemetry.delivered_observations;
    out["effective_commands"] = telemetry.effective_commands;
    out["algorithm_errors"] = telemetry.algorithm_errors;
    out["mission_events_recorded"] = telemetry.mission_events_recorded;
    out["collision_events_recorded"] = telemetry.collision_events_recorded;
    out["vehicle_pose"] =
        Json{{"x", controller.runtime().current_snapshot()->physical.vehicle_pose.x_m},
             {"y", controller.runtime().current_snapshot()->physical.vehicle_pose.y_m},
             {"yaw", controller.runtime().current_snapshot()->physical.vehicle_pose.yaw_rad}};
    const auto command = controller.runtime().active_vehicle_command();
    if (command.has_value()) {
        out["last_command"] = Json{{"speed", command->effective_speed_mps},
                                   {"steering", command->effective_steering_value},
                                   {"kind", static_cast<int>(command->steering_kind)}};
    } else {
        out["last_command"] = nullptr;
    }
    Json collisions_out = Json::array();
    for (auto const& event : controller.runtime().collision_events()) {
        Json item = Json::object();
        item["time_ns"] = event.time_ns;
        item["entity"] = event.entity_id;
        item["interaction"] = static_cast<int>(event.interaction);
        item["penetration"] = event.penetration_m;
        collisions_out.push_back(std::move(item));
    }
    out["collisions"] = std::move(collisions_out);
    if (const auto* loc = controller.runtime().latest_localization(); loc != nullptr) {
        out["localization"] = Json{{"valid", loc->valid},
                                   {"source_time_ns", loc->source_time_ns},
                                   {"x", loc->x_m},
                                   {"y", loc->y_m},
                                   {"yaw", loc->yaw_rad}};
    } else {
        out["localization"] = nullptr;
    }
    if (const auto* sensor = controller.runtime().latest_sensor_output(); sensor != nullptr) {
        Json s = Json::object();
        if (sensor->imu.has_value()) {
            s["imu"] = Json{{"accel_forward", sensor->imu->accel_forward_mps2},
                            {"accel_left", sensor->imu->accel_left_mps2},
                            {"accel_up", sensor->imu->accel_up_mps2},
                            {"gyro_yaw", sensor->imu->gyro_yaw_radps}};
        }
        if (sensor->encoder.has_value()) {
            s["encoder"] = Json{{"left_ticks", sensor->encoder->left_ticks},
                                {"left_distance", sensor->encoder->left_distance_m},
                                {"right_distance", sensor->encoder->right_distance_m},
                                {"left_speed", sensor->encoder->left_speed_mps},
                                {"right_speed", sensor->encoder->right_speed_mps}};
        }
        Json ranges = Json::array();
        for (auto const& sample : sensor->range_sensors) {
            Json dets = Json::array();
            for (auto const& detection : sample.detections) {
                dets.push_back(
                    Json{{"range", detection.range_m}, {"bearing", detection.bearing_rad}});
            }
            ranges.push_back(Json{{"id", sample.sensor_id}, {"detections", std::move(dets)}});
        }
        s["ranges"] = std::move(ranges);
        out["sensors"] = std::move(s);
    } else {
        out["sensors"] = nullptr;
    }
    Json entities = Json::array();
    for (auto const& state : controller.runtime().current_snapshot()->virtual_world.entity_states) {
        entities.push_back(Json{{"id", state.entity_id},
                                {"x", state.position_m.x},
                                {"y", state.position_m.y},
                                {"yaw", state.yaw_rad}});
    }
    out["virtual_entities"] = std::move(entities);
    return out;
}

}  // namespace

int main(int argc, char** argv)
{
    try {
        std::filesystem::path output_path;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--output" && i + 1 < argc) {
                output_path = argv[++i];
            } else if (arg.rfind("--output=", 0) == 0) {
                output_path = arg.substr(9U);
            } else {
                std::cerr << "usage: fogre_behavior_probe [--output <path>]\n";
                return 2;
            }
        }
        Json root = Json::object();
        root["probe_schema_version"] = 1;
        root["time"] = probe_time();
        root["delay_queue"] = probe_delay_queue();
        root["random"] = probe_random();
        root["fog"] = probe_fog();
        root["parsers"] = probe_parsers();
        root["detection"] = probe_detection();
        root["target_timing"] = probe_target_timing();
        root["c_abi"] = probe_c_abi();
        root["demo_vision"] = probe_demo_vision();
        root["runtime"] = probe_runtime();
        const std::string text = root.dump(2) + "\n";
        if (output_path.empty()) {
            std::cout << text;
            return 0;
        }
        if (!output_path.parent_path().empty()) {
            std::filesystem::create_directories(output_path.parent_path());
        }
        std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
        if (!output) {
            std::cerr << "failed to open output path\n";
            return 1;
        }
        output << text;
        if (!output) {
            std::cerr << "failed to write output\n";
            return 1;
        }
        return 0;
    } catch (std::exception const& error) {
        std::cerr << "behavior probe exception: " << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "behavior probe unknown exception\n";
        return 1;
    }
}
