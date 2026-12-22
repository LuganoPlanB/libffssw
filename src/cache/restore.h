#pragma once
#include "file.h"
#include "windows/ntfs/journal.h"
namespace winsearch::cache {
struct Restore {
    ntfs::VolumeSnapshot view;
    bool rebuilt{};
    double validation_ms{}, replay_ms{};
};
std::expected<Restore, ntfs::Error> restore(wchar_t, std::span<const std::byte>,
                                            ntfs::Io &, ntfs::DirectoryIo &,
                                            winsearch_scan_cancel = nullptr,
                                            void * = nullptr);
} // namespace winsearch::cache
