#pragma once
#include "support/ntfs_pipe_io.h"
#include "windows/name_policy.h"
#include "windows/ntfs/journal.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
using namespace ffssw;
using namespace ffssw::ntfs;
#define CHECK(x)                                                               \
    do {                                                                       \
        if (!(x))                                                              \
            throw std::runtime_error("line " + std::to_string(__LINE__));      \
    } while (false)
template <class T>
void put(std::span<std::byte> bytes, size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}
struct Event {
    Record record;
    DWORD reason;
};
static size_t encode(std::span<std::byte> out, const Event &e) {
    auto size = (60 + e.record.name.size() * 2 + 7) & ~size_t{7};
    CHECK(out.size() >= size);
    std::fill_n(out.data(), size, std::byte{});
    put(out, 0, static_cast<uint32_t>(size));
    put(out, 4, uint16_t{2});
    put(out, 8, e.record.file);
    put(out, 16, e.record.parent);
    put(out, 24, e.record.usn.value);
    put(out, 40, e.reason);
    put(out, 52, e.record.attributes);
    put(out, 56, static_cast<uint16_t>(e.record.name.size() * 2));
    put(out, 58, uint16_t{60});
    std::memcpy(out.data() + 60, e.record.name.data(),
                e.record.name.size() * 2);
    return size;
}
struct Fixture : Io, DirectoryIo {
    std::map<std::wstring, DirectoryPage> pages;
    std::vector<Event> events;
    std::vector<Record> records;
    int enums{}, lists{}, closes{};
    uint64_t volume = 42, journal = 7;
    int64_t first = 0;
    bool stuck{}, fail{}, fail_enum{}, duplicate = true;
    bool churn{};
    std::function<void()> during;
    std::function<void()> after_read;
    std::expected<HANDLE, Error> open(wchar_t) override {
        return reinterpret_cast<HANDLE>(1);
    }
    void close(HANDLE) noexcept override { ++closes; }
    std::expected<ObjectKey, Error>
    identity(const std::wstring &path) override {
        auto slash = path.find_last_of(L'\\');
        if (slash != path.npos && slash + 1 < path.size()) {
            auto name = path.substr(slash + 1);
            if (name == L"A" || name == L"C")
                return ObjectKey{42, 10, 0};
            if (name == L"B")
                return ObjectKey{42, 11, 0};
        }
        return ObjectKey{42, 5, 0};
    }
    std::expected<DirectoryPage, Error> list(const std::wstring &path, CancellationProbe,
                                              void *) override {
        ++lists;
        auto result = pages[path];
        if (during) {
            auto callback = std::move(during);
            during = {};
            callback();
        }
        return result;
    }
    std::expected<size_t, Error> control(HANDLE, DWORD code,
                                         std::span<const std::byte> in,
                                         std::span<std::byte> out) override {
        if (code == FSCTL_QUERY_USN_JOURNAL) {
            if (churn)
                event(30, 10, u"new", USN_REASON_CLOSE);
            USN_JOURNAL_DATA_V0 value{};
            value.UsnJournalID = journal;
            value.FirstUsn = first;
            value.NextUsn = static_cast<USN>(events.size() * 100);
            std::memcpy(out.data(), &value, sizeof(value));
            return sizeof(value);
        }
        if (code == FSCTL_GET_NTFS_VOLUME_DATA) {
            NTFS_VOLUME_DATA_BUFFER value{};
            value.VolumeSerialNumber.QuadPart = static_cast<LONGLONG>(volume);
            std::memcpy(out.data(), &value, sizeof(value));
            return sizeof(value);
        }
        if (code == FSCTL_ENUM_USN_DATA) {
            ++enums;
            if (fail_enum)
                return std::unexpected(Error{Code::io, ERROR_ACCESS_DENIED});
            MFT_ENUM_DATA_V0 request{};
            std::memcpy(&request, in.data(), sizeof(request));
            if (request.StartFileReferenceNumber)
                return std::unexpected(Error{Code::end});
            put(out, 0, uint64_t{999});
            size_t size = 8;
            for (const auto &record : records)
                size += encode(out.subspan(size), {record, 0});
            return size;
        }
        CHECK(code == FSCTL_READ_USN_JOURNAL);
        if (fail)
            return std::unexpected(Error{Code::io, ERROR_ACCESS_DENIED});
        READ_USN_JOURNAL_DATA_V0 request{};
        std::memcpy(&request, in.data(), sizeof(request));
        auto index = static_cast<size_t>(request.StartUsn / 100);
        CHECK(index < events.size());
        put(out, 0, stuck ? request.StartUsn : request.StartUsn + 100);
        auto size = 8 + encode(out.subspan(8), events[index]);
        if (duplicate)
            size += encode(out.subspan(size), events[index]);
        if (after_read) {
            auto callback = std::exchange(after_read, {});
            callback();
        }
        return size;
    }
    void event(uint64_t file, uint64_t parent, std::u16string name,
               DWORD reason, DWORD attributes = 0) {
        events.push_back({{file,
                           parent,
                           {static_cast<int64_t>(events.size() * 100)},
                           attributes,
                           std::move(name)},
                          reason});
    }
};
static std::map<std::u16string, ObjectKey> manifest(const Snapshot &s) {
    std::map<std::u16string, ObjectKey> result;
    for (auto id : s.ordered_ids()) {
        auto size = copy_windows_path(s, id, {});
        CHECK(size);
        std::vector<uint16_t> path(size->required);
        CHECK(copy_windows_path(s, id, path));
        result.emplace(std::u16string(path.begin(), path.end() - 1),
                       s.entries()[id].identity);
    }
    return result;
}
