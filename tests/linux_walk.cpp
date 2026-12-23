#include "linux/walk.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
static int descriptors() {
    DIR* dir = opendir("/proc/self/fd");
    if (!dir) return -1;
    int count = 0;
    while (readdir(dir)) ++count;
    closedir(dir); return count;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/walk-XXXXXX";
    CHECK(fs::is_directory(argv[1]));
    CHECK(mkdtemp(pattern.data()));
    Tree tree{pattern};
    std::map<std::string, bool> oracle;
    const auto file = [&](const std::string& path) {
        std::ofstream(tree.path / path).put('x'); oracle[path] = false;
    };
    const auto directory = [&](const std::string& path) {
        fs::create_directory(tree.path / path); oracle[path] = true;
    };
    file(".hidden"); directory("empty"); directory("ordinary"); file("ordinary/file");
    fs::create_symlink("missing", tree.path / "dangling"); oracle["dangling"] = false;
    fs::create_symlink(".", tree.path / "loop"); oracle["loop"] = false;
    CHECK(mkfifo((tree.path / "fifo").c_str(), 0600) == 0); oracle["fifo"] = false;
    for (int i = 0; i < 500; ++i) file("wide-" + std::to_string(i));
    int root = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(root >= 0);
    int current = dup(root);
    std::string deep;
    const std::string component(100, 'd');
    for (int i = 0; i < 45; ++i) {
        CHECK(mkdirat(current, component.c_str(), 0700) == 0);
        int next = openat(current, component.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        close(current); current = next; CHECK(current >= 0);
        deep += (deep.empty() ? "" : "/") + component;
        oracle[deep] = true;
    }
    close(current); close(root);
    const int before = descriptors(); CHECK(before > 0);
    const auto compare = [&]() {
        std::vector<std::string> paths{""};
        std::map<std::string, bool> actual;
        auto result = walk(tree.path.c_str(), [&](std::size_t parent, std::string_view name, const struct stat& st, const auto&, auto)
            -> std::expected<std::size_t, ffssw_status> {
            auto path = paths.at(parent) + (parent ? "/" : "") + std::string(name);
            actual[path] = S_ISDIR(st.st_mode); paths.push_back(path); return paths.size() - 1;
        });
        return result && *result == 0 && actual == oracle;
    };
    CHECK(compare());
    WalkVisitor ignore = [](auto, auto, const auto&, const auto&, auto) -> std::expected<std::size_t, ffssw_status> { return 0; };
    CHECK(walk((tree.path / deep).c_str(), ignore)); // root longer than PATH_MAX
    auto limited = walk(tree.path.c_str(), ignore, {}, {4});
    CHECK(!limited && limited.error() == FFSSW_IO_ERROR);
    for (const auto& suffix : {"loop", "loop/", "loop/.", "loop/ordinary"}) {
        auto result = walk((tree.path / suffix).c_str(), ignore);
        CHECK(!result && result.error() == FFSSW_INVALID_ARGUMENT);
    }
    auto missing = walk((tree.path / "absent").c_str(), ignore);
    CHECK(!missing && missing.error() == FFSSW_INVALID_ARGUMENT);
    auto regular = walk((tree.path / ".hidden").c_str(), ignore);
    CHECK(!regular && regular.error() == FFSSW_INVALID_ARGUMENT);
    fs::create_directories(tree.path / "search-only/readable");
    CHECK(chmod((tree.path / "search-only").c_str(), 0100) == 0);
    auto searchable = walk((tree.path / "search-only/readable").c_str(), ignore);
    auto unreadable = walk((tree.path / "search-only").c_str(), ignore);
    CHECK(chmod((tree.path / "search-only").c_str(), 0700) == 0);
    CHECK(searchable && *searchable == 0);
    if (geteuid() != 0) CHECK(!unreadable && unreadable.error() == FFSSW_ACCESS_DENIED);
    else std::cout << "permission denial not exercised: privileged uid\n";
    directory("replace"); file("replace/old");
    for (int trial = 0; trial < 20; ++trial) {
        bool replaced = false, escaped = false;
        auto result = walk(tree.path.c_str(), [&](auto parent, std::string_view name, const auto&, const auto&, auto)
            -> std::expected<std::size_t, ffssw_status> {
            if (name == "replace" && !replaced) {
                fs::rename(tree.path / "replace", tree.path / "saved");
                fs::create_directory(tree.path / "replace");
                std::ofstream(tree.path / "replace/wrong").put('x'); replaced = true;
                return 1;
            }
            // readdir may return the replacement name again after mutation;
            // traversing that independently observed identity is legitimate.
            if (name == "wrong" && parent == 1) escaped = true;
            return 0;
        });
        CHECK(result && *result == 1 && replaced && !escaped);
        fs::remove_all(tree.path / "replace"); fs::rename(tree.path / "saved", tree.path / "replace");
        CHECK(descriptors() == before);
    }
    CHECK(descriptors() == before);
}
