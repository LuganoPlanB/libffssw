#include "source.h"
#include "codec.h"
#include "object_namespace.h"
#include <atomic>
#include <limits>
#include <new>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <array>
#include <cstring>

namespace ffssw::linux_fs {
namespace {
// Saturating allocation prevents scope reuse even on counter exhaustion.
std::atomic<std::uint64_t> next_scope{1};
std::expected<std::uint64_t, ffssw_status> scope() {
    auto value = next_scope.load(std::memory_order_relaxed);
    do {
        if (value == std::numeric_limits<std::uint64_t>::max())
            return std::unexpected(FFSSW_INTERNAL_ERROR);
    } while (!next_scope.compare_exchange_weak(value, value + 1, std::memory_order_relaxed));
    return value;
}
ffssw_status status(CatalogError value) {
    return value == CatalogError::cancelled ? FFSSW_CANCELLED : FFSSW_INTERNAL_ERROR;
}
// Process-local opaque identity, epoch and candidate revision. This is not a
// persisted cursor. Candidate allocation never changes the installed token;
// only core publication commits that transition.
class LiveSource final : public Source {
public:
    LiveSource(int owned, uint64_t identity, uint64_t epoch, WalkOptions options)
        : tree_(owned, std::move(options)), identity_(identity), epoch_(epoch) {}
    SourceCapabilities capabilities() const noexcept override { return {true, false}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation cancel) override {
        auto candidate = tree_.scan(cancel);
        if (!candidate) return std::unexpected(candidate.error());
        auto revision = scope();
        if (!revision) return std::unexpected(revision.error());
        const std::array<uint64_t, 3> fields{identity_, epoch_, *revision};
        candidate->token.resize(sizeof(fields));
        std::memcpy(candidate->token.data(), fields.data(), sizeof(fields));
        return candidate;
    }
    std::expected<SourceChanges, ffssw_status>
    changes(const SourceSnapshot& before, ScanCancellation cancel) override {
        std::array<uint64_t, 3> fields{};
        if (!before.snapshot || before.token.size() != sizeof(fields))
            return std::unexpected(FFSSW_REBUILD_REQUIRED);
        std::memcpy(fields.data(), before.token.data(), sizeof(fields));
        if (fields[0] != identity_ || fields[1] != epoch_ || !fields[2])
            return std::unexpected(FFSSW_REBUILD_REQUIRED);
        // Full visible-tree reconciliation is the fallback without a watch.
        auto next = scan(cancel);
        if (!next) return std::unexpected(next.error());
        return SourceChanges{before.token, std::move(*next)};
    }
private:
    TreeSource tree_;
    const uint64_t identity_, epoch_;
};
}
TreeSource::~TreeSource() { if (fd_ >= 0) ::close(fd_); }
std::expected<SourceSnapshot, ffssw_status> TreeSource::scan(ScanCancellation cancel) {
    try {
        if (root_.find('\0') != std::string::npos) return std::unexpected(FFSSW_INVALID_ARGUMENT);
        auto scan_scope = scope();
        if (!scan_scope) return std::unexpected(scan_scope.error());
        CatalogBuilder builder;
        // Intern exact device/subvolume tuples, without lossy packing. Unknown
        // Btrfs roots get directory-local namespaces rather than aliasing.
        ObjectNamespaces namespaces;
        static_assert(sizeof(ino_t) <= sizeof(std::uint64_t));
        const WalkVisitor visitor = [&](std::size_t parent, std::string_view raw,
            const struct stat& metadata, const DirectoryInfo& info,
            std::uint64_t uncertainty) -> std::expected<std::size_t, ffssw_status> {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto name = linux_names::decode(raw);
            if (!name) return std::unexpected(FFSSW_INTERNAL_ERROR);
            const auto space = namespaces.intern(metadata.st_dev, info, uncertainty);
            const BatchEntry entry{{*scan_scope, static_cast<std::uint64_t>(metadata.st_ino), space},
                *name, S_ISDIR(metadata.st_mode) ? EntryKind::directory : EntryKind::file};
            // name remains owned and valid through this synchronous append.
            auto added = builder.append(static_cast<EntryId>(parent), std::span{&entry, 1}, cancel);
            if (!added) return std::unexpected(status(added.error()));
            return *added;
        };
        auto skipped = fd_ >= 0 ? walk(fd_, visitor, cancel, options_)
                                : walk(root_.c_str(), visitor, cancel, options_);
        if (!skipped) return std::unexpected(skipped.error());
        auto snapshot = std::move(builder).freeze(cancel);
        if (!snapshot) return std::unexpected(status(snapshot.error()));
        auto candidate = std::make_shared<const Snapshot>(std::move(*snapshot));
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        return SourceSnapshot{std::move(candidate), *skipped, {}};
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
std::expected<std::unique_ptr<ffssw_index>, ffssw_status>
make_live_index(int borrowed_root, ScanCancellation cancel, WalkOptions options) {
    // Acquire ownership before any user callback can close or recycle the fd.
    int owned;
    do { owned = ::fcntl(borrowed_root, F_DUPFD_CLOEXEC, 0); }
    while (owned < 0 && errno == EINTR);
    if (owned < 0) return std::unexpected(errno == EBADF ? FFSSW_INVALID_ARGUMENT :
        errno == ENOMEM ? FFSSW_OUT_OF_MEMORY : FFSSW_IO_ERROR);
    struct Guard { int fd; ~Guard() { if (fd >= 0) ::close(fd); } } guard{owned};
    struct stat metadata{};
    int result;
    do { result = ::fstat(owned, &metadata); } while (result < 0 && errno == EINTR);
    if (result < 0) return std::unexpected(errno == ENOMEM ? FFSSW_OUT_OF_MEMORY : FFSSW_IO_ERROR);
    if (!S_ISDIR(metadata.st_mode)) return std::unexpected(FFSSW_INVALID_ARGUMENT);
    auto identity = scope(), epoch = scope();
    if (!identity || !epoch) return std::unexpected(FFSSW_INTERNAL_ERROR);
    auto source = std::make_unique<LiveSource>(owned, *identity, *epoch, std::move(options));
    guard.fd = -1;
    auto initial = source->scan(cancel);
    if (!initial) return std::unexpected(initial.error());
    auto index = std::make_unique<ffssw_index>(std::move(initial->snapshot));
    index->generation = {initial->skipped, 0, FFSSW_GENERATION_FRESH};
    index->token = std::move(initial->token);
    index->source = std::move(source);
    if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
    return index;
}
}
