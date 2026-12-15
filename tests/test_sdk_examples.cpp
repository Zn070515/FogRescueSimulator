// C SDK example plugins: load the shared libraries built from examples/ through
// the public C ABI v2 path and verify real behavior on compliant observations.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/observation.hpp"

using fogrescue::core::AlgorithmStatus;
using fogrescue::core::DynamicAlgorithm;
using fogrescue::core::EncoderSample;
using fogrescue::core::Frame;
using fogrescue::core::ImuSample;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RangeDetection;
using fogrescue::core::RangeSensorKind;
using fogrescue::core::RangeSensorSample;
using fogrescue::core::SteeringKind;

namespace {

const std::filesystem::path kCvExamplePath = FOGRE_EXAMPLE_CV_PATH;
const std::filesystem::path kFusionExamplePath = FOGRE_EXAMPLE_FUSION_PATH;

auto make_road_frame(std::uint64_t frame_id, std::uint64_t generation, int width, int height,
                     int center_x, int half_band) -> Frame
{
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U, 0U);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                 static_cast<std::size_t>(x)) *
                3U;
            if (x >= center_x - half_band && x <= center_x + half_band) {
                pixels[offset] = 245U;
                pixels[offset + 1U] = 245U;
                pixels[offset + 2U] = 245U;
            } else {
                pixels[offset] = 25U;
                pixels[offset + 1U] = 80U;
                pixels[offset + 2U] = 190U;
            }
        }
    }
    return Frame(1, frame_id, generation, 0, 0, ObservationSource::kScreenCapture, width, height,
                 PixelFormat::kRgb8, std::move(pixels));
}

auto contains_text(fogrescue::core::DebugOutput const& debug, std::string const& needle) -> bool
{
    for (auto const& line : debug.texts) {
        if (line.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

void add_sensors(ObservationBundle& bundle, double gyro, double left_speed, double right_speed,
                 double range_m)
{
    ImuSample imu;
    imu.valid = true;
    imu.sample_time_ns = 100;
    imu.delivery_time_ns = 110;
    imu.gyro_yaw_radps = gyro;
    bundle.imu = imu;
    EncoderSample encoder;
    encoder.valid = true;
    encoder.sample_time_ns = 100;
    encoder.delivery_time_ns = 110;
    encoder.left_speed_mps = left_speed;
    encoder.right_speed_mps = right_speed;
    encoder.left_distance_m = 0.1;
    encoder.right_distance_m = 0.1;
    bundle.encoder = encoder;
    RangeSensorSample range;
    range.sensor_id = "tof_front";
    range.kind = RangeSensorKind::kTof;
    range.valid = true;
    range.sample_time_ns = 100;
    range.delivery_time_ns = 110;
    range.detections.push_back(RangeDetection{range_m, 0.0});
    bundle.range_sensors.push_back(std::move(range));
}

}  // namespace

int main()
{
    // Traditional-CV example: frame-only steering follows the road centroid,
    // drops speed when the road/range is unsafe, and resets state cleanly.
    {
        DynamicAlgorithm algorithm(kCvExamplePath);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);

        ObservationBundle bundle;
        bundle.session_generation = 5;
        bundle.frame = make_road_frame(1, 5, 32, 16, 24, 2);
        add_sensors(bundle, 0.0, 0.30, 0.30, 2.0);
        const auto right_road = algorithm.on_step(bundle, 1'000'000);
        FOGRE_CHECK(right_road.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(right_road.command.has_value());
        if (right_road.command) {
            FOGRE_CHECK(right_road.command->steering_kind == SteeringKind::kFrontWheelRad);
            FOGRE_CHECK(right_road.command->speed_mps > 0.4 &&
                        right_road.command->speed_mps <= 0.6);
            FOGRE_CHECK(right_road.command->steering_value > 0.05);
        }
        FOGRE_CHECK(contains_text(right_road.debug, "road_found=1"));
        FOGRE_CHECK(contains_text(right_road.debug, "frame=1"));

        bundle.frame = make_road_frame(2, 5, 32, 16, 8, 2);
        const auto left_road = algorithm.on_step(bundle, 2'000'000);
        FOGRE_CHECK(left_road.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(left_road.command.has_value());
        if (left_road.command) {
            FOGRE_CHECK(left_road.command->steering_value < -0.05);
        }

        // Close front range forces zero speed.
        bundle.frame = make_road_frame(3, 5, 32, 16, 16, 2);
        bundle.range_sensors.clear();
        add_sensors(bundle, 0.0, 0.30, 0.30, 0.2);
        const auto stopped = algorithm.on_step(bundle, 3'000'000);
        FOGRE_CHECK(stopped.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(stopped.command.has_value());
        if (stopped.command) {
            FOGRE_CHECK(stopped.command->speed_mps == 0.0);
        }

        // Frame-less sensor observations decelerate instead of fabricating vision.
        ObservationBundle sensor_only;
        sensor_only.session_generation = 5;
        add_sensors(sensor_only, 0.0, 0.0, 0.0, 2.0);
        const auto no_frame = algorithm.on_step(sensor_only, 4'000'000);
        FOGRE_CHECK(no_frame.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(no_frame.command.has_value());
        if (no_frame.command) {
            FOGRE_CHECK(no_frame.command->speed_mps == 0.0);
        }
        FOGRE_CHECK(contains_text(no_frame.debug, "frame=0"));
        FOGRE_CHECK(contains_text(no_frame.debug, "road_found=0"));

        algorithm.on_reset();
        bundle.frame = make_road_frame(4, 5, 32, 16, 16, 2);
        bundle.range_sensors.clear();
        add_sensors(bundle, 0.0, 0.30, 0.30, 2.0);
        const auto after_reset = algorithm.on_step(bundle, 5'000'000);
        FOGRE_CHECK(contains_text(after_reset.debug, "step=1"));
        algorithm.on_shutdown();
    }

    // Sensor-fusion example: runs without a camera frame, damps yaw rate, and
    // scales speed down with range / overspeed observations.
    {
        DynamicAlgorithm algorithm(kFusionExamplePath);
        FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);

        ObservationBundle bundle;
        bundle.session_generation = 9;
        add_sensors(bundle, 0.0, 0.30, 0.30, 2.0);
        const auto cruise = algorithm.on_step(bundle, 1'000'000);
        FOGRE_CHECK(cruise.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(cruise.command.has_value());
        if (cruise.command) {
            FOGRE_CHECK(cruise.command->steering_kind == SteeringKind::kFrontWheelRad);
            FOGRE_CHECK(cruise.command->speed_mps > 0.45 && cruise.command->speed_mps <= 0.6);
            FOGRE_CHECK(std::fabs(cruise.command->steering_value) < 1e-9);
        }
        FOGRE_CHECK(contains_text(cruise.debug, "frame=0"));
        FOGRE_CHECK(contains_text(cruise.debug, "range_found=1"));

        bundle.imu->gyro_yaw_radps = 1.0;
        const auto yaw_damped = algorithm.on_step(bundle, 2'000'000);
        FOGRE_CHECK(yaw_damped.command.has_value());
        if (yaw_damped.command) {
            FOGRE_CHECK(yaw_damped.command->steering_value < -0.1);
        }

        bundle.imu->gyro_yaw_radps = 0.0;
        bundle.range_sensors.clear();
        add_sensors(bundle, 0.0, 0.8, 0.7, 2.0);
        const auto overspeed = algorithm.on_step(bundle, 3'000'000);
        FOGRE_CHECK(overspeed.command.has_value());
        if (overspeed.command) {
            FOGRE_CHECK(overspeed.command->speed_mps < 0.35);
        }

        bundle.range_sensors.clear();
        add_sensors(bundle, 0.0, 0.3, 0.3, 0.2);
        const auto blocked = algorithm.on_step(bundle, 4'000'000);
        FOGRE_CHECK(blocked.command.has_value());
        if (blocked.command) {
            FOGRE_CHECK(blocked.command->speed_mps == 0.0);
        }

        algorithm.on_reset();
        bundle.range_sensors.clear();
        add_sensors(bundle, 0.0, 0.3, 0.3, 2.0);
        const auto after_reset = algorithm.on_step(bundle, 5'000'000);
        FOGRE_CHECK(contains_text(after_reset.debug, "step=1"));
        algorithm.on_shutdown();
    }

    return fogrescue::test::summary("test_sdk_examples");
}
