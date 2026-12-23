#include "libffssw.h"
#include "libffssw.h"

int abi_smoke_cpp(void);

int main(void)
{
    uint32_t version = UINT32_MAX;
    if (sizeof(ffssw_status) != 4 || sizeof(version) != 4) {
        return 1;
    }
    if (ffssw_get_abi_version(&version) != FFSSW_OK ||
        version != UINT32_C(2) || version != FFSSW_ABI_VERSION) {
        return 2;
    }
    if (ffssw_get_abi_version(0) != FFSSW_INVALID_ARGUMENT) {
        return 3;
    }
    {
        ffssw_index *index = 0;
        uint32_t rebuilt = 99;
        if (ffssw_checkpoint(0, 0, 0) != FFSSW_INVALID_ARGUMENT ||
            ffssw_restore_volume(ffssw_root_drive_letter('D'), 0, 0, 0, 0, &index, &rebuilt) != FFSSW_INVALID_ARGUMENT || index || rebuilt) {
            return 4;
        }
    }
    return abi_smoke_cpp();
}
