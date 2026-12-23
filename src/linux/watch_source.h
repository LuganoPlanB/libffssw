#pragma once
#include "delta.h"
namespace ffssw::linux_fs {
// Internal factory; duplicates borrowed root before any callback. Public live
// adoption is separate. The core's installed token is the commit receipt.
std::expected<std::unique_ptr<Source>, ffssw_status> make_watch_source(int borrowed_root,
    WalkOptions = {}, std::unique_ptr<WatchEvents> = native_watch_events(),
    WatchTopology = native_watch_topology,
    std::function<void()> before_stage = {}); // per-instance failure/test seam
}
