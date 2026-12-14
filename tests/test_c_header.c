/* Compile/link check: the public C ABI header must be usable from plain C. */
#include "fogrescue/c_api/fogrescue_algorithm.h"

int main(void)
{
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
    return 0;
}
