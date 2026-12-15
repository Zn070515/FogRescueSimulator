/* Test plugin shared library implementing only the FogRescue C ABI v2 entry
 * point. Reports whether IMU/encoder/range observations and a frame were present
 * so tests can verify multi-sensor contract translation and sensor-only steps.
 */
#define FOGRE_ALGORITHM_BUILDING_DLL
#include <stdio.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

typedef struct plugin_v2_state
{
    int init_count;
    int step_count;
    int last_has_frame;
    int last_has_imu;
    int last_has_encoder;
    size_t last_range_count;
    double last_range_m;
} plugin_v2_state_t;

static plugin_v2_state_t g_v2_state;

static fogre_status_t v2_on_init(void* user_data)
{
    ++((plugin_v2_state_t*)user_data)->init_count;
    return FOGRE_ALG_OK;
}

static fogre_status_t v2_on_step(void* user_data, const fogre_observation_view_v2_t* observation,
                                 int64_t sim_time_ns, fogre_command_t* out_command,
                                 fogre_debug_sink_t* debug_sink)
{
    plugin_v2_state_t* state = (plugin_v2_state_t*)user_data;
    ++state->step_count;
    state->last_has_frame = observation->has_frame;
    state->last_has_imu = observation->has_imu;
    state->last_has_encoder = observation->has_encoder;
    state->last_range_count = observation->range_sensor_count;
    state->last_range_m = -1.0;
    if (observation->range_sensor_count > 0 && observation->range_sensors != NULL &&
        observation->range_sensors[0].detection_count > 0 &&
        observation->range_sensors[0].detections != NULL) {
        state->last_range_m = observation->range_sensors[0].detections[0].range_m;
    }
    if (debug_sink != NULL && debug_sink->emit_text != NULL) {
        char text[160];
        snprintf(text, sizeof(text), "v2 step=%d frame=%d imu=%d enc=%d ranges=%zu sim=%lld",
                 state->step_count, state->last_has_frame, state->last_has_imu,
                 state->last_has_encoder, state->last_range_count, (long long)sim_time_ns);
        debug_sink->emit_text(debug_sink->user_data, text);
    }
    if (out_command != NULL) {
        out_command->has_command = 1;
        out_command->speed_mps = 0.6;
        out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
        out_command->steering_value = 0.05;
    }
    return FOGRE_ALG_OK;
}

static void v2_on_reset(void* user_data)
{
    plugin_v2_state_t* state = (plugin_v2_state_t*)user_data;
    state->last_has_frame = 0;
    state->last_has_imu = 0;
    state->last_has_encoder = 0;
    state->last_range_count = 0;
    state->last_range_m = -1.0;
}

static void v2_on_shutdown(void* user_data)
{
    (void)user_data;
}

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v2(fogre_algorithm_ops_v2_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = FOGRE_ALGORITHM_ABI_VERSION_V2;
    out_ops->user_data = &g_v2_state;
    out_ops->on_init = v2_on_init;
    out_ops->on_step = v2_on_step;
    out_ops->on_reset = v2_on_reset;
    out_ops->on_shutdown = v2_on_shutdown;
    return FOGRE_ALG_OK;
}
