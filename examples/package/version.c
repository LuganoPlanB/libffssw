#include <libffssw.h>
#include <stdio.h>
int main(void) {
    uint32_t version = 0;
    if (ffssw_get_abi_version(&version) != FFSSW_OK ||
        version != FFSSW_ABI_VERSION ||
        ffssw_get_abi_version(NULL) != FFSSW_INVALID_ARGUMENT) return 1;
    printf("ABI %u\n", (unsigned)version);
    return 0;
}
