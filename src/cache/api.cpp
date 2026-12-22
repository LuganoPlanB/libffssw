#include "restore.h"
#include <optional>
#include <stdexcept>
#include "core/handles.h"
#include "windows/ntfs/publication.h"
namespace {
std::optional<std::filesystem::path> path(const uint16_t *p, size_t units) {
    if (!p || !units || units >= 32767)
        return {};
    std::wstring name;
    name.reserve(units);
    for (size_t i = 0; i < units; ++i) {
        if (!p[i])
            return {};
        name.push_back(wchar_t(p[i]));
    }
    std::filesystem::path result(name);
    if (!result.is_absolute() || result.root_name().wstring().size() != 2)
        return {};
    return result;
}
template <class F> winsearch_status boundary(F &&f) {
    try {
        return f();
    } catch (const std::length_error &) {
        return WINSEARCH_INVALID_ARGUMENT;
    } catch (const std::bad_alloc &) {
        return WINSEARCH_OUT_OF_MEMORY;
    } catch (...) {
        return WINSEARCH_INTERNAL_ERROR;
    }
}
} // namespace
extern "C" winsearch_status winsearch_checkpoint(const winsearch_index *index,
                                                 const uint16_t *p,
                                                 size_t units) {
    if (!index)
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        auto target = path(p, units);
        if (!target)
            return WINSEARCH_INVALID_ARGUMENT;
        std::shared_ptr<const winsearch::Snapshot> snapshot;
        winsearch_generation generation{};
        {
            std::lock_guard lock(index->mutex);
            snapshot = index->snapshot;
            generation = index->generation;
        }
        if (generation.state != WINSEARCH_GENERATION_FRESH)
            return WINSEARCH_STALE;
        auto bytes = winsearch::cache::encode(
            *snapshot,
            {generation.cursor.volume_serial, generation.cursor.journal_id,
             uint64_t(generation.cursor.next_usn), generation.skipped});
        auto result = winsearch::cache::write(*target, bytes);
        return result ? WINSEARCH_OK
               : result.error() == winsearch::cache::Error::unsafe_location
                   ? WINSEARCH_ACCESS_DENIED
                   : WINSEARCH_IO_ERROR;
    });
}
extern "C" winsearch_status
winsearch_restore_volume(uint16_t drive, const uint16_t *p, size_t units,
                         winsearch_scan_cancel cancel, void *context,
                         winsearch_index **out, uint32_t *rebuilt) {
    if (out)
        *out = nullptr;
    if (rebuilt)
        *rebuilt = 0;
    if (!out || !rebuilt ||
        !((drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z')))
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        auto target = path(p, units);
        if (!target)
            return WINSEARCH_INVALID_ARGUMENT;
        wchar_t letter = wchar_t(drive >= 'a' ? drive - 'a' + 'A' : drive);
        std::wstring root;
        root += letter;
        root += L":\\";
        auto type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            return WINSEARCH_UNSUPPORTED;
        auto bytes = winsearch::cache::read(*target);
        if (!bytes && bytes.error() == winsearch::cache::Error::unsafe_location)
            return WINSEARCH_ACCESS_DENIED;
        auto io = std::make_shared<winsearch::ntfs::WindowsIo>();
        auto dirs = std::make_shared<winsearch::ntfs::WindowsDirectories>();
        auto result =
            winsearch::cache::restore(letter,
                                      bytes ? std::span<const std::byte>(*bytes)
                                            : std::span<const std::byte>{},
                                      *io, *dirs, cancel, context);
        if (!result)
            return result.error().code == winsearch::ntfs::Code::cancelled
                       ? WINSEARCH_CANCELLED
                   : result.error().code == winsearch::ntfs::Code::access_denied
                       ? WINSEARCH_ACCESS_DENIED
                       : WINSEARCH_IO_ERROR;
        auto index =
            winsearch::ntfs::make_live_index(letter, result->view, io, dirs);
        index->generation.state = WINSEARCH_GENERATION_FRESH;
        *rebuilt = result->rebuilt;
        *out = index.release();
        return result->view.skipped ? WINSEARCH_PARTIAL : WINSEARCH_OK;
    });
}
