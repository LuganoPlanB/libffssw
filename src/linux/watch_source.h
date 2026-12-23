#pragma once
#include "delta.h"
#include "checkpoint.h"
namespace ffssw::linux_fs {
struct RestoreCounters {
    std::uint64_t directory_reads{}, catalogue_builds{}, cache_hits{};
};
struct RestoredIndex { std::unique_ptr<ffssw_index> index; bool rebuilt{}; };
std::expected<RestoredIndex,ffssw_status> restore_live_index(int borrowed_root,
    std::u16string_view cache_path, ScanCancellation = {}, RestoreCounters* = nullptr,
    WalkOptions = {}, std::unique_ptr<WatchEvents> = native_watch_events());
// Reads immutable provider identity only; safe alongside scan/changes. The
// caller captures this with the installed snapshot and receipt under its lock.
std::optional<CheckpointRoot> checkpoint_binding(const Source&, const SourceToken&);
// Internal factory; duplicates borrowed root before any callback. Public live
// adoption is separate. The core's installed token is the commit receipt.
std::expected<std::unique_ptr<Source>, ffssw_status> make_watch_source(int borrowed_root,
    WalkOptions = {}, std::unique_ptr<WatchEvents> = native_watch_events(),
    WatchTopology = native_watch_topology,
    std::function<void()> before_stage = {}); // per-instance failure/test seam
}
