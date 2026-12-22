#include "catalog.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace winsearch {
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
    if (entries.empty() || entries[0].parent != root_id || entries[0].name_length != 0)
        return std::unexpected(CatalogError::invalid_root);
    if (entries.size() - 1 > std::numeric_limits<EntryId>::max())
        return std::unexpected(CatalogError::too_large);
    for (const auto& entry : entries) {
        if (entry.parent >= entries.size())
            return std::unexpected(CatalogError::invalid_parent);
        if (entry.name_offset > arena.size() ||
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

CatalogBuilder::CatalogBuilder() : entries_(1) {}

std::expected<EntryId, CatalogError> CatalogBuilder::add(
    EntryId parent, FileIdentity identity, std::u16string_view name) {
    if (entries_.size() > std::numeric_limits<EntryId>::max() ||
        name.size() > std::numeric_limits<std::uint32_t>::max() ||
        name.size() > arena_.max_size() - arena_.size())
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
    entries_.push_back({identity, static_cast<std::uint64_t>(offset),
                        static_cast<std::uint32_t>(name.size()), parent});
    return id;
}

std::expected<Snapshot, CatalogError> CatalogBuilder::freeze() && {
    return Snapshot::create(std::move(entries_), std::move(arena_));
}
}
