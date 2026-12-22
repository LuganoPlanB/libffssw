#pragma once
#include "inventory.h"
namespace winsearch::ntfs {
struct ReplayState {
    VolumeSnapshot view;
};
// Transactional: caller state remains usable on failure. Cursor freshness does
// not imply complete metadata coverage: view.skipped remains authoritative.
std::expected<ReplayState, Error> replay(wchar_t, const ReplayState &, Io &,
                                         DirectoryIo &,
                                         winsearch_scan_cancel = nullptr,
                                         void * = nullptr);
} // namespace winsearch::ntfs
