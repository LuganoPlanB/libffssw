#include "inventory.h"
#include "root.h"
#include "core/handles.h"
#include "windows/entry_metadata.h"
#include "publication.h"
#include <cstring>
#include <map>
#include <set>
#include <tuple>
namespace ffssw::ntfs {
namespace {
bool valid_name(std::u16string_view name) {
    return !name.empty() && name != u"." && name != u".." &&
           name.find_first_of(u"\\/:") == name.npos &&
           name.find(u'\0') == name.npos;
}
std::wstring child(const std::wstring &path, std::u16string_view name) {
    std::wstring result = path;
    if (result.back() != L'\\')
        result += L'\\';
    for (auto unit : name)
        result += static_cast<wchar_t>(unit);
    return result;
}
Error scan_error(CatalogError error) {
    return {error == CatalogError::cancelled ? Code::cancelled : Code::malformed};
}
auto open_entry(const std::wstring &path) {
    return windows::own_file(CreateFileW(
        path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}
std::expected<ObjectKey, Error> identity_from_handle(HANDLE handle) {
    FILE_ID_INFO info{};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &info,
                                      sizeof(info)))
        return std::unexpected(Error{Code::io, GetLastError()});
    ObjectKey id{info.VolumeSerialNumber};
    std::memcpy(&id.low, info.FileId.Identifier, 8);
    std::memcpy(&id.high, info.FileId.Identifier + 8, 8);
    return id;
}
} // namespace
std::expected<ObjectKey, Error>
WindowsDirectories::identity(const std::wstring &path) {
    auto handle = open_entry(path);
    if (!handle)
        return std::unexpected(Error{Code::io, GetLastError()});
    return identity_from_handle(handle.get());
}
std::expected<DirectoryPage, Error>
WindowsDirectories::list(const std::wstring &path, CancellationProbe cancel, void *context) {
    const auto cancelled = [cancel, context] { return cancel && cancel(context); };
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    DirectoryPage page;
    auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        page.failed = true;
        return page;
    }
    WIN32_FIND_DATAW data{};
    auto pattern = path + (path.back() == L'\\' ? L"*" : L"\\*");
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    auto handle = windows::own_search(FindFirstFileW(pattern.c_str(), &data));
    if (!handle) {
        page.failed = GetLastError() != ERROR_FILE_NOT_FOUND;
        return page;
    }
    for (;;) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        std::wstring_view name(data.cFileName);
        if (name != L"." && name != L"..") {
            std::u16string units;
            for (auto u : name)
                units += static_cast<char16_t>(u);
            auto entry = open_entry(child(path, units));
            if (!entry) {
                ++page.skipped;
            } else if (auto id = identity_from_handle(entry.get())) {
                BY_HANDLE_FILE_INFORMATION info{};
                const bool observed = GetFileInformationByHandle(entry.get(), &info) != 0;
                const auto attributes = observed ? info.dwFileAttributes : data.dwFileAttributes;
                page.entries.push_back(
                    {std::move(units), *id,
                     attributes & FILE_ATTRIBUTE_DIRECTORY ? EntryKind::directory : EntryKind::file,
                     (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0,
                     observed ? windows::entry_metadata(info) : EntryMetadata{}});
            } else {
                ++page.skipped;
            }
        }
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (!FindNextFileW(handle.get(), &data)) {
            page.failed = GetLastError() != ERROR_NO_MORE_FILES;
            break;
        }
    }
    return page;
}
std::expected<VolumeSnapshot, Error> reconcile(const std::wstring &root,
                                               Inventory inventory,
                                               DirectoryIo &directories,
                                               ffssw_scan_cancel cancel,
                                               void *context) {
    const auto cancelled = [cancel, context] { return cancel && cancel(context); };
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    auto root_identity = directories.identity(root);
    if (!root_identity)
        return std::unexpected(root_identity.error());
    if (root_identity->scope != inventory.volume || root_identity->high)
        return std::unexpected(Error{Code::malformed});
    // Full references retain NTFS sequence numbers. No truncation to MFT slot
    // numbers.
    std::map<uint64_t, const Record *> objects;
    for (const auto &record : inventory.records) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (!objects.emplace(record.file, &record).second)
            return std::unexpected(Error{Code::malformed});
    }
    VolumeSnapshot output;
    output.journal = inventory.journal;
    output.volume = inventory.volume;
    // Second pass resolves primary names only after every full parent reference
    // exists. Directory evidence below both checks these paths and supplies
    // additional hard links.
    std::set<uint64_t> primary{root_identity->low};
    std::set<uint64_t> unresolved;
    for (const auto &[id, record] : objects) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        std::vector<uint64_t> chain;
        std::set<uint64_t> active;
        auto cursor = id;
        while (!primary.contains(cursor) && !unresolved.contains(cursor)) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            auto object = objects.find(cursor);
            if (object == objects.end() || !active.insert(cursor).second ||
                !valid_name(object->second->name))
                break;
            chain.push_back(cursor);
            cursor = object->second->parent;
        }
        if (!primary.contains(cursor)) {
            unresolved.insert(chain.begin(), chain.end());
            unresolved.insert(id);
            continue;
        }
        while (!chain.empty()) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            auto next = chain.back();
            chain.pop_back();
            primary.insert(next);
        }
    }
    output.skipped += unresolved.size();
    const ScanCancellation stop{cancel, context};
    auto snapshot = build_catalogue([&](CatalogBuilder &builder) -> std::expected<void, Error> {
        struct Pending {
            std::wstring path;
            size_t entry;
            uint64_t file;
        };
        std::vector<Pending> pending{{root, root_id, root_identity->low}};
        std::set<uint64_t> matched_primary{root_identity->low};
        std::set<uint64_t> visited{root_identity->low};
        std::vector<BatchEntry> batch;
        while (!pending.empty()) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            auto current = std::move(pending.back());
            pending.pop_back();
            auto page = directories.list(current.path, cancel, context);
            if (!page)
                return std::unexpected(page.error());
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            output.skipped += page->skipped;
            if (page->failed)
                ++output.skipped;
            std::set<std::u16string_view> names;
            batch.clear();
            const auto first_pending = pending.size();
            for (const auto &item : page->entries) {
                if (cancelled())
                    return std::unexpected(Error{Code::cancelled});
                if (!valid_name(item.name) || !names.insert(item.name).second)
                    return std::unexpected(Error{Code::malformed});
                if (item.identity.scope != inventory.volume ||
                    item.identity.high || !objects.contains(item.identity.low)) {
                    ++output.skipped;
                    continue;
                }
                const auto offset = batch.size();
                batch.push_back({item.identity, item.name, item.kind, item.metadata});
                const auto &original = *objects.at(item.identity.low);
                if (original.parent == current.file && original.name == item.name)
                    matched_primary.insert(item.identity.low);
                if (item.kind == EntryKind::directory) {
                    if (item.reparse || !visited.insert(item.identity.low).second)
                        ++output.skipped;
                    else
                        pending.push_back({child(current.path, item.name), offset, item.identity.low});
                }
            }
            auto first_id = builder.append(static_cast<EntryId>(current.entry), batch, stop);
            if (!first_id)
                return std::unexpected(scan_error(first_id.error()));
            // Convert directory offsets in this batch to catalogue IDs.
            for (auto i = first_pending; i < pending.size(); ++i)
                pending[i].entry += *first_id;
        }
        for (const auto id : primary) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            if (!matched_primary.contains(id))
                ++output.skipped;
        }
        return {};
    }, stop, scan_error);
    if (!snapshot)
        return std::unexpected(snapshot.error());
    output.snapshot = std::move(*snapshot);
    return output;
}
std::expected<VolumeSnapshot, Error> open_volume(wchar_t drive, Io &io,
                                                 DirectoryIo &directories,
                                                 ffssw_scan_cancel cancel,
                                                 void *context) {
    if (drive >= L'a' && drive <= L'z')
        drive -= L'a' - L'A';
    auto inventory = enumerate(drive, io, cancel, context);
    if (!inventory)
        return std::unexpected(inventory.error());
    std::wstring root = L"\\\\?\\";
    root += drive;
    root += L":\\";
    return reconcile(root, std::move(*inventory), directories, cancel, context);
}
} // namespace ffssw::ntfs
extern "C" ffssw_status
ffssw_open_volume(ffssw_root selected, ffssw_scan_cancel cancel,
                      void *context, ffssw_index **out, uint64_t *skipped,
                      ffssw_volume_cursor *cursor) {
    if (out)
        *out = nullptr;
    if (skipped)
        *skipped = 0;
    if (cursor)
        *cursor = {};
    if (!out || !skipped || !cursor ||
        !ffssw::valid_root(selected, FFSSW_ROOT_DRIVE_LETTER))
        return FFSSW_INVALID_ARGUMENT;
    const auto drive = selected.value;
    try {
        std::wstring root;
        root += static_cast<wchar_t>(drive);
        root += L":\\";
        auto type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            return FFSSW_UNSUPPORTED;
        auto io = std::make_shared<ffssw::ntfs::WindowsIo>();
        auto directories =
            std::make_shared<ffssw::ntfs::WindowsDirectories>();
        auto result = ffssw::ntfs::open_volume(
            static_cast<wchar_t>(drive), *io, *directories, cancel, context);
        if (!result) {
            switch (result.error().code) {
            case ffssw::ntfs::Code::access_denied:
                return FFSSW_ACCESS_DENIED;
            case ffssw::ntfs::Code::unsupported:
                return FFSSW_UNSUPPORTED;
            case ffssw::ntfs::Code::cancelled:
                return FFSSW_CANCELLED;
            default:
                return FFSSW_IO_ERROR;
            }
        }
        auto index = ffssw::ntfs::make_live_index(
            static_cast<wchar_t>(drive), *result, io, directories);
        if (cancel && cancel(context))
            return FFSSW_CANCELLED;
        *skipped = result->skipped;
        *cursor = {result->volume, result->journal.id,
                   result->journal.next.value};
        *out = index.release();
        return *skipped ? FFSSW_PARTIAL : FFSSW_OK;
    } catch (const std::bad_alloc &) {
        return FFSSW_OUT_OF_MEMORY;
    } catch (...) {
        return FFSSW_INTERNAL_ERROR;
    }
}
