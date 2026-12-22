#pragma once
#include "core/catalog.h"
#include "libwinsearch.h"
#include "volume.h"
#include <memory>
namespace winsearch::ntfs {
struct DirectoryEntry {
    std::u16string name;
    FileIdentity identity;
    bool directory{}, reparse{};
};
struct DirectoryPage {
    std::vector<DirectoryEntry> entries;
    uint64_t skipped{};
    bool failed{};
};
struct DirectoryIo {
    virtual ~DirectoryIo() = default;
    virtual std::expected<FileIdentity, Error> identity(const std::wstring &) = 0;
    virtual DirectoryPage list(const std::wstring &) = 0;
};
class WindowsDirectories final : public DirectoryIo {
  public:
    std::expected<FileIdentity, Error> identity(const std::wstring &) override;
    DirectoryPage list(const std::wstring &) override;
};
struct VolumeSnapshot {
    std::shared_ptr<const Snapshot> snapshot;
    uint64_t skipped{};
    JournalState journal;
    uint64_t volume{};
};
std::expected<VolumeSnapshot, Error> reconcile(const std::wstring &root, Inventory, DirectoryIo &,
                                               winsearch_scan_cancel = nullptr,
                                               void *context = nullptr);
std::expected<VolumeSnapshot, Error>
open_volume(wchar_t, Io &, DirectoryIo &, winsearch_scan_cancel = nullptr, void *context = nullptr);
} // namespace winsearch::ntfs
