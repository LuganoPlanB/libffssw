#pragma once
#include "walk.h"
#include <string>

namespace ffssw::linux_fs {
// Static path source. Every scan has a new scope: inode identities are not
// durable across scans, mounts or restart. Hard links retain distinct entries.
class TreeSource final : public Source {
public:
    explicit TreeSource(std::string root, WalkOptions options = {})
        : root_(std::move(root)), options_(std::move(options)) {}
    SourceCapabilities capabilities() const noexcept override { return {}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation) override;
private:
    std::string root_;
    WalkOptions options_;
};
}
