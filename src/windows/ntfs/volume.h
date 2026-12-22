#pragma once
#include "records.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
namespace ffssw::ntfs {
struct JournalState {
    uint64_t id{};
    JournalUsn first, next, lowest;
};
struct Inventory {
    uint64_t volume{};
    JournalState journal;
    std::vector<Record> records;
};
struct Io {
    virtual ~Io() = default;
    virtual std::expected<HANDLE, Error> open(wchar_t drive) = 0;
    virtual void close(HANDLE) noexcept = 0;
    virtual std::expected<size_t, Error> control(HANDLE, DWORD, std::span<const std::byte>,
                                                 std::span<std::byte>) = 0;
};
class WindowsIo final : public Io {
  public:
    std::expected<HANDLE, Error> open(wchar_t) override;
    void close(HANDLE) noexcept override;
    std::expected<size_t, Error> control(HANDLE, DWORD, std::span<const std::byte>,
                                         std::span<std::byte>) override;
};
// Trusted local caller only. Reads existing journal state; never configures it.
// The journal cursor is captured before enumeration for subsequent replay.
std::expected<Inventory, Error> enumerate(wchar_t drive, Io &,
                                         CancellationProbe = nullptr, void *context = nullptr);
} // namespace ffssw::ntfs
