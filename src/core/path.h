#ifndef FFSSW_CORE_PATH_H
#define FFSSW_CORE_PATH_H

#include "catalog.h"
#include <algorithm>
#include <limits>

namespace ffssw {
struct PathCopy {
    std::size_t required; // includes the terminating unit
    bool copied;         // false leaves the supplied buffer untouched
};

// Walk the parent chain twice so measurement and short copies allocate nothing.
// The policy supplies the prefix for each component and the terminating unit.
template <typename PathPolicy, typename Catalog, typename Unit>
std::expected<PathCopy, CatalogError> copy_path(
    const Catalog& snapshot, EntryId id, std::span<Unit> buffer,
    std::size_t max_units = std::numeric_limits<std::size_t>::max()) {
    const auto entries = snapshot.entries();
    if (id >= entries.size()) return std::unexpected(CatalogError::invalid_id);
    if (max_units == 0) return std::unexpected(CatalogError::too_large);
    std::size_t units = 1;
    for (auto current = id; current != root_id; current = entries[current].parent) {
        const auto& entry = entries[current];
        const std::size_t prefix = PathPolicy::prefix(entry.parent).has_value();
        if (prefix > max_units - units || entry.name_length > max_units - units - prefix)
            return std::unexpected(CatalogError::too_large);
        units += entry.name_length + prefix;
    }
    if (buffer.size() < units) return PathCopy{units, false};
    auto position = units - 1;
    buffer[position] = PathPolicy::terminator;
    for (auto current = id; current != root_id; current = entries[current].parent) {
        const auto text = snapshot.name(current);
        position -= text.size();
        std::copy(text.begin(), text.end(), buffer.data() + position);
        if (const auto prefix = PathPolicy::prefix(entries[current].parent))
            buffer[--position] = *prefix;
    }
    return PathCopy{units, true};
}
}
#endif
