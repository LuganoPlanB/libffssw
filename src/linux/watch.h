#pragma once
#include "source.h"
#include <map>
#include <set>
#include <span>

namespace ffssw::linux_fs {
struct WatchDirectory {
    std::uint64_t device{}, inode{};
    auto operator<=>(const WatchDirectory&) const = default;
};
struct WatchHints {
    std::set<WatchDirectory> dirty;
    bool reconcile{};
    std::set<WatchDirectory> directory_children;
    bool classified{}; // false: dirty parents may replace directory children
};
// Kernel read boundaries contain whole records. A short or invalid record is a
// continuity gap. Names are hints only: consumers must re-enumerate listings.
class WatchDecoder {
public:
    bool add(int wd, WatchDirectory);
    std::expected<void, ffssw_status> parse(std::span<const std::byte>);
    std::expected<WatchHints, ffssw_status> take();
    void invalidate() noexcept { lost_ = true; }
private:
    std::map<int, WatchDirectory> watches_;
    std::set<int> retiring_;
    std::set<int> retired_; // never rebind a descriptor within one stream epoch
    WatchHints pending_;
    bool lost_{};
};
// Read seam returns bytes or captured errno, including EINTR and EAGAIN.
using WatchRead = std::function<std::expected<std::size_t, int>(std::span<std::byte>)>;
std::expected<WatchHints, ffssw_status> collect_watch_events(WatchDecoder&, const WatchRead&);
using WatchTopology = std::function<std::expected<std::string, ffssw_status>()>;
std::expected<std::string, ffssw_status> native_watch_topology();
// Internal seam. An empty drain establishes a queue observation point, not an
// atomic filesystem snapshot. Implementations must bound drain work.
class WatchEvents {
public:
    virtual ~WatchEvents() = default;
    virtual void stop() = 0;
    virtual bool reset() = 0;
    virtual bool add(int verified_directory) = 0;
    virtual std::expected<bool, ffssw_status> drain() = 0;
    virtual std::expected<WatchHints, ffssw_status> changes() {
        auto changed = drain();
        if (!changed) return std::unexpected(changed.error());
        return WatchHints{{}, *changed};
    }
};
std::unique_ptr<WatchEvents> native_watch_events();
struct WatchStart {
    SourceSnapshot candidate;
    bool covered{}; // false requires full reconciliation on subsequent updates
    std::size_t attempts{};
    std::uint64_t epoch{}; // zero denotes reconciliation without a stream
};
class DeltaTree;
class WatchSession {
public:
    using ScanOperation = std::function<std::expected<SourceSnapshot,ffssw_status>(WalkOptions)>;
    explicit WatchSession(std::unique_ptr<WatchEvents> events = native_watch_events(),
        WatchTopology topology = native_watch_topology)
        : events_(std::move(events)), topology_reader_(std::move(topology)) {}
    // Root is borrowed for this call. TreeSource obtains an independent offset.
    // Successful covered scans retain the active event source in this session.
    std::expected<WatchStart, ffssw_status> scan(int root, ScanCancellation = {},
        WalkOptions = {}, std::size_t max_attempts = 4, DeltaTree* = nullptr,
        const ScanOperation* = nullptr);
    // Collection only: L9 owns retention until transactional publication.
    std::expected<WatchHints, ffssw_status> observe(std::uint64_t epoch);
    bool add_directory(int fd) { return active_ && events_->add(fd); }
private:
    std::unique_ptr<WatchEvents> events_;
    WatchTopology topology_reader_;
    std::string topology_;
    std::uint64_t epoch_{};
    bool active_{}, lost_{};
};
}
