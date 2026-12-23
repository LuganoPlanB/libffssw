#include "file.h"
#include "root.h"
#include <optional>
#include <stdexcept>
#include "core/handles.h"
#include "windows/ntfs/checkpoint.h"
#include "windows/ntfs/publication.h"
#include "windows/ntfs/token.h"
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
template <class F> ffssw_status boundary(F &&f) {
    try {
        return f();
    } catch (const std::length_error &) {
        return FFSSW_INVALID_ARGUMENT;
    } catch (const std::bad_alloc &) {
        return FFSSW_OUT_OF_MEMORY;
    } catch (...) {
        return FFSSW_INTERNAL_ERROR;
    }
}
} // namespace
extern "C" ffssw_status ffssw_checkpoint(const ffssw_index *index,
                                                 const uint16_t *p,
                                                 size_t units) {
    if (!index)
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        auto target = path(p, units);
        if (!target)
            return FFSSW_INVALID_ARGUMENT;
        std::shared_ptr<const ffssw::Snapshot> snapshot;
        std::optional<ffssw_volume_cursor> cursor;
        uint64_t skipped{};
        {
            std::lock_guard lock(index->mutex);
            if (index->generation.state != FFSSW_GENERATION_FRESH)
                return FFSSW_STALE;
            if (!index->source || !index->source->capabilities().resume ||
                !dynamic_cast<const ffssw::ntfs::NtfsSource *>(index->source.get()))
                return FFSSW_UNSUPPORTED;
            snapshot = index->snapshot;
            skipped = index->generation.skipped;
            cursor = ffssw::ntfs::decode_token(index->token);
        }
        if (!cursor)
            return FFSSW_STALE;
        auto bytes = ffssw::ntfs::encode_checkpoint(*snapshot, *cursor, skipped);
        auto result = ffssw::cache::write(*target, bytes);
        return result ? FFSSW_OK
               : result.error() == ffssw::cache::Error::unsafe_location
                   ? FFSSW_ACCESS_DENIED
                   : FFSSW_IO_ERROR;
    });
}
extern "C" ffssw_status
ffssw_restore_volume(ffssw_root selected, const uint16_t *p, size_t units,
                         ffssw_scan_cancel cancel, void *context,
                         ffssw_index **out, uint32_t *rebuilt) {
    if (out)
        *out = nullptr;
    if (rebuilt)
        *rebuilt = 0;
    if (!out || !rebuilt ||
        !ffssw::valid_root(selected, FFSSW_ROOT_DRIVE_LETTER))
        return FFSSW_INVALID_ARGUMENT;
    const auto drive = selected.value;
    return boundary([&]() -> ffssw_status {
        auto target = path(p, units);
        if (!target)
            return FFSSW_INVALID_ARGUMENT;
        wchar_t letter = wchar_t(drive >= 'a' ? drive - 'a' + 'A' : drive);
        std::wstring root;
        root += letter;
        root += L":\\";
        auto type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            return FFSSW_UNSUPPORTED;
        auto bytes = ffssw::cache::read(*target);
        if (!bytes && bytes.error() == ffssw::cache::Error::unsafe_location)
            return FFSSW_ACCESS_DENIED;
        auto io = std::make_shared<ffssw::ntfs::WindowsIo>();
        auto dirs = std::make_shared<ffssw::ntfs::WindowsDirectories>();
        auto result = ffssw::ntfs::restore(letter,
                                           bytes ? std::span<const std::byte>(*bytes)
                                                 : std::span<const std::byte>{},
                                           *io, *dirs, cancel, context);
        if (!result)
            return result.error().code == ffssw::ntfs::Code::cancelled
                       ? FFSSW_CANCELLED
                   : result.error().code == ffssw::ntfs::Code::access_denied
                       ? FFSSW_ACCESS_DENIED
                       : FFSSW_IO_ERROR;
        auto index =
            ffssw::ntfs::make_live_index(letter, result->view, io, dirs);
        index->generation.state = FFSSW_GENERATION_FRESH;
        *rebuilt = result->rebuilt;
        *out = index.release();
        return result->view.skipped ? FFSSW_PARTIAL : FFSSW_OK;
    });
}
