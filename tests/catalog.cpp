#include "core/catalog.h"
#include "windows/name_policy.h"

#include <iostream>
#include <limits>
#include <utility>

using namespace ffssw;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

static std::expected<std::u16string, CatalogError> path(const Snapshot& snapshot, EntryId id) {
    auto measured = copy_windows_path(snapshot, id, {});
    if (!measured) return std::unexpected(measured.error());
    std::vector<std::uint16_t> buffer(measured->required);
    auto copied = copy_windows_path(snapshot, id, buffer);
    if (!copied) return std::unexpected(copied.error());
    return std::u16string(buffer.begin(), buffer.end() - 1);
}

int main() {
    CatalogBuilder builder;
    const ObjectKey file{12, 34, 56};
    auto a = builder.add(root_id, {12, 1, 0}, u"A");
    auto b = builder.add(root_id, {12, 2, 0}, u"B");
    CHECK(a && b);
    auto x = builder.add(*a, file, u"same.txt");
    auto y = builder.add(*b, file, u"same.txt");
    CHECK(x && y && *x != *y);
    std::u16string long_name(100000, u'z');
    auto long_id = builder.add(*a, {12}, long_name);
    CHECK(long_id);
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    CHECK(snapshot->entries()[*x].identity == snapshot->entries()[*y].identity);
    CHECK(path(*snapshot, *x) == u"A\\same.txt");
    CHECK(path(*snapshot, *y) == u"B\\same.txt");
    CHECK(snapshot->name(*x) == u"same.txt");
    CHECK(snapshot->name(*long_id) == long_name);
    CHECK(path(*snapshot, *long_id)->size() == long_name.size() + 2);
    CHECK(path(*snapshot, root_id) == u"");
    CHECK(snapshot->searchable_entries().size() == 5);
    CHECK(!path(*snapshot, 999));

    auto fails = [](std::vector<Entry> entries, std::u16string arena, CatalogError error) {
        auto value = Snapshot::create(std::move(entries), std::move(arena));
        return !value && value.error() == error;
    };
    CHECK(fails({}, {}, CatalogError::invalid_root));
    CHECK(fails({{{}, 0, 0, 1, EntryKind::root}}, {}, CatalogError::invalid_root));
    CHECK(fails({root_entry, {{}, 0, 1, 2}}, u"x", CatalogError::invalid_parent));
    CHECK(fails({root_entry, {{}, 0, 1, 1}}, u"x", CatalogError::cycle));
    CHECK(fails({root_entry, {{}, 0, 1, 2}, {{}, 0, 1, 1}}, u"x", CatalogError::cycle));
    CHECK(fails({root_entry, {{}, std::numeric_limits<std::uint64_t>::max(), 1, 0}},
                u"x", CatalogError::invalid_name_range));
    CHECK(fails({root_entry, {{}, 1, 1, 0}}, u"x", CatalogError::invalid_name_range));
    CHECK(fails({{{}, 1, 0, 0, EntryKind::root}}, {}, CatalogError::invalid_name_range));
    CHECK(Snapshot::create({root_entry, {{}, 1, 0, 0}}, u"x"));

    // Forward references and deep chains must validate without recursion or
    // repeated walks from each descendant. Arena growth must preserve offsets.
    CatalogBuilder deep;
    constexpr EntryId depth = 100000;
    for (EntryId id = 1; id <= depth; ++id) {
        auto next = deep.add(id == depth ? root_id : id + 1, {}, u"x");
        CHECK(next && *next == id);
    }
    auto tree = std::move(deep).freeze();
    CHECK(tree);
    CHECK(path(*tree, 1)->size() == depth * 2 - 1);
    CHECK(tree->name(depth) == u"x");
    CatalogBuilder empty;
    auto root = std::move(empty).freeze();
    CHECK(root && root->searchable_entries().empty());
    std::cout << "catalog checks passed\n";
}
