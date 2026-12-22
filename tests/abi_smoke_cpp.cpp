#include "libwinsearch.h"
#include "libwinsearch.h"

#include <type_traits>

static_assert(std::is_same<winsearch_status, int32_t>::value, "status ABI");

extern "C" int abi_smoke_cpp(void)
{
    uint32_t version = UINT32_MAX;
    if (winsearch_get_abi_version(&version) != WINSEARCH_OK ||
        version != UINT32_C(1) || version != WINSEARCH_ABI_VERSION) {
        return 4;
    }
    if (winsearch_get_abi_version(nullptr) != WINSEARCH_INVALID_ARGUMENT) {
        return 5;
    }
    return 0;
}
