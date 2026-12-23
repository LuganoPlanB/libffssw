#include "abi_query.h"
#include "core/handles.h"
#include <iostream>
#include <stdexcept>

#define CHECK(condition) do { if (!(condition)) \
    throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition); } while (false)

namespace {
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
using Ids = std::vector<ffssw_entry_id>;

ffssw_query_term term(std::wstring_view text) {
    return {reinterpret_cast<const uint16_t *>(text.data()), text.size()};
}

Query create(const ffssw_index &index, std::span<const ffssw_query_term> terms,
             uint32_t flags = 0, uint32_t mode = FFSSW_MATCH_EXACT,
             uint32_t combine = FFSSW_QUERY_AND, ffssw_status expected = FFSSW_OK) {
    const ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE, FFSSW_QUERY_WILDCARD | flags,
        mode, 0, terms.data(), static_cast<uint32_t>(terms.size()), combine};
    auto *raw = reinterpret_cast<ffssw_query *>(uintptr_t{1});
    CHECK(ffssw_query_create_ex(&index, &options, &raw) == expected);
    CHECK((raw != nullptr) == (expected == FFSSW_OK));
    return Query(raw, ffssw_query_release);
}

Ids read(Query query) {
    Ids result;
    for (;;) {
        ffssw_entry_id id{};
        size_t count{};
        CHECK(ffssw_query_next(query.get(), &id, 1, &count) == FFSSW_OK);
        if (!count)
            return result;
        result.push_back(id);
    }
}
}

int main() try {
    using namespace ffssw;
    CatalogBuilder builder;
    CHECK(builder.add(root_id, {1, 1}, u"Docs", EntryKind::directory) == 1);
    CHECK(builder.add(1, {1, 2}, u"\u00c4-\U0001F600.txt", EntryKind::file) == 2);
    CHECK(builder.add(root_id, {1, 3}, u"star*?`.txt", EntryKind::file) == 3);
    CHECK(builder.add(root_id, {1, 4}, std::u16string(255, u'a'), EntryKind::file) == 4);
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    ffssw_index index(std::make_shared<const Snapshot>(std::move(*snapshot)));

    const auto match = [&](std::wstring_view pattern, uint32_t flags = 0,
                           uint32_t mode = FFSSW_MATCH_EXACT) {
        const auto needle = term(pattern);
        return read(create(index, std::span{&needle, 1}, flags, mode));
    };
    CHECK(read(create(index, {})).size() == 4);
    CHECK(match(L"").empty());
    CHECK(match(L"*").size() == 4);
    CHECK(match(L"star`*`?``.txt") == (Ids{3}));
    CHECK(match(L"star").empty());
    CHECK(match(L"\u00c4-?.txt").empty());
    CHECK(match(L"\u00c4-??.txt") == (Ids{2}));
    CHECK(match(L"\u00e4-??.TXT").empty());
    CHECK(match(L"\u00e4-??.TXT", 0, FFSSW_MATCH_IGNORE_CASE) == (Ids{2}));
    CHECK(match(L"Docs\\*.txt", FFSSW_QUERY_FULL_PATH | FFSSW_QUERY_FILES_ONLY) == (Ids{2}));
    CHECK(match(L"Docs?*txt", FFSSW_QUERY_FULL_PATH).empty());
    CHECK(match(L"*.txt", FFSSW_QUERY_FULL_PATH) == (Ids{3}));
    CHECK(match(L"*\\*.txt", FFSSW_QUERY_FULL_PATH) == (Ids{2}));
    CHECK(match(L"Docs/*.txt", FFSSW_QUERY_FULL_PATH) == (Ids{2}));

    const auto path = term(L"*\\*");
    const auto top = term(L"*");
    const ffssw_query_term paths[] = {path, top};
    CHECK(read(create(index, paths, FFSSW_QUERY_FULL_PATH, FFSSW_MATCH_EXACT, FFSSW_QUERY_AND)).empty());
    CHECK(read(create(index, paths, FFSSW_QUERY_FULL_PATH, FFSSW_MATCH_EXACT, FFSSW_QUERY_OR)).size() == 4);

    std::wstring repeated;
    for (unsigned i = 0; i < 127; ++i)
        repeated += L"*a";
    CHECK(match(repeated + L"*b").empty());
    CHECK(match(repeated + L"*a") == (Ids{4}));
    const auto star = term(L"*");
    const auto compiled = QueryPattern::wildcard({star.text, star.units}, MatchMode::exact, true);
    CHECK(compiled);
    const std::u16string largest_target(QueryPattern::max_target_units, u'a');
    unsigned checkpoints = 0;
    const auto interrupted = compiled->matches(largest_target, [&] { return ++checkpoints == 5; });
    CHECK(!interrupted && interrupted.error() == MatchError::cancelled && checkpoints == 5);
    CHECK(compiled->matches(largest_target, [] { return false; }).value());
    const auto oversized = compiled->matches(largest_target + u'a', [] { return false; });
    CHECK(!oversized && oversized.error() == MatchError::target_too_long);
    const std::wstring excess(FFSSW_QUERY_MAX_PATTERN_UNITS + 1, L'*');
    for (const auto invalid : {term(excess), term(L"`"), term(L"`x"), term(std::wstring_view(L"x\0y", 3))})
        CHECK(!create(index, std::span{&invalid, 1}, 0, FFSSW_MATCH_EXACT,
                      FFSSW_QUERY_AND, FFSSW_INVALID_ARGUMENT));

    auto cancelled = create(index, std::span{&path, 1}, FFSSW_QUERY_FULL_PATH);
    ffssw_entry_id id{};
    size_t written{};
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_OK && written == 1 && id == 2);
    ffssw_query_cancel(cancelled.get());
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_CANCELLED && !written);

    CatalogBuilder deep;
    EntryId parent = root_id;
    const std::u16string component(255, u'd');
    for (uint64_t i = 1; i <= 128; ++i) {
        const auto directory = deep.add(parent, {2, i}, component, EntryKind::directory);
        CHECK(directory);
        parent = *directory;
    }
    CHECK(deep.add(parent, {2, 129}, u"file", EntryKind::file));
    auto deep_snapshot = std::move(deep).freeze();
    CHECK(deep_snapshot);
    const ffssw_index deep_index(std::make_shared<const Snapshot>(std::move(*deep_snapshot)));
    auto too_long = create(deep_index, std::span{&star, 1}, FFSSW_QUERY_FULL_PATH | FFSSW_QUERY_FILES_ONLY);
    written = 1;
    CHECK(ffssw_query_next(too_long.get(), &id, 1, &written) == FFSSW_INVALID_ARGUMENT && !written);
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
