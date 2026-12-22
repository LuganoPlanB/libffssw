#include "catalog.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ffssw {
Snapshot::Snapshot(std::vector<Entry> entries, std::u16string arena)
    : entries_(std::move(entries)), arena_(std::move(arena)) {
    ordered_ids_.reserve(entries_.size() - 1);
    for (std::size_t id = 1; id < entries_.size(); ++id)
        ordered_ids_.push_back(static_cast<EntryId>(id));
    std::ranges::sort(ordered_ids_, [this](EntryId left, EntryId right) {
        const auto a = name(left);
        const auto b = name(right);
        return a == b ? left < right : a < b;
    });
}

std::expected<Snapshot, CatalogError> Snapshot::create(
    std::vector<Entry> entries, std::u16string arena) {
    if (entries.empty() || entries[0].kind != EntryKind::root ||
        entries[0].parent != root_id || entries[0].name_length != 0)
        return std::unexpected(CatalogError::invalid_root);
    if (entries.size() - 1 > std::numeric_limits<EntryId>::max())
        return std::unexpected(CatalogError::too_large);
    for (const auto& entry : entries) {
        if (entry.parent >= entries.size())
            return std::unexpected(CatalogError::invalid_parent);
        if (entry.parent != root_id && entry.identity.scope != entries[entry.parent].identity.scope)
            return std::unexpected(CatalogError::invalid_parent);
        if (entry.kind > EntryKind::directory ||
            (entry.kind == EntryKind::root && &entry != &entries.front()) ||
            entries[entry.parent].kind == EntryKind::file)
            return std::unexpected(CatalogError::invalid_kind);
        if (entry.name_offset == Entry::invalid_name_offset || entry.name_offset > arena.size() ||
            entry.name_length > arena.size() - entry.name_offset)
            return std::unexpected(CatalogError::invalid_name_range);
    }
    // Three colors give linear work even for a deep chain or forward references.
    std::vector<std::uint8_t> state(entries.size());
    state[root_id] = 2;
    for (std::size_t start = 1; start < entries.size(); ++start) {
        auto current = start;
        while (state[current] == 0) {
            state[current] = 1;
            current = entries[current].parent;
        }
        if (state[current] == 1)
            return std::unexpected(CatalogError::cycle);
        current = start;
        while (state[current] == 1) {
            state[current] = 2;
            current = entries[current].parent;
        }
    }
    return Snapshot(std::move(entries), std::move(arena));
}

std::u16string_view Snapshot::name(EntryId id) const {
    const auto& entry = entries_.at(id);
    return std::u16string_view{arena_}.substr(
        static_cast<std::size_t>(entry.name_offset), entry.name_length);
}

std::expected<PathCopy, CatalogError> Snapshot::copy_path(
    EntryId id, std::span<std::uint16_t> buffer) const {
    if (id >= entries_.size()) return std::unexpected(CatalogError::invalid_id);
    std::size_t units = 1;
    for (auto current = id; current != root_id; current = entries_[current].parent) {
        const auto& entry = entries_[current];
        const std::size_t separator = entry.parent != root_id ? 1 : 0;
        if (separator > std::numeric_limits<std::size_t>::max() - units ||
            entry.name_length > std::numeric_limits<std::size_t>::max() - units - separator)
            return std::unexpected(CatalogError::too_large);
        units += entry.name_length + separator;
    }
    if (buffer.size() < units) return PathCopy{units, false};
    auto position = units - 1;
    buffer[position] = 0;
    for (auto current = id; current != root_id; current = entries_[current].parent) {
        const auto text = name(current);
        position -= text.size();
        std::copy(text.begin(), text.end(), buffer.data() + position);
        if (entries_[current].parent != root_id) buffer[--position] = u'\\';
    }
    return PathCopy{units, true};
}

CatalogBuilder::CatalogBuilder() : entries_{root_entry} {}

std::expected<EntryId, CatalogError> CatalogBuilder::add(
    EntryId parent, ObjectKey identity, std::u16string_view name, EntryKind kind) {
    if (kind == EntryKind::root || kind > EntryKind::directory)
        return std::unexpected(CatalogError::invalid_kind);
    if (entries_.size() > std::numeric_limits<EntryId>::max() ||
        name.size() > std::numeric_limits<std::uint32_t>::max() ||
        name.size() > arena_.max_size() - arena_.size() ||
        arena_.size() >= Entry::invalid_name_offset)
        return std::unexpected(CatalogError::too_large);
    const auto offset = arena_.size();
    // Reserve the record first so a failed allocation never leaves a partial entry.
    if (entries_.size() == entries_.capacity()) {
        const auto capacity = entries_.size() <= entries_.max_size() / 2
            ? entries_.size() * 2 : entries_.max_size();
        entries_.reserve(capacity);
    }
    arena_.append(name);
    const auto id = static_cast<EntryId>(entries_.size());
    entries_.emplace_back(identity, static_cast<std::uint64_t>(offset),
                          static_cast<std::uint32_t>(name.size()), parent, kind);
    return id;
}

std::expected<EntryId, CatalogError> CatalogBuilder::append(
    EntryId parent, std::span<const BatchEntry> batch, ScanCancellation cancel) {
    const auto first = entries_.size();
    if (first > std::numeric_limits<EntryId>::max())
        return std::unexpected(CatalogError::too_large);
    const auto name_start = arena_.size();
    auto rollback = [&] {
        entries_.resize(first);
        arena_.resize(name_start);
    };
    try {
        for (const auto& entry : batch) {
            if (cancel.requested()) {
                rollback();
                return std::unexpected(CatalogError::cancelled);
            }
            auto added = add(parent, entry.object, entry.name, entry.kind);
            if (!added) {
                rollback();
                return std::unexpected(added.error());
            }
        }
    } catch (...) {
        rollback();
        throw;
    }
    return static_cast<EntryId>(first);
}

std::expected<Snapshot, CatalogError> CatalogBuilder::freeze(ScanCancellation cancel) && {
    if (cancel.requested())
        return std::unexpected(CatalogError::cancelled);
    auto snapshot = Snapshot::create(std::move(entries_), std::move(arena_));
    if (snapshot && cancel.requested())
        return std::unexpected(CatalogError::cancelled);
    return snapshot;
}
}
