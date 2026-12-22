#include "cache/codec.h"

#include <array>
#include <iostream>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

static void write(std::vector<std::byte>& bytes, size_t offset, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        bytes[offset + i] = std::byte(value >> (8 * i));
}

static void seal(std::vector<std::byte>& bytes) {
    write(bytes, 72, 0);
    uint64_t checksum = 14695981039346656037ull;
    for (auto byte : bytes) {
        checksum ^= std::to_integer<unsigned>(byte);
        checksum *= 1099511628211ull;
    }
    write(bytes, 72, checksum);
}

// Version 1 encoded an empty catalogue as an 80-byte header and a 40-byte root.
static std::vector<std::byte> legacy_cache() {
    std::vector<std::byte> bytes(120);
    write(bytes, 0, 0x3150414e5353574cull);
    write(bytes, 8, 1ull | (80ull << 32));
    write(bytes, 16, bytes.size());
    write(bytes, 56, 1);
    seal(bytes);
    return bytes;
}

int main() {
    CHECK(!cache::decode(legacy_cache()));

    CatalogBuilder builder;
    const ObjectKey shared{42, 17, 0};
    const ObjectKey foreign{93, 17, 0};
    auto directory = builder.add(root_id, {42, 4, 0}, u"directory", EntryKind::directory);
    CHECK(directory);
    auto link = builder.add(*directory, shared, u"link", EntryKind::file);
    auto alias = builder.add(root_id, shared, u"alias", EntryKind::file);
    auto unknown = builder.add(root_id, foreign, u"unknown");
    CHECK(link && alias && unknown);
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    CHECK(snapshot->entries()[root_id].kind == EntryKind::root);
    CHECK(snapshot->entries()[*directory].kind == EntryKind::directory);
    CHECK(snapshot->entries()[*alias].identity == snapshot->entries()[*link].identity);
    CHECK(snapshot->key(*alias) != snapshot->key(*link));
    CHECK(snapshot->entries()[*alias].identity != snapshot->entries()[*unknown].identity);
    CHECK(snapshot->entries()[*unknown].kind == EntryKind::unknown);

    for (auto parent : {EntryId{2}, EntryId{99}}) {
        CatalogBuilder malformed;
        CHECK(malformed.add(parent, shared, u"missing-or-cross-scope"));
        CHECK(malformed.add(root_id, foreign, u"directory", EntryKind::directory));
        auto result = std::move(malformed).freeze();
        CHECK(!result && result.error() == CatalogError::invalid_parent);
    }

    CatalogBuilder renamed;
    auto parent = renamed.add(root_id, {42, 4, 0}, u"directory", EntryKind::directory);
    CHECK(parent);
    auto moved = renamed.add(root_id, shared, u"renamed", EntryKind::file);
    auto kept = renamed.add(root_id, shared, u"alias", EntryKind::file);
    auto written_unknown = renamed.add(*parent, {42, 18, 0}, u"unknown");
    CHECK(moved && kept && written_unknown);
    auto updated = std::move(renamed).freeze();
    CHECK(updated);
    CHECK(updated->key(*moved) != snapshot->key(*link));
    CHECK(updated->key(*kept) == snapshot->key(*alias));
    CHECK(updated->entries()[*moved].identity == shared);
    const auto bytes = cache::encode(*updated, {42, 7, 1, 1}, 0, std::array{std::byte{1}});
    auto restored = cache::decode(bytes);
    CHECK(restored);
    CHECK(restored->snapshot.entries()[*moved].kind == EntryKind::file);
    CHECK(restored->snapshot.entries()[*written_unknown].kind == EntryKind::unknown);
    CHECK(restored->snapshot.entries()[*parent].kind == EntryKind::directory);
    CHECK(restored->snapshot.key(*moved) == updated->key(*moved));

    auto invalid_kind = bytes;
    invalid_kind[80 + 41 + 40] = std::byte{8};
    seal(invalid_kind);
    CHECK(!cache::decode(invalid_kind));
    auto invalid_offset = bytes;
    write(invalid_offset, 80 + 24, 1ull << 61);
    seal(invalid_offset);
    CHECK(!cache::decode(invalid_offset));
    CHECK(!Snapshot::create({root_entry, {{}, 0, 1, root_id, static_cast<EntryKind>(8)}}, u"x"));
    CHECK(!Snapshot::create({root_entry, {{}, 1ull << 61, 1, root_id}}, u"x"));
}
