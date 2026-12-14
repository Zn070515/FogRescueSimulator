/* Test plugin shared library implementing the FogRescue C ABI v1 entry point.
 * FOGRE_TEST_PLUGIN_ID selects variant 1 (speed 0.4, front wheel) or 2 (speed 0.8, yaw rate).
 */
#define FOGRE_ALGORITHM_BUILDING_DLL
#include <stdio.h>

#include "fogrescue/c_api/fogrescue_algorithm.h"

#ifndef FOGRE_TEST_PLUGIN_ID
#define FOGRE_TEST_PLUGIN_ID 1
#endif

typedef struct plugin_state
{
    int init_count;
    int step_count;
    int reset_count;
    int shutdown_count;
} plugin_state_t;

static plugin_state_t g_state;

static fogre_status_t plugin_on_init(void* user_data)
{
    ++((plugin_state_t*)user_data)->init_count;
    return FOGRE_ALG_OK;
}

static fogre_status_t plugin_on_step(void* user_data, const fogre_observation_view_t* observation,
                                     int64_t sim_time_ns, fogre_command_t* out_command,
                                     fogre_debug_sink_t* debug_sink)
{
    plugin_state_t* state = (plugin_state_t*)user_data;
    ++state->step_count;
    if (debug_sink != NULL && debug_sink->emit_text != NULL) {
        char text[96];
        snprintf(text, sizeof(text), "plugin_%c step=%d gen=%llu sim=%lld",
                 (char)('a' + (FOGRE_TEST_PLUGIN_ID - 1)), state->step_count,
                 (unsigned long long)observation->session_generation, (long long)sim_time_ns);
        debug_sink->emit_text(debug_sink->user_data, text);
    }
    if (out_command != NULL) {
        out_command->has_command = 1;
        out_command->speed_mps = (FOGRE_TEST_PLUGIN_ID == 1) ? 0.4 : 0.8;
        out_command->steering_kind = (FOGRE_TEST_PLUGIN_ID == 1) ? FOGRE_STEERING_FRONT_WHEEL_RAD
                                                                 : FOGRE_STEERING_YAW_RATE_RAD_S;
        out_command->steering_value = (FOGRE_TEST_PLUGIN_ID == 1) ? 0.1 : -0.2;
    }
    return FOGRE_ALG_OK;
}

static void plugin_on_reset(void* user_data)
{
    ++((plugin_state_t*)user_data)->reset_count;
}

static void plugin_on_shutdown(void* user_data)
{
    ++((plugin_state_t*)user_data)->shutdown_count;
}

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v1(fogre_algorithm_ops_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    out_ops->user_data = &g_state;
    out_ops->on_init = plugin_on_init;
    out_ops->on_step = plugin_on_step;
    out_ops->on_reset = plugin_on_reset;
    out_ops->on_shutdown = plugin_on_shutdown;
    return FOGRE_ALG_OK;
}
