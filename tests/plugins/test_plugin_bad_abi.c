/* Test plugin exporting the entry symbol but reporting an unsupported ABI version. */
#define FOGRE_ALGORITHM_BUILDING_DLL
#include "fogrescue/c_api/fogrescue_algorithm.h"

FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v1(fogre_algorithm_ops_t* out_ops)
{
    if (out_ops == NULL) {
        return FOGRE_ALG_ERROR;
    }
    out_ops->struct_size = sizeof(*out_ops);
    out_ops->abi_version = 999u;
    return FOGRE_ALG_OK;
}
