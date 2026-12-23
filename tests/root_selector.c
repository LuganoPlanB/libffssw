#include "libffssw.h"
#include <limits.h>

_Static_assert(FFSSW_ABI_VERSION == 2, "ABI version");
_Static_assert(sizeof(ffssw_root) == 8, "root size");
_Static_assert(_Alignof(ffssw_root) == 4, "root alignment");
_Static_assert(offsetof(ffssw_root, kind) == 0, "kind offset");
_Static_assert(offsetof(ffssw_root, value) == 4, "value offset");
_Static_assert(_Generic(&ffssw_open_volume, ffssw_status (*)(ffssw_root,
    ffssw_scan_cancel, void *, ffssw_index **, uint64_t *, ffssw_volume_cursor *): 1,
    default: 0), "open signature");
_Static_assert(_Generic(&ffssw_restore_volume, ffssw_status (*)(ffssw_root,
    const uint16_t *, size_t, ffssw_scan_cancel, void *, ffssw_index **, uint32_t *): 1,
    default: 0), "restore signature");
int main(void) {
    ffssw_root fd = ffssw_root_directory_fd(INT_MAX);
    ffssw_root drive = ffssw_root_drive_letter('z');
    return fd.kind != FFSSW_ROOT_DIRECTORY_FD || fd.value != INT_MAX ||
           drive.kind != FFSSW_ROOT_DRIVE_LETTER || drive.value != 'z';
}
