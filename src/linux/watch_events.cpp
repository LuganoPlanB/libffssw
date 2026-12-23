#include "watch.h"
#include <array>
#include <cstring>
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace ffssw::linux_fs {
bool WatchDecoder::add(int wd, WatchDirectory directory) {
    if (lost_ || wd < 0 || retiring_.contains(wd) || retired_.contains(wd) ||
        watches_.size() + retired_.size() >= 65536) { lost_ = true; return false; }
    auto [found, inserted] = watches_.emplace(wd, directory);
    if (!inserted && found->second != directory) { lost_ = true; return false; }
    return true; // aliases map to the same object; all occurrences are dirty
}
std::expected<void, ffssw_status> WatchDecoder::parse(std::span<const std::byte> bytes) {
    const auto gap = [&]() -> std::expected<void, ffssw_status> {
        lost_ = true; return std::unexpected(FFSSW_REBUILD_REQUIRED);
    };
    if (lost_ || bytes.empty() || bytes.size() > 16384) return gap();
    while (!bytes.empty()) {
        if (bytes.size() < sizeof(inotify_event)) return gap();
        inotify_event event{};
        std::memcpy(&event, bytes.data(), sizeof(event));
        if (event.len > bytes.size() - sizeof(event)) return gap();
        if (event.len > 256 || event.len % 4) return gap();
        if (!event.len && (event.mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)))
            return gap();
        if (event.len && !std::memchr(bytes.data() + sizeof(event), 0, event.len)) return gap();
        bytes = bytes.subspan(sizeof(event) + event.len);
        if (event.mask & (IN_Q_OVERFLOW | IN_UNMOUNT)) return gap();
        const auto known = watches_.find(event.wd);
        if (known == watches_.end()) return gap();
        if (event.mask & IN_IGNORED) {
            if (!retiring_.erase(event.wd)) return gap();
            retired_.insert(event.wd);
            watches_.erase(known); pending_.reconcile = true;
            continue;
        }
        constexpr auto changes = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
            IN_ATTRIB | IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF;
        if (!(event.mask & changes) || (event.mask & ~(changes | IN_ISDIR))) return gap();
        pending_.dirty.insert(known->second);
        if ((event.mask & IN_ISDIR) && (event.mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)))
            pending_.directory_children.insert(known->second);
        // Both rename records dirty their own containing directory immediately.
        // Cookies need no pairing: an unmatched end remains a dirty listing.
        if (event.mask & (IN_DELETE_SELF | IN_MOVE_SELF)) pending_.reconcile = true;
        if (event.mask & IN_DELETE_SELF) retiring_.insert(event.wd);
    }
    return {};
}
std::expected<WatchHints, ffssw_status> WatchDecoder::take() {
    if (lost_) return std::unexpected(FFSSW_REBUILD_REQUIRED);
    auto result = std::exchange(pending_, {});
    result.classified = true;
    return result;
}
std::expected<WatchHints, ffssw_status> collect_watch_events(WatchDecoder& decoder, const WatchRead& read) {
    std::array<std::byte, 16384> bytes;
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        auto count = read(bytes);
        if (!count) {
            if (count.error() == EINTR) continue;
            if (count.error() == EAGAIN) return decoder.take();
            break;
        }
        if (*count == 0 || *count > bytes.size()) break;
        auto parsed = decoder.parse(std::span(bytes).first(*count));
        if (!parsed) return std::unexpected(parsed.error());
    }
    decoder.invalidate();
    return std::unexpected(FFSSW_REBUILD_REQUIRED);
}
std::expected<std::string, ffssw_status> native_watch_topology() {
    // inotify cannot see a mount placed over a watched directory. Independently
    // compare bounded mountinfo snapshots even when the event queue is empty.
    int fd;
    do { fd = ::open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC); }
    while (fd < 0 && errno == EINTR);
    if (fd < 0) return std::unexpected(FFSSW_IO_ERROR);
    struct Close { int fd; ~Close() { ::close(fd); } } close{fd};
    std::string result;
    std::array<char, 4096> bytes;
    for (unsigned attempt = 0; attempt < 256; ++attempt) {
        auto count = ::read(fd, bytes.data(), bytes.size());
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return std::unexpected(FFSSW_IO_ERROR);
        if (count == 0) return result;
        result.append(bytes.data(), static_cast<std::size_t>(count));
    }
    return std::unexpected(FFSSW_IO_ERROR);
}
std::expected<WatchHints, ffssw_status> WatchSession::observe(std::uint64_t epoch) {
    try {
        if (lost_) return std::unexpected(FFSSW_REBUILD_REQUIRED);
        if (!active_ && !epoch) return WatchHints{{}, true};
        if (!active_ || epoch != epoch_) return std::unexpected(FFSSW_REBUILD_REQUIRED);
        auto topology = topology_reader_();
        // Read events even when topology cannot be verified: overflow must win
        // over a request for full reconciliation in that same observation.
        auto hints = events_->changes();
        if (!hints || !topology || *topology != topology_) {
            active_ = false; lost_ = true; events_->stop();
            return std::unexpected(FFSSW_REBUILD_REQUIRED);
        }
        return hints;
    } catch (const std::bad_alloc&) {
        active_ = false; lost_ = true; events_->stop();
        return std::unexpected(FFSSW_OUT_OF_MEMORY);
    } catch (...) {
        active_ = false; lost_ = true; events_->stop();
        return std::unexpected(FFSSW_REBUILD_REQUIRED);
    }
}
}
