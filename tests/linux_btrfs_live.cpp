#include "libffssw.hpp"
#include "linux/source.h"
#include "linux/codec.h"
#include <array>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/stat.h>
#if __has_include(<linux/btrfs.h>)
#include <linux/btrfs.h>
#endif
#include <sys/ioctl.h>
#include <sys/statfs.h>
#include <unistd.h>
namespace fs = std::filesystem;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x " errno=" << errno << '\n'; return 1; } } while (false)
struct Tree { std::string path; ~Tree() { fs::remove_all(path); } };
struct Fd { int value; ~Fd() { if (value >= 0) close(value); } };
struct Listing { std::set<std::string> paths; std::uint64_t skipped{}; };
// Independent libc/filesystem traversal; no production walker or namespace helper.
static Listing oracle(const fs::path& root, bool conservative) {
    Listing result;
    std::vector<struct stat> ancestors;
    const auto visit = [&](auto&& self, const fs::path& path, const std::string& prefix) -> void {
        if (ancestors.size() >= 128) throw std::runtime_error("oracle depth/cycle bound");
        struct stat directory{};
        if (lstat(path.c_str(), &directory)) throw std::runtime_error("oracle stat");
        ancestors.push_back(directory);
        for (const auto& entry : fs::directory_iterator(path)) {
            const auto name = prefix + entry.path().filename().native();
            result.paths.insert(name);
            struct stat st{};
            if (lstat(entry.path().c_str(), &st)) throw std::runtime_error("oracle child stat");
            if (!S_ISDIR(st.st_mode)) continue;
            bool alias = false;
            for (const auto& ancestor : ancestors)
                if (ancestor.st_dev == st.st_dev && ancestor.st_ino == st.st_ino) alias = true;
            if (conservative && alias) { ++result.skipped; continue; }
            self(self, entry.path(), name + "/");
        }
        ancestors.pop_back();
    };
    visit(visit, root, "");
    return result;
}
static auto units(const std::string& path) {
    auto text = ffssw::linux_names::decode(path, ffssw::linux_names::NameForm::path);
    if (!text) throw std::runtime_error("path codec");
    return std::vector<uint16_t>(text->begin(), text->end());
}
// Independent inverse of public UTF-16 copies, including escaped invalid bytes.
static std::string bytes(std::span<const uint16_t> text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t cp = text[i];
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) std::abort();
            cp = 0x10000 + ((cp - 0xd800) << 10) + text[i] - 0xdc00;
        } else if (cp >= 0xdc80 && cp <= 0xdcff) { out += static_cast<char>(cp - 0xdc00); continue; }
        else if (cp >= 0xdc00 && cp <= 0xdfff) std::abort();
        if (cp < 128) out += static_cast<char>(cp);
        else {
            const int extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            out += static_cast<char>((extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0) | (cp >> (6 * extra)));
            for (int j = extra - 1; j >= 0; --j) out += static_cast<char>(0x80 | ((cp >> (6 * j)) & 63));
        }
    }
    return out;
}
static std::set<std::string> search(ffssw::index& index) {
    auto query = index.search(std::span<const uint16_t>{});
    if (!query) throw std::runtime_error("query");
    std::set<std::string> paths;
    std::array<ffssw_entry_id, 3> page{}; std::vector<uint16_t> buffer;
    for (;;) {
        auto ids = query->next_page(page);
        if (!ids) throw std::runtime_error("query page");
        if (ids->empty()) break;
        for (auto id : *ids) {
            auto path = query->path(id, buffer);
            if (!path || !paths.insert(bytes(*path)).second) throw std::runtime_error("query path");
        }
    }
    return paths;
}
static int exercise(const std::string& path, bool report) {
    const auto full = oracle(path, false), generic = oracle(path, true);
    std::set<std::pair<dev_t, std::uint64_t>> subvolumes;
    unsigned directories{}, statx_ids{}, ioctl_ids{}, unknown{}, readonly{}, readonly_snapshots{}, mount_boundaries{};
    WalkOptions native;
    native.directory = [&](int fd, const DirectoryInfo& info, bool boundary) {
        ++directories; mount_boundaries += boundary;
        struct stat st{}; if (fstat(fd, &st)) throw std::runtime_error("directory stat");
        if (!info.subvolume) ++unknown;
        else {
            subvolumes.emplace(st.st_dev, *info.subvolume);
            if (info.subvolume_source == SubvolumeIdSource::statx) ++statx_ids;
            else if (info.subvolume_source == SubvolumeIdSource::ioctl) ++ioctl_ids;
            else throw std::runtime_error("verified subvolume lacks ID source");
        }
#if defined(BTRFS_IOC_GET_SUBVOL_INFO) && defined(BTRFS_SUBVOL_RDONLY)
        btrfs_ioctl_get_subvol_info_args data{};
        if (info.filesystem == Filesystem::btrfs
                && ioctl(fd, BTRFS_IOC_GET_SUBVOL_INFO, &data) == 0 && (data.flags & BTRFS_SUBVOL_RDONLY)) {
            ++readonly;
            if (std::ranges::any_of(data.parent_uuid, [](auto byte) { return byte != 0; })) ++readonly_snapshots;
        }
#endif
    };
    auto first = TreeSource(path, native).scan({}); CHECK(first);
    CHECK(first->skipped == 0 || (generic.skipped > 0 && first->skipped == generic.skipped));
    WalkOptions disabled; disabled.optional_probes = false;
    auto fallback = TreeSource(path, disabled).scan({}); CHECK(fallback);
    const auto paths = [](const ffssw::Snapshot& snapshot) {
        std::vector<std::string> by_id(snapshot.entries().size());
        std::set<std::string> actual;
        for (ffssw::EntryId id = 1; id < by_id.size(); ++id) {
            auto name = ffssw::linux_names::encode(snapshot.name(id));
            if (!name) throw std::runtime_error("snapshot name");
            const auto parent = snapshot.entries()[id].parent;
            by_id[id] = by_id[parent] + (parent ? "/" : "") + *name;
            if (!actual.insert(by_id[id]).second) throw std::runtime_error("duplicate path");
        }
        return actual;
    };
    CHECK(paths(*fallback->snapshot) == generic.paths && fallback->skipped == generic.skipped);
    auto public_first = ffssw::index::open_folder(units(path)); CHECK(public_first);
    const auto public_paths = search(*public_first);
    CHECK(public_paths == (first->skipped ? generic.paths : full.paths));
    CHECK(paths(*first->snapshot) == public_paths);
    CHECK(public_first->opening().skipped == first->skipped);
    CHECK(public_first->opening().status == (first->skipped ? FFSSW_PARTIAL : FFSSW_OK));
    auto second = ffssw::index::open_folder(units(path)); CHECK(second);
    CHECK(search(*second) == public_paths && second->opening().skipped == first->skipped);
    CHECK(oracle(path, false).paths == full.paths);
    if (report) std::cout << "directories=" << directories << " subvolume_namespaces=" << subvolumes.size()
        << " statx_ids=" << statx_ids << " ioctl_ids=" << ioctl_ids << " unknown_ids=" << unknown
        << " readonly_subvolume_directories=" << readonly << " readonly_snapshot_directories=" << readonly_snapshots
        << " mount_boundaries=" << mount_boundaries << '\n';
    if (report) for (const auto& [device, id] : subvolumes)
        std::cout << "observed_namespace device=" << device << " subvolume=" << id << '\n';
    std::cout << "public queries and second scan=" << public_paths.size() << "; generic oracle="
        << generic.paths.size() << " skipped=" << generic.skipped << '\n';
    if (report && subvolumes.size() < 2) std::cout << "SKIP nested/snapshot boundary coverage: fewer than two verified subvolume namespaces\n";
    if (report && !readonly_snapshots) std::cout << "SKIP readonly snapshot coverage: no readonly subvolume with snapshot parent UUID observed\n";
    return 0;
}
int main(int argc, char** argv) {
    CHECK(argc >= 3);
    const bool live = std::string_view(argv[1]) == "live";
    if (live && !*argv[2]) { std::cout << "SKIP live Btrfs: FFSSW_TEST_BTRFS_SCRATCH was not supplied\n"; return 77; }
    const auto base = fs::canonical(argv[2]).string();
    Fd root{open(base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)}; CHECK(root.value >= 0);
    struct statfs filesystem{}; CHECK(fstatfs(root.value, &filesystem) == 0);
    struct stat st{}; CHECK(fstat(root.value, &st) == 0);
    const auto info = inspect_directory(root.value, st, native_directory_probe());
    std::cout << "magic=0x" << std::hex << filesystem.f_type << std::dec << " device=" << st.st_dev
        << " mount_id=" << (info.mount_id ? std::to_string(*info.mount_id) : "unknown") << '\n';
    if (live && filesystem.f_type != BTRFS_SUPER_MAGIC) {
        std::cout << "SKIP live Btrfs: supplied scratch is not Btrfs\n"; return 77;
    }
    std::string pattern = base + "/btrfs-live-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    fs::create_directories(tree.path + "/a/b");
    std::ofstream(tree.path + "/a/file").put('x');
    fs::create_hard_link(tree.path + "/a/file", tree.path + "/a/b/link");
    fs::create_symlink("missing", tree.path + "/dangling");
    fs::create_symlink(".", tree.path + "/loop");
    CHECK(exercise(tree.path, live) == 0);
    const auto before = oracle(tree.path, false).paths;
    { std::ofstream added(tree.path + "/after"); added.put('y'); added.close(); CHECK(added.good()); }
    const auto after = oracle(tree.path, false).paths;
    auto expected = before; CHECK(expected.insert("after").second);
    CHECK(after == expected);
    CHECK(exercise(tree.path, false) == 0);
    if (live && argc > 3 && *argv[3]) {
        const auto fixture = fs::canonical(argv[3]).string();
        Fd fd{open(fixture.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)}; CHECK(fd.value >= 0);
        struct statfs type{}; CHECK(fstatfs(fd.value, &type) == 0 && type.f_type == BTRFS_SUPER_MAGIC);
        // Supplied fixtures are only read; never part of Tree cleanup.
        CHECK(exercise(fixture, true) == 0);
    } else if (live) std::cout << "SKIP prearranged nested/snapshot fixtures: FFSSW_TEST_BTRFS_FIXTURE was not supplied\n";
    std::cout << (live ? "live Btrfs" : "generic fallback") << " matrix passed\n";
}
