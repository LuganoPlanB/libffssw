#ifndef FFSSW_CORE_CATALOG_H
#define FFSSW_CORE_CATALOG_H

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ffssw {
using EntryId = std::uint32_t;
inline constexpr EntryId root_id = 0;

// The source defines the scope and the opaque object identifier within it.
struct ObjectKey {
    std::uint64_t scope{};
    std::uint64_t low{};
    std::uint64_t high{};
    bool operator==(const ObjectKey&) const = default;
};

enum class EntryKind : std::uint64_t { unknown, root, file, directory, invalid };

struct EntryMetadata {
    std::uint64_t file_size{};
    std::int64_t modified_seconds{};
    std::uint32_t modified_nanoseconds{};
    std::uint32_t native_attributes{};
    bool has_attributes{};
    bool has_size{};
    bool has_modified{};
    bool regular_file{};

    bool observed() const noexcept { return has_attributes || has_size || has_modified; }
    bool operator==(const EntryMetadata&) const = default;
};

// Parent IDs address entry occurrences within a snapshot, including hard links.
struct EntryKey {
    EntryId parent;
    std::u16string_view name;
    bool operator==(const EntryKey&) const = default;
};

struct Entry {
    static constexpr auto invalid_name_offset = (std::uint64_t{1} << 61) - 1;

    constexpr Entry(ObjectKey object = {}, std::uint64_t offset = 0,
                    std::uint32_t length = 0, EntryId parent_id = root_id,
                    EntryKind entry_kind = EntryKind::unknown)
        : identity(object), name_offset(offset < invalid_name_offset ? offset : invalid_name_offset),
          kind(entry_kind <= EntryKind::directory ? entry_kind : EntryKind::invalid),
          name_length(length), parent(parent_id) {}

    ObjectKey identity;
    // Reserve sentinels so out-of-range data cannot become a valid entry.
    std::uint64_t name_offset : 61;
    EntryKind kind : 3;
    std::uint32_t name_length{};
    EntryId parent{};
};
inline constexpr Entry root_entry{{}, 0, 0, root_id, EntryKind::root};
static_assert(sizeof(Entry) == 40);

enum class CatalogError { invalid_root, invalid_parent, cycle, invalid_name_range,
                          too_large, invalid_id, invalid_kind, cancelled };

// All views and IDs belong to this snapshot and require its lifetime to continue.
// Entry zero is a synthetic root, excluded from searchable entries.
class Snapshot {
public:
    static std::expected<Snapshot, CatalogError> create(
        std::vector<Entry> entries, std::u16string arena,
        std::vector<EntryMetadata> metadata = {});
    std::span<const Entry> entries() const noexcept { return entries_; }
    std::span<const Entry> searchable_entries() const noexcept {
        return std::span{entries_}.subspan(1);
    }
    std::u16string_view name(EntryId id) const;
    EntryKey key(EntryId id) const { return {entries_.at(id).parent, name(id)}; }
    std::span<const EntryId> ordered_ids() const noexcept { return ordered_ids_; }
    EntryMetadata metadata(EntryId id) const noexcept {
        return metadata_.empty() ? EntryMetadata{} : metadata_[id];
    }
    std::uint64_t logical_storage_bytes() const noexcept {
        return entries_.size() * sizeof(Entry) + arena_.size() * sizeof(char16_t)
            + ordered_ids_.size() * sizeof(EntryId) + metadata_.size() * sizeof(EntryMetadata);
    }

private:
    Snapshot(std::vector<Entry> entries, std::u16string arena,
             std::vector<EntryMetadata> metadata);
    std::vector<Entry> entries_;
    std::u16string arena_;
    std::vector<EntryId> ordered_ids_;
    std::vector<EntryMetadata> metadata_;
};

struct ScanCancellation {
    int (*probe)(void*){};
    void* context{};
    bool requested() const { return probe && probe(context); }
};

struct BatchEntry {
    ObjectKey object;
    std::u16string_view name;
    EntryKind kind{EntryKind::unknown};
    EntryMetadata metadata{};
};

class CatalogBuilder {
public:
    CatalogBuilder();
    std::expected<EntryId, CatalogError> add(
        EntryId parent, ObjectKey identity, std::u16string_view name,
        EntryKind kind = EntryKind::unknown, EntryMetadata metadata = {});
    // Borrow the batch and its names only for this call. Return the first ID.
    std::expected<EntryId, CatalogError> append(
        EntryId parent, std::span<const BatchEntry> batch, ScanCancellation cancel);
    std::expected<Snapshot, CatalogError> freeze(ScanCancellation cancel = {}) &&;

private:
    std::vector<Entry> entries_;
    std::u16string arena_;
    std::vector<EntryMetadata> metadata_;
};

// Let each adapter keep its own errors. A failed scan never reaches freeze.
template <typename Scan, typename MapError>
auto build_catalogue(Scan scan, ScanCancellation cancel, MapError map_error) {
    CatalogBuilder builder;
    auto scanned = scan(builder);
    using Error = typename decltype(scanned)::error_type;
    using Result = std::expected<std::shared_ptr<const Snapshot>, Error>;
    if (!scanned)
        return Result{std::unexpected(scanned.error())};
    auto snapshot = std::move(builder).freeze(cancel);
    if (!snapshot)
        return Result{std::unexpected(map_error(snapshot.error()))};
    auto candidate = std::make_shared<const Snapshot>(std::move(*snapshot));
    if (cancel.requested())
        return Result{std::unexpected(map_error(CatalogError::cancelled))};
    return Result{std::move(candidate)};
}
}
#endif
