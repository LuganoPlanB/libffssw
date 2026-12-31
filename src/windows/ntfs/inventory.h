#pragma once
#include "core/catalog.h"
#include "libffssw.h"
#include "volume.h"
#include <memory>
namespace ffssw::ntfs {
struct DirectoryEntry {
    std::u16string name;
    ObjectKey identity;
    EntryKind kind{EntryKind::unknown};
    bool reparse{};
    EntryMetadata metadata{};
};
struct DirectoryPage {
    std::vector<DirectoryEntry> entries;
    uint64_t skipped{};
    bool failed{};
};
struct DirectoryIo {
    virtual ~DirectoryIo() = default;
    virtual std::expected<ObjectKey, Error> identity(const std::wstring &) = 0;
    virtual std::expected<DirectoryPage, Error> list(const std::wstring &, CancellationProbe,
                                                    void *context) = 0;
};
class WindowsDirectories final : public DirectoryIo {
  public:
    std::expected<ObjectKey, Error> identity(const std::wstring &) override;
    std::expected<DirectoryPage, Error> list(const std::wstring &, CancellationProbe,
                                             void *context) override;
};
struct VolumeSnapshot {
    std::shared_ptr<const Snapshot> snapshot;
    uint64_t skipped{};
    JournalState journal;
    uint64_t volume{};
};
std::expected<VolumeSnapshot, Error> reconcile(const std::wstring &root, Inventory, DirectoryIo &,
                                               ffssw_scan_cancel = nullptr,
                                               void *context = nullptr);
std::expected<VolumeSnapshot, Error>
open_volume(wchar_t, Io &, DirectoryIo &, ffssw_scan_cancel = nullptr, void *context = nullptr);
} // namespace ffssw::ntfs
