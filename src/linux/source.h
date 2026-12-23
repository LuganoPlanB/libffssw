#pragma once
#include "walk.h"
#include "core/handles.h"
#include <string>

namespace ffssw::linux_fs {
std::expected<std::uint64_t, ffssw_status> allocate_scan_scope();
// Path or pinned-directory source. Every scan has a new scope: inode identities are not
// durable across scans, mounts or restart. Hard links retain distinct entries.
class TreeSource final : public Source {
public:
    explicit TreeSource(std::string root, WalkOptions options = {})
        : root_(std::move(root)), options_(std::move(options)) {}
    // Takes ownership of an already validated private directory reference.
    explicit TreeSource(int owned_root, WalkOptions options = {})
        : fd_(owned_root), options_(std::move(options)) {}
    ~TreeSource() override;
    TreeSource(const TreeSource&) = delete;
    TreeSource& operator=(const TreeSource&) = delete;
    SourceCapabilities capabilities() const noexcept override { return {}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation) override;
private:
    std::string root_;
    int fd_{-1};
    WalkOptions options_;
};
std::expected<std::unique_ptr<ffssw_index>, ffssw_status>
make_live_index(int borrowed_root, ScanCancellation, WalkOptions = {});
}
