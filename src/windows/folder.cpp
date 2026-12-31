#include "folder.h"
#include "core/handles.h"
#define WIN32_LEAN_AND_MEAN
#include "entry_metadata.h"
#include <algorithm>
#include <new>

namespace ffssw::folder {
namespace {
bool stopped(ffssw_scan_cancel cancel, void* context) { return cancel && cancel(context); }
std::wstring child_path(const std::wstring& parent, std::wstring_view name) {
    return parent + (parent.back() == L'\\' ? L"" : L"\\") + std::wstring(name);
}
struct NativeSource final : Source {
    Listing list(const std::wstring& path, ffssw_scan_cancel cancel, void* context) override {
        Listing result;
        // Recheck before opening each directory, including queued descendants.
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) { result.failed = true; return result; }
        WIN32_FIND_DATAW data{};
        const auto pattern = child_path(path, L"*");
        auto handle = windows::own_search(FindFirstFileW(pattern.c_str(), &data));
        if (!handle) {
            result.failed = GetLastError() != ERROR_FILE_NOT_FOUND;
            return result;
        }
        for (;;) {
            if (stopped(cancel, context)) { result.cancelled = true; return result; }
            std::wstring_view name(data.cFileName);
            if (name != L"." && name != L"..") {
                Item item;
                for (auto unit : name) item.name.push_back(static_cast<char16_t>(unit));
                // Open the entry itself, never a reparse target, to preserve hard-link identity.
                const auto entry_path = child_path(path, name);
                BY_HANDLE_FILE_INFORMATION info{};
                bool valid;
                {
                    auto file = windows::own_file(CreateFileW(entry_path.c_str(), 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                    valid = file && GetFileInformationByHandle(file.get(), &info);
                }
                if (valid) {
                    item.kind = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY
                        ? EntryKind::directory : EntryKind::file;
                    item.reparse = (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                    item.metadata = windows::entry_metadata(info);
                    item.identity = {info.dwVolumeSerialNumber,
                        (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow, 0};
                    result.items.push_back(std::move(item));
                } else ++result.skipped;
            }
            if (!FindNextFileW(handle.get(), &data)) {
                if (GetLastError() != ERROR_NO_MORE_FILES) result.failed = true;
                return result;
            }
        }
    }
};
ffssw_status status(CatalogError error) {
    return error == CatalogError::cancelled ? FFSSW_CANCELLED : FFSSW_INTERNAL_ERROR;
}
std::expected<void, ffssw_status> scan(const std::wstring& root, Source& source,
    CatalogBuilder& builder, ScanCancellation cancel, uint64_t& skipped) {
    struct Pending { std::wstring path; EntryId parent; };
    std::vector<Pending> pending{{root, root_id}};
    std::vector<BatchEntry> batch;
    bool first = true;
    while (!pending.empty()) {
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        auto current = std::move(pending.back()); pending.pop_back();
        auto listing = source.list(current.path, cancel.probe, cancel.context);
        if (listing.cancelled || cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        if (listing.failed) {
            if (first) return std::unexpected(FFSSW_IO_ERROR);
            ++skipped;
        }
        first = false;
        skipped += listing.skipped;
        batch.clear();
        for (const auto& item : listing.items) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            batch.push_back({item.identity, item.name, item.kind, item.metadata});
        }
        auto first_id = builder.append(current.parent, batch, cancel);
        if (!first_id) return std::unexpected(status(first_id.error()));
        for (size_t offset = 0; offset < listing.items.size(); ++offset) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            const auto& item = listing.items[offset];
            if (item.kind != EntryKind::directory) continue;
            if (item.reparse) { ++skipped; continue; }
            std::wstring name(item.name.begin(), item.name.end());
            pending.push_back({child_path(current.path, name), *first_id + static_cast<EntryId>(offset)});
        }
    }
    return {};
}
}
ffssw_status walk(const std::wstring& root, Source& source, ffssw_scan_cancel cancel,
    void* context, std::shared_ptr<const Snapshot>& out, uint64_t& skipped) {
    out.reset(); skipped = 0;
    const ScanCancellation stop{cancel, context};
    auto snapshot = build_catalogue([&](CatalogBuilder& builder) {
        return scan(root, source, builder, stop, skipped);
    }, stop, status);
    if (!snapshot) return snapshot.error();
    out = std::move(*snapshot);
    return skipped ? FFSSW_PARTIAL : FFSSW_OK;
}
}
extern "C" ffssw_status ffssw_open_folder(const uint16_t* root, size_t units,
    ffssw_scan_cancel cancel, void* context, ffssw_index** out, uint64_t* skipped) {
    if (out) *out = nullptr;
    if (skipped) *skipped = 0;
    if (!out || !skipped || !root || units < 3 || units >= 32767) return FFSSW_INVALID_ARGUMENT;
    try {
        std::wstring path; path.reserve(units);
        for (size_t i = 0; i < units; ++i) {
            if (!root[i]) return FFSSW_INVALID_ARGUMENT;
            path.push_back(wchar_t(root[i]));
        }
        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (!((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
            path[1] != L':' || path[2] != L'\\' || path.find(L':', 2) != path.npos)
            return FFSSW_INVALID_ARGUMENT;
        // Resolve dot components before adding the extended path prefix.
        DWORD count = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (!count || count >= 32767) return FFSSW_INVALID_ARGUMENT;
        std::wstring full(count, L'\0');
        DWORD length = GetFullPathNameW(path.c_str(), count, full.data(), nullptr);
        if (!length || length >= count) return FFSSW_IO_ERROR;
        full.resize(length);
        const auto drive = full.substr(0, 3);
        const auto drive_type = GetDriveTypeW(drive.c_str());
        if (drive_type == DRIVE_REMOTE || drive_type == DRIVE_UNKNOWN || drive_type == DRIVE_NO_ROOT_DIR)
            return FFSSW_INVALID_ARGUMENT;
        while (full.size() > 3 && full.back() == L'\\') full.pop_back();
        path = L"\\\\?\\" + full;
        auto index = std::make_unique<ffssw_index>();
        ffssw::folder::NativeSource source;
        auto status = ffssw::folder::walk(path, source, cancel, context, index->snapshot, *skipped);
        if (status == FFSSW_OK || status == FFSSW_PARTIAL) {
            index->generation.skipped = *skipped;
            *out = index.release();
        }
        return status;
    } catch (const std::bad_alloc&) { return FFSSW_OUT_OF_MEMORY; }
    catch (...) { return FFSSW_INTERNAL_ERROR; }
}
