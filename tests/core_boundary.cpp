#include "core/match.h"
#include "core/path.h"

#include <array>
#include <iostream>
#include <optional>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

namespace {
constexpr std::string_view opaque = "\xff\x80";
constexpr std::string_view composed = "\xc3\xa9";
constexpr std::string_view decomposed = "e\xcc\x81";
constexpr std::string_view uppercase = "\xc3\x89";

struct RawEntry {
    EntryId parent;
    std::size_t name_length;
};

struct RawCatalog {
    static constexpr std::array<std::string_view, 6> names{
        "", "TREE", opaque, composed, decomposed, uppercase};
    static constexpr std::array<RawEntry, 6> nodes{{
        {root_id, 0}, {root_id, names[1].size()}, {1, opaque.size()},
        {1, composed.size()}, {1, decomposed.size()}, {1, uppercase.size()},
    }};
    static constexpr std::array<EntryId, 5> order{1, 4, 5, 3, 2};

    std::span<const RawEntry> entries() const { return nodes; }
    std::span<const EntryId> ordered_ids() const { return order; }
    std::string_view name(EntryId id) const { return names.at(id); }
};

struct AsciiCase {
    static constexpr std::size_t max_units = std::numeric_limits<std::size_t>::max();

    static constexpr char fold(char unit) {
        if (unit >= 'A' && unit <= 'Z') return static_cast<char>(unit + ('a' - 'A'));
        return unit;
    }

    static std::expected<bool, MatchError> equal(std::string_view left, std::string_view right) {
        return std::ranges::equal(left, right, {}, fold, fold);
    }
};

struct RawPath {
    static constexpr char terminator = '\0';
    static constexpr std::optional<char> prefix(EntryId) { return '/'; }
};
}

int main() {
    using RawMatcher = BasicLiteralMatcher<char, AsciiCase>;
    const RawCatalog snapshot;
    auto hits = [&](std::string_view term, MatchMode mode = MatchMode::ordinal_ignore_case) {
        return scalar_scan(snapshot, *RawMatcher::create(std::string{term}, mode));
    };
    CHECK((hits("") == std::vector<EntryId>{1, 4, 5, 3, 2}));
    CHECK((hits("tree") == std::vector<EntryId>{1}));
    CHECK(hits("tree", MatchMode::exact)->empty());
    CHECK((hits("\x80") == std::vector<EntryId>{2}));
    CHECK((hits(composed) == std::vector<EntryId>{3}));
    CHECK((hits(decomposed) == std::vector<EntryId>{4}));
    CHECK((hits(uppercase) == std::vector<EntryId>{5}));

    constexpr std::string_view expected = "/TREE/\xff\x80";
    const auto measured = copy_path<RawPath>(snapshot, 2, std::span<char>{});
    CHECK(measured && measured->required == expected.size() + 1 && !measured->copied);
    std::array<char, expected.size() + 1> rendered{};
    const auto copied = copy_path<RawPath>(snapshot, 2, std::span<char>{rendered});
    CHECK(copied && copied->required == rendered.size() && copied->copied);
    CHECK((std::string_view{rendered.data(), expected.size()} == expected));
    CHECK(rendered.back() == '\0');
}
