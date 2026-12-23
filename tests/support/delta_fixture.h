#pragma once

#include "abi_query.h"
#include "support/journal_fixture.h"
#include "windows/ntfs/publication.h"

namespace ffssw::test_delta {
inline const std::wstring root = L"\\\\?\\D:\\";

struct Volume : Fixture {
    std::map<std::wstring, ObjectKey> identities{{root, {42, 5, 0}}};

    std::expected<ObjectKey, Error> identity(const std::wstring& path) override {
        const auto found = identities.find(path);
        if (found == identities.end()) return std::unexpected(Error{Code::unsupported});
        return found->second;
    }

    std::expected<DirectoryPage, Error> list(const std::wstring& path,
                                             CancellationProbe cancel, void* context) override {
        if (cancel && cancel(context)) return std::unexpected(Error{Code::cancelled});
        CHECK(pages.contains(path));
        return Fixture::list(path, cancel, context);
    }

    std::expected<size_t, Error> control(HANDLE handle, DWORD code,
                                        std::span<const std::byte> in,
                                        std::span<std::byte> out) override {
        if (code == FSCTL_ENUM_USN_DATA) {
            ++enums;
            MFT_ENUM_DATA_V0 request{};
            std::memcpy(&request, in.data(), sizeof(request));
            auto next = static_cast<size_t>(request.StartFileReferenceNumber);
            if (next == records.size()) return std::unexpected(Error{Code::end});
            const auto end = std::min(next + 256, records.size());
            size_t size = sizeof(uint64_t);
            while (next < end) size += encode(out.subspan(size), {records[next++], 0});
            put(out, 0, static_cast<uint64_t>(next));
            return size;
        }
        if (code == FSCTL_READ_USN_JOURNAL) {
            READ_USN_JOURNAL_DATA_V0 request{};
            std::memcpy(&request, in.data(), sizeof(request));
            auto next = static_cast<size_t>(request.StartUsn / 100);
            CHECK(next < events.size());
            const auto end = std::min(next + 256, events.size());
            size_t size = sizeof(int64_t);
            while (next < end) size += encode(out.subspan(size), events[next++]);
            put(out, 0, static_cast<int64_t>(next * 100));
            return size;
        }
        return Fixture::control(handle, code, in, out);
    }

    void add(const std::wstring& parent_path, uint64_t parent, uint64_t id,
             std::u16string name, EntryKind kind = EntryKind::file) {
        const ObjectKey object{volume, id, 0};
        pages[parent_path].entries.push_back({name, object, kind});
        if (kind == EntryKind::directory) {
            auto path = parent_path;
            if (path.back() != L'\\') path += L'\\';
            path.append(name.begin(), name.end());
            identities.emplace(path, object);
            pages.try_emplace(path);
        }
        const uint32_t attributes = kind == EntryKind::directory ? FILE_ATTRIBUTE_DIRECTORY : 0;
        records.push_back({id, parent, {}, attributes, std::move(name)});
    }
};

using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;

inline Query query(ffssw_index& index, std::u16string_view term = {}) {
    ffssw_query* raw{};
    CHECK(ffssw_query_create(&index, reinterpret_cast<const uint16_t*>(term.data()),
                             term.size(), FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    return Query(raw, ffssw_query_release);
}

inline ffssw_generation generation(ffssw_index& index) {
    ffssw_generation result{};
    CHECK(ffssw_get_generation(&index, &result) == FFSSW_OK);
    return result;
}
}
