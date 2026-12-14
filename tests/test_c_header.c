/* Compile/link check: the public C ABI header must be usable from plain C. */
#include "fogrescue/c_api/fogrescue_algorithm.h"

int main(void)
{
    fogre_algorithm_ops_t ops = {0};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    if (FOGRE_ALG_OK != 0) {
        return 1;
    }
    if (FOGRE_ALG_ERROR == FOGRE_ALG_OK) {
        return 1;
    }
    if (FOGRE_STEERING_FRONT_WHEEL_RAD != 1 || FOGRE_PIXEL_RGB8 != 1 ||
        FOGRE_SOURCE_VIRTUAL_CAMERA != 1) {
        return 1;
    }
    if (ops.struct_size == 0 || ops.abi_version != 1U) {
        return 1;
    }
    return 0;
}
