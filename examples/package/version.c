#include <libffssw.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint32_t abi = 0;
    ffssw_status status = ffssw_get_abi_version(&abi);
    if (status != FFSSW_OK) {
        fprintf(stderr, "%s\n", ffssw_status_string(status));
        return 1;
    }
    if (abi != FFSSW_ABI_VERSION ||
        ffssw_get_abi_version(NULL) != FFSSW_INVALID_ARGUMENT)
        return 1;

    const char *version = ffssw_get_version();
    if (strcmp(version, FFSSW_PACKAGE_VERSION) != 0) {
        fprintf(stderr, "DLL version %s differs from package version %s\n",
                version, FFSSW_PACKAGE_VERSION);
        return 1;
    }
    printf("libffssw %s (ABI %u)\n", version, (unsigned)abi);
    return 0;
}
