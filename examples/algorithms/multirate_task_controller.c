/*
 * FogRescue C SDK example: C ABI v3 multi-rate task controller.
 *
 * EXPERIMENTAL / NOT CALIBRATED / NOT OFFICIAL COMPETITION CODE.
 * Demonstrates a v3 plugin opting into observation + decision + control +
 * emergency tasks. Decision tasks (e.g. 50 Hz) update a desired speed/steering
 * setpoint from compliant sensor samples; control tasks (e.g. 400 Hz) apply
 * yaw-rate damping and emit the actual command; emergency tasks stop the
 * vehicle; observation tasks only report frame presence and never fabricate
 * detections. All gains/limits are illustrative placeholders, not vehicle
 * parameters or confirmed competition rules.
 *
 * Build: build the example target `fogrescue_example_multirate_task_controller`
 * (shared library exporting fogre_algorithm_get_ops_v3).
 */
#ifndef FOGRE_ALGORITHM_BUILDING_DLL
#define FOGRE_ALGORITHM_BUILDING_DLL
#endif
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

typedef struct multirate_state
{
    int init_count;
    int observation_steps;
    int decision_steps;
    int control_steps;
    int emergency_steps;
    double desired_speed_mps;
    double desired_steering_rad;
    double nearest_range_m;
} multirate_state_t;

static multirate_state_t g_multirate_state = {0, 0, 0, 0, 0, 0.45, 0.0, -1.0};

static double clamp_value(double value, double limit)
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

static double nearest_front_range_m(const fogre_observation_view_v3_t* observation, int* found)
{
    double nearest = 0.0;
    *found = 0;
    if (observation->range_sensors == NULL) {
        return nearest;
    }
    for (size_t i = 0; i < observation->range_sensor_count; ++i) {
        const fogre_range_sensor_sample_t* sensor = &observation->range_sensors[i];
        if (sensor->valid == 0 || sensor->detections == NULL) {
            continue;
        }
        for (size_t j = 0; j < sensor->detection_count; ++j) {
            const fogre_range_detection_t detection = sensor->detections[j];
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

static fogre_status_t multirate_on_init(void* user_data)
{
    multirate_state_t* state = (multirate_state_t*)user_data;
    if (state == NULL) {
        return FOGRE_ALG_ERROR;
    }
    memset(state, 0, sizeof(*state));
    state->init_count = 1;
    state->desired_speed_mps = 0.45;
    state->desired_steering_rad = 0.0;
    state->nearest_range_m = -1.0;
    return FOGRE_ALG_OK;
}

static fogre_status_t multirate_on_step(void* user_data,
                                        const fogre_observation_view_v3_t* observation,
                                        int64_t sim_time_ns, fogre_command_t* out_command,
                                        fogre_debug_sink_t* debug_sink)
{
    multirate_state_t* state = (multirate_state_t*)user_data;
    if (state == NULL || observation == NULL || out_command == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_command->has_command = 0;
    out_command->speed_mps = 0.0;
    out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
    out_command->steering_value = 0.0;

    int range_found = 0;
    const double nearest = nearest_front_range_m(observation, &range_found);
    if (observation->task_kind == FOGRE_TASK_OBSERVATION) {
        ++state->observation_steps;
        if (debug_sink != NULL && debug_sink->emit_text != NULL) {
            char text[160];
            snprintf(text, sizeof(text), "multirate observation=%d frame=%d sim=%lld",
                     state->observation_steps, observation->has_frame, (long long)sim_time_ns);
            debug_sink->emit_text(debug_sink->user_data, text);
        }
        return FOGRE_ALG_OK;
    }
    if (observation->task_kind == FOGRE_TASK_DECISION) {
        ++state->decision_steps;
        double desired_speed = 0.45; /* illustrative placeholder */
        double desired_steering = 0.0;
        if (range_found != 0) {
            state->nearest_range_m = nearest;
            if (nearest <= 0.2) {
                desired_speed = 0.0;
            } else if (nearest < 1.0) {
                desired_speed = 0.45 * (nearest - 0.2) / 0.8;
            }
        }
        if (observation->has_encoder != 0 && observation->encoder.valid != 0 &&
            isfinite(observation->encoder.left_speed_mps) &&
            isfinite(observation->encoder.right_speed_mps)) {
            desired_steering +=
                0.08 * (observation->encoder.left_speed_mps - observation->encoder.right_speed_mps);
        }
        state->desired_speed_mps = clamp_value(desired_speed, 0.6);
        if (state->desired_speed_mps < 0.0) {
            state->desired_speed_mps = 0.0;
        }
        state->desired_steering_rad = clamp_value(desired_steering, 0.3);
        if (debug_sink != NULL && debug_sink->emit_text != NULL) {
            char text[180];
            snprintf(text, sizeof(text),
                     "multirate decision=%d range_found=%d nearest=%.2f target_speed=%.3f "
                     "target_steer=%.3f sim=%lld",
                     state->decision_steps, range_found, state->nearest_range_m,
                     state->desired_speed_mps, state->desired_steering_rad, (long long)sim_time_ns);
            debug_sink->emit_text(debug_sink->user_data, text);
        }
        return FOGRE_ALG_OK;
    }
    if (observation->task_kind == FOGRE_TASK_EMERGENCY) {
        ++state->emergency_steps;
        state->desired_speed_mps = 0.0;
        out_command->has_command = 1;
        out_command->speed_mps = 0.0;
        out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
        out_command->steering_value = 0.0;
        if (debug_sink != NULL && debug_sink->emit_text != NULL) {
            char text[140];
            snprintf(text, sizeof(text), "multirate emergency=%d stopped sim=%lld",
                     state->emergency_steps, (long long)sim_time_ns);
            debug_sink->emit_text(debug_sink->user_data, text);
        }
        return FOGRE_ALG_OK;
    }
    if (observation->task_kind == FOGRE_TASK_CONTROL) {
        ++state->control_steps;
        double steering = state->desired_steering_rad;
        if (observation->has_imu != 0 && observation->imu.valid != 0 &&
            isfinite(observation->imu.gyro_yaw_radps)) {
            steering -= 0.10 * observation->imu.gyro_yaw_radps;
        }
        out_command->has_command = 1;
        out_command->speed_mps = state->desired_speed_mps;
        out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
        out_command->steering_value = clamp_value(steering, 0.3);
        if (debug_sink != NULL && debug_sink->emit_text != NULL) {
            char text[160];
            snprintf(text, sizeof(text), "multirate control=%d speed=%.3f steer=%.3f sim=%lld",
                     state->control_steps, out_command->speed_mps, out_command->steering_value,
                     (long long)sim_time_ns);
            debug_sink->emit_text(debug_sink->user_data, text);
        }
        return FOGRE_ALG_OK;
    }
    return FOGRE_ALG_ERROR;
}

static void multirate_on_reset(void* user_data)
{
    multirate_state_t* state = (multirate_state_t*)user_data;
    if (state == NULL) {
        return;
    }
    const int init_count = state->init_count;
    memset(state, 0, sizeof(*state));
    state->init_count = init_count;
    state->desired_speed_mps = 0.45;
    state->desired_steering_rad = 0.0;
    state->nearest_range_m = -1.0;
}

static void multirate_on_shutdown(void* user_data)
{
    multirate_state_t* state = (multirate_state_t*)user_data;
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
}

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v3(fogre_algorithm_ops_v3_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = FOGRE_ALGORITHM_ABI_VERSION_V3;
    out_ops->user_data = &g_multirate_state;
    out_ops->accepted_task_kinds = FOGRE_TASK_KIND_BIT_OBSERVATION | FOGRE_TASK_KIND_BIT_DECISION |
                                   FOGRE_TASK_KIND_BIT_CONTROL | FOGRE_TASK_KIND_BIT_EMERGENCY;
    out_ops->reserved = 0U;
    out_ops->on_init = multirate_on_init;
    out_ops->on_step = multirate_on_step;
    out_ops->on_reset = multirate_on_reset;
    out_ops->on_shutdown = multirate_on_shutdown;
    return FOGRE_ALG_OK;
}
