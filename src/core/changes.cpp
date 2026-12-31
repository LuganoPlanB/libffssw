#include "changes.h"

#include <algorithm>
#include <array>

namespace ffssw {
namespace {
constexpr std::size_t maximum_entries = 1'000'000;
constexpr std::size_t maximum_hints = 65'536;

// Keep children in basename order using the existing ordinal sequence.
// One integer per occurrence suffices to address the next child range.
struct Children {
    std::vector<EntryId> ids;
    std::vector<EntryId> offsets;

    std::span<const EntryId> of(EntryId parent) const {
        return std::span{ids}.subspan(offsets[parent], offsets[parent + 1] - offsets[parent]);
    }

    static std::expected<Children, ffssw_status> build(const Snapshot &snapshot,
                                                       ScanCancellation cancel) {
        Children result;
        result.offsets.resize(snapshot.entries().size() + 1);
        result.ids.resize(snapshot.ordered_ids().size());
        for (auto id : snapshot.ordered_ids()) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            ++result.offsets[snapshot.entries()[id].parent + 1];
        }
        for (std::size_t i = 1; i < result.offsets.size(); ++i)
            result.offsets[i] += result.offsets[i - 1];
        auto current = result.offsets;
        for (auto id : snapshot.ordered_ids()) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            const auto parent = snapshot.entries()[id].parent;
            const auto slot = current[parent]++;
            if (slot != result.offsets[parent] &&
                snapshot.name(result.ids[slot - 1]) == snapshot.name(id))
                return std::unexpected(FFSSW_REBUILD_REQUIRED);
            result.ids[slot] = id;
        }
        return result;
    }
};

using Identity = std::array<uint64_t, 3>;
Identity identity(const Entry &entry) {
    return {entry.identity.scope, entry.identity.low, entry.identity.high};
}

struct Occurrence {
    Identity key;
    EntryId id;
};

bool needs_upsert(const Snapshot &before, EntryId from, const Snapshot &after, EntryId to,
                  bool stable_identities, const SourceChanges::ContentHints &content) {
    const auto &old = before.entries()[from];
    const auto &current = after.entries()[to];
    return old.kind != current.kind || before.metadata(from) != after.metadata(to) ||
        (stable_identities && (old.identity != current.identity ||
         std::ranges::binary_search(content.touched, current.identity.low)));
}
} // namespace

std::expected<ChangeSet, ffssw_status> compare_inventories(
    const Snapshot &before, const Snapshot &after, bool stable_identities,
    const SourceChanges::ContentHints &content, ScanCancellation cancel) {
    if (before.entries().size() > maximum_entries || after.entries().size() > maximum_entries)
        return ChangeSet{{}, true};
    auto old_children = Children::build(before, cancel);
    if (!old_children)
        return std::unexpected(old_children.error());
    auto new_children = Children::build(after, cancel);
    if (!new_children)
        return std::unexpected(new_children.error());

    std::vector<EntryId> old_matches(before.entries().size());
    std::vector<bool> new_matched(after.entries().size());
    std::vector<std::pair<EntryId, EntryId>> parents{{root_id, root_id}};
    while (!parents.empty()) {
        auto [old_parent, new_parent] = parents.back();
        parents.pop_back();
        auto left = old_children->of(old_parent);
        auto right = new_children->of(new_parent);
        while (!left.empty() && !right.empty()) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            const auto from = left.front(), to = right.front();
            const auto old_name = before.name(from), new_name = after.name(to);
            if (old_name <= new_name)
                left = left.subspan(1);
            if (old_name >= new_name)
                right = right.subspan(1);
            if (old_name == new_name) {
                old_matches[from] = to;
                new_matched[to] = true;
                if (!old_children->of(from).empty() && !new_children->of(to).empty())
                    parents.emplace_back(from, to);
            }
        }
    }

    std::vector<ffssw_change> removed, added, written;
    for (auto from : before.ordered_ids()) {
        if (cancel.requested())
            return std::unexpected(FFSSW_CANCELLED);
        const auto to = old_matches[from];
        if (!to)
            removed.push_back({FFSSW_CHANGE_REMOVE, from, 0, 0});
        else if (needs_upsert(before, from, after, to, stable_identities, content))
            written.push_back({FFSSW_CHANGE_WRITE, from, to, 0});
        if (removed.size() + written.size() > maximum_hints)
            return ChangeSet{{}, true};
    }
    for (auto to : after.ordered_ids()) {
        if (cancel.requested())
            return std::unexpected(FFSSW_CANCELLED);
        if (!new_matched[to])
            added.push_back({FFSSW_CHANGE_CREATE, 0, to, 0});
        if (removed.size() + written.size() + added.size() > maximum_hints)
            return ChangeSet{{}, true};
    }

    ChangeSet result;
    result.hints.reserve(removed.size() + written.size() + added.size());
    std::vector<ffssw_change> renamed;
    if (stable_identities && !removed.empty() && !added.empty()) {
        // A single old and new name for a known reference imply the same
        // object moved. Keep ambiguous hard-link changes as path operations.
        std::vector<Occurrence> old_names, new_names;
        old_names.reserve(removed.size());
        new_names.reserve(added.size());
        const auto remember = [](std::vector<Occurrence> &names, const Entry &entry, EntryId id) {
            if (entry.kind == EntryKind::file && entry.identity != ObjectKey{})
                names.push_back({identity(entry), id});
        };
        for (const auto &hint : removed) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            remember(old_names, before.entries()[hint.before], hint.before);
        }
        for (const auto &hint : added) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            remember(new_names, after.entries()[hint.after], hint.after);
        }
        std::ranges::sort(old_names, {}, &Occurrence::key);
        std::ranges::sort(new_names, {}, &Occurrence::key);
        for (const auto &hint : removed) {
            if (cancel.requested())
                return std::unexpected(FFSSW_CANCELLED);
            const auto key = identity(before.entries()[hint.before]);
            const auto old = std::ranges::equal_range(old_names, key, {}, &Occurrence::key);
            const auto next = std::ranges::equal_range(new_names, key, {}, &Occurrence::key);
            if (old.size() != 1 || old.front().id != hint.before || next.size() != 1) {
                result.hints.push_back(hint);
                continue;
            }
            const auto to = next.front().id;
            renamed.push_back({FFSSW_CHANGE_RENAME, hint.before, to, 0});
            new_matched[to] = true;
        }
    } else {
        result.hints.insert(result.hints.end(), removed.begin(), removed.end());
    }
    result.hints.insert(result.hints.end(), renamed.begin(), renamed.end());
    for (const auto &hint : added) {
        if (!new_matched[hint.after])
            result.hints.push_back(hint);
    }
    result.hints.insert(result.hints.end(), written.begin(), written.end());
    if (cancel.requested())
        return std::unexpected(FFSSW_CANCELLED);
    return result;
}
}
