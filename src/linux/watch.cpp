#include "watch.h"
#include "delta.h"
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/inotify.h>
#include <sys/vfs.h>
#include <linux/magic.h>
#include <limits>
#include <unistd.h>

namespace ffssw::linux_fs {
namespace {
class NativeEvents final : public WatchEvents {
public:
    ~NativeEvents() override { close(); }
    void stop() override { close(); }
    bool reset() override {
        close();
        decoder_ = {};
        do { fd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC); }
        while (fd_ < 0 && errno == EINTR);
        return fd_ >= 0;
    }
    bool add(int directory) override {
        struct stat metadata{};
        struct statfs filesystem{};
        if (::fstat(directory, &metadata) < 0 || ::fstatfs(directory, &filesystem) < 0)
            return false;
        // Remote and unrecognized providers cannot promise local event coverage.
        if (filesystem.f_type != EXT4_SUPER_MAGIC && filesystem.f_type != BTRFS_SUPER_MAGIC &&
            filesystem.f_type != TMPFS_MAGIC && filesystem.f_type != OVERLAYFS_SUPER_MAGIC)
            return false;
        // proc resolves the already verified descriptor, including renamed roots.
        // IN_DONT_FOLLOW would watch the proc symlink instead of that directory.
        char path[64];
        std::snprintf(path, sizeof(path), "/proc/self/fd/%d", directory);
        int result;
        do { result = ::inotify_add_watch(fd_, path, IN_ONLYDIR | IN_CREATE |
            IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_MODIFY |
            IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT); }
        while (result < 0 && errno == EINTR);
        // Aliases return the same wd; identical masks preserve all subscriptions.
        return result >= 0 && decoder_.add(result,
            {static_cast<std::uint64_t>(metadata.st_dev), static_cast<std::uint64_t>(metadata.st_ino)});
    }
    std::expected<bool, ffssw_status> drain() override {
        auto hints = changes();
        if (!hints) return std::unexpected(hints.error());
        return hints->reconcile || !hints->dirty.empty();
    }
    std::expected<WatchHints, ffssw_status> changes() override {
        return collect_watch_events(decoder_, [&](std::span<std::byte> bytes)
            -> std::expected<std::size_t, int> {
            auto count = ::read(fd_, bytes.data(), bytes.size());
            if (count < 0) return std::unexpected(errno);
            return static_cast<std::size_t>(count);
        });
    }
private:
    void close() { if (fd_ >= 0) ::close(std::exchange(fd_, -1)); }
    int fd_{-1};
    WatchDecoder decoder_;
};
}
std::unique_ptr<WatchEvents> native_watch_events() { return std::make_unique<NativeEvents>(); }
std::expected<WatchStart, ffssw_status> WatchSession::scan(int root,
    ScanCancellation cancel, WalkOptions options, std::size_t max_attempts, DeltaTree* cache,
    const ScanOperation* operation) {
    try {
        if (!events_ || !max_attempts || max_attempts > 64)
            return std::unexpected(FFSSW_INVALID_ARGUMENT);
        lost_ = lost_ || active_;
        active_ = false;
        struct Cleanup { WatchEvents* events; bool keep{};
            ~Cleanup() { if (!keep) events->stop(); } } cleanup{events_.get()};
        for (std::size_t attempt = 1; attempt <= max_attempts; ++attempt) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto topology = topology_reader_ ? topology_reader_() :
                std::expected<std::string, ffssw_status>(std::unexpected(FFSSW_IO_ERROR));
            bool covered = events_->reset() && topology.has_value() && !options.force_reconciliation;
            bool listing_started{}, late_loss{};
            auto watched = options;
            watched.directory = [&](int fd, const DirectoryInfo& info, bool transition) {
                // Registration precedes both user hooks and the first readdir.
                if (covered && !events_->add(fd)) { covered = false; late_loss = listing_started; }
                if (options.directory) options.directory(fd, info, transition);
            };
            watched.listing = [&](int fd) { listing_started = true; if (options.listing) options.listing(fd); };
            const auto scan_tree = [&](WalkOptions walk_options) -> std::expected<SourceSnapshot, ffssw_status> {
                if (operation) return (*operation)(std::move(walk_options));
                if (cache) return cache->reconcile(root, {{}, true}, cancel, std::move(walk_options));
                // Copy option arguments before acquiring descriptor ownership.
                int owned;
                do { owned = ::fcntl(root, F_DUPFD_CLOEXEC, 0); }
                while (owned < 0 && errno == EINTR);
                if (owned < 0) return std::unexpected(FFSSW_IO_ERROR);
                TreeSource tree(owned, std::move(walk_options));
                return tree.scan(cancel);
            };
            auto candidate = scan_tree(std::move(watched));
            if (!candidate) return std::unexpected(candidate.error());
            // Inaccessible/replaced children cannot claim continuous coverage.
            if (covered && candidate->skipped) { covered = false; late_loss = true; }
            if (!covered) {
                // A late watch failure may hide edits to an earlier listing.
                // Discard that candidate and reconcile once with no watch claim.
                events_->stop();
                if (!late_loss) {
                    lost_ = false;
                    return WatchStart{std::move(*candidate), false, attempt};
                }
                auto reconciled = scan_tree(options);
                if (!reconciled) return std::unexpected(reconciled.error());
                lost_ = false;
                return WatchStart{std::move(*reconciled), false, attempt};
            }
            auto changed = events_->drain();
            if (!changed) return std::unexpected(changed.error());
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto after_topology = topology_reader_();
            if (!*changed && after_topology && *topology == *after_topology) {
                if (epoch_ == std::numeric_limits<std::uint64_t>::max())
                    return std::unexpected(FFSSW_INTERNAL_ERROR);
                topology_ = std::move(*topology);
                active_ = true; lost_ = false; ++epoch_;
                cleanup.keep = true;
                return WatchStart{std::move(*candidate), true, attempt, epoch_};
            }
            // Rebuild every listing, covering newly created and moved-in trees.
        }
        return std::unexpected(FFSSW_IO_ERROR);
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
}
