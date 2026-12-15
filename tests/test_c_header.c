/* Compile/link check: the public C ABI header must be usable from plain C and
 * its field ordering must remain compatible with CAlgorithmAdapter. */
#include "fogrescue/c_api/fogrescue_algorithm.h"

int main(void)
{
    volatile unsigned abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    if (abi_version != 1u) {
        return 1;
    }
    fogre_algorithm_ops_t ops = {0};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION;

    volatile fogre_status_t status_ok = FOGRE_ALG_OK;
    volatile fogre_status_t status_error = FOGRE_ALG_ERROR;
    volatile int steering = FOGRE_STEERING_FRONT_WHEEL_RAD;
    volatile int pixel_format = FOGRE_PIXEL_RGB8;
    volatile int source = FOGRE_SOURCE_VIRTUAL_CAMERA;

    if (status_ok != 0 || status_error == status_ok || steering != 1 || pixel_format != 1 ||
        source != 1) {
        return 1;
    }
    if (ops.struct_size == 0 || ops.abi_version != 1u) {
        return 1;
    }

    fogre_frame_view_t frame = {0};
    if ((const char*)&frame.frame_id <= (const char*)&frame.schema_version ||
        (const char*)&frame.session_generation <= (const char*)&frame.frame_id ||
        (const char*)&frame.capture_time_ns <= (const char*)&frame.session_generation ||
        (const char*)&frame.source <= (const char*)&frame.delivery_time_ns ||
        (const char*)&frame.pixel_format <= (const char*)&frame.source ||
        (const char*)&frame.width <= (const char*)&frame.pixel_format ||
        (const char*)&frame.height <= (const char*)&frame.width ||
        (const char*)&frame.channels <= (const char*)&frame.height ||
        (const char*)&frame.stride <= (const char*)&frame.channels ||
        (const char*)&frame.data <= (const char*)&frame.stride ||
        (const char*)&frame.byte_size <= (const char*)&frame.data) {
        return 1;
    }

    fogre_observation_view_t observation = {0};
    if ((const char*)&observation.has_frame <= (const char*)&observation.session_generation ||
        (const char*)&observation.frame <= (const char*)&observation.has_frame) {
        return 1;
    }

    fogre_command_t command = {0};
    if ((const char*)&command.speed_mps <= (const char*)&command.has_command ||
        (const char*)&command.steering_kind <= (const char*)&command.speed_mps ||
        (const char*)&command.steering_value <= (const char*)&command.steering_kind) {
        return 1;
    }

    fogre_debug_sink_t sink = {0};
    if ((const char*)&sink.emit_text <= (const char*)&sink.user_data ||
        (const char*)&sink.emit_detection <= (const char*)&sink.emit_text) {
        return 1;
    }

    if ((const char*)&ops.abi_version <= (const char*)&ops.struct_size ||
        (const char*)&ops.user_data <= (const char*)&ops.abi_version ||
        (const char*)&ops.on_init <= (const char*)&ops.user_data ||
        (const char*)&ops.on_step <= (const char*)&ops.on_init ||
        (const char*)&ops.on_reset <= (const char*)&ops.on_step ||
        (const char*)&ops.on_shutdown <= (const char*)&ops.on_reset) {
        return 1;
    }
    return 0;
}
