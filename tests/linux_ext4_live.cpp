#include "libffssw.hpp"
#include "linux/codec.h"
#include "linux/probe.h"
#include <array>
#include <cerrno>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <fcntl.h>
#if __has_include(<linux/fs.h>)
#include <linux/fs.h>
#endif
#include <linux/magic.h>
#include <sys/ioctl.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x " errno=" << errno << '\n'; return 1; } } while (false)
struct Tree { std::string path; ~Tree() { std::filesystem::remove_all(path); } };
struct Fd { int value; ~Fd() { if (value >= 0) close(value); } };

static std::string unescape(std::string_view text) {
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3 < text.size()
                && text[i+1] >= '0' && text[i+1] <= '7'
                && text[i+2] >= '0' && text[i+2] <= '7'
                && text[i+3] >= '0' && text[i+3] <= '7') {
            result += static_cast<char>((text[i+1]-'0')*64 + (text[i+2]-'0')*8 + text[i+3]-'0');
            i += 3;
        } else result += text[i];
    }
    return result;
}
// Match the descriptor's verified mount ID, or device + longest containing path
// when mount IDs are unavailable. Magic alone cannot distinguish ext2/3/4.
static std::string filesystem_type(const std::string& path, const struct stat& st,
        const DirectoryInfo& info) {
    std::ifstream input("/proc/self/mountinfo");
    std::string line, best_type; std::size_t best_length{};
    while (std::getline(input, line)) {
        std::istringstream row(line);
        std::uint64_t id{}; std::string parent, device, root, point, field;
        if (!(row >> id >> parent >> device >> root >> point)) continue;
        while (row >> field && field != "-") {}
        std::string type; if (!(row >> type)) continue;
        if (info.mount_id) { if (id == *info.mount_id) return type; continue; }
        if (device != std::to_string(major(st.st_dev)) + ":" + std::to_string(minor(st.st_dev))) continue;
        point = unescape(point);
        if ((point == "/" || path == point || path.starts_with(point + "/"))
                && point.size() > best_length) { best_length = point.size(); best_type = type; }
    }
    return best_type;
}

// Independent test inverse: public UTF-16 copies become bytes for comparison
// with readdir. Production codec is used only to prepare input paths/terms.
static std::string bytes(std::span<const uint16_t> text) {
    std::string result;
    for (std::size_t i = 0; i < text.size(); ++i) {
        uint32_t cp = text[i];
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) std::abort();
            cp = 0x10000 + ((cp - 0xd800) << 10) + text[i] - 0xdc00;
        } else if (cp >= 0xdc80 && cp <= 0xdcff) {
            result += static_cast<char>(cp - 0xdc00); continue;
        } else if (cp >= 0xdc00 && cp <= 0xdfff) std::abort();
        if (cp < 128) result += static_cast<char>(cp);
        else {
            const int extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            result += static_cast<char>((extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0) | (cp >> (6 * extra)));
            for (int j = extra - 1; j >= 0; --j) result += static_cast<char>(0x80 | ((cp >> (6 * j)) & 63));
        }
    }
    return result;
}
static auto units(const std::string& text) {
    const auto decoded = ffssw::linux_names::decode(text, ffssw::linux_names::NameForm::path);
    if (!decoded) std::abort();
    return std::vector<uint16_t>(decoded->begin(), decoded->end());
}
static std::expected<std::set<std::string>, int> listing(int fd) {
    int independent = openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (independent < 0) return std::unexpected(errno);
    DIR* dir = fdopendir(independent);
    if (!dir) { const int error = errno; close(independent); return std::unexpected(error); }
    std::set<std::string> names;
    errno = 0;
    while (auto* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name != "." && name != "..") names.insert(name);
    }
    const int error = errno; closedir(dir);
    if (error) return std::unexpected(error);
    return names;
}
static std::expected<std::set<std::string>, ffssw_status> search(
        ffssw::index& index, std::span<const uint16_t> term = {}) {
    auto query = index.search(term); if (!query) return std::unexpected(query.error());
    std::set<std::string> paths;
    std::array<ffssw_entry_id, 3> page{}; std::vector<uint16_t> buffer;
    for (;;) {
        const auto ids = query->next_page(page); if (!ids) return std::unexpected(ids.error());
        if (ids->empty()) break;
        for (auto id : *ids) {
            const auto path = query->path(id, buffer); if (!path) return std::unexpected(path.error());
            if (!paths.insert(bytes(*path)).second) return std::unexpected(FFSSW_INTERNAL_ERROR);
        }
    }
    return paths;
}
static int create(int fd, const std::string& name) {
    Fd file{openat(fd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)};
    return file.value >= 0 ? 0 : errno;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::filesystem::canonical(argv[1]).string() + "/ext4-live-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    Fd fd{open(tree.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)}; CHECK(fd.value >= 0);
    struct stat st{}; CHECK(fstat(fd.value, &st) == 0);
    const auto info = inspect_directory(fd.value, st, native_directory_probe());
    const auto type = filesystem_type(tree.path, st, info);
    struct statfs fs{}; CHECK(fstatfs(fd.value, &fs) == 0);
    std::cout << "filesystem=" << type << " magic=0x" << std::hex << fs.f_type << std::dec
        << " mount_id=" << (info.mount_id ? std::to_string(*info.mount_id) : "unknown") << '\n';
    if (type != "ext4" || fs.f_type != EXT4_SUPER_MAGIC) {
        std::cout << "SKIP live ext4: scratch filesystem is not identified as ext4\n"; return 77;
    }
    CHECK(info.filesystem == Filesystem::ext4_family);
#ifdef FS_IOC_GETFLAGS
    int flags{}; const int result = ioctl(fd.value, FS_IOC_GETFLAGS, &flags);
    if (result == 0) {
        CHECK(info.inode_flags == static_cast<uint32_t>(flags));
#ifdef FS_CASEFOLD_FL
        CHECK(info.casefold == ((flags & FS_CASEFOLD_FL) ? Casefold::enabled : Casefold::disabled));
#endif
        std::cout << "FS_IOC_GETFLAGS=0x" << std::hex << flags << std::dec << '\n';
    } else { CHECK(!info.inode_flags); std::cout << "FS_IOC_GETFLAGS errno=" << errno << '\n'; }
#endif
    std::cout << "casefold=" << (info.casefold == Casefold::enabled ? "enabled" :
        info.casefold == Casefold::disabled ? "disabled" : "unknown") << '\n';
    CHECK(create(fd.value, "Case") == 0);
    const int case_result = create(fd.value, "case");
    CHECK(case_result == 0 || case_result == EEXIST);
    CHECK(create(fd.value, "\xc3\xa9") == 0);
    const int normalization_result = create(fd.value, "e\xcc\x81");
    CHECK(normalization_result == 0 || normalization_result == EEXIST);
    if (info.casefold == Casefold::enabled) {
        CHECK(case_result == EEXIST && normalization_result == EEXIST);
        struct stat original{}, alias{};
        CHECK(fstatat(fd.value, "Case", &original, AT_SYMLINK_NOFOLLOW) == 0);
        CHECK(fstatat(fd.value, "case", &alias, AT_SYMLINK_NOFOLLOW) == 0);
        CHECK(original.st_ino == alias.st_ino && original.st_dev == alias.st_dev);
        CHECK(fstatat(fd.value, "\xc3\xa9", &original, AT_SYMLINK_NOFOLLOW) == 0);
        CHECK(fstatat(fd.value, "e\xcc\x81", &alias, AT_SYMLINK_NOFOLLOW) == 0);
        CHECK(original.st_ino == alias.st_ino && original.st_dev == alias.st_dev);
        std::cout << "casefold-specific aliases exercised\n";
    } else std::cout << "SKIP casefold-specific aliases: directory casefold is not confirmed enabled; deterministic ext4_flags covers hint states\n";
    const int raw_result = create(fd.value, "raw\xff");
    CHECK(raw_result == 0 || raw_result == EILSEQ || raw_result == EINVAL);
    std::cout << "raw-byte=" << (raw_result == 0 ? "exercised" : "SKIP rejected by filesystem") << '\n';
    CHECK(create(fd.value, "original") == 0);
    CHECK(linkat(fd.value, "original", fd.value, "hard-link", 0) == 0);
    CHECK(symlinkat("original", fd.value, "symbolic-link") == 0);
    CHECK(symlinkat("missing", fd.value, "dangling-link") == 0);
    auto before = listing(fd.value); CHECK(before);
    auto first = ffssw::index::open_folder(units(tree.path)); CHECK(first);
    CHECK(first->opening().status == FFSSW_OK && first->opening().skipped == 0);
    CHECK(search(*first) == *before);
    if (info.casefold == Casefold::enabled) {
        CHECK(!before->contains("case") && !before->contains("e\xcc\x81"));
        const auto case_alias = search(*first, units("case"));
        const auto normalization_alias = search(*first, units("e\xcc\x81"));
        CHECK(case_alias && case_alias->empty());
        CHECK(normalization_alias && normalization_alias->empty());
    }
    CHECK(unlinkat(fd.value, "original", 0) == 0);
    CHECK(create(fd.value, "original") == 0);
    CHECK(unlinkat(fd.value, "Case", 0) == 0);
    CHECK(create(fd.value, "after-reopen") == 0);
    auto after = listing(fd.value); CHECK(after && *before != *after);
    auto reopened = ffssw::index::open_folder(units(tree.path)); CHECK(reopened);
    CHECK(reopened->opening().status == FFSSW_OK && reopened->opening().skipped == 0);
    CHECK(search(*reopened) == *after);
    CHECK(search(*first) == *before);
    struct stat replacement{}, linked{};
    CHECK(fstatat(fd.value, "original", &replacement, AT_SYMLINK_NOFOLLOW) == 0);
    CHECK(fstatat(fd.value, "hard-link", &linked, AT_SYMLINK_NOFOLLOW) == 0);
    CHECK(replacement.st_ino != linked.st_ino);
    std::cout << "public search == independent readdir: before=" << before->size()
        << " after=" << after->size() << "; reopened mutation and pinned snapshot passed; no inode continuity assumed\n";
}
