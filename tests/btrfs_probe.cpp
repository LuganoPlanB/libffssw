#include "linux/source.h"
#include "linux/object_namespace.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
using namespace ffssw;
using namespace ffssw::linux_fs;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
struct Probe : DirectoryProbe {
    bool missing{}, mismatch{}, denied{}, unknown{}, same_subvolume{};
    unsigned ioctls{};
    std::expected<long, int> filesystem(int) override {
        if (unknown) return std::unexpected(EACCES);
        return BTRFS_SUPER_MAGIC;
    }
    std::expected<StatxFields, int> extended(int fd) override {
        struct stat st{}; if (fstat(fd, &st)) return std::unexpected(errno);
        StatxFields fields{STATX_INO | STATX_TYPE, st.st_ino + mismatch, 0, 0, 0,
            major(st.st_dev), minor(st.st_dev), static_cast<std::uint16_t>(st.st_mode)};
#ifdef STATX_SUBVOL
        if (!missing) { fields.mask |= STATX_SUBVOL; fields.subvolume = same_subvolume ? 5 : st.st_ino; }
#endif
        return fields;
    }
    std::expected<std::uint32_t, int> flags(int) override { return std::unexpected(ENOTTY); }
    std::expected<std::uint64_t, int> subvolume(int fd) override {
        ++ioctls;
        if (denied) return std::unexpected(EACCES);
        struct stat st{}; if (fstat(fd, &st)) return std::unexpected(errno);
        return same_subvolume ? 5 : st.st_ino;
    }
};
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string path = std::string(argv[1]) + "/btrfs-XXXXXX";
    CHECK(mkdtemp(path.data()));
    struct Cleanup { std::string path; ~Cleanup() { fs::remove_all(path); } } cleanup{path};
    fs::create_directories(path + "/a/b");
    std::ofstream(path + "/a/file").put('x');
    CHECK(link((path + "/a/file").c_str(), (path + "/a/link").c_str()) == 0);
    CHECK(link((path + "/a/file").c_str(), (path + "/a/b/nested").c_str()) == 0);
    int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); CHECK(fd >= 0);
    struct stat st{}; CHECK(fstat(fd, &st) == 0);
    Probe probe;
    auto info = inspect_directory(fd, st, probe);
    CHECK(info.subvolume == st.st_ino);
#ifdef STATX_SUBVOL
    CHECK(probe.ioctls == 0);
    CHECK(info.subvolume_source == SubvolumeIdSource::statx);
#else
    CHECK(info.subvolume_source == SubvolumeIdSource::ioctl);
#endif
    probe.missing = true;
    const auto calls = probe.ioctls;
    CHECK(inspect_directory(fd, st, probe).subvolume == st.st_ino && probe.ioctls == calls + 1);
    CHECK(inspect_directory(fd, st, probe).subvolume_source == SubvolumeIdSource::ioctl);
    probe.denied = true;
    CHECK(!inspect_directory(fd, st, probe).subvolume);
    CHECK(inspect_directory(fd, st, probe).subvolume_source == SubvolumeIdSource::unknown);
    probe.missing = false; probe.mismatch = true;
    CHECK(!inspect_directory(fd, st, probe).subvolume);
    close(fd);
    DirectoryInfo a, b; a.filesystem = b.filesystem = Filesystem::btrfs;
    a.subvolume = 0; b.subvolume = UINT64_MAX;
    ObjectNamespaces spaces;
    CHECK(spaces.intern(st.st_dev, a, 1) != spaces.intern(st.st_dev, b, 1));
    CHECK(spaces.intern(st.st_dev, a, 1) == spaces.intern(st.st_dev, a, 99));
    CHECK(spaces.intern(st.st_dev, a, 1) != spaces.intern(st.st_dev + 1, a, 1));
    CHECK(!possible_directory_alias(st, a, st, b));
    CHECK(possible_directory_alias(st, a, st, a));
    b.subvolume.reset();
    CHECK(possible_directory_alias(st, a, st, b));
    CHECK(spaces.intern(st.st_dev, b, 1) != spaces.intern(st.st_dev, b, 2));
    DirectoryInfo unknown;
    CHECK(spaces.intern(st.st_dev, unknown, 1) != spaces.intern(st.st_dev, unknown, 2));
    CHECK(spaces.intern(st.st_dev, unknown, 1) == spaces.intern(st.st_dev, unknown, 1));
    for (int mode : {0, 1, 2}) {
        const bool denied = mode == 1;
        probe.same_subvolume = mode == 2;
        probe.mismatch = false; probe.missing = denied; probe.denied = denied;
        WalkOptions options; options.probe = &probe;
        auto scan = TreeSource(path, options).scan({}); CHECK(scan && scan->skipped == 0);
        CHECK(scan->snapshot->searchable_entries().size() == 5);
        std::map<std::u16string, EntryId> ids;
        for (EntryId id = 1; id < scan->snapshot->entries().size(); ++id)
            ids[std::u16string(scan->snapshot->name(id))] = id;
        const auto entries = scan->snapshot->entries();
        const auto dir_a = entries[ids[u"a"]], dir_b = entries[ids[u"b"]];
        const auto ordinary = entries[ids[u"file"]], nested = entries[ids[u"nested"]];
        CHECK(ordinary.identity.high == dir_a.identity.high);
        CHECK(nested.identity.high == dir_b.identity.high);
        CHECK(ordinary.identity.low == nested.identity.low);
        CHECK((ordinary.identity == nested.identity) == (mode == 2));
        CHECK((dir_a.identity.high == dir_b.identity.high) == (mode == 2));
        CHECK(ordinary.identity.scope == nested.identity.scope);
        CHECK(ordinary.parent == ids[u"a"] && nested.parent == ids[u"b"]);
        CHECK(ids[u"file"] != ids[u"nested"] && dir_b.parent == ids[u"a"]);
        ObjectKey file{}, link{};
        for (EntryId id = 1; id < scan->snapshot->entries().size(); ++id) {
            if (scan->snapshot->name(id) == u"file") file = scan->snapshot->entries()[id].identity;
            if (scan->snapshot->name(id) == u"link") link = scan->snapshot->entries()[id].identity;
        }
        CHECK(file == link && file.scope != 0);
    }
    probe.unknown = true;
    WalkOptions fallback; fallback.probe = &probe;
    auto unknown_scan = TreeSource(path, fallback).scan({});
    CHECK(unknown_scan && unknown_scan->skipped == 0);
    fallback.optional_probes = false;
    auto disabled_scan = TreeSource(path, fallback).scan({});
    CHECK(disabled_scan && disabled_scan->skipped == 0);
    std::cout << "statx/ioctl/denied; exact namespaces; nested scopes; hard links; cycles passed\n";
}
