#pragma once
#include "core/handles.h"
#include "journal.h"
namespace ffssw::ntfs {
// Test adapters remain private; the public provider always uses Windows I/O.
std::unique_ptr<ffssw_index> make_live_index(wchar_t, VolumeSnapshot,
                                                 std::shared_ptr<Io>,
                                                 std::shared_ptr<DirectoryIo>);
} // namespace ffssw::ntfs
