#include "linux/delta.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <linux/magic.h>
#include <unistd.h>
namespace ffssw::linux_fs {
struct DeltaTreeTestAccess {
    static void collide(DeltaTree& tree, std::string_view path, const struct stat& current) {
        for (auto& r : tree.records_) if (r.path == path) {
            auto old_mode = r.metadata.st_mode;
            r.metadata = current;
            r.metadata.st_mode = old_mode;
        }
    }
};
}
namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while(false)
static std::map<std::u16string, std::pair<EntryKind, std::pair<uint64_t,uint64_t>>> paths(const Snapshot& s) {
    std::map<std::u16string, std::pair<EntryKind, std::pair<uint64_t,uint64_t>>> out;
    std::vector<std::u16string> names(s.entries().size());
    for (EntryId id = 1; id < s.entries().size(); ++id) {
        const auto& e = s.entries()[id];
        names[id] = names[e.parent]; if (!names[id].empty()) names[id] += u'/';
        names[id] += s.name(id);
        out.emplace(names[id], std::pair{e.kind, std::pair{e.identity.low,e.identity.high}});
    }
    return out;
}
static bool equal(const Snapshot& a, const Snapshot& b) {
    auto x = paths(a), y = paths(b);
    if (x.size() != y.size()) return false;
    for (const auto& [name, value] : x) if (!y.contains(name)) return false;
    for (auto& [name, value] : x) {
        auto found = y.find(name);
        if (found == y.end() || value.first != found->second.first || value.second.first != found->second.second.first) return false;
        for (auto& [other, v] : x) {
            bool ax = value.second == v.second;
            bool by = found->second.second == y.at(other).second;
            if (ax != by) return false;
        }
    }
    return true;
}
struct SnapshotProbe : DirectoryProbe {
    bool denied{};
    std::expected<long, int> filesystem(int) override { return BTRFS_SUPER_MAGIC; }
    std::expected<StatxFields, int> extended(int) override { return std::unexpected(ENOSYS); }
    std::expected<std::uint32_t, int> flags(int) override { return std::unexpected(ENOTTY); }
    std::expected<std::uint64_t, int> subvolume(int fd) override {
        if (denied) return std::unexpected(EACCES);
        struct stat st{}; if (fstat(fd, &st)) return std::unexpected(errno);
        return st.st_ino; // deterministic distinct snapshot/subvolume namespaces
    }
};
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/delta-XXXXXX";
    CHECK(mkdtemp(pattern.data()));
    struct Cleanup { fs::path path; ~Cleanup(){fs::remove_all(path);} } cleanup{pattern};
    fs::path root_path(pattern);
    fs::create_directories(root_path / "left/deep");
    fs::create_directories(root_path / "right/stable");
    std::ofstream(root_path / "left/deep/file").put('x');
    std::ofstream(root_path / "right/stable/untouched").put('x');
    int root = open(pattern.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(root >= 0);
    struct Close {int fd; ~Close(){close(fd);}} close_root{root};
    DeltaTree delta;
    std::size_t listings{}, registrations{};
    std::set<ino_t> read;
    WalkOptions options;
    options.listing = [&](int fd){ struct stat s{}; fstat(fd,&s); read.insert(s.st_ino); ++listings; };
    options.directory = [&](int, const auto&, bool){++registrations;};
    auto first = delta.reconcile(root, {{},true}, {}, options);
    CHECK(first && !first->skipped && listings == 5);
    auto pinned = first->snapshot;
    auto check = [&](const fs::path& dirty, WalkOptions opts = {}, fs::path second = {}) {
        struct stat st{}; if (stat(dirty.c_str(), &st)) return false;
        WatchHints hints{{{static_cast<uint64_t>(st.st_dev),static_cast<uint64_t>(st.st_ino)}},false};
        if (!second.empty()) { if (stat(second.c_str(), &st)) return false; hints.dirty.insert({static_cast<uint64_t>(st.st_dev),static_cast<uint64_t>(st.st_ino)}); }
        hints.classified = true; hints.directory_children = hints.dirty;
        auto result = delta.reconcile(root, hints, {}, opts);
        TreeSource clean(fcntl(root,F_DUPFD_CLOEXEC,0), opts);
        auto full = clean.scan({});
        return result && full && result->skipped == full->skipped && equal(*result->snapshot,*full->snapshot);
    };
    listings = registrations = 0; read.clear();
    std::ofstream(root_path / "left/deep/new").put('x');
    struct stat dirty{}, unrelated{};
    CHECK(stat((root_path/"left/deep").c_str(), &dirty) == 0);
    CHECK(stat((root_path/"right").c_str(), &unrelated) == 0);
    WatchHints leaf_hints{{{static_cast<uint64_t>(dirty.st_dev),static_cast<uint64_t>(dirty.st_ino)}},false,{},true};
    auto leaf = delta.reconcile(root, leaf_hints, {}, options);
    CHECK(leaf && listings == 3 && !read.contains(unrelated.st_ino));
    TreeSource clean(fcntl(root,F_DUPFD_CLOEXEC,0)); auto fresh = clean.scan({});
    CHECK(fresh && equal(*leaf->snapshot,*fresh->snapshot));
    CHECK(pinned->entries()[1].identity.scope != leaf->snapshot->entries()[1].identity.scope);
    CHECK(pinned->entries().size() + 1 == leaf->snapshot->entries().size());
    // Classified file-only root hints must not enumerate unrelated child dirs.
    std::ofstream(root_path/"root-leaf").put('x');
    struct stat root_st{}; CHECK(fstat(root, &root_st) == 0);
    WatchHints root_leaf{{{static_cast<uint64_t>(root_st.st_dev),static_cast<uint64_t>(root_st.st_ino)}},false,{},true};
    listings = 0;
    CHECK(delta.reconcile(root, root_leaf, {}, options));
    CHECK(listings == 1);
    // Same guarantee for a non-root parent with a child directory.
    CHECK(stat((root_path/"left").c_str(), &dirty) == 0);
    std::ofstream(root_path/"left/parent-leaf").put('x');
    listings = 0;
    CHECK(delta.reconcile(root, {{{static_cast<uint64_t>(dirty.st_dev),static_cast<uint64_t>(dirty.st_ino)}},false,{},true}, {}, options));
    CHECK(listings == 2);
    fs::rename(root_path/"left/deep/file",root_path/"right/moved");
    // Both rename ends are represented by hints; conservative reconcile is also valid.
    CHECK(check(root_path/"left/deep", {}, root_path/"right"));
    fs::rename(root_path/"left/deep", root_path/"left/renamed");
    CHECK(check(root_path/"left"));
    fs::remove(root_path/"right/moved"); std::ofstream(root_path/"right/moved").put('y');
    CHECK(check(root_path/"right"));
    fs::create_hard_link(root_path/"right/moved", root_path/"left/link");
    CHECK(check(root_path/"left"));
    std::ofstream(root_path/"left"/std::string("bad-\xff",5)).put('x');
    CHECK(check(root_path/"left"));
    fs::create_directories(root_path/"incoming/nested");
    std::ofstream(root_path/"incoming/nested/new").put('x');
    CHECK(check(root_path));
    fs::remove_all(root_path/"incoming"); CHECK(check(root_path));
    WalkOptions denied;
    denied.fault = [](auto op,int,std::string_view name){return op == WalkOptions::Operation::open_directory && name == "right" ? EACCES : 0;};
    auto partial = delta.reconcile(root, {{},true}, {}, denied); CHECK(partial && partial->skipped == 1);
    CHECK(check(root_path));
    // Repeated same-name delete/create schedules allow allocator inode reuse.
    for (int i=0;i<32;++i) {
        fs::remove(root_path/"left/reused"); std::ofstream(root_path/"left/reused").put('x');
        CHECK(check(root_path/"left"));
    }
    // A previous symlink and a replacement directory can have identical inode
    // and timestamps. Force that collision rather than rely on allocator timing.
    fs::create_symlink("absent", root_path/"right/collision");
    CHECK(check(root_path/"right"));
    fs::remove(root_path/"right/collision");
    fs::create_directory(root_path/"right/collision");
    std::ofstream(root_path/"right/collision/data").put('x');
    struct stat collision{};
    CHECK(stat((root_path/"right/collision").c_str(), &collision) == 0);
    DeltaTreeTestAccess::collide(delta, "right/collision", collision);
    CHECK(check(root_path/"right"));
    // Same-kind replacements have the same ambiguity and need parent hints.
    fs::remove_all(root_path/"right/collision");
    fs::create_directory(root_path/"right/collision");
    std::ofstream(root_path/"right/collision/replaced").put('x');
    CHECK(stat((root_path/"right/collision").c_str(), &collision) == 0);
    DeltaTreeTestAccess::collide(delta, "right/collision", collision);
    CHECK(check(root_path/"right"));
    SnapshotProbe probe;
    WalkOptions snapshots; snapshots.probe = &probe;
    fs::copy(root_path/"right", root_path/"snapshot", fs::copy_options::recursive);
    CHECK(delta.reconcile(root, {{},true}, {}, snapshots));
    CHECK(check(root_path, snapshots));
    std::ofstream(root_path/"left/new-in-subvolume").put('x');
    CHECK(check(root_path/"left", snapshots));
    probe.denied = true;
    CHECK(delta.reconcile(root, {{},true}, {}, snapshots));
    CHECK(check(root_path, snapshots));
    probe.denied = false;
    CHECK(check(root_path, snapshots));
    std::cout << "linux_delta PASS: leaf listings=3/5, root-leaf=1/5, parent-leaf=2/5; cross-parent move, nested rename, replacement, hard links, invalid bytes, new/deleted subtrees, permission recovery, inode reuse schedules, simulated snapshots and unknown subvolumes; deterministic kind/same-kind metadata collisions; fresh scopes; pinned snapshot retained\n";
}
