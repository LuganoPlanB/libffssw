#pragma once
#include "inventory.h"
#include "core/source.h"
namespace ffssw::ntfs {
struct ReplayState {
    VolumeSnapshot view;
    SourceChanges::ContentHints content;
};
// Transactional: caller state remains usable on failure. Cursor freshness does
// not imply complete metadata coverage: view.skipped remains authoritative.
std::expected<ReplayState, Error> replay(wchar_t, const ReplayState &, Io &,
                                         DirectoryIo &,
                                         ffssw_scan_cancel = nullptr,
                                         void * = nullptr);
} // namespace ffssw::ntfs
