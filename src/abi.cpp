#include "libwinsearch.h"

extern "C" winsearch_status winsearch_get_abi_version(uint32_t *out)
{
    if (out == nullptr) {
        return WINSEARCH_INVALID_ARGUMENT;
    }
    *out = WINSEARCH_ABI_VERSION;
    return WINSEARCH_OK;
}
