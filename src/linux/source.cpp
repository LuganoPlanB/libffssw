#include "source.h"
#include "codec.h"
#include <atomic>
#include <limits>
#include <map>
#include <new>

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
}
std::expected<SourceSnapshot, ffssw_status> TreeSource::scan(ScanCancellation cancel) {
    try {
        if (root_.find('\0') != std::string::npos) return std::unexpected(FFSSW_INVALID_ARGUMENT);
        auto scan_scope = scope();
        if (!scan_scope) return std::unexpected(scan_scope.error());
        CatalogBuilder builder;
        // Exact native device values are interned, never truncated or hashed.
        // Mount aliases keep the same device namespace; optional capability
        // observations never change generic catalogue identity or paths.
        std::map<dev_t, std::uint64_t> namespaces;
        static_assert(sizeof(ino_t) <= sizeof(std::uint64_t));
        auto skipped = walk(root_.c_str(), [&](std::size_t parent, std::string_view raw,
            const struct stat& metadata) -> std::expected<std::size_t, ffssw_status> {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto name = linux_names::decode(raw);
            if (!name) return std::unexpected(FFSSW_INTERNAL_ERROR);
            const auto [space, inserted] = namespaces.try_emplace(metadata.st_dev, namespaces.size() + 1);
            (void)inserted;
            const BatchEntry entry{{*scan_scope, static_cast<std::uint64_t>(metadata.st_ino), space->second},
                *name, S_ISDIR(metadata.st_mode) ? EntryKind::directory : EntryKind::file};
            // name remains owned and valid through this synchronous append.
            auto added = builder.append(static_cast<EntryId>(parent), std::span{&entry, 1}, cancel);
            if (!added) return std::unexpected(status(added.error()));
            return *added;
        }, cancel, options_);
        if (!skipped) return std::unexpected(skipped.error());
        auto snapshot = std::move(builder).freeze(cancel);
        if (!snapshot) return std::unexpected(status(snapshot.error()));
        auto candidate = std::make_shared<const Snapshot>(std::move(*snapshot));
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        return SourceSnapshot{std::move(candidate), *skipped, {}};
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
}
