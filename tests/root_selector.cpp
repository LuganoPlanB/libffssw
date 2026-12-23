#include "libffssw.hpp"
#include "root.h"
#include <climits>
#include <type_traits>

static_assert(sizeof(ffssw_root) == 8 && alignof(ffssw_root) == 4);
static_assert(std::is_standard_layout_v<ffssw_root>);
static_assert(std::is_same_v<decltype(&ffssw_open_volume), ffssw_status (*)(
    ffssw_root, ffssw_scan_cancel, void *, ffssw_index **, uint64_t *, ffssw_volume_cursor *)>);
static_assert(std::is_same_v<decltype(&ffssw_restore_volume), ffssw_status (*)(
    ffssw_root, const uint16_t *, size_t, ffssw_scan_cancel, void *, ffssw_index **, uint32_t *)>);
static_assert(!std::is_convertible_v<int, ffssw_root>);
int main() {
    using ffssw::valid_root;
    for (const int fd : {0, 1, 65535, 65536, INT_MAX}) {
        const auto root = ffssw::directory_fd(fd);
        if (root.value != fd || !valid_root(root, FFSSW_ROOT_DIRECTORY_FD) ||
            valid_root(root, FFSSW_ROOT_DRIVE_LETTER)) return 1;
    }
    for (const int letter : {'A', 'Z', 'a', 'z'}) {
        const auto root = ffssw::drive_letter(letter);
        if (!valid_root(root, FFSSW_ROOT_DRIVE_LETTER) ||
            valid_root(root, FFSSW_ROOT_DIRECTORY_FD)) return 2;
    }
    for (const int letter : {0, -1, 64, 91, 96, 123, 65536, INT_MAX})
        if (valid_root(ffssw::drive_letter(letter), FFSSW_ROOT_DRIVE_LETTER)) return 3;
    for (const int fd : {-1, INT_MIN})
        if (valid_root(ffssw::directory_fd(fd), FFSSW_ROOT_DIRECTORY_FD)) return 4;
    for (const uint32_t kind : {0u, 3u, UINT32_MAX})
        if (valid_root({kind, 0}, kind) ||
            valid_root({kind, 0}, FFSSW_ROOT_DIRECTORY_FD) ||
            valid_root({kind, 'D'}, FFSSW_ROOT_DRIVE_LETTER)) return 5;
}
