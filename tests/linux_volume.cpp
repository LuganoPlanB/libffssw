#include "linux/source.h"
#include "libffssw.hpp"
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
namespace fs = std::filesystem;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (0)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
int main() {
    char pattern[] = "volume-cpp-XXXXXX"; CHECK(mkdtemp(pattern)); Tree tree{pattern};
    fs::create_directory(tree.path / "denied"); std::ofstream(tree.path / "denied/hidden").put('x');
    int fd = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    int duplicate = dup(fd); CHECK(duplicate >= 0);
    auto public_first = ffssw::index::open_volume(ffssw_root_directory_fd(fd));
    auto public_second = ffssw::index::open_volume(ffssw_root_directory_fd(duplicate));
    CHECK(public_first && public_second);
    close(fd); close(duplicate);
    CHECK(public_first->opening().status == FFSSW_OK && public_second->opening().skipped == 0);
    auto first_query = public_first->search(), second_query = public_second->search();
    CHECK(first_query && second_query);
    ffssw_entry_id ids[8];
    auto first_page = first_query->next_page(ids), second_page = second_query->next_page(ids);
    CHECK(first_page && second_page && first_page->size() == 2 && second_page->size() == 2);
    fd = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    auto index = make_live_index(fd, {}); CHECK(index);
    CHECK((*index)->source && (*index)->generation.skipped == 0);
    auto renamed = tree.path.string() + "-renamed"; fs::rename(tree.path, renamed); tree.path = renamed;
    close(fd); std::ofstream(tree.path / "new").put('x');
    auto scan = (*index)->source->scan({}); CHECK(scan && scan->snapshot->entries().size() == 4);
    fd = open(tree.path.c_str(), O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    WalkOptions options;
    options.directory = [](int descriptor, const DirectoryInfo&, bool) {
        if (!(fcntl(descriptor, F_GETFD) & FD_CLOEXEC)) std::abort();
    };
    options.fault = [](WalkOptions::Operation op, int, std::string_view name) {
        return op == WalkOptions::Operation::open_directory && name == "denied" ? EACCES : 0;
    };
    TreeSource partial(fcntl(fd, F_DUPFD_CLOEXEC, 0), options);
    scan = partial.scan({}); CHECK(scan && scan->skipped == 1 && scan->snapshot->entries().size() == 3);
    fs::permissions(tree.path / "denied", fs::perms::none);
    auto permission = make_live_index(fd, {});
    if (geteuid() != 0) {
        CHECK(permission && (*permission)->generation.skipped == 1);
        auto public_partial = ffssw::index::open_volume(ffssw_root_directory_fd(fd));
        CHECK(public_partial && public_partial->opening().status == FFSSW_PARTIAL && public_partial->opening().skipped == 1);
    } else std::cout << "permission denial not exercised: privileged uid\n";
    fs::permissions(tree.path, fs::perms::none);
    auto denied = make_live_index(fd, {});
    if (geteuid() != 0) CHECK(!denied && denied.error() == FFSSW_ACCESS_DENIED);
    fs::permissions(tree.path, fs::perms::owner_all);
    fs::permissions(tree.path / "denied", fs::perms::owner_all);
    close(fd);
    return 0;
}
