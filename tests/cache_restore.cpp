#include "support/journal_fixture.h"
#include "cache/restore.h"
#include "windows/ntfs/publication.h"

#include <chrono>
#include <sddl.h>
#include <aclapi.h>
#include "corpus.h"
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
struct PrivateDir {
    fs::path path;
    PrivateDir() {
        HANDLE token{};
        DWORD size{};
        CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        std::vector<std::byte> data(size);
        bool ok = GetTokenInformation(token, TokenUser, data.data(), size,
                                      &size) != 0;
        CloseHandle(token);
        CHECK(ok);
        LPWSTR sid{};
        CHECK(ConvertSidToStringSidW(
            reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sid));
        // Elevated tokens may default to a group owner. Require the process user.
        std::wstring sddl = L"O:" + std::wstring(sid) + L"D:P(A;OICI;FA;;;" + sid + L")";
        LocalFree(sid);
        PSECURITY_DESCRIPTOR sd{};
        CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr));
        SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
        path = fs::current_path() /
               (L"cache-restore-" + std::to_wstring(GetCurrentProcessId()));
        bool made = CreateDirectoryW(path.c_str(), &sa) != 0;
        LocalFree(sd);
        CHECK(made);
    }
    ~PrivateDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
static void seal(std::vector<std::byte> &bytes) {
    std::fill(bytes.begin() + 72, bytes.begin() + 80, std::byte{});
    uint64_t hash = 14695981039346656037ull;
    for (auto c : bytes) {
        hash ^= std::to_integer<unsigned>(c);
        hash *= 1099511628211ull;
    }
    put(bytes, 72, hash);
}
static void synthetic() {
    Fixture fixture;
    const std::wstring root = L"\\\\?\\D:\\";
    fixture.pages[root] = {{{u"old", {42, 20, 0}}}};
    fixture.records = {{20, 5, {}, 0, u"old"}};
    auto initial = open_volume(L'D', fixture, fixture);
    CHECK(initial);
    auto bytes =
        cache::encode(*initial->snapshot, {42, 7, 0, initial->skipped});
    CHECK(cache::decode(bytes));
    bool too_large = false;
    try {
        (void)cache::encode(*initial->snapshot, {42, 7, 0, initial->skipped},
                            bytes.size());
    } catch (const std::length_error &) {
        too_large = true;
    }
    CHECK(too_large);
    auto rootid = bytes;
    put(rootid, 80, uint64_t{42});
    seal(rootid);
    CHECK(!cache::decode(rootid));
    auto high = bytes;
    put(high, 136, uint64_t{1});
    seal(high);
    CHECK(!cache::decode(high));
    CatalogBuilder duplicate;
    CHECK(duplicate.add(0, {42, 1, 0}, u"same"));
    CHECK(duplicate.add(0, {42, 2, 0}, u"same"));
    auto duplicates = std::move(duplicate).freeze();
    CHECK(duplicates);
    CHECK(!cache::decode(cache::encode(*duplicates, {42, 7, 0, 0})));
    CatalogBuilder interleaved;
    CHECK(interleaved.add(0, {42, 10, 0}, u"A"));
    CHECK(interleaved.add(0, {42, 11, 0}, u"B"));
    CHECK(interleaved.add(1, {42, 21, 0}, u"same"));
    CHECK(interleaved.add(2, {42, 22, 0}, u"same"));
    auto different = interleaved;
    auto distinct = std::move(different).freeze();
    CHECK(distinct);
    CHECK(cache::decode(cache::encode(*distinct, {42, 7, 0, 0})));
    CHECK(interleaved.add(1, {42, 23, 0}, u"same"));
    auto collision = std::move(interleaved).freeze();
    CHECK(collision);
    CHECK(!cache::decode(cache::encode(*collision, {42, 7, 0, 0})));
    auto damaged = bytes;
    damaged.back() ^= std::byte{1};
    CHECK(!cache::decode(damaged));
    for (size_t size = 0; size < bytes.size(); ++size)
        CHECK(!cache::decode(std::span(bytes).first(size)));
    for (size_t offset : {size_t(8), size_t(16), size_t(56), size_t(64),
                          size_t(104), size_t(144), size_t(152), size_t(156)}) {
        auto bad = bytes;
        bad[offset] ^= std::byte{127};
        seal(bad);
        CHECK(!cache::decode(bad));
    }
    auto cycle = bytes;
    put(cycle, 156, uint32_t{1});
    seal(cycle);
    CHECK(!cache::decode(cycle));
    auto badname = bytes;
    badname[160] = std::byte{'/'};
    seal(badname);
    CHECK(!cache::decode(badname));
    CHECK(!cache::decode(bytes, bytes.size()));
    fixture.pages[root].entries = {{u"new", {42, 20, 0}}};
    fixture.records[0].name = u"new";
    fixture.event(20, 5, u"new", USN_REASON_RENAME_NEW_NAME);
    auto next = cache::restore(L'D', bytes, fixture, fixture);
    CHECK(next && !next->rebuilt);
    CHECK(next->view.snapshot->name(1) == u"new");
    auto swapped = bytes;
    put(swapped, 24, uint64_t{99});
    seal(swapped);
    CHECK(cache::restore(L'D', swapped, fixture, fixture)->rebuilt);
    ++fixture.journal;
    CHECK(cache::restore(L'D', bytes, fixture, fixture)->rebuilt);
    --fixture.journal;
    fixture.first = 100;
    CHECK(cache::restore(L'D', bytes, fixture, fixture)->rebuilt);
    fixture.first = 0;
    auto future = bytes;
    put(future, 40, uint64_t{200});
    seal(future);
    CHECK(cache::restore(L'D', future, fixture, fixture)->rebuilt);
    CHECK(!cache::restore(L'D', bytes, fixture, fixture,
                          [](void *) { return 1; }));
    PrivateDir dir;
    auto path = dir.path / L"snapshot";
    CHECK(cache::write(path, bytes));
    auto readback = cache::read(path);
    CHECK(readback && *readback == bytes);
    CHECK(!cache::read(path, 1));
    auto linked = dir.path / L"link";
    CHECK(CreateHardLinkW(linked.c_str(), path.c_str(), nullptr));
    CHECK(!cache::read(path));
    CHECK(!cache::write(path, bytes));
    fs::remove(linked);
    // Foreign-readable file DACL must fail even inside a private directory.
    PSECURITY_DESCRIPTOR sd{};
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &sd, nullptr));
    PACL acl{};
    BOOL present{}, def{};
    CHECK(GetSecurityDescriptorDacl(sd, &present, &acl, &def));
    CHECK(SetNamedSecurityInfoW(
              const_cast<wchar_t *>(path.c_str()), SE_FILE_OBJECT,
              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
              nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS);
    LocalFree(sd);
    CHECK(!cache::read(path));
    CHECK(!cache::write(path, bytes));
    // Folder/static indexes cannot be checkpointed; invalid arguments stay
    // null.
    ffssw_index index(initial->snapshot);
    auto u = path.u16string();
    CHECK(ffssw_checkpoint(&index,
                               reinterpret_cast<const uint16_t *>(u.data()),
                               u.size()) == FFSSW_STALE);
    ffssw_index *out = reinterpret_cast<ffssw_index *>(1);
    uint32_t rebuilt{};
    CHECK(ffssw_restore_volume('D', nullptr, 0, nullptr, nullptr, &out,
                                   &rebuilt) == FFSSW_INVALID_ARGUMENT &&
          !out);
    std::cout << "corruption/structure/identities/gaps/offline changes/private "
                 "files validated\n";
}
static std::set<std::pair<std::u16string, uint64_t>>
paths(const Snapshot &snapshot) {
    std::set<std::pair<std::u16string, uint64_t>> result;
    for (EntryId id = 1; id < snapshot.entries().size(); ++id) {
        auto n = snapshot.copy_path(id, {});
        CHECK(n);
        std::vector<uint16_t> buf(n->required);
        CHECK(snapshot.copy_path(id, buf));
        result.emplace(std::u16string(buf.begin(), buf.end() - 1),
                       snapshot.entries()[id].identity.low);
    }
    return result;
}
static int benchmark() {
    PrivateDir dir;
    auto file = dir.path / L"l4.snapshot";
    auto a = Clock::now();
    auto corpus = bench::make_corpus(1000000, 42);
    auto b = Clock::now();
    auto bytes = cache::encode(corpus.snapshot, {1, 7, 0, 0});
    CHECK(cache::write(file, bytes));
    auto c = Clock::now();
    auto readback = cache::read(file);
    auto d = Clock::now();
    CHECK(readback);
    auto decoded = cache::decode(*readback);
    auto e = Clock::now();
    CHECK(decoded);
    CHECK(std::ranges::equal(corpus.snapshot.ordered_ids(),
                             decoded->snapshot.ordered_ids()));
    for (EntryId id = 0; id < corpus.snapshot.entries().size(); ++id)
        CHECK(corpus.snapshot.name(id) == decoded->snapshot.name(id));
    std::cout << "L4 entries=1000000 seed=42 corpus_hash=" << corpus.checksum
              << " build_ms=" << ms(a, b) << " read_ms=" << ms(c, d)
              << " validation_ms=" << ms(d, e) << " bytes=" << bytes.size()
              << " ordered_parity=1\n";
    return 0;
}
static int live() {
    wchar_t designated[8]{};
    if (GetEnvironmentVariableW(L"FFSSW_TEST_NTFS_DRIVE", designated, 8) !=
            1 ||
        designated[0] != L'D')
        return 77;
    auto root = fs::path(L"D:/libwinsearch-fixture") /
                (L"cache-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{root};
    {
        std::ofstream f(root / L"old");
        f << "x";
    }
    auto io = std::make_shared<test_pipe::PipeIo>();
    auto dirs = std::make_shared<WindowsDirectories>();
    auto initial = open_volume(L'D', *io, *dirs);
    CHECK(initial);
    auto caught = replay(L'D', {*initial}, *io, *dirs);
    CHECK(caught);
    auto index = make_live_index(L'D', caught->view, io, dirs);
    index->generation.state = FFSSW_GENERATION_FRESH;
    PrivateDir dir;
    auto file = dir.path / L"snapshot";
    auto u = file.u16string();
    CHECK(ffssw_checkpoint(index.get(),
                               reinterpret_cast<const uint16_t *>(u.data()),
                               u.size()) == FFSSW_OK);
    fs::rename(root / L"old", root / L"new");
    auto a = Clock::now();
    auto bytes = cache::read(file);
    auto b = Clock::now();
    CHECK(bytes);
    auto restored = cache::restore(L'D', *bytes, *io, *dirs);
    CHECK(restored && !restored->rebuilt);
    auto c = Clock::now();
    auto fresh = open_volume(L'D', *io, *dirs);
    CHECK(fresh);
    auto cold = replay(L'D', {*fresh}, *io, *dirs);
    CHECK(cold);
    auto d = Clock::now();
    CHECK(paths(*restored->view.snapshot) == paths(*cold->view.snapshot));
    std::cout << "LIVE read_ms=" << ms(a, b)
              << " validation_ms=" << restored->validation_ms
              << " replay_ms=" << restored->replay_ms
              << " cold_build_ms=" << ms(c, d)
              << " parity=1 skipped=" << restored->view.skipped << '\n';
    return 0;
}
int main(int argc, char **argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--bench")
            return benchmark();
        if (argc > 1)
            return live();
        synthetic();
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
