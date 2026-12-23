#include "support/ntfs_pipe_io.h"
#include "support/live_fixture.h"
#include "windows/name_policy.h"
#include "windows/ntfs/inventory.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::ntfs;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            throw std::runtime_error("check line " + std::to_string(__LINE__));                    \
    } while (false)
static std::map<std::u16string, ObjectKey> paths(
    const Snapshot &snapshot, EntryId subtree = root_id,
    const std::map<std::u16string, EntryKind> *expected_kinds = nullptr) {
    std::map<std::u16string, ObjectKey> result;
    for (auto id : snapshot.ordered_ids()) {
        auto parent = snapshot.entries()[id].parent;
        while (parent != root_id && parent != subtree)
            parent = snapshot.entries()[parent].parent;
        if (parent != subtree) continue;
        auto size = copy_windows_path(snapshot, id, {});
        CHECK(size);
        std::vector<uint16_t> buffer(size->required);
        CHECK(copy_windows_path(snapshot, id, buffer));
        std::u16string path(buffer.begin(), buffer.end() - 1);
        if (expected_kinds) {
            const auto kind = expected_kinds->find(path);
            if (kind != expected_kinds->end())
                CHECK(snapshot.entries()[id].kind == kind->second);
        }
        result.emplace(std::move(path), snapshot.entries()[id].identity);
    }
    return result;
}
struct FakeDirectories : DirectoryIo {
    std::map<std::wstring, DirectoryPage> pages;
    ObjectKey root{42, 5, 0};
    std::expected<ObjectKey, Error> identity(const std::wstring &) override { return root; }
    std::expected<DirectoryPage, Error> list(const std::wstring &path, CancellationProbe,
                                              void *) override {
        auto i = pages.find(path);
        return i == pages.end() ? DirectoryPage{{}, 0, true} : i->second;
    }
};
struct UnsupportedVolume : Io {
    int controls{}, closed{};
    std::expected<HANDLE, Error> open(wchar_t) override { return reinterpret_cast<HANDLE>(1); }
    void close(HANDLE) noexcept override { ++closed; }
    std::expected<size_t, Error> control(HANDLE, DWORD code, std::span<const std::byte>,
                                         std::span<std::byte>) override {
        ++controls;
        CHECK(code == FSCTL_GET_NTFS_VOLUME_DATA);
        return std::unexpected(Error{Code::unsupported, ERROR_INVALID_FUNCTION});
    }
};
static int synthetic() {
    Inventory inventory{42,
                        {7, {0}, {20}, {0}},
                        {{10, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"A"},
                         {11, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"B"},
                         {0x1234000000000014, 10, {}, 0, u"x"}}};
    FakeDirectories source;
    UnsupportedVolume unsupported_volume;
    auto volume_result = open_volume(L'D', unsupported_volume, source);
    CHECK(!volume_result && volume_result.error().code == Code::unsupported &&
          unsupported_volume.controls == 1 && unsupported_volume.closed == 1);
    source.pages[L"root"] = {{{u"A", {42, 10, 0}, EntryKind::directory, false}, {u"B", {42, 11, 0}, EntryKind::directory, false}}};
    source.pages[L"root\\A"] = {{{u"x", {42, 0x1234000000000014, 0}, EntryKind::file, false}}};
    source.pages[L"root\\B"] = {{{u"y", {42, 0x1234000000000014, 0}, EntryKind::file, false}}};
    auto result = reconcile(L"root", inventory, source);
    CHECK(result && !result->skipped && result->journal.next.value == 20);
    auto manifest = paths(*result->snapshot);
    CHECK(manifest.size() == 4 && manifest.at(u"A\\x") == manifest.at(u"B\\y"));
    auto orphan = inventory;
    orphan.records.back().parent = 999;
    auto incomplete = reconcile(L"root", orphan, source);
    CHECK(incomplete && incomplete->skipped);
    auto cycle = inventory;
    cycle.records[0].parent = 11;
    cycle.records[1].parent = 10;
    auto cyclic = reconcile(L"root", cycle, source);
    CHECK(cyclic && cyclic->skipped);
    auto renamed = inventory;
    renamed.records.back().name = u"stale";
    auto conflict = reconcile(L"root", renamed, source);
    CHECK(conflict && conflict->skipped && paths(*conflict->snapshot).contains(u"A\\x"));
    auto reused = inventory;
    reused.records.back().file = 20;
    auto mismatch = reconcile(L"root", reused, source);
    CHECK(mismatch && mismatch->skipped && paths(*mismatch->snapshot).size() == 2);
    auto denied = source;
    denied.pages.erase(L"root\\A");
    auto denied_result = reconcile(L"root", inventory, denied);
    CHECK(denied_result && denied_result->skipped);
    auto invalid = source;
    invalid.pages[L"root"].entries[0].name = u"..";
    CHECK(!reconcile(L"root", inventory, invalid));
    auto foreign = source;
    foreign.root.scope = 99;
    CHECK(!reconcile(L"root", inventory, foreign));
    auto duplicate = inventory;
    duplicate.records.push_back(duplicate.records.back());
    CHECK(!reconcile(L"root", duplicate, source));
    auto cancelled = reconcile(L"root", inventory, source, [](void *) { return 1; });
    CHECK(!cancelled && cancelled.error().code == Code::cancelled);
    test_pipe::PipeIo pipe;
    CHECK(!pipe.open(L'C'));
    auto unsupported = pipe.control(nullptr, FSCTL_CREATE_USN_JOURNAL, {}, {});
    CHECK(!unsupported && unsupported.error().code == Code::unsupported);
    ffssw_index *index = reinterpret_cast<ffssw_index *>(1);
    uint64_t skipped{};
    ffssw_volume_cursor cursor{};
    CHECK(ffssw_open_volume(ffssw_root_drive_letter('?'), nullptr, nullptr, &index, &skipped, &cursor) ==
              FFSSW_INVALID_ARGUMENT &&
          !index);
    return 0;
}
static int blocked(const char *reason, DWORD error = ERROR_SUCCESS) {
    std::cerr << "BLOCKED: " << reason << " (Windows error " << error << ")\n";
    return 2;
}

static int preflight(Io &io) {
    auto volume = volume_serial(io, nullptr);
    if (!volume)
        return blocked("read-only NTFS reader unavailable", volume.error().native);
    USN_JOURNAL_DATA_V0 journal{};
    const auto count = io.control(nullptr, FSCTL_QUERY_USN_JOURNAL, {},
                                  std::as_writable_bytes(std::span{&journal, 1}));
    if (!count || *count != sizeof(journal) || !journal.UsnJournalID ||
        journal.FirstUsn < 0 || journal.FirstUsn > journal.NextUsn)
        return blocked("existing USN journal unavailable", count ? 0 : count.error().native);
    if (!test::live_requested() || !test::live_root_is_directory())
        return blocked("authorize D: and provision the separate disposable fixture directory");
    WindowsDirectories directories;
    const auto root_id = directories.identity(test::live_fixture_root);
    if (!root_id || root_id->scope != *volume)
        return blocked("fixture directory volume does not match the NTFS reader");
    try {
        test::LiveFixture probe{L"preflight"};
        auto file = probe.path / L"write-probe";
        std::ofstream output(file);
        output << "fixture";
        output.close();
        if (!output || !fs::remove(file))
            return blocked("fixture directory write probe failed");
    } catch (const std::exception &) {
        return blocked("fixture directory write probe failed");
    }
    std::cout << "Live NTFS preflight passed\n";
    return 0;
}

struct MissingReader : Io {
    std::expected<HANDLE, Error> open(wchar_t) override {
        return std::unexpected(Error{Code::io, ERROR_FILE_NOT_FOUND});
    }
    void close(HANDLE) noexcept override {}
    std::expected<size_t, Error> control(HANDLE, DWORD code, std::span<const std::byte>,
                                        std::span<std::byte>) override {
        CHECK(code == FSCTL_GET_NTFS_VOLUME_DATA);
        return std::unexpected(Error{Code::io, ERROR_FILE_NOT_FOUND});
    }
};

static int live(bool pipe_mode, bool benchmark = false) {
    if (!test::live_requested()) {
        std::cout
            << "SKIP: explicitly set FFSSW_TEST_NTFS_DRIVE=D for designated disposable NTFS\n";
        return 77;
    }
    WindowsDirectories directories;
    WindowsIo direct;
    test_pipe::PipeIo pipe;
    Io &io = pipe_mode ? static_cast<Io &>(pipe) : static_cast<Io &>(direct);
    test::LiveFixture owned{L"inventory"};
    const auto &fixture = owned.path;
    CHECK(fs::create_directories(fixture / L"A" / L"deep" / L"tree"));
    CHECK(fs::create_directory(fixture / L"B"));
    {
        std::ofstream file(fixture / L"A" / L"x.txt");
        file << "fixture";
        CHECK(file.good());
    }
    CHECK(CreateHardLinkW((fixture / L"B" / L"y.txt").c_str(), (fixture / L"A" / L"x.txt").c_str(),
                          nullptr));
    {
        std::ofstream file(fixture / L"A" / L"deep" / L"tree" / L"unicod\u00e9.txt");
        file << "fixture";
        CHECK(file.good());
    }
    if (benchmark) {
        for (auto number = 0; number < 64; ++number) {
            const auto name = L"repeat-" + std::to_wstring(number) + L".txt";
            std::ofstream first(fixture / L"A" / name);
            std::ofstream second(fixture / L"B" / name);
            CHECK(first.good() && second.good());
        }
    }
    std::map<std::u16string, ObjectKey> expected;
    std::map<std::u16string, EntryKind> expected_kinds;
    const auto prefix = fixture.lexically_relative(L"D:\\").u16string() + u"\\";
    for (const auto &item : fs::recursive_directory_iterator(fixture)) {
        auto id = directories.identity(item.path().wstring());
        CHECK(id);
        auto path = item.path().lexically_relative(L"D:\\").u16string();
        expected_kinds.emplace(path, item.is_directory() ? EntryKind::directory : EntryKind::file);
        expected.emplace(std::move(path), *id);
    }
    CHECK(expected.size() == (benchmark ? 135 : 7));
    CHECK(expected.at(prefix + u"A\\x.txt") == expected.at(prefix + u"B\\y.txt"));
    auto result = open_volume(L'D', io, directories);
    if (!result) {
        std::cerr << "live open error code=" << static_cast<int>(result.error().code)
                  << " native=" << result.error().native << '\n';
        return 1;
    }
    std::map<std::u16string, ObjectKey> actual;
    EntryId subtree = root_id;
    if (benchmark) {
        const auto basename = fixture.filename().u16string();
        const auto parent_name = fixture.parent_path().filename().u16string();
        for (auto id : result->snapshot->ordered_ids()) {
            if (result->snapshot->name(id) != basename) continue;
            const auto parent = result->snapshot->entries()[id].parent;
            if (result->snapshot->entries()[parent].parent != root_id ||
                result->snapshot->name(parent) != parent_name)
                continue;
            subtree = id;
            break;
        }
        CHECK(subtree != root_id);
    }
    for (auto &[path, id] : paths(*result->snapshot, subtree, &expected_kinds))
        if (path.starts_with(prefix))
            actual.emplace(path, id);
    CHECK(actual == expected);
    CHECK(result->journal.id && result->journal.next.value >= 0);
    if (benchmark) {
        std::cout << "population=live-ntfs provider=test-pipe entries=" << actual.size()
                  << " directories=4 file_entries=131 hard_link_pairs=1"
                  << " repeated_basename_pairs=64 path_and_identity_parity=1\n";
        return 0;
    }
    if (pipe_mode) {
        test_pipe::Request denied;
        denied.operation = static_cast<test_pipe::Operation>(0x900e7);
        auto rejected = test_pipe::PipeIo::transact(denied, {});
        CHECK(!rejected && rejected.error().native == ERROR_INVALID_PARAMETER);
        test_pipe::Request read;
        read.operation = test_pipe::Operation::read;
        read.cursor = result->journal.next.value;
        read.journal_id = result->journal.id;
        std::array<std::byte, test_pipe::capacity> buffer;
        auto journal = test_pipe::PipeIo::transact(read, buffer);
        CHECK(journal && *journal >= 8);
        read.journal_id ^= 1;
        auto wrong = test_pipe::PipeIo::transact(read, buffer);
        CHECK(!wrong && wrong.error().native == ERROR_JOURNAL_ENTRY_DELETED);
    }
    std::cout << "LIVE PASS manifest=" << actual.size()
              << " identity_and_path_parity=1 skipped_volume=" << result->skipped
              << " provider=" << (pipe_mode ? "test-pipe" : "direct") << '\n';
    return 0;
}
int main(int argc, char **argv) {
    const bool benchmark = argc == 2 && std::string_view(argv[1]) == "--bench-live";
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--preflight") {
            if (!test::live_requested())
                return blocked("set FFSSW_TEST_NTFS_DRIVE=D on the authorized fixture runner");
            test_pipe::PipeIo reader;
            return preflight(reader);
        }
        if (argc == 2 && std::string_view(argv[1]) == "--preflight-missing-reader") {
            MissingReader missing;
            CHECK(preflight(missing) == 2);
            return 0;
        }
        return argc > 1 ? live(benchmark || std::string_view(argv[1]) == "--live-pipe", benchmark)
                        : synthetic();
    } catch (const fs::filesystem_error &e) {
        if (benchmark)
            std::cerr << "live fixture filesystem error=" << e.code().value() << '\n';
        else
            std::cerr << e.what() << '\n';
        return 1;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
