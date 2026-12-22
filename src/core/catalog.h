#ifndef WINSEARCH_CORE_CATALOG_H
#define WINSEARCH_CORE_CATALOG_H

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace winsearch {
using EntryId = std::uint32_t;
inline constexpr EntryId root_id = 0;

// Object identity is independent of the snapshot-local directory entry ID.
struct FileIdentity {
    std::uint64_t volume{};
    std::uint64_t low{};
    std::uint64_t high{};
    bool operator==(const FileIdentity&) const = default;
};

struct Entry {
    FileIdentity identity;
    std::uint64_t name_offset{};
    std::uint32_t name_length{};
    EntryId parent{};
};

enum class CatalogError { invalid_root, invalid_parent, cycle, invalid_name_range,
                          too_large, invalid_id };
struct PathCopy {
    std::size_t required; // includes terminating NUL
    bool copied;         // false leaves the supplied buffer untouched
};

// All views and IDs belong to this snapshot and require its lifetime to continue.
// Entry zero is a synthetic root, excluded from searchable entries.
class Snapshot {
public:
    static std::expected<Snapshot, CatalogError> create(
        std::vector<Entry> entries, std::u16string arena);
    std::span<const Entry> entries() const noexcept { return entries_; }
    std::span<const Entry> searchable_entries() const noexcept {
        return std::span{entries_}.subspan(1);
    }
    std::u16string_view name(EntryId id) const;
    std::span<const EntryId> ordered_ids() const noexcept { return ordered_ids_; }
    std::expected<PathCopy, CatalogError> copy_path(
        EntryId id, std::span<std::uint16_t> buffer) const;

private:
    Snapshot(std::vector<Entry> entries, std::u16string arena);
    std::vector<Entry> entries_;
    std::u16string arena_;
    std::vector<EntryId> ordered_ids_;
};

class CatalogBuilder {
public:
    CatalogBuilder();
    std::expected<EntryId, CatalogError> add(
        EntryId parent, FileIdentity identity, std::u16string_view name);
    std::expected<Snapshot, CatalogError> freeze() &&;

private:
    std::vector<Entry> entries_;
    std::u16string arena_;
};
}
#endif
