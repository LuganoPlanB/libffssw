#include "folder.h"
#include "core/handles.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <new>

namespace winsearch::folder {
namespace {
bool stopped(winsearch_scan_cancel cancel, void* context) { return cancel && cancel(context); }
std::wstring child_path(const std::wstring& parent, std::wstring_view name) {
    return parent + (parent.back() == L'\\' ? L"" : L"\\") + std::wstring(name);
}
struct FindHandle {
    HANDLE value;
    ~FindHandle() { if (value != INVALID_HANDLE_VALUE) FindClose(value); }
    FindHandle(const FindHandle&) = delete;
    FindHandle& operator=(const FindHandle&) = delete;
    explicit FindHandle(HANDLE h) : value(h) {}
};
struct NativeSource final : Source {
    Listing list(const std::wstring& path, winsearch_scan_cancel cancel, void* context) override {
        Listing result;
        // Recheck before opening each directory, including queued descendants.
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) { result.failed = true; return result; }
        WIN32_FIND_DATAW data{};
        const auto pattern = child_path(path, L"*");
        FindHandle handle(FindFirstFileW(pattern.c_str(), &data));
        if (handle.value == INVALID_HANDLE_VALUE) {
            result.failed = GetLastError() != ERROR_FILE_NOT_FOUND;
            return result;
        }
        for (;;) {
            if (stopped(cancel, context)) { result.cancelled = true; return result; }
            std::wstring_view name(data.cFileName);
            if (name != L"." && name != L"..") {
                Item item;
                for (auto unit : name) item.name.push_back(static_cast<char16_t>(unit));
                item.directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                item.reparse = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                // Open the entry itself, never a reparse target, to preserve hard-link identity.
                const auto entry_path = child_path(path, name);
                HANDLE file = CreateFileW(entry_path.c_str(), 0,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                BY_HANDLE_FILE_INFORMATION info{};
                const bool valid = file != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &info);
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                if (valid) {
                    item.identity = {info.dwVolumeSerialNumber,
                        (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow, 0};
                    result.items.push_back(std::move(item));
                } else ++result.skipped;
            }
            if (!FindNextFileW(handle.value, &data)) {
                if (GetLastError() != ERROR_NO_MORE_FILES) result.failed = true;
                return result;
            }
        }
    }
};
}
winsearch_status walk(const std::wstring& root, Source& source, winsearch_scan_cancel cancel,
    void* context, std::shared_ptr<const Snapshot>& out, uint64_t& skipped) {
    out.reset(); skipped = 0;
    CatalogBuilder builder;
    struct Pending { std::wstring path; EntryId parent; };
    std::vector<Pending> pending{{root, root_id}};
    bool first = true;
    while (!pending.empty()) {
        if (stopped(cancel, context)) return WINSEARCH_CANCELLED;
        auto current = std::move(pending.back()); pending.pop_back();
        auto listing = source.list(current.path, cancel, context);
        if (listing.cancelled) return WINSEARCH_CANCELLED;
        if (stopped(cancel, context)) return WINSEARCH_CANCELLED;
        if (listing.failed) {
            if (first) return WINSEARCH_IO_ERROR;
            ++skipped;
        }
        first = false;
        skipped += listing.skipped;
        for (const auto& item : listing.items) {
            if (stopped(cancel, context)) return WINSEARCH_CANCELLED;
            auto id = builder.add(current.parent, item.identity, item.name);
            if (!id) return WINSEARCH_INTERNAL_ERROR;
            if (item.directory && item.reparse) ++skipped;
            if (item.directory && !item.reparse) {
                std::wstring name; for (auto unit : item.name) name.push_back(wchar_t(unit));
                pending.push_back({child_path(current.path, name), *id});
            }
        }
    }
    if (stopped(cancel, context)) return WINSEARCH_CANCELLED;
    auto snapshot = std::move(builder).freeze();
    if (!snapshot) return WINSEARCH_INTERNAL_ERROR;
    out = std::make_shared<const Snapshot>(std::move(*snapshot));
    return skipped ? WINSEARCH_PARTIAL : WINSEARCH_OK;
}
}
extern "C" winsearch_status winsearch_open_folder(const uint16_t* root, size_t units,
    winsearch_scan_cancel cancel, void* context, winsearch_index** out, uint64_t* skipped) {
    if (out) *out = nullptr;
    if (skipped) *skipped = 0;
    if (!out || !skipped || !root || units < 3 || units >= 32767) return WINSEARCH_INVALID_ARGUMENT;
    try {
        std::wstring path; path.reserve(units);
        for (size_t i = 0; i < units; ++i) {
            if (!root[i]) return WINSEARCH_INVALID_ARGUMENT;
            path.push_back(wchar_t(root[i]));
        }
        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (!((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
            path[1] != L':' || path[2] != L'\\' || path.find(L':', 2) != path.npos)
            return WINSEARCH_INVALID_ARGUMENT;
        // Resolve dot components before adding the extended path prefix.
        DWORD count = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (!count || count >= 32767) return WINSEARCH_INVALID_ARGUMENT;
        std::wstring full(count, L'\0');
        DWORD length = GetFullPathNameW(path.c_str(), count, full.data(), nullptr);
        if (!length || length >= count) return WINSEARCH_IO_ERROR;
        full.resize(length);
        const auto drive = full.substr(0, 3);
        const auto drive_type = GetDriveTypeW(drive.c_str());
        if (drive_type == DRIVE_REMOTE || drive_type == DRIVE_UNKNOWN || drive_type == DRIVE_NO_ROOT_DIR)
            return WINSEARCH_INVALID_ARGUMENT;
        while (full.size() > 3 && full.back() == L'\\') full.pop_back();
        path = L"\\\\?\\" + full;
        auto index = std::make_unique<winsearch_index>();
        winsearch::folder::NativeSource source;
        auto status = winsearch::folder::walk(path, source, cancel, context, index->snapshot, *skipped);
        if (status == WINSEARCH_OK || status == WINSEARCH_PARTIAL) *out = index.release();
        return status;
    } catch (const std::bad_alloc&) { return WINSEARCH_OUT_OF_MEMORY; }
    catch (...) { return WINSEARCH_INTERNAL_ERROR; }
}
