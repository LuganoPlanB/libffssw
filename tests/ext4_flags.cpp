#include "linux/source.h"
#include "linux/name_policy.h"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#if __has_include(<linux/fs.h>)
#include <linux/fs.h>
#endif
#include <linux/magic.h>
#include <unistd.h>

using namespace ffssw;
using namespace ffssw::linux_fs;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
struct FlagsProbe final : DirectoryProbe {
    ino_t enabled_inode{};
    int error{};
    long type{EXT4_SUPER_MAGIC};
    unsigned calls{};
    std::expected<long, int> filesystem(int) override { return type; }
    std::expected<StatxFields, int> extended(int) override { return std::unexpected(ENOSYS); }
    std::expected<std::uint32_t, int> flags(int fd) override {
        ++calls;
        if (error) return std::unexpected(error);
        struct stat st{};
        if (fstat(fd, &st)) return std::unexpected(errno);
        // Fixed UAPI bit keeps injected coverage independent of host headers.
        return st.st_ino == enabled_inode ? 0x40000000U : 0U;
    }
};
static auto paths(const Snapshot& snapshot) {
    std::vector<std::u16string> result;
    for (EntryId id = 1; id < snapshot.entries().size(); ++id) {
        std::u16string scratch;
        const auto path = render_linux_path(snapshot, id, scratch);
        if (path) result.emplace_back(*path);
    }
    std::ranges::sort(result);
    return result;
}
static auto hits(const Snapshot& snapshot, MatchMode mode) {
    const auto matcher = LinuxLiteralMatcher::create(u"Case", mode);
    unsigned result{};
    for (EntryId id = 1; id < snapshot.entries().size(); ++id)
        if (matcher->contains(snapshot.name(id)) == true) ++result;
    return result;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/ext4-flags-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    fs::create_directory(tree.path / "a"); fs::create_directory(tree.path / "b");
    for (const auto* dir : {"a", "b"})
        // Distinct prefixes avoid aliases even on a folding scratch directory.
        for (const std::string name : {std::string("c1-Case"), std::string("c2-case"),
                std::string("n1-\xc3\xa9"), std::string("n2-e\xcc\x81")})
            CHECK(std::ofstream(tree.path / dir / name).put('x'));
    struct stat a{}; CHECK(stat((tree.path / "a").c_str(), &a) == 0);
    FlagsProbe fake; fake.enabled_inode = a.st_ino;
    WalkOptions disabled; disabled.optional_probes = false;
    auto baseline = TreeSource(tree.path.string(), disabled).scan({}); CHECK(baseline);
    CHECK(baseline->skipped == 0 && baseline->snapshot->entries().size() == 11);
    const std::vector<std::u16string> expected{u"a", u"a/c1-Case", u"a/c2-case",
        u"a/n1-\u00e9", u"a/n2-e\u0301", u"b", u"b/c1-Case", u"b/c2-case",
        u"b/n1-\u00e9", u"b/n2-e\u0301"};
    CHECK(paths(*baseline->snapshot) == expected);
    CHECK(hits(*baseline->snapshot, MatchMode::exact) == 2);
    CHECK(hits(*baseline->snapshot, MatchMode::ordinal_ignore_case) == 4);
    WalkOptions options; options.probe = &fake;
    for (int failure : {0, ENOTTY, EOPNOTSUPP, EACCES}) {
        fake.error = failure;
        unsigned enabled{}, disabled_count{}, unknown{};
        options.directory = [&](int, const DirectoryInfo& info, bool) {
            if (info.casefold == Casefold::enabled) ++enabled;
            else if (info.casefold == Casefold::disabled) ++disabled_count;
            else ++unknown;
        };
        const auto scan = TreeSource(tree.path.string(), options).scan({}); CHECK(scan);
        CHECK(scan->skipped == 0 && paths(*scan->snapshot) == paths(*baseline->snapshot));
        CHECK(hits(*scan->snapshot, MatchMode::exact) == 2);
        CHECK(hits(*scan->snapshot, MatchMode::ordinal_ignore_case) == 4);
#ifndef FS_CASEFOLD_FL
        CHECK(enabled == 0 && disabled_count == 0 && unknown == 3);
#else
        if (!failure) CHECK(enabled == 1 && disabled_count == 2 && unknown == 0);
        else CHECK(enabled == 0 && disabled_count == 0 && unknown == 3);
#endif
    }
    int fd = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); CHECK(fd >= 0);
    struct stat root{}; CHECK(fstat(fd, &root) == 0);
    fake.error = 0;
    for (long type : {static_cast<long>(BTRFS_SUPER_MAGIC), 0x1234L}) {
        fake.type = type;
        CHECK(inspect_directory(fd, root, fake).casefold == Casefold::unknown);
    }
#ifndef FS_IOC_GETFLAGS
    const auto missing = native_directory_probe().flags(fd);
    CHECK(!missing && missing.error() == EOPNOTSUPP);
#endif
    close(fd);
    CHECK(fake.calls >= 12);
    std::cout << "mixed per-directory flags, three ioctl failures, exact names and explicit query policy passed\n";
}
