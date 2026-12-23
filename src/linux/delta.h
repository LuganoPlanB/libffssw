#pragma once
#include "watch.h"
#include "object_namespace.h"

namespace ffssw::linux_fs {
// Internal listing reconciler. The owner supplies every aliased dirty directory
// and must retain hints until publication. This cache is not a durable cursor.
class DeltaTree {
public:
    std::expected<SourceSnapshot, ffssw_status> reconcile(int root,
        const WatchHints&, ScanCancellation = {}, WalkOptions = {});
    std::vector<std::byte> checkpoint_namespaces() const;
private:
    friend struct DeltaTreeTestAccess; // deterministic metadata-collision regression
    struct Record {
        std::string path, raw;
        EntryId parent{};
        struct stat metadata{};
        DirectoryInfo info;
        std::uint64_t uncertainty{};
    };
    std::vector<Record> records_;
    bool complete_{};
};
}
