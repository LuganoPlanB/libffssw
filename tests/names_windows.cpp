#include "windows/name_policy.h"

#include <algorithm>
#include <array>
#include <iostream>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

static bool path_matches(const Snapshot& snapshot, EntryId id, std::u16string_view text) {
    const auto required = text.size() + 1;
    const auto measured = copy_windows_path(snapshot, id, {});
    std::vector<std::uint16_t> output(required + 1, 0xffff);
    const auto short_copy = copy_windows_path(snapshot, id, std::span{output}.first(required - 1));
    if (!measured || measured->required != required || measured->copied ||
        !short_copy || short_copy->required != required || short_copy->copied ||
        output != std::vector<std::uint16_t>(required + 1, 0xffff))
        return false;
    const auto copied = copy_windows_path(snapshot, id, output);
    std::vector<std::uint16_t> expected(text.begin(), text.end());
    expected.push_back(0);
    expected.push_back(0xffff);
    return copied && copied->required == required && copied->copied && output == expected;
}

int main() {
    CatalogBuilder builder;
    const auto drive = builder.add(root_id, {}, u"C:", EntryKind::directory);
    const auto unc = builder.add(root_id, {}, u"\\\\server\\Share", EntryKind::directory);
    CHECK(drive && unc);
    const auto mixed = builder.add(*drive, {}, u"alpha.txt");
    const auto upper = builder.add(*unc, {}, u"Alpha.txt");
    const auto mixed_duplicate = builder.add(*unc, {}, u"alpha.txt");
    const auto composed = builder.add(*unc, {}, u"caf\u00e9");
    const auto decomposed = builder.add(*unc, {}, u"cafe\u0301");
    const auto supplementary = builder.add(*unc, {}, u"folder-\U0001f600");
    CHECK(mixed && upper && mixed_duplicate && composed && decomposed && supplementary);
    const auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);

    const std::array expected_order{
        *upper, *drive, *unc, *mixed, *mixed_duplicate, *decomposed, *composed, *supplementary};
    CHECK(std::ranges::equal(snapshot->ordered_ids(), expected_order));
    auto hits = [&](std::u16string term, MatchMode mode) {
        return scalar_scan(*snapshot, *LiteralMatcher::create(std::move(term), mode));
    };
    CHECK((hits(u"Alpha", MatchMode::exact) == std::vector{*upper}));
    CHECK((hits(u"ALPHA", MatchMode::ordinal_ignore_case) ==
           std::vector{*upper, *mixed, *mixed_duplicate}));
    CHECK((hits(u"CAF\u00c9", MatchMode::ordinal_ignore_case) == std::vector{*composed}));
    CHECK((hits(u"CAFE\u0301", MatchMode::ordinal_ignore_case) == std::vector{*decomposed}));
    CHECK((hits(u"\U0001f600", MatchMode::ordinal_ignore_case) == std::vector{*supplementary}));
    CHECK((hits(std::u16string{0xde00}, MatchMode::ordinal_ignore_case) == std::vector{*supplementary}));

    CHECK(path_matches(*snapshot, root_id, u""));
    CHECK(path_matches(*snapshot, *drive, u"C:"));
    CHECK(path_matches(*snapshot, *mixed, u"C:\\alpha.txt"));
    CHECK(path_matches(*snapshot, *unc, u"\\\\server\\Share"));
    CHECK(path_matches(*snapshot, *supplementary, u"\\\\server\\Share\\folder-\U0001f600"));
    const auto invalid = copy_windows_path(*snapshot, 99, {});
    CHECK(!invalid && invalid.error() == CatalogError::invalid_id);
}
