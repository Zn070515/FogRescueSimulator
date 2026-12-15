/*
 * FogRescue C SDK example: traditional-CV road centering (C ABI v2).
 *
 * EXPERIMENTAL / NOT CALIBRATED / NOT OFFICIAL COMPETITION CODE.
 * This plugin demonstrates how a traditional vision algorithm consumes only
 * compliant camera frames plus optional v2 sensor observations through the C
 * ABI. Brightness/centroid thresholds, steering gains and speed limits are
 * illustrative placeholders for interface testing, not calibrated vehicle
 * parameters or confirmed competition rules.
 *
 * Build: build the example target `fogrescue_example_cv_road_centering`
 * (shared library exporting fogre_algorithm_get_ops_v2).
 */
#ifndef FOGRE_ALGORITHM_BUILDING_DLL
#define FOGRE_ALGORITHM_BUILDING_DLL
#endif
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

typedef struct cv_road_state
{
    int init_count;
    int step_count;
    int frame_steps;
    int road_found_steps;
    double last_steering_rad;
    double last_speed_mps;
} cv_road_state_t;

static cv_road_state_t g_cv_state = {0, 0, 0, 0, 0.0, 0.0};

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

static int frame_is_readable_rgb(const fogre_frame_view_t* frame)
{
    if (frame == NULL || frame->data == NULL || frame->width <= 0 || frame->height <= 0 ||
        frame->channels < 3U || frame->pixel_format != FOGRE_PIXEL_RGB8) {
        return 0;
    }
    if (frame->stride < (uint32_t)frame->width * frame->channels) {
        return 0;
    }
    return frame->byte_size >= (size_t)frame->stride * (size_t)frame->height;
}

/* Returns 1 when enough bright low-saturation road pixels were found. */
static int estimate_road_center_x(const fogre_frame_view_t* frame, double* center_x_out)
{
    const int width = frame->width;
    const int height = frame->height;
    const int row_start = height * 55 / 100;
    const int row_end = height * 90 / 100;
    if (row_end <= row_start) {
        return 0;
    }
    double weighted_sum = 0.0;
    double weight_total = 0.0;
    int bright_count = 0;
    const int step_x = width > 64 ? 2 : 1;
    for (int y = row_start; y < row_end; ++y) {
        const uint8_t* row = frame->data + (size_t)y * (size_t)frame->stride;
        for (int x = 0; x < width; x += step_x) {
            const uint8_t r = row[(size_t)x * frame->channels + 0U];
            const uint8_t g = row[(size_t)x * frame->channels + 1U];
            const uint8_t b = row[(size_t)x * frame->channels + 2U];
            const int maximum = (r > g ? (r > b ? r : b) : (g > b ? g : b));
            const int minimum = (r < g ? (r < b ? r : b) : (g < b ? g : b));
            /* Experimental road heuristic: bright, low-saturation pixels. */
            if (maximum >= 150 && (maximum - minimum) <= 80) {
                const double luminance =
                    (299.0 * (double)r + 587.0 * (double)g + 114.0 * (double)b) / 1000.0;
                const double weight = luminance - 120.0;
                weighted_sum += ((double)x + 0.5) * weight;
                weight_total += weight;
                ++bright_count;
            }
        }
    }
    const int samples_per_row = (width + step_x - 1) / step_x;
    const int minimum_pixels = (row_end - row_start) * samples_per_row / 50;
    if (bright_count < minimum_pixels || bright_count < 8 || weight_total <= 1.0) {
        return 0;
    }
    *center_x_out = weighted_sum / weight_total;
    return 1;
}

static double nearest_front_range_m(const fogre_observation_view_v2_t* observation, int* found)
{
    double nearest = 0.0;
    *found = 0;
    if (observation == NULL || observation->range_sensors == NULL) {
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
                !isfinite(detection.bearing_rad) || fabs(detection.bearing_rad) > 0.6) {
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

static fogre_status_t cv_on_init(void* user_data)
{
    cv_road_state_t* state = (cv_road_state_t*)user_data;
    if (state == NULL) {
        return FOGRE_ALG_ERROR;
    }
    memset(state, 0, sizeof(*state));
    state->init_count = 1;
    return FOGRE_ALG_OK;
}

static fogre_status_t cv_on_step(void* user_data, const fogre_observation_view_v2_t* observation,
                                 int64_t sim_time_ns, fogre_command_t* out_command,
                                 fogre_debug_sink_t* debug_sink)
{
    cv_road_state_t* state = (cv_road_state_t*)user_data;
    if (state == NULL || observation == NULL || out_command == NULL) {
        return FOGRE_ALG_ERROR;
    }
    ++state->step_count;

    const double cruise_speed_mps = 0.45;   /* experimental placeholder */
    const double min_range_m = 0.6;         /* experimental placeholder */
    const double stop_range_m = 0.25;       /* experimental placeholder */
    const double steering_limit_rad = 0.35; /* experimental placeholder */
    const double steering_gain = 0.45;      /* experimental placeholder */

    int road_found = 0;
    double road_center_x = -1.0;
    double steering = state->last_steering_rad * 0.5;
    double speed = state->last_speed_mps * 0.5;
    const int has_frame = observation->has_frame != 0;
    if (has_frame && frame_is_readable_rgb(&observation->frame)) {
        ++state->frame_steps;
        if (estimate_road_center_x(&observation->frame, &road_center_x)) {
            road_found = 1;
            ++state->road_found_steps;
            const double half_width = ((double)observation->frame.width - 1.0) * 0.5;
            const double normalized_error =
                half_width > 1.0
                    ? (road_center_x - ((double)observation->frame.width * 0.5)) / half_width
                    : 0.0;
            steering = steering_gain * normalized_error;
            speed = cruise_speed_mps;
        } else {
            speed = 0.0;
            steering = 0.0;
        }
    } else if (!has_frame) {
        /* Sensor-only / dropped-camera step: decelerate safely and hold a damped steering. */
        speed = state->last_speed_mps * 0.5;
        steering = state->last_steering_rad * 0.5;
    }

    double encoder_average_mps = 0.0;
    if (observation->has_encoder != 0 && observation->encoder.valid != 0 &&
        isfinite(observation->encoder.left_speed_mps) &&
        isfinite(observation->encoder.right_speed_mps)) {
        encoder_average_mps =
            0.5 * (observation->encoder.left_speed_mps + observation->encoder.right_speed_mps);
        /* Small experimental trim when left/right wheel speed differs. */
        steering -=
            0.08 * (observation->encoder.left_speed_mps - observation->encoder.right_speed_mps);
    }
    if (observation->has_imu != 0 && observation->imu.valid != 0 &&
        isfinite(observation->imu.gyro_yaw_radps)) {
        steering -= 0.05 * observation->imu.gyro_yaw_radps;
    }

    int range_found = 0;
    const double nearest_range_m = nearest_front_range_m(observation, &range_found);
    if (range_found != 0) {
        if (nearest_range_m <= stop_range_m) {
            speed = 0.0;
        } else if (nearest_range_m < min_range_m) {
            const double scale = (nearest_range_m - stop_range_m) / (min_range_m - stop_range_m);
            speed *= scale;
        }
    }
    if (!isfinite(speed) || speed < 0.0) {
        speed = 0.0;
    }
    if (speed > 0.6) {
        speed = 0.6;
    }
    steering = clamp_value(steering, steering_limit_rad);
    state->last_speed_mps = speed;
    state->last_steering_rad = steering;

    out_command->has_command = 1;
    out_command->speed_mps = speed;
    out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
    out_command->steering_value = steering;

    if (debug_sink != NULL && debug_sink->emit_text != NULL) {
        char text[240];
        snprintf(text, sizeof(text),
                 "cv_road_centering step=%d frame=%d road_found=%d center_x=%.1f "
                 "enc_avg=%.3f range_found=%d nearest_range=%.2f speed=%.3f steer=%.3f sim=%lld",
                 state->step_count, has_frame, road_found, road_center_x, encoder_average_mps,
                 range_found, nearest_range_m, speed, steering, (long long)sim_time_ns);
        debug_sink->emit_text(debug_sink->user_data, text);
    }
    return FOGRE_ALG_OK;
}

static void cv_on_reset(void* user_data)
{
    cv_road_state_t* state = (cv_road_state_t*)user_data;
    if (state == NULL) {
        return;
    }
    const int init_count = state->init_count;
    memset(state, 0, sizeof(*state));
    state->init_count = init_count;
}

static void cv_on_shutdown(void* user_data)
{
    cv_road_state_t* state = (cv_road_state_t*)user_data;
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
    out_ops->user_data = &g_cv_state;
    out_ops->on_init = cv_on_init;
    out_ops->on_step = cv_on_step;
    out_ops->on_reset = cv_on_reset;
    out_ops->on_shutdown = cv_on_shutdown;
    return FOGRE_ALG_OK;
}
