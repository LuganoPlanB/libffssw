#include "walk.h"
#include "object_namespace.h"
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <new>
#include <unistd.h>

namespace ffssw::linux_fs {
namespace {
// close must not be retried after EINTR: Linux has already released the fd.
struct Fd {
    int value{-1};
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { if (value >= 0) ::close(value); }
    int release() { return std::exchange(value, -1); }
};
struct CloseDir { void operator()(DIR* dir) const { ::closedir(dir); } };
using Directory = std::unique_ptr<DIR, CloseDir>;
template<class Call> int retry(Call call) {
    int result;
    do { result = call(); } while (result < 0 && errno == EINTR);
    return result;
}
ffssw_status error(int value) {
    if (value == EACCES || value == EPERM) return FFSSW_ACCESS_DENIED;
    if (value == ENOENT || value == ENOTDIR || value == ELOOP) return FFSSW_INVALID_ARGUMENT;
    if (value == ENOMEM) return FFSSW_OUT_OF_MEMORY;
    return FFSSW_IO_ERROR;
}
bool fatal(int value) { return value == EMFILE || value == ENFILE || value == ENOMEM || value == EIO; }
bool same(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
struct Frame { Directory directory; struct stat metadata; std::size_t parent; DirectoryInfo info; std::uint64_t uncertainty; };
std::expected<int, ffssw_status> open_root(std::string_view path) {
    constexpr int flags = O_PATH | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
    Fd current(retry([&] { return ::open(path.front() == '/' ? "/" : ".", flags); }));
    if (current.value < 0) return std::unexpected(error(errno));
    while (!path.empty()) {
        const auto end = path.find('/');
        const auto part = path.substr(0, end);
        if (!part.empty() && part != ".") {
            const std::string component(part);
            const int next = retry([&] { return ::openat(current.value, component.c_str(), flags); });
            if (next < 0) return std::unexpected(error(errno));
            ::close(current.value);
            current.value = next;
        }
        if (end == path.npos) break;
        path.remove_prefix(end + 1);
    }
    // Resolution requires only search permission on ancestors; enumeration
    // requires read permission on the selected root itself.
    const int readable = retry([&] { return ::openat(current.value, ".",
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW); });
    if (readable < 0) return std::unexpected(error(errno));
    return readable;
}
}
static std::expected<std::uint64_t, ffssw_status> walk_opened(int root,
    const WalkVisitor& visitor, ScanCancellation cancel, WalkOptions options) {
    Fd fd(root);
    try {
        if (!visitor || !options.max_open_directories)
            return std::unexpected(FFSSW_INVALID_ARGUMENT);
        struct stat root_stat{};
        if (retry([&] { return ::fstat(fd.value, &root_stat); }) < 0)
            return std::unexpected(error(errno));
        const auto inspect = [&](int descriptor, const struct stat& metadata) {
            if (options.optional_probes) return inspect_directory(descriptor, metadata,
                options.probe ? *options.probe : native_directory_probe());
            return DirectoryInfo{};
        };
        auto root_info = inspect(fd.value, root_stat);
        if (options.directory) options.directory(fd.value, root_info, false);
        if (options.listing) options.listing(fd.value);
        Directory directory(::fdopendir(fd.value));
        if (!directory) return std::unexpected(error(errno));
        fd.release();
        std::vector<Frame> stack;
        std::uint64_t uncertainty = 1;
        stack.push_back({std::move(directory), root_stat, 0, root_info, uncertainty});
        std::uint64_t skipped{};
        while (!stack.empty()) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto& current = stack.back();
            errno = 0;
            auto* entry = ::readdir(current.directory.get());
            if (!entry) {
                if (errno == EINTR) continue;
                if (errno) return std::unexpected(error(errno));
                stack.pop_back();
                continue;
            }
            std::string_view name(entry->d_name);
            if (name == "." || name == "..") continue;
            const int parent_fd = ::dirfd(current.directory.get());
            const auto fault = [&](WalkOptions::Operation operation) {
                return options.fault ? options.fault(operation, parent_fd, name) : 0;
            };
            struct stat metadata{};
            // Do not trust d_type, including DT_UNKNOWN. fstatat also preserves
            // symlink identity and never opens a FIFO or device.
            const int metadata_error = fault(WalkOptions::Operation::metadata);
            if (metadata_error || retry([&] { return ::fstatat(parent_fd, entry->d_name, &metadata, AT_SYMLINK_NOFOLLOW); }) < 0) {
                if (metadata_error) errno = metadata_error;
                if (fatal(errno)) return std::unexpected(error(errno));
                ++skipped; continue;
            }
            const auto visit = [&](const DirectoryInfo& info, std::uint64_t unknown) {
                return visitor(current.parent, name, metadata, info, unknown);
            };
            if (!S_ISDIR(metadata.st_mode)) {
                auto token = visit(current.info, current.uncertainty);
                if (!token) return std::unexpected(token.error());
                continue;
            }
            if (stack.size() >= options.max_open_directories)
                return std::unexpected(FFSSW_IO_ERROR);
            const int open_error = fault(WalkOptions::Operation::open_directory);
            Fd child(open_error ? -1 : retry([&] { return ::openat(parent_fd, entry->d_name,
                O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW); }));
            if (child.value < 0) {
                if (open_error) errno = open_error;
                if (fatal(errno)) return std::unexpected(error(errno));
                DirectoryInfo unknown;
                auto token = visit(unknown, ++uncertainty);
                if (!token) return std::unexpected(token.error());
                ++skipped; continue;
            }
            struct stat opened{};
            if (retry([&] { return ::fstat(child.value, &opened); }) < 0)
                return std::unexpected(error(errno));
            auto info = same(metadata, opened) ? inspect(child.value, opened) : DirectoryInfo{};
            const auto child_uncertainty = ++uncertainty;
            auto token = visit(info, child_uncertainty);
            if (!token) return std::unexpected(token.error());
            struct stat after_visit{};
            if (retry([&] { return ::fstatat(parent_fd, entry->d_name, &after_visit, AT_SYMLINK_NOFOLLOW); }) < 0) {
                if (fatal(errno)) return std::unexpected(error(errno));
                ++skipped; continue;
            }
            if (!same(metadata, after_visit)) { ++skipped; continue; }
            bool cycle = false;
            for (const auto& ancestor : stack)
                if (possible_directory_alias(ancestor.metadata, ancestor.info, opened, info)) cycle = true;
            if (!same(metadata, opened) || cycle) { ++skipped; continue; }
            const bool transition = mount_transition(current.metadata, current.info, opened, info);
            if (options.directory) options.directory(child.value, info, transition);
            if (options.reuse && options.reuse(*token)) continue;
            if (options.listing) options.listing(child.value);
            Directory next(::fdopendir(child.value));
            if (!next) return std::unexpected(error(errno));
            child.release();
            stack.push_back({std::move(next), opened, *token, info, child_uncertainty});
        }
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        return skipped;
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
std::expected<std::uint64_t, ffssw_status> walk(const char* root,
    const WalkVisitor& visitor, ScanCancellation cancel, WalkOptions options) {
    try {
        if (!root || !*root || !visitor || !options.max_open_directories)
            return std::unexpected(FFSSW_INVALID_ARGUMENT);
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        auto opened = open_root(root);
        if (!opened) return std::unexpected(opened.error());
        return walk_opened(*opened, visitor, cancel, std::move(options));
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
std::expected<std::uint64_t, ffssw_status> walk(int root,
    const WalkVisitor& visitor, ScanCancellation cancel, WalkOptions options) {
    try {
        if (!visitor || !options.max_open_directories) return std::unexpected(FFSSW_INVALID_ARGUMENT);
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        const int opened = retry([&] { return ::openat(root, ".",
            O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW); });
        if (opened < 0) return std::unexpected(error(errno));
        return walk_opened(opened, visitor, cancel, std::move(options));
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
}
