#ifndef FFSSW_ROOT_H
#define FFSSW_ROOT_H
#include "libffssw.h"
namespace ffssw {
// Validate before any narrowing, allocation or I/O. Both adapters share this rule.
constexpr bool valid_root(ffssw_root root, uint32_t platform_kind) noexcept {
    if (root.kind != platform_kind)
        return false;
    if (root.kind == FFSSW_ROOT_DIRECTORY_FD)
        return root.value >= 0;
    if (root.kind == FFSSW_ROOT_DRIVE_LETTER)
        return (root.value >= 'A' && root.value <= 'Z') ||
               (root.value >= 'a' && root.value <= 'z');
    return false;
}
}
#endif
