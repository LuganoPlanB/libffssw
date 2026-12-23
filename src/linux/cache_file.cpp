#include "cache_file.h"
#include "codec.h"
#include "cache/file.h"
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <linux/magic.h>
#if __has_include(<linux/openat2.h>) && !defined(FFSSW_CACHE_NO_OPENAT2)
#include <linux/openat2.h>
#endif
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/random.h>
#include <utility>

namespace ffssw::linux_fs {
namespace {
struct Fd {
    int value;
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : value(std::exchange(other.value, -1)) {}
    ~Fd() { if (value >= 0) ::close(value); }
};
template<class F> auto retry(F f) {
    decltype(f()) result;
    do { result = f(); } while (result < 0 && errno == EINTR);
    return result;
}
CacheReadError error(int e) {
    if (e == ENOENT) return CacheReadError::missing;
    if (e == EACCES || e == EPERM || e == ELOOP || e == ENOTDIR || e == EXDEV)
        return CacheReadError::unsafe_location;
    return CacheReadError::io;
}
int open_component(int parent, const char* name, int flags, CacheReadProbe probe,
                   bool leaf = false) {
#if defined(RESOLVE_BENEATH) && defined(SYS_openat2)
    if (!probe.fallback) {
        open_how how{};
        how.flags = static_cast<unsigned>(flags | O_CLOEXEC | O_NOFOLLOW);
        how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS;
        if (leaf) how.resolve |= RESOLVE_NO_XDEV;
        Fd fd(retry([&] { return int(::syscall(SYS_openat2, parent, name, &how, sizeof(how))); }));
        if (fd.value >= 0 && probe.visit) probe.visit(CacheReadProbe::Step::openat2_open, fd.value, probe.context);
        if (fd.value >= 0 || (errno != ENOSYS && errno != EINVAL && errno != E2BIG)) return std::exchange(fd.value, -1);
    }
#else
    (void)leaf;
#endif
    Fd fd(retry([&] { return ::openat(parent, name, flags | O_CLOEXEC | O_NOFOLLOW); }));
    if (fd.value >= 0 && probe.visit) probe.visit(CacheReadProbe::Step::fallback_open, fd.value, probe.context);
    return std::exchange(fd.value, -1);
}
bool local_filesystem(int fd) {
    struct statfs fs{};
    if (::fstatfs(fd, &fs)) return false;
    // Unknown/remote/pseudo providers fail closed. No format promises for them.
    return fs.f_type == EXT4_SUPER_MAGIC || fs.f_type == BTRFS_SUPER_MAGIC ||
           fs.f_type == TMPFS_MAGIC || fs.f_type == OVERLAYFS_SUPER_MAGIC ||
           fs.f_type == XFS_SUPER_MAGIC;
}
bool safe_ancestor(const struct stat& st, uid_t user) {
    return S_ISDIR(st.st_mode) && (st.st_uid == 0 || st.st_uid == user) &&
        (!(st.st_mode & 0022) || (st.st_uid == 0 && (st.st_mode & S_ISVTX)));
}
bool same_mount(int parent, int file, const struct stat& a, const struct stat& b) {
    if (a.st_dev != b.st_dev) return false;
    struct statx pa{}, pb{};
    if (::statx(parent, "", AT_EMPTY_PATH, STATX_MNT_ID, &pa) == 0 &&
        ::statx(file, "", AT_EMPTY_PATH, STATX_MNT_ID, &pb) == 0 &&
        (pa.stx_mask & STATX_MNT_ID) && (pb.stx_mask & STATX_MNT_ID))
        return pa.stx_mnt_id == pb.stx_mnt_id;
    // Mount administration is trusted; fstat remains available on old kernels.
    return true;
}
bool readable_metadata(struct stat st, uid_t user) {
    // A verified directory entry may be atomically replaced after open. Zero
    // links on its pinned old inode is safe; multiple links are always denied.
    if (st.st_nlink == 0) st.st_nlink = 1;
    return private_cache_metadata(st, user, false);
}
struct Location {
    Fd parent;
    std::string leaf;
    struct stat metadata;
};
std::expected<Location, CacheReadError> prepare_location(std::u16string_view path,
                                                       CacheReadProbe probe = {}) {
    auto encoded = linux_names::encode(path, linux_names::NameForm::path);
    if (!encoded || encoded->size() < 2 || encoded->front() != '/')
        return std::unexpected(CacheReadError::unsafe_location);
    std::vector<std::string> components;
    for (size_t start = 1; start <= encoded->size();) {
        auto end = encoded->find('/', start);
        if (end == std::string::npos) end = encoded->size();
        auto part = encoded->substr(start, end - start);
        if (part.empty() || part == "." || part == "..")
            return std::unexpected(CacheReadError::unsafe_location);
        components.push_back(std::move(part));
        start = end + 1;
    }
    Fd parent(retry([] { return ::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC); }));
    if (parent.value < 0) return std::unexpected(error(errno));
    const auto user = ::geteuid();
    struct stat st{};
    if (::fstat(parent.value, &st) || !safe_ancestor(st, user))
        return std::unexpected(CacheReadError::unsafe_location);
    for (size_t i = 0; i + 1 < components.size(); ++i) {
        Fd next(open_component(parent.value, components[i].c_str(), O_PATH | O_DIRECTORY, probe));
        if (next.value < 0) return std::unexpected(error(errno));
        if (::fstat(next.value, &st) || !safe_ancestor(st, user))
            return std::unexpected(CacheReadError::unsafe_location);
        std::swap(parent.value, next.value);
    }
    if (!private_cache_metadata(st, user, true) || !local_filesystem(parent.value))
        return std::unexpected(CacheReadError::unsafe_location);
    return Location{std::move(parent), std::move(components.back()), st};
}
}
bool private_cache_metadata(const struct stat& st, uid_t user, bool directory) {
    return st.st_uid == user && !(st.st_mode & 0077) && !(st.st_mode & 07000) &&
        (directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode) && st.st_nlink == 1);
}
std::expected<std::vector<std::byte>, CacheReadError> read_cache_file(
    std::u16string_view path, size_t limit, CacheReadProbe probe) {
    limit = std::min(limit, cache::checkpoint_limit);
    auto location = prepare_location(path, probe);
    if (!location) return std::unexpected(location.error());
    auto& parent = location->parent;
    const auto& st = location->metadata;
    const auto user = ::geteuid();
    auto visit = [&](CacheReadProbe::Step step, int fd) {
        if (probe.visit) probe.visit(step, fd, probe.context);
    };
    visit(CacheReadProbe::Step::parent_opened, parent.value);
    // O_PATH pins even a raced special file without opening a device. Reject
    // symlinks/nonregular objects before acquiring a readable descriptor.
    Fd pinned(open_component(parent.value, location->leaf.c_str(), O_PATH, probe, true));
    if (pinned.value < 0) return std::unexpected(error(errno));
    struct stat before{};
    if (::fstat(pinned.value, &before) || !readable_metadata(before, user) ||
        !same_mount(parent.value, pinned.value, st, before))
        return std::unexpected(CacheReadError::unsafe_location);
    if (before.st_size < 0 || uint64_t(before.st_size) > limit)
        return std::unexpected(CacheReadError::too_large);
    // This is a trusted procfs descriptor reference, not a caller path. If
    // procfs is unavailable, fail closed. Keep pinned alive through reopening.
    Fd descriptors(::open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    struct statfs proc{};
    if (descriptors.value < 0 || ::fstatfs(descriptors.value, &proc) || proc.f_type != PROC_SUPER_MAGIC)
        return std::unexpected(CacheReadError::io);
    auto number = std::to_string(pinned.value);
    Fd file(retry([&] { return ::openat(descriptors.value, number.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC); }));
    if (file.value < 0) return std::unexpected(error(errno));
    struct stat opened{};
    if (::fstat(file.value, &opened) || opened.st_dev != before.st_dev || opened.st_ino != before.st_ino ||
        !readable_metadata(opened, user))
        return std::unexpected(CacheReadError::unsafe_location);
    before = opened;
    if (before.st_size < 0 || uint64_t(before.st_size) > limit)
        return std::unexpected(CacheReadError::too_large);
    visit(CacheReadProbe::Step::file_opened, file.value);
    std::vector<std::byte> bytes(static_cast<size_t>(before.st_size));
    size_t pos = 0;
    while (pos < bytes.size()) {
        visit(CacheReadProbe::Step::before_read, file.value);
        auto n = retry([&] { return ::read(file.value, bytes.data() + pos,
            std::min<size_t>(bytes.size() - pos, 1024 * 1024)); });
        if (n < 0) return std::unexpected(error(errno));
        if (!n) return std::unexpected(CacheReadError::invalid);
        pos += static_cast<size_t>(n);
    }
    visit(CacheReadProbe::Step::after_read, file.value);
    std::byte extra{};
    auto n = retry([&] { return ::read(file.value, &extra, 1); });
    if (n < 0) return std::unexpected(error(errno));
    struct stat after{};
    if (::fstat(file.value, &after)) return std::unexpected(CacheReadError::io);
    if (!readable_metadata(after, user))
        return std::unexpected(CacheReadError::unsafe_location);
    if (n || before.st_size != after.st_size ||
        before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
        (after.st_nlink != 0 && (before.st_ctim.tv_sec != after.st_ctim.tv_sec || before.st_ctim.tv_nsec != after.st_ctim.tv_nsec)))
        return std::unexpected(CacheReadError::invalid);
    return bytes;
}
namespace {
class CacheWriter final : public cache::FileIo {
    std::u16string_view path_;
    CacheWriteProbe probe_;
    Fd parent_{-1}, file_{-1};
    std::string leaf_, temporary_;
    struct stat parent_metadata_{};
    bool renamed_{};

    bool fails(CacheWriteProbe::Step step, std::string_view name) {
        return probe_.visit && probe_.visit(step, parent_.value, name, file_.value, probe_.context);
    }
    std::expected<void, cache::Error> destination_safe() {
        Fd target(open_component(parent_.value, leaf_.c_str(), O_PATH, {}, true));
        if (target.value < 0) {
            if (errno == ENOENT) return {};
            return std::unexpected(error(errno) == CacheReadError::unsafe_location
                ? cache::Error::unsafe_location : cache::Error::io);
        }
        struct stat st{};
        if (::fstat(target.value, &st) || !readable_metadata(st, ::geteuid()) ||
            !same_mount(parent_.value, target.value, parent_metadata_, st))
            return std::unexpected(cache::Error::unsafe_location);
        return {};
    }
    bool owns_temporary() const noexcept {
        if (temporary_.empty() || file_.value < 0) return false;
        struct stat fd{}, name{};
        return ::fstat(file_.value, &fd) == 0 &&
            ::fstatat(parent_.value, temporary_.c_str(), &name, AT_SYMLINK_NOFOLLOW) == 0 &&
            fd.st_dev == name.st_dev && fd.st_ino == name.st_ino;
    }
  public:
    CacheWriter(std::u16string_view path, CacheWriteProbe probe) : path_(path), probe_(probe) {}
    ~CacheWriter() override { cleanup(); }
    bool renamed() const noexcept { return renamed_; }
    std::expected<void, cache::Error> begin() override {
        auto location = prepare_location(path_);
        if (!location) return std::unexpected(location.error() == CacheReadError::unsafe_location
            ? cache::Error::unsafe_location : cache::Error::io);
        // Reopen dot on the pinned inode for directory fsync. Never re-resolve
        // the caller path, even if a same-user rename moves this parent.
        Fd parent(retry([&] { return ::openat(location->parent.value, ".",
            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); }));
        if (parent.value < 0) return std::unexpected(error(errno) == CacheReadError::unsafe_location
            ? cache::Error::unsafe_location : cache::Error::io);
        struct stat st{};
        if (::fstat(parent.value, &st) || !private_cache_metadata(st, ::geteuid(), true) ||
            st.st_dev != location->metadata.st_dev || st.st_ino != location->metadata.st_ino)
            return std::unexpected(cache::Error::unsafe_location);
        std::swap(parent_.value, parent.value);
        parent_metadata_ = st;
        leaf_ = std::move(location->leaf);
        if (auto result = destination_safe(); !result) return result;
        for (int attempt = 0; attempt < 64; ++attempt) {
            std::array<unsigned char, 16> random{};
            size_t pos = 0;
            while (pos < random.size()) {
                auto got = retry([&] { return ::getrandom(random.data() + pos, random.size() - pos, 0); });
                if (got <= 0) return std::unexpected(cache::Error::io);
                pos += static_cast<size_t>(got);
            }
            std::string candidate = ".ffssw-";
            for (auto byte : random) {
                candidate.push_back("0123456789abcdef"[byte >> 4]);
                candidate.push_back("0123456789abcdef"[byte & 15]);
            }
            candidate += ".tmp";
            if (candidate == leaf_) continue;
            if (fails(CacheWriteProbe::Step::candidate, candidate))
                return std::unexpected(cache::Error::io);
            int fd = retry([&] { return ::openat(parent_.value, candidate.c_str(),
                O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600); });
            if (fd < 0) {
                if (errno == EEXIST) continue;
                return std::unexpected(error(errno) == CacheReadError::unsafe_location
                    ? cache::Error::unsafe_location : cache::Error::io);
            }
            // Arm only after O_EXCL establishes ownership. All subsequent
            // callbacks and failures are guarded by the instance destructor.
            file_.value = fd;
            temporary_.swap(candidate);
            if (::fchmod(file_.value, 0600) || fails(CacheWriteProbe::Step::created, temporary_))
                return std::unexpected(cache::Error::io);
            // Casefold filesystems can alias differently spelled names. Never
            // write if creation unexpectedly established the destination itself.
            struct stat created{}, destination{};
            if (::fstat(file_.value, &created)) return std::unexpected(cache::Error::io);
            if (!private_cache_metadata(created, ::geteuid(), false))
                return std::unexpected(cache::Error::unsafe_location);
            if (::fstatat(parent_.value, leaf_.c_str(), &destination, AT_SYMLINK_NOFOLLOW) == 0) {
                if (created.st_dev == destination.st_dev && created.st_ino == destination.st_ino)
                    return std::unexpected(cache::Error::unsafe_location);
            } else if (errno != ENOENT) return std::unexpected(cache::Error::io);
            return {};
        }
        return std::unexpected(cache::Error::io);
    }
    std::expected<size_t, cache::Error> write(std::span<const std::byte> bytes) override {
        if (fails(CacheWriteProbe::Step::write, temporary_)) return std::unexpected(cache::Error::io);
        auto chunk = bytes.first(std::min<size_t>(bytes.size(), 1024 * 1024));
        auto n = retry([&] { return probe_.write_call
            ? probe_.write_call(file_.value, chunk, probe_.context)
            : ::write(file_.value, chunk.data(), chunk.size()); });
        if (n < 0 || static_cast<size_t>(n) > chunk.size()) return std::unexpected(cache::Error::io);
        return static_cast<size_t>(n);
    }
    std::expected<void, cache::Error> flush() override {
        if (fails(CacheWriteProbe::Step::file_sync, temporary_) ||
            retry([&] { return ::fsync(file_.value); }))
            return std::unexpected(cache::Error::io);
        return {};
    }
    std::expected<void, cache::Error> replace() override {
        if (fails(CacheWriteProbe::Step::rename, temporary_)) return std::unexpected(cache::Error::io);
        struct stat st{}, parent{};
        if (!owns_temporary() || ::fstat(file_.value, &st) ||
            !private_cache_metadata(st, ::geteuid(), false) || (st.st_mode & 0777) != 0600 ||
            ::fstat(parent_.value, &parent) || !private_cache_metadata(parent, ::geteuid(), true))
            return std::unexpected(cache::Error::unsafe_location);
        if (auto result = destination_safe(); !result) return result;
        if (::renameat(parent_.value, temporary_.c_str(), parent_.value, leaf_.c_str()))
            return std::unexpected(cache::Error::io);
        renamed_ = true;
        temporary_.clear();
        if (fails(CacheWriteProbe::Step::directory_sync, {}) ||
            retry([&] { return ::fsync(parent_.value); }))
            return std::unexpected(cache::Error::io);
        return {};
    }
    void cleanup() noexcept override {
        // A same-user substitution is outside the trust boundary, but never
        // remove an unrelated inode occupying the old temporary name.
        if (owns_temporary()) ::unlinkat(parent_.value, temporary_.c_str(), 0);
        temporary_.clear();
        if (file_.value >= 0) ::close(std::exchange(file_.value, -1));
    }
};
}
std::expected<void, CacheWriteError> write_cache_file(std::u16string_view path,
    std::span<const std::byte> bytes, CacheWriteProbe probe) {
    if (bytes.size() > cache::checkpoint_limit) return std::unexpected(CacheWriteError::too_large);
    CacheWriter io(path, probe);
    auto result = cache::write(bytes, io);
    if (result) return {};
    if (io.renamed()) return std::unexpected(CacheWriteError::durability_uncertain);
    if (result.error() == cache::Error::unsafe_location) return std::unexpected(CacheWriteError::unsafe_location);
    return std::unexpected(CacheWriteError::io);
}
}
