#include "windows/folder.h"
#include "windows/name_policy.h"
#include "windows/ntfs/inventory.h"
#include "core/handles.h"

#include <array>
#include <iostream>
#include <stdexcept>
#include <tuple>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

struct EmptyFolder final : folder::Source {
    folder::Listing list(const std::wstring&, ffssw_scan_cancel, void*) override { return {}; }
};

struct Folder final : folder::Source {
    folder::Listing list(const std::wstring& path, ffssw_scan_cancel, void*) override {
        if (path == L"root")
            return {{{u"directory", {42, 4}, EntryKind::directory}, {u"unknown", {42, 8}}}};
        return {{{u"file", {42, 7}, EntryKind::file}}};
    }
};

struct NtfsDirectories final : ntfs::DirectoryIo {
    std::expected<ObjectKey, ntfs::Error> identity(const std::wstring&) override {
        return ObjectKey{42, 5};
    }
    std::expected<ntfs::DirectoryPage, ntfs::Error> list(
        const std::wstring& path, ntfs::CancellationProbe, void*) override {
        if (path == L"root")
            return ntfs::DirectoryPage{{{u"directory", {42, 4}, EntryKind::directory},
                                        {u"unknown", {42, 8}}}};
        return ntfs::DirectoryPage{{{u"file", {42, 7}, EntryKind::file}}};
    }
};

static auto ordered(const Snapshot& snapshot) {
    std::vector<std::tuple<std::u16string, ObjectKey, EntryKind>> result;
    for (auto id : snapshot.ordered_ids()) {
        const auto size = copy_windows_path(snapshot, id, {})->required;
        std::vector<uint16_t> path(size);
        if (!copy_windows_path(snapshot, id, path)->copied)
            throw std::runtime_error("path copy failed");
        const auto& entry = snapshot.entries()[id];
        const auto kind = entry.kind;
        result.emplace_back(std::u16string(path.begin(), path.end() - 1), entry.identity, kind);
    }
    return result;
}

enum class MemoryError { read, catalogue, cancelled };
static MemoryError memory_error(CatalogError error) {
    return error == CatalogError::cancelled ? MemoryError::cancelled : MemoryError::catalogue;
}

static auto scan_memory(bool fail, ScanCancellation cancel = {}) {
    return build_catalogue([&](CatalogBuilder& builder) -> std::expected<void, MemoryError> {
        EntryId directory;
        {
            std::u16string scratch = u"directory";
            const std::array batch{BatchEntry{{42, 4}, scratch, EntryKind::directory},
                                   BatchEntry{{42, 8}, u"unknown"}};
            auto first = builder.append(root_id, batch, cancel);
            if (!first) return std::unexpected(memory_error(first.error()));
            directory = *first;
            scratch.assign(scratch.size(), u'?');
        }
        if (fail) return std::unexpected(MemoryError::read);
        std::u16string scratch = u"file";
        const std::array batch{BatchEntry{{42, 7}, scratch, EntryKind::file}};
        auto first = builder.append(directory, batch, cancel);
        if (!first) return std::unexpected(memory_error(first.error()));
        scratch.assign(scratch.size(), u'?');
        return {};
    }, cancel, memory_error);
}

int main() {
    EmptyFolder empty;
    int probes{};
    const auto cancel = [](void* context) { return int(++*static_cast<int*>(context) == 4); };
    std::shared_ptr<const Snapshot> snapshot;
    uint64_t skipped{};
    CHECK(folder::walk(L"root", empty, cancel, &probes, snapshot, skipped) == FFSSW_CANCELLED);
    CHECK(!snapshot);

    Folder folder_source;
    CHECK(folder::walk(L"root", folder_source, nullptr, nullptr, snapshot, skipped) == FFSSW_OK);
    CHECK(skipped == 0);
    NtfsDirectories directories;
    auto volume = ntfs::reconcile(L"root", {42, {}, {{4, 5, {}, 0, u"directory"},
                                                    {8, 5, {}, 0, u"unknown"},
                                                    {7, 4, {}, 0, u"file"}}}, directories);
    CHECK(volume && volume->skipped == 0);
    auto memory = scan_memory(false);
    CHECK(memory);
    const auto entries = ordered(**memory);
    CHECK(entries == ordered(*snapshot) && entries == ordered(*volume->snapshot));
    CHECK(entries.size() == 3);
    CHECK(std::get<0>(entries[0]) == u"directory" && std::get<2>(entries[0]) == EntryKind::directory);
    CHECK(std::get<0>(entries[1]) == u"directory\\file" && std::get<2>(entries[1]) == EntryKind::file);
    CHECK(std::get<0>(entries[2]) == u"unknown" && std::get<2>(entries[2]) == EntryKind::unknown);
    ffssw_index scan_only{*memory};
    CHECK(ffssw_refresh(&scan_only, nullptr, nullptr) == FFSSW_UNSUPPORTED);
    CHECK(scan_only.snapshot == *memory);
    auto failed = scan_memory(true);
    CHECK(!failed && failed.error() == MemoryError::read);
    CHECK(scan_only.snapshot == *memory && ordered(*scan_only.snapshot) == entries);
    probes = 2;
    auto stopped = scan_memory(false, {cancel, &probes});
    CHECK(!stopped && stopped.error() == MemoryError::cancelled);

    CatalogBuilder retry;
    const std::array mixed{BatchEntry{{42, 1}, u"discarded"},
                           BatchEntry{{42, 2}, u"invalid", static_cast<EntryKind>(8)}};
    auto rejected = retry.append(root_id, mixed, {});
    CHECK(!rejected && rejected.error() == CatalogError::invalid_kind);
    probes = 2;
    auto interrupted = retry.append(root_id, mixed, {cancel, &probes});
    CHECK(!interrupted && interrupted.error() == CatalogError::cancelled);
    auto retained = retry.append(root_id, std::span{mixed}.first(1), {});
    CHECK(retained == 1);
    auto retried = std::move(retry).freeze();
    CHECK(retried && retried->searchable_entries().size() == 1);
}
