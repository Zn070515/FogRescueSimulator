/*
 * FogRescue C SDK example: sensor-fusion speed guard (C ABI v2).
 *
 * EXPERIMENTAL / NOT CALIBRATED / NOT OFFICIAL COMPETITION CODE.
 * Fuses compliant IMU, encoder and range-sensor observations (no camera frame
 * required) to demonstrate a v2 plugin that works under sensor-triggered and
 * frame-less scheduling. Gains and thresholds are illustrative placeholders
 * for interface validation, not calibrated vehicle parameters or official
 * competition logic.
 *
 * Build: build the example target
 * `fogrescue_example_sensor_fusion_speed_guard` (shared library exporting
 * fogre_algorithm_get_ops_v2).
 */
#ifndef FOGRE_ALGORITHM_BUILDING_DLL
#define FOGRE_ALGORITHM_BUILDING_DLL
#endif
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

typedef struct sensor_fusion_state
{
    int init_count;
    int step_count;
    double last_speed_mps;
    double last_steering_rad;
} sensor_fusion_state_t;

static sensor_fusion_state_t g_fusion_state = {0, 0, 0.0, 0.0};

static double clamp_limit(double value, double limit)
{
    if (!isfinite(value)) {
        return 0.0;
    }
    if (value > limit) {
        return limit;
    }
    if (value < -limit) {
        return -limit;
    }
    return value;
}

static double nearest_front_range_m(const fogre_observation_view_v2_t* observation, int* found)
{
    double nearest = 0.0;
    *found = 0;
    if (observation->range_sensors == NULL) {
        return nearest;
    }
    for (size_t s = 0; s < observation->range_sensor_count; ++s) {
        const fogre_range_sensor_sample_t* sensor = &observation->range_sensors[s];
        if (sensor->valid == 0 || sensor->detections == NULL) {
            continue;
        }
        for (size_t i = 0; i < sensor->detection_count; ++i) {
            const fogre_range_detection_t detection = sensor->detections[i];
            if (!isfinite(detection.range_m) || detection.range_m <= 0.0 ||
                !isfinite(detection.bearing_rad) || fabs(detection.bearing_rad) > 0.5) {
                continue;
            }
            if (*found == 0 || detection.range_m < nearest) {
                nearest = detection.range_m;
                *found = 1;
            }
        }
    }
    return nearest;
}

static fogre_status_t fusion_on_init(void* user_data)
{
    sensor_fusion_state_t* state = (sensor_fusion_state_t*)user_data;
    if (state == NULL) {
        return FOGRE_ALG_ERROR;
    }
    memset(state, 0, sizeof(*state));
    state->init_count = 1;
    return FOGRE_ALG_OK;
}

static fogre_status_t fusion_on_step(void* user_data,
                                     const fogre_observation_view_v2_t* observation,
                                     int64_t sim_time_ns, fogre_command_t* out_command,
                                     fogre_debug_sink_t* debug_sink)
{
    sensor_fusion_state_t* state = (sensor_fusion_state_t*)user_data;
    if (state == NULL || observation == NULL || out_command == NULL) {
        return FOGRE_ALG_ERROR;
    }
    ++state->step_count;

    const double cruise_speed_mps = 0.50;   /* experimental placeholder */
    const double caution_range_m = 1.2;     /* experimental placeholder */
    const double stop_range_m = 0.2;        /* experimental placeholder */
    const double steering_limit_rad = 0.30; /* experimental placeholder */

    double target_speed = cruise_speed_mps;
    double steering = 0.0;

    if (observation->has_encoder != 0 && observation->encoder.valid != 0 &&
        isfinite(observation->encoder.left_speed_mps) &&
        isfinite(observation->encoder.right_speed_mps)) {
        const double average_speed =
            0.5 * (observation->encoder.left_speed_mps + observation->encoder.right_speed_mps);
        /* Experimental differential-speed trim and overspeed limiting. */
        steering +=
            0.10 * (observation->encoder.left_speed_mps - observation->encoder.right_speed_mps);
        if (average_speed > cruise_speed_mps + 0.15) {
            target_speed = cruise_speed_mps * 0.5;
        }
    }
    double gyro_yaw_radps = 0.0;
    if (observation->has_imu != 0 && observation->imu.valid != 0 &&
        isfinite(observation->imu.gyro_yaw_radps)) {
        gyro_yaw_radps = observation->imu.gyro_yaw_radps;
        steering -= 0.20 * gyro_yaw_radps;
    }

    int range_found = 0;
    const double nearest_range_m = nearest_front_range_m(observation, &range_found);
    if (range_found != 0) {
        if (nearest_range_m <= stop_range_m) {
            target_speed = 0.0;
        } else if (nearest_range_m < caution_range_m) {
            const double scale =
                (nearest_range_m - stop_range_m) / (caution_range_m - stop_range_m);
            target_speed *= scale;
        }
    }
    if (!isfinite(target_speed) || target_speed < 0.0) {
        target_speed = 0.0;
    }
    if (target_speed > 0.6) {
        target_speed = 0.6;
    }
    steering = clamp_limit(steering, steering_limit_rad);
    state->last_speed_mps = target_speed;
    state->last_steering_rad = steering;

    out_command->has_command = 1;
    out_command->speed_mps = target_speed;
    out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
    out_command->steering_value = steering;

    if (debug_sink != NULL && debug_sink->emit_text != NULL) {
        char text[220];
        snprintf(text, sizeof(text),
                 "sensor_fusion_speed_guard step=%d frame=%d gyro=%.3f range_found=%d "
                 "nearest_range=%.2f speed=%.3f steer=%.3f sim=%lld",
                 state->step_count, observation->has_frame != 0, gyro_yaw_radps, range_found,
                 nearest_range_m, target_speed, steering, (long long)sim_time_ns);
        debug_sink->emit_text(debug_sink->user_data, text);
    }
    return FOGRE_ALG_OK;
}

static void fusion_on_reset(void* user_data)
{
    sensor_fusion_state_t* state = (sensor_fusion_state_t*)user_data;
    if (state == NULL) {
        return;
    }
    const int init_count = state->init_count;
    memset(state, 0, sizeof(*state));
    state->init_count = init_count;
}

static void fusion_on_shutdown(void* user_data)
{
    sensor_fusion_state_t* state = (sensor_fusion_state_t*)user_data;
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
}

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v2(fogre_algorithm_ops_v2_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = FOGRE_ALGORITHM_ABI_VERSION_V2;
    out_ops->user_data = &g_fusion_state;
    out_ops->on_init = fusion_on_init;
    out_ops->on_step = fusion_on_step;
    out_ops->on_reset = fusion_on_reset;
    out_ops->on_shutdown = fusion_on_shutdown;
    return FOGRE_ALG_OK;
}
