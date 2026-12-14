/* Test plugin without the required C ABI entry symbol. */
#define FOGRE_ALGORITHM_BUILDING_DLL
#include "fogrescue/c_api/fogrescue_algorithm.h"

FOGRE_ALGORITHM_API int fogre_not_the_entry_symbol(void)
{
    return 0;
}
