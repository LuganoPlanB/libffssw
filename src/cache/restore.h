#pragma once
#include "file.h"
#include "windows/ntfs/journal.h"
namespace ffssw::cache {
struct Restore {
    ntfs::VolumeSnapshot view;
    bool rebuilt{};
    double validation_ms{}, replay_ms{};
};
std::expected<Restore, ntfs::Error> restore(wchar_t, std::span<const std::byte>,
                                            ntfs::Io &, ntfs::DirectoryIo &,
                                            ffssw_scan_cancel = nullptr,
                                            void * = nullptr);
} // namespace ffssw::cache
