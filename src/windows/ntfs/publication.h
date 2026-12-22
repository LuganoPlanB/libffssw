#pragma once
#include "core/handles.h"
#include "journal.h"
namespace winsearch::ntfs {
// Test adapters remain private; the public provider always uses Windows I/O.
std::unique_ptr<winsearch_index> make_live_index(wchar_t, VolumeSnapshot,
                                                 std::shared_ptr<Io>,
                                                 std::shared_ptr<DirectoryIo>);
} // namespace winsearch::ntfs
