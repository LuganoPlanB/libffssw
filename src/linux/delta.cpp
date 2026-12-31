#include "delta.h"
#include "codec.h"
#include "checkpoint.h"
#include <algorithm>
#include <map>
#include <array>

namespace ffssw::linux_fs {
std::vector<std::byte> DeltaTree::checkpoint_namespaces() const {
    ObjectNamespaces spaces;
    std::vector<CheckpointNamespace> table;
    for (const auto& record : records_) {
        const auto id = spaces.intern(record.metadata.st_dev,record.info,record.uncertainty);
        auto value = checkpoint_namespace(record.metadata,record.info);
        if (id>checkpoint_namespace_limit || (value.flags&4))
            return encode_namespaces(std::array{CheckpointNamespace{0,0,0,4,0,0}});
        if (id > table.size()) table.push_back(value);
        else if (table[id-1] != value)
            return encode_namespaces(std::array{CheckpointNamespace{0,0,0,4,0,0}});
    }
    return encode_namespaces(table);
}
std::expected<SourceSnapshot, ffssw_status> DeltaTree::reconcile(int root,
    const WatchHints& hints, ScanCancellation cancel, WalkOptions options) {
    try {
        auto scope = allocate_scan_scope();
        if (!scope) return std::unexpected(scope.error());
        bool full = !complete_ || hints.reconcile;
        bool reusable = true;
        std::set<std::string> dirty, directory_children;
        std::set<WatchDirectory> found;
        struct stat selected{};
        if (::fstat(root, &selected) < 0) return std::unexpected(FFSSW_IO_ERROR);
        WatchDirectory selected_key{static_cast<std::uint64_t>(selected.st_dev), static_cast<std::uint64_t>(selected.st_ino)};
        if (hints.dirty.contains(selected_key)) { found.insert(selected_key); dirty.insert("");
            if (!hints.classified || hints.directory_children.contains(selected_key)) directory_children.insert("");
        }
        // One membership pass covers every aliased occurrence without K*N work.
        for (const auto& r : records_) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            WatchDirectory key{static_cast<std::uint64_t>(r.metadata.st_dev), static_cast<std::uint64_t>(r.metadata.st_ino)};
            if (S_ISDIR(r.metadata.st_mode) && hints.dirty.contains(key)) {
                dirty.insert(r.path); found.insert(key);
                if (!hints.classified || hints.directory_children.contains(key)) directory_children.insert(r.path);
            }
        }
        if (found.size() != hints.dirty.size()) full = true;
        std::map<std::string, std::size_t> old;
        for (std::size_t i = 0; i < records_.size(); ++i) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            old.emplace(records_[i].path, i);
        }
        std::vector<std::vector<std::size_t>> children(records_.size() + 1);
        for (std::size_t i = 0; i < records_.size(); ++i) {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            children.at(records_[i].parent).push_back(i);
        }
        std::vector<Record> next;
        ObjectNamespaces spaces;
        if(options.catalogue) options.catalogue();
        CatalogBuilder builder;
        const auto append = [&](Record record) -> std::expected<std::size_t, ffssw_status> {
            if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
            auto name = linux_names::decode(record.raw);
            if (!name) return std::unexpected(FFSSW_INTERNAL_ERROR);
            auto space = spaces.intern(record.metadata.st_dev, record.info, record.uncertainty);
            BatchEntry entry{{*scope, static_cast<std::uint64_t>(record.metadata.st_ino), space},
                *name, S_ISDIR(record.metadata.st_mode) ? EntryKind::directory : EntryKind::file,
                entry_metadata(record.metadata)};
            auto added = builder.append(record.parent, std::span{&entry, 1}, cancel);
            if (!added) return std::unexpected(added.error() == CatalogError::cancelled ?
                FFSSW_CANCELLED : FFSSW_INTERNAL_ERROR);
            next.push_back(std::move(record));
            return *added;
        };
        std::map<std::size_t, std::size_t> reused;
        auto walk_options = options;
        walk_options.reuse = [&](std::size_t token) {
            if (full) return false;
            const auto& current = next.at(token - 1);
            const auto known = old.find(current.path);
            if (known == old.end()) return false;
            const auto& previous = records_[known->second];
            const auto& a = previous.metadata; const auto& b = current.metadata;
            if (!S_ISDIR(a.st_mode) || a.st_dev != b.st_dev || a.st_ino != b.st_ino ||
                a.st_ctim.tv_sec != b.st_ctim.tv_sec || a.st_ctim.tv_nsec != b.st_ctim.tv_nsec ||
                a.st_mtim.tv_sec != b.st_mtim.tv_sec || a.st_mtim.tv_nsec != b.st_mtim.tv_nsec ||
                previous.info.subvolume != current.info.subvolume ||
                !current.info.filesystem_type ||
                (current.info.filesystem == Filesystem::btrfs && !current.info.subvolume)) return false;
            const auto prefix = current.path + '/';
            // A dirty containing listing may replace a same-name child while
            // inode and coarse timestamps recycle. Re-read immediate child
            // directories even when their observed metadata looks identical.
            const auto parent_path = current.parent ? next.at(current.parent - 1).path : "";
            if (directory_children.contains(parent_path) || dirty.contains(current.path)) return false;
            const auto descendant = dirty.lower_bound(prefix);
            if (descendant != dirty.end() && descendant->starts_with(prefix)) return false;
            reused.emplace(token, known->second);
            return true;
        };
        const WalkVisitor visitor = [&](std::size_t parent, std::string_view raw,
            const struct stat& metadata, const DirectoryInfo& info, std::uint64_t uncertainty)
            -> std::expected<std::size_t, ffssw_status> {
            std::string path = parent ? next.at(parent - 1).path + '/' : "";
            path += raw;
            // Unknown namespaces cannot be reused across independent walks.
            if (!info.filesystem_type || (info.filesystem == Filesystem::btrfs && !info.subvolume)) { full = true; reusable = false; }
            return append({std::move(path), std::string(raw), static_cast<EntryId>(parent), metadata, info, uncertainty});
        };
        auto skipped = walk(root, visitor, cancel, std::move(walk_options));
        if (!skipped) return std::unexpected(skipped.error());
        // Copy cached subtrees parent-first, remapping every occurrence ID.
        for (auto [token, index] : reused) {
            std::map<EntryId, EntryId> ids{{static_cast<EntryId>(index + 1), static_cast<EntryId>(token)}};
            std::vector<std::size_t> pending = children[index + 1];
            while (!pending.empty()) {
                const auto i = pending.back(); pending.pop_back();
                pending.insert(pending.end(), children[i + 1].begin(), children[i + 1].end());
                auto record = records_[i];
                auto parent = ids.find(record.parent);
                if (parent == ids.end()) return std::unexpected(FFSSW_INTERNAL_ERROR);
                record.parent = parent->second;
                auto added = append(std::move(record));
                if (!added) return std::unexpected(added.error());
                ids.emplace(i + 1, *added);
            }
        }
        auto snapshot = std::move(builder).freeze(cancel);
        if (!snapshot) return std::unexpected(snapshot.error() == CatalogError::cancelled ? FFSSW_CANCELLED : FFSSW_INTERNAL_ERROR);
        auto candidate = std::make_shared<const Snapshot>(std::move(*snapshot));
        if (cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        records_ = std::move(next); complete_ = *skipped == 0 && reusable;
        return SourceSnapshot{std::move(candidate), *skipped, {}};
    } catch (const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch (...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
}
