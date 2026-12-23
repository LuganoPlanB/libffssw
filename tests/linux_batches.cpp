#include "linux/source.h"
#include "linux/codec.h"
#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <new>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
struct GenericProbe : DirectoryProbe {
    std::expected<long, int> filesystem(int) override { return 0x1234; }
    std::expected<StatxFields, int> extended(int) override { return std::unexpected(ENOSYS); }
    std::expected<std::uint32_t, int> flags(int) override { return std::unexpected(ENOTTY); }
};
static int descriptors() {
    auto* directory = opendir("/proc/self/fd");
    if (!directory) return -1;
    int count{}; while (readdir(directory)) ++count;
    closedir(directory); return count;
}
struct Cancellation {
    unsigned calls{}, stop{};
    static int probe(void* context) {
        auto& self = *static_cast<Cancellation*>(context);
        return ++self.calls == self.stop;
    }
    ScanCancellation token() { return {probe, this}; }
};
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/batches-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    fs::create_directory(tree.path / "a"); fs::create_directory(tree.path / "b");
    for (auto path : {"a/same", "b/same", "original"}) std::ofstream(tree.path / path).put('x');
    fs::create_hard_link(tree.path / "original", tree.path / "alias");
    fs::create_symlink("missing", tree.path / "link");
    const std::string raw = "bad-\xff\xc0\\";
    std::ofstream(tree.path / raw).put('x');
    const int before = descriptors(); CHECK(before > 0);
    GenericProbe generic;
    WalkOptions baseline_options; baseline_options.probe = &generic;
    TreeSource source(tree.path.string(), baseline_options);
    CHECK(!source.capabilities().incremental && !source.capabilities().resume);
    Cancellation baseline;
    auto result = source.scan(baseline.token());
    CHECK(result && result->skipped == 0 && result->token.empty());
    const auto& snapshot = *result->snapshot;
    CHECK(snapshot.entries().size() == 9);
    std::map<std::string, EntryId> paths;
    std::vector<std::string> by_id(snapshot.entries().size());
    for (EntryId id = 1; id < snapshot.entries().size(); ++id) {
        const auto& entry = snapshot.entries()[id];
        auto bytes = linux_names::encode(snapshot.name(id)); CHECK(bytes);
        by_id[id] = by_id[entry.parent] + (entry.parent ? "/" : "") + *bytes;
        paths[by_id[id]] = id;
        CHECK(entry.identity.scope == snapshot.entries()[1].identity.scope);
        CHECK(entry.identity.high == 1); // explicitly known device-only namespace
    }
    for (const auto& path : {std::string("a"), std::string("b"), std::string("a/same"),
             std::string("b/same"), std::string("original"), std::string("alias"), std::string("link"), raw})
        CHECK(paths.contains(path));
    CHECK(paths["original"] != paths["alias"]);
    CHECK(snapshot.entries()[paths["original"]].identity == snapshot.entries()[paths["alias"]].identity);
    CHECK(snapshot.entries()[paths["link"]].kind == EntryKind::file);
    std::vector<EntryId> expected;
    for (EntryId id = 1; id < snapshot.entries().size(); ++id) expected.push_back(id);
    std::ranges::sort(expected, [&](EntryId a, EntryId b) {
        return snapshot.name(a) == snapshot.name(b) ? a < b : snapshot.name(a) < snapshot.name(b);
    });
    CHECK(std::ranges::equal(expected, snapshot.ordered_ids()));
    auto again = source.scan({}); CHECK(again);
    CHECK(again->snapshot->entries()[1].identity.scope != snapshot.entries()[1].identity.scope);
    // Cancel at every poll observed on the successful path, including the
    // builder's append, freeze pre/post validation, and final candidate check.
    CHECK(baseline.calls > 20);
    for (unsigned stop = 1; stop <= baseline.calls; ++stop) {
        Cancellation cancel{0, stop};
        auto cancelled = source.scan(cancel.token());
        CHECK(!cancelled && cancelled.error() == FFSSW_CANCELLED);
        CHECK(descriptors() == before);
    }
    for (auto operation : {WalkOptions::Operation::metadata, WalkOptions::Operation::open_directory}) {
        for (const int failure : {EACCES, ENOENT, EIO, EMFILE, ENOMEM}) {
            unsigned injected{};
            WalkOptions options;
            options.fault = [&](auto op, int, std::string_view name) {
                if (op == operation && name == "a") { ++injected; return failure; }
                return 0;
            };
            for (int repeat = 0; repeat < 10; ++repeat) {
                auto partial = TreeSource(tree.path.string(), options).scan({});
                if (failure == EACCES || failure == ENOENT) {
                    CHECK(partial && partial->skipped == 1);
                    CHECK(partial->snapshot->entries().size() ==
                        (operation == WalkOptions::Operation::metadata ? 7 : 8));
                } else {
                    CHECK(!partial);
                    CHECK(partial.error() == (failure == ENOMEM ? FFSSW_OUT_OF_MEMORY : FFSSW_IO_ERROR));
                }
                CHECK(descriptors() == before);
            }
            CHECK(injected == 10);
        }
    }
    WalkOptions allocation;
    allocation.fault = [](auto, int, auto) -> int { throw std::bad_alloc(); };
    auto exhausted = TreeSource(tree.path.string(), allocation).scan({});
    CHECK(!exhausted && exhausted.error() == FFSSW_OUT_OF_MEMORY);
    WalkOptions unexpected;
    unexpected.fault = [](auto, int, auto) -> int { throw 7; };
    auto failed = TreeSource(tree.path.string(), unexpected).scan({});
    CHECK(!failed && failed.error() == FFSSW_INTERNAL_ERROR);
    CHECK(descriptors() == before);
    std::cout << "cancel positions=" << baseline.calls << "; fault scans=100; allocation/exception containment=2\n";
}
