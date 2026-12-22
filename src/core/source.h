#pragma once
#include "catalog.h"
#include "libffssw.h"
#include <memory>

namespace ffssw {
// Providers own the contents. A token identifies a source, stream and position.
using SourceToken = std::vector<std::byte>;

struct SourceSnapshot {
    std::shared_ptr<const Snapshot> snapshot;
    uint64_t skipped{};
    SourceToken token;
};

struct SourceChanges {
    SourceToken from;
    SourceSnapshot next;
};

struct SourceCapabilities {
    bool incremental{};
    bool resume{};
};

struct Source {
    virtual ~Source() = default;
    virtual SourceCapabilities capabilities() const noexcept = 0;
    virtual std::expected<SourceSnapshot, ffssw_status>
    scan(ScanCancellation) = 0;
    virtual std::expected<SourceChanges, ffssw_status>
    changes(const SourceSnapshot &, ScanCancellation) {
        return std::unexpected(FFSSW_UNSUPPORTED);
    }
};
} // namespace ffssw
