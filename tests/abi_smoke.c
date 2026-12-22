#include "libwinsearch.h"
#include "libwinsearch.h"

int abi_smoke_cpp(void);

int main(void)
{
    uint32_t version = UINT32_MAX;
    if (sizeof(winsearch_status) != 4 || sizeof(version) != 4) {
        return 1;
    }
    if (winsearch_get_abi_version(&version) != WINSEARCH_OK ||
        version != UINT32_C(1) || version != WINSEARCH_ABI_VERSION) {
        return 2;
    }
    if (winsearch_get_abi_version(0) != WINSEARCH_INVALID_ARGUMENT) {
        return 3;
    }
    {
        winsearch_index *index = 0;
        uint32_t rebuilt = 99;
        if (winsearch_checkpoint(0, 0, 0) != WINSEARCH_INVALID_ARGUMENT ||
            winsearch_restore_volume('D', 0, 0, 0, 0, &index, &rebuilt) != WINSEARCH_INVALID_ARGUMENT || index || rebuilt) {
            return 4;
        }
    }
    return abi_smoke_cpp();
}
