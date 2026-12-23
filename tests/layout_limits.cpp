#include "core/catalog.h"

#include <iostream>
#include <limits>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

int main() {
    constexpr auto max_word = std::numeric_limits<std::uint64_t>::max();
    constexpr auto max_id = std::numeric_limits<EntryId>::max();
    constexpr auto max_length = std::numeric_limits<std::uint32_t>::max();
    constexpr auto last_offset = Entry::invalid_name_offset - 1;
    constexpr Entry last{{max_word, max_word, max_word}, last_offset, max_length,
                         max_id, EntryKind::directory};
    static_assert(last.name_offset == last_offset && last.name_length == max_length);
    static_assert(last.parent == max_id && last.kind == EntryKind::directory);

    // High values that would alias offset zero on truncation must fail validation.
    for (const auto offset : {std::uint64_t{1} << 32, last_offset,
                              Entry::invalid_name_offset, max_word}) {
        auto invalid = Snapshot::create({root_entry, {{}, offset, 1}}, u"x");
        CHECK(!invalid && invalid.error() == CatalogError::invalid_name_range);
    }
    auto invalid_length = Snapshot::create({root_entry, {{}, 1, max_length}}, u"x");
    CHECK(!invalid_length && invalid_length.error() == CatalogError::invalid_name_range);
    auto invalid_parent = Snapshot::create({root_entry, {{}, 0, 1, max_id}}, u"x");
    CHECK(!invalid_parent && invalid_parent.error() == CatalogError::invalid_parent);
    auto invalid_kind = Snapshot::create(
        {root_entry, {{}, 0, 1, root_id, static_cast<EntryKind>(8)}}, u"x");
    CHECK(!invalid_kind && invalid_kind.error() == CatalogError::invalid_kind);

    constexpr ObjectKey synthetic_root{max_word, 0, max_word};
    constexpr ObjectKey link{max_word, max_word, max_word};
    constexpr std::size_t wide_length = 70000;
    std::u16string arena(wide_length, u'a');
    arena += u"link";
    std::vector<Entry> rows{
        {synthetic_root, 0, 0, root_id, EntryKind::root},
        {{max_word, 1, max_word}, 0, wide_length, root_id, EntryKind::directory},
        {{max_word, 2, max_word}, 0, 1, root_id, EntryKind::directory},
        {link, wide_length, 4, 1, EntryKind::file},
        {link, wide_length, 4, 2, EntryKind::file},
    };
    const auto compact = Snapshot::create(rows, arena);
    CHECK(compact && compact->entries()[root_id].identity == synthetic_root);
    CHECK(compact->entries()[3].identity == link && compact->entries()[4].identity == link);
    CHECK(compact->key(3).parent == 1 && compact->key(4).parent == 2);
    CHECK(compact->name(1).size() == wide_length && compact->name(4) == u"link");

    constexpr ObjectKey other_scope{0, max_word, 0};
    constexpr ObjectKey other_high{max_word, max_word, 0};
    rows.emplace_back(other_scope, wide_length, 4, root_id, EntryKind::file);
    rows.emplace_back(other_high, wide_length, 4, root_id, EntryKind::file);
    const auto wide = Snapshot::create(rows, arena);
    CHECK(wide && wide->entries()[root_id].identity == synthetic_root);
    CHECK(wide->entries()[3].identity == link && wide->entries()[4].identity == link);
    CHECK(wide->entries()[5].identity == other_scope && wide->entries()[6].identity == other_high);
    std::cout << "layout limits passed\n";
}
