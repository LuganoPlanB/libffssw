#include <libwinsearch.h>
#include <stdio.h>
int main(void) {
    uint32_t version = 0;
    if (winsearch_get_abi_version(&version) != WINSEARCH_OK ||
        version != WINSEARCH_ABI_VERSION ||
        winsearch_get_abi_version(NULL) != WINSEARCH_INVALID_ARGUMENT) return 1;
    printf("ABI %u\n", (unsigned)version);
    return 0;
}
