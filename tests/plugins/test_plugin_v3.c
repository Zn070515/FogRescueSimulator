/* Test plugin shared library implementing the FogRescue C ABI v3 task-aware
 * entry point. Advertises observation + decision + control + emergency tasks,
 * reports task kind/frame/sensor presence via debug text and returns distinct
 * commands per task kind so tests can verify multi-rate dispatch. */
#ifndef FOGRE_ALGORITHM_BUILDING_DLL
#define FOGRE_ALGORITHM_BUILDING_DLL
#endif
#include <stdio.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

typedef struct plugin_v3_state
{
    int init_count;
    int reset_count;
    int shutdown_count;
    int step_count;
    int task_counts[5];
    int last_task_kind;
    int last_has_frame;
    int last_has_imu;
    int last_has_encoder;
    size_t last_range_count;
    int64_t last_sim_time_ns;
} plugin_v3_state_t;

static plugin_v3_state_t g_v3_state;

static fogre_status_t v3_on_init(void* user_data)
{
    ++((plugin_v3_state_t*)user_data)->init_count;
    return FOGRE_ALG_OK;
}

static fogre_status_t v3_on_step(void* user_data, const fogre_observation_view_v3_t* observation,
                                 int64_t sim_time_ns, fogre_command_t* out_command,
                                 fogre_debug_sink_t* debug_sink)
{
    plugin_v3_state_t* state = (plugin_v3_state_t*)user_data;
    if (observation == NULL) {
        return FOGRE_ALG_ERROR;
    }
    ++state->step_count;
    state->last_task_kind = observation->task_kind;
    if (observation->task_kind >= 1 && observation->task_kind <= 4) {
        ++state->task_counts[observation->task_kind];
    }
    state->last_has_frame = observation->has_frame;
    state->last_has_imu = observation->has_imu;
    state->last_has_encoder = observation->has_encoder;
    state->last_range_count = observation->range_sensor_count;
    state->last_sim_time_ns = sim_time_ns;
    if (debug_sink != NULL && debug_sink->emit_text != NULL) {
        char text[180];
        snprintf(text, sizeof(text),
                 "v3 step=%d task=%d frame=%d imu=%d enc=%d ranges=%zu sim=%lld", state->step_count,
                 state->last_task_kind, state->last_has_frame, state->last_has_imu,
                 state->last_has_encoder, state->last_range_count, (long long)sim_time_ns);
        debug_sink->emit_text(debug_sink->user_data, text);
    }
    if (out_command != NULL) {
        out_command->has_command = 1;
        out_command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
        switch (observation->task_kind) {
            case FOGRE_TASK_OBSERVATION:
                out_command->speed_mps = 0.4;
                out_command->steering_value = 0.1;
                break;
            case FOGRE_TASK_DECISION:
                out_command->speed_mps = 0.3;
                out_command->steering_value = 0.05;
                break;
            case FOGRE_TASK_CONTROL:
                out_command->speed_mps = 0.2;
                out_command->steering_value = -0.05;
                break;
            case FOGRE_TASK_EMERGENCY:
                out_command->speed_mps = 0.0;
                out_command->steering_value = 0.0;
                break;
            default:
                out_command->has_command = 0;
                break;
        }
    }
    return FOGRE_ALG_OK;
}

static void v3_on_reset(void* user_data)
{
    plugin_v3_state_t* state = (plugin_v3_state_t*)user_data;
    ++state->reset_count;
    state->last_task_kind = 0;
    state->last_has_frame = 0;
    state->last_has_imu = 0;
    state->last_has_encoder = 0;
    state->last_range_count = 0;
    state->last_sim_time_ns = 0;
}

static void v3_on_shutdown(void* user_data)
{
    ++((plugin_v3_state_t*)user_data)->shutdown_count;
}

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v3(fogre_algorithm_ops_v3_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = FOGRE_ALGORITHM_ABI_VERSION_V3;
    out_ops->user_data = &g_v3_state;
    out_ops->accepted_task_kinds = FOGRE_TASK_KIND_BIT_ALL;
    out_ops->reserved = 0U;
    out_ops->on_init = v3_on_init;
    out_ops->on_step = v3_on_step;
    out_ops->on_reset = v3_on_reset;
    out_ops->on_shutdown = v3_on_shutdown;
    return FOGRE_ALG_OK;
}
