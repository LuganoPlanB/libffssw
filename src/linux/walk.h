#pragma once
#include "core/source.h"
#include "probe.h"
#include <functional>
#include <string_view>
#include <sys/stat.h>

namespace ffssw::linux_fs {
inline EntryMetadata entry_metadata(const struct stat& st) {
    const bool regular = S_ISREG(st.st_mode);
    const bool has_size = regular && st.st_size >= 0;
    return {has_size ? static_cast<std::uint64_t>(st.st_size) : 0,
            st.st_mtim.tv_sec, static_cast<std::uint32_t>(st.st_mtim.tv_nsec),
            static_cast<std::uint32_t>(st.st_mode), true, has_size, true, regular};
}

// Names are borrowed for the synchronous call only. The returned token becomes
// the parent for children. Non-directory objects (including links) are leaves.
using WalkVisitor = std::function<std::expected<std::size_t, ffssw_status>(
    std::size_t parent, std::string_view name, const struct stat& metadata,
    const DirectoryInfo& containing_namespace, std::uint64_t uncertainty)>;
struct WalkOptions {
    std::size_t max_open_directories{128};
    enum class Operation { metadata, open_directory };
    // Internal deterministic I/O fault seam; zero performs the native call.
    std::function<int(Operation, int, std::string_view)> fault;
    bool optional_probes{true};
    bool force_reconciliation{}; // internal per-instance fallback test seam
    DirectoryProbe* probe{}; // borrowed; null selects the native implementation
    std::function<void(int, const DirectoryInfo&, bool mount_transition)> directory;
    // Called after validation/registration, before reading a child listing.
    // A true result means the visitor already supplied its cached descendants.
    std::function<bool(std::size_t)> reuse;
    std::function<void(int)> listing; // diagnostic: actual directory enumeration
    std::function<void()> catalogue; // diagnostic: actual catalogue construction
};
// Every root component must be a real directory, not a symlink. Descendants are never followed
// through symlinks. Each opened directory is pinned and checked against lstat;
// this is a best-effort view, not an atomic namespace snapshot.
std::expected<std::uint64_t, ffssw_status> walk(
    const char* root, const WalkVisitor&, ScanCancellation = {}, WalkOptions = {});
// Borrowed pinned root; each traversal opens dot with an independent offset.
std::expected<std::uint64_t, ffssw_status> walk(
    int root, const WalkVisitor&, ScanCancellation = {}, WalkOptions = {});
}
