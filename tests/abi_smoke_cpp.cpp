#include "libffssw.h"
#include "libffssw.h"

#include <type_traits>

static_assert(std::is_same<ffssw_status, int32_t>::value, "status ABI");

extern "C" int abi_smoke_cpp(void)
{
    uint32_t version = UINT32_MAX;
    if (ffssw_get_abi_version(&version) != FFSSW_OK ||
        version != UINT32_C(2) || version != FFSSW_ABI_VERSION) {
        return 4;
    }
    if (ffssw_get_abi_version(nullptr) != FFSSW_INVALID_ARGUMENT) {
        return 5;
    }
    return 0;
}
