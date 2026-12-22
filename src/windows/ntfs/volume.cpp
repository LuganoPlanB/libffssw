#include "volume.h"
#include <array>
#include <limits>
namespace ffssw::ntfs {
static Error error(DWORD e) {
    switch (e) {
    case ERROR_ACCESS_DENIED:
        return {Code::access_denied, e};
    case ERROR_HANDLE_EOF:
        return {Code::end, e};
    case ERROR_INVALID_FUNCTION:
    case ERROR_NOT_SUPPORTED:
        return {Code::unsupported, e};
    default:
        return {Code::io, e};
    }
}
std::expected<HANDLE, Error> WindowsIo::open(wchar_t drive) {
    const wchar_t path[]{L'\\', L'\\', L'.', L'\\', drive, L':', 0};
    HANDLE h =
        CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const auto e = GetLastError();
        return std::unexpected(error(e));
    }
    return h;
}
void WindowsIo::close(HANDLE h) noexcept { CloseHandle(h); }
std::expected<size_t, Error> WindowsIo::control(HANDLE h, DWORD code, std::span<const std::byte> in,
                                                std::span<std::byte> out) {
    if (in.size() > MAXDWORD || out.size() > MAXDWORD)
        return std::unexpected(Error{Code::invalid_argument});
    DWORD bytes{};
    if (!DeviceIoControl(h, code, const_cast<std::byte *>(in.data()), static_cast<DWORD>(in.size()),
                         out.data(), static_cast<DWORD>(out.size()), &bytes, nullptr)) {
        const auto e = GetLastError();
        return std::unexpected(error(e));
    }
    if (bytes > out.size())
        return std::unexpected(Error{Code::malformed});
    return bytes;
}
struct Handle {
    Io &io;
    HANDLE value;
    ~Handle() { io.close(value); }
};
template <class T> static auto bytes(T &v) { return std::as_writable_bytes(std::span{&v, 1}); }
std::expected<Inventory, Error> enumerate(wchar_t drive, Io &io, CancellationProbe cancel,
                                         void *context) {
    if (drive >= L'a' && drive <= L'z')
        drive -= L'a' - L'A';
    if (drive < L'A' || drive > L'Z')
        return std::unexpected(Error{Code::invalid_argument});
    const auto cancelled = [cancel, context] { return cancel && cancel(context); };
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    auto opened = io.open(drive);
    if (!opened)
        return std::unexpected(opened.error());
    Handle handle{io, *opened};
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    NTFS_VOLUME_DATA_BUFFER volume{};
    auto got = io.control(handle.value, FSCTL_GET_NTFS_VOLUME_DATA, {}, bytes(volume));
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    if (!got)
        return std::unexpected(got.error());
    if (*got != sizeof(volume))
        return std::unexpected(Error{Code::malformed});
    USN_JOURNAL_DATA_V0 journal{};
    got = io.control(handle.value, FSCTL_QUERY_USN_JOURNAL, {}, bytes(journal));
    if (!got)
        return std::unexpected(got.error());
    if (*got != sizeof(journal) || journal.NextUsn < 0 || journal.FirstUsn > journal.NextUsn)
        return std::unexpected(Error{Code::malformed});
    Inventory inventory{
        static_cast<uint64_t>(volume.VolumeSerialNumber.QuadPart),
        {journal.UsnJournalID, {journal.FirstUsn}, {journal.NextUsn}, {journal.LowestValidUsn}},
        {}};
    MFT_ENUM_DATA_V0 request{};
    request.LowUsn = 0;
    request.HighUsn = std::numeric_limits<int64_t>::max();
    FileReferenceCursor continuation{};
    std::array<std::byte, 65536> buffer;
    for (;;) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        got = io.control(handle.value, FSCTL_ENUM_USN_DATA, bytes(request), buffer);
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (!got) {
            if (got.error().code == Code::end)
                return inventory;
            return std::unexpected(got.error());
        }
        if (*got > buffer.size())
            return std::unexpected(Error{Code::malformed});
        auto page = parse_enumeration(std::span{buffer}.first(*got), cancel, context);
        if (!page)
            return std::unexpected(page.error());
        if (page->next.value <= continuation.value)
            return std::unexpected(Error{Code::no_progress});
        continuation = page->next;
        request.StartFileReferenceNumber = continuation.value;
        for (auto &record : page->records)
            inventory.records.push_back(std::move(record));
    }
}
} // namespace ffssw::ntfs
