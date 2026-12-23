#include "linux/source.h"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

using namespace ffssw;
using namespace ffssw::linux_fs;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
struct FakeProbe : DirectoryProbe {
    int failure{}, ioctl_error{ENOTTY};
    unsigned flag_calls{}, calls{};
    bool missing{}, mismatch{}, unknown{};
    ino_t root_inode{}, btrfs_inode{};
    std::expected<long, int> filesystem(int fd) override {
        ++calls;
        if (failure) return std::unexpected(failure);
        struct stat st{}; if (fstat(fd, &st)) return std::unexpected(errno);
        return unknown ? 0x1234 : st.st_ino == btrfs_inode ? BTRFS_SUPER_MAGIC : EXT4_SUPER_MAGIC;
    }
    std::expected<StatxFields, int> extended(int fd) override {
        ++calls;
        if (failure) return std::unexpected(failure);
        struct stat st{}; if (fstat(fd, &st)) return std::unexpected(errno);
        return StatxFields{missing ? 0U : STATX_TYPE | STATX_INO | STATX_MNT_ID,
            st.st_ino + (mismatch ? 1U : 0U), st.st_ino == root_inode ? 1U : 2U,
            0xff, 0x04, major(st.st_dev), minor(st.st_dev), static_cast<std::uint16_t>(st.st_mode)};
    }
    std::expected<std::uint32_t, int> flags(int) override {
        ++flag_calls;
        if (ioctl_error) return std::unexpected(ioctl_error);
        return 0x20;
    }
};
static bool same_paths(const Snapshot& a, const Snapshot& b) {
    if (a.entries().size() != b.entries().size()) return false;
    for (EntryId id = 1; id < a.entries().size(); ++id)
        if (a.name(id) != b.name(id) || a.entries()[id].parent != b.entries()[id].parent
            || a.entries()[id].kind != b.entries()[id].kind) return false;
    return true;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/probe-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    fs::create_directory(tree.path / "a"); fs::create_directory(tree.path / "b");
    std::ofstream(tree.path / "a/file").put('x'); std::ofstream(tree.path / "b/file").put('x');
    int fd = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); CHECK(fd >= 0);
    struct stat root{}, b{}; CHECK(fstat(fd, &root) == 0); CHECK(stat((tree.path / "b").c_str(), &b) == 0);
    FakeProbe fake; fake.root_inode = root.st_ino; fake.btrfs_inode = b.st_ino;
    auto info = inspect_directory(fd, root, fake);
    CHECK(info.filesystem == Filesystem::ext4_family && info.mount_id == 1);
    CHECK(info.attributes == 4 && info.attributes_mask == 4 && !info.inode_flags);
    fake.ioctl_error = 0;
    CHECK(inspect_directory(fd, root, fake).inode_flags == 0x20);
    for (const int failure : {ENOSYS, EINVAL, EACCES, EPERM}) {
        fake.failure = failure;
        const auto missing = inspect_directory(fd, root, fake);
        CHECK(missing.filesystem == Filesystem::generic && !missing.filesystem_type);
        CHECK(!missing.mount_id && !missing.inode_flags && missing.attributes_mask == 0);
    }
    fake.failure = 0;
    fake.missing = true;
    CHECK(!inspect_directory(fd, root, fake).mount_id);
    CHECK(inspect_directory(fd, root, fake).attributes_mask == 0);
    fake.missing = false; fake.mismatch = true;
    CHECK(!inspect_directory(fd, root, fake).mount_id);
    fake.mismatch = false; fake.unknown = true;
    const auto flags_before = fake.flag_calls;
    CHECK(inspect_directory(fd, root, fake).filesystem == Filesystem::generic);
    CHECK(fake.flag_calls == flags_before);
    fake.unknown = false; fake.ioctl_error = ENOTTY;
    WalkOptions disabled; disabled.optional_probes = false; disabled.probe = &fake;
    const auto calls_before = fake.calls;
    auto generic = TreeSource(tree.path.string(), disabled).scan({}); CHECK(generic);
    CHECK(fake.calls == calls_before);
    unsigned transitions{}, ext4{}, btrfs{};
    WalkOptions mixed; mixed.probe = &fake;
    mixed.directory = [&](int descriptor, const DirectoryInfo& observed, bool changed) {
        if (descriptor >= 0 && changed) ++transitions;
        if (observed.filesystem == Filesystem::ext4_family) ++ext4;
        if (observed.filesystem == Filesystem::btrfs) ++btrfs;
    };
    auto scanned = TreeSource(tree.path.string(), mixed).scan({});
    CHECK(scanned && scanned->skipped == 0 && same_paths(*generic->snapshot, *scanned->snapshot));
    CHECK(transitions == 2 && ext4 == 2 && btrfs == 1);
    for (const int failure : {ENOSYS, EINVAL, EACCES, EPERM}) {
        fake.failure = failure;
        auto fallback = TreeSource(tree.path.string(), mixed).scan({});
        CHECK(fallback && fallback->skipped == 0 && same_paths(*generic->snapshot, *fallback->snapshot));
    }
    DirectoryInfo no_id, first, second; first.mount_id = 1; second.mount_id = 2;
    CHECK(mount_transition(root, first, root, second)); // same device, bind boundary
    CHECK(!mount_transition(root, no_id, root, second)); // unknown stays unknown
    auto different = root; ++different.st_dev;
    CHECK(mount_transition(root, no_id, different, no_id));
    auto native = TreeSource(tree.path.string()).scan({});
    CHECK(native && same_paths(*generic->snapshot, *native->snapshot));
    close(fd);
    std::cout << "mixed filesystem and mount injection; optional fallback parity; native probe parity passed\n";
}
