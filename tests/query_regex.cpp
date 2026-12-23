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
             uint32_t combination = FFSSW_QUERY_AND, ffssw_status expected = FFSSW_OK) {
    const ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE, FFSSW_QUERY_REGEX | flags,
        mode, 0, terms.data(), static_cast<uint32_t>(terms.size()), combination};
    auto *raw = reinterpret_cast<ffssw_query *>(uintptr_t{1});
    CHECK(ffssw_query_create_ex(&index, &options, &raw) == expected);
    CHECK((raw != nullptr) == (expected == FFSSW_OK));
    return Query(raw, ffssw_query_release);
}

Ids read(Query query) {
    Ids result;
    for (;;) {
        ffssw_entry_id ids[2]{};
        size_t count{};
        CHECK(ffssw_query_next(query.get(), ids, 2, &count) == FFSSW_OK);
        if (!count)
            return result;
        result.insert(result.end(), ids, ids + count);
    }
}

Ids literal(const ffssw_index &index, std::wstring_view text, uint32_t mode) {
    const auto needle = term(text);
    ffssw_query *raw{};
    CHECK(ffssw_query_create(&index, needle.text, needle.units, mode, &raw) == FFSSW_OK);
    return read(Query(raw, ffssw_query_release));
}
}

int main(int argc, char **argv) try {
    using namespace ffssw;
    CHECK(argc == 2 && (std::string_view(argv[1]) == "0" || std::string_view(argv[1]) == "1"));
    const bool enabled = std::string_view(argv[1]) == "1";
    CatalogBuilder builder;
    CHECK(builder.add(root_id, {1, 1}, u"Docs", EntryKind::directory) == 1);
    CHECK(builder.add(1, {1, 2}, u"Alpha.txt", EntryKind::file) == 2);
    CHECK(builder.add(root_id, {1, 3}, u"aLPHa+beta.log", EntryKind::file) == 3);
    CHECK(builder.add(root_id, {1, 4}, u"beta.txt", EntryKind::file) == 4);
    CHECK(builder.add(root_id, {1, 5}, u"\u00c4\U0001F600.txt", EntryKind::file) == 5);
    CHECK(builder.add(root_id, {1, 6}, std::u16string(255, u'a'), EntryKind::file) == 6);
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    const ffssw_index index(std::make_shared<const Snapshot>(std::move(*snapshot)));

    const auto valid = term(L"Alpha");
    CHECK(!create(index, std::span{&valid, 1}, FFSSW_QUERY_WILDCARD, FFSSW_MATCH_EXACT,
                  FFSSW_QUERY_AND, FFSSW_INVALID_ARGUMENT));
    if (!enabled) {
        CHECK(!create(index, std::span{&valid, 1}, 0, FFSSW_MATCH_EXACT,
                      FFSSW_QUERY_AND, FFSSW_UNSUPPORTED));
        CHECK(!create(index, {}, 0, FFSSW_MATCH_EXACT, FFSSW_QUERY_OR, FFSSW_UNSUPPORTED));
        CHECK(literal(index, L"Alpha", FFSSW_MATCH_EXACT) == (Ids{2}));
        return 0;
    }

    const auto match = [&](std::wstring_view expression, uint32_t flags = 0,
                           uint32_t mode = FFSSW_MATCH_EXACT) {
        const auto needle = term(expression);
        return read(create(index, std::span{&needle, 1}, flags, mode));
    };
    CHECK(match(L"").size() == 6);
    CHECK(match(L"^$").empty());
    CHECK(match(L"^Alpha\\.txt$") == (Ids{2}));
    CHECK(match(L"Alpha$").empty());
    CHECK(match(L"\\.txt$").size() == 3);
    CHECK(match(L"aLPHa\\+beta") == (Ids{3}));
    CHECK(match(L"Alpha.?txt") == (Ids{2}));
    CHECK(match(L"^a+$") == (Ids{6}));
    CHECK(match(L"a*a*a*b") == literal(index, L"b", FFSSW_MATCH_EXACT));
    CHECK(match(L"^Docs\\\\Alpha\\.txt$", FFSSW_QUERY_FULL_PATH) == (Ids{2}));
    CHECK(match(L"^Docs.*txt$", FFSSW_QUERY_FULL_PATH | FFSSW_QUERY_FILES_ONLY) == (Ids{2}));
    CHECK(match(L"^\u00e4..\\.txt$", 0, FFSSW_MATCH_IGNORE_CASE) == (Ids{5}));
    CHECK(match(L"^\u00c4.\\.txt$").empty());

    for (const auto mode : {FFSSW_MATCH_EXACT, FFSSW_MATCH_IGNORE_CASE}) {
        for (const auto text : {L"", L"ha", L"ALPHA", L"beta", L"txt", L"z", L"Docs", L"\u00e4"})
            CHECK(match(text, 0, mode) == literal(index, text, mode));
        constexpr std::wstring_view alphabet = L"aAbBtx+.^$?*()[]{}|\\";
        for (const auto first : alphabet) {
            for (const auto second : alphabet) {
                const std::wstring needle{first, second};
                std::wstring escaped;
                for (const auto unit : needle) {
                    if (std::wstring_view(L"\\.^$?*+()[]{}|").contains(unit))
                        escaped += L'\\';
                    escaped += unit;
                }
                CHECK(match(escaped, 0, mode) == literal(index, needle, mode));
            }
        }
    }
    const ffssw_query_term terms[] = {term(L"Alpha"), term(L"beta")};
    CHECK(read(create(index, terms, 0, FFSSW_MATCH_IGNORE_CASE, FFSSW_QUERY_AND)) == (Ids{3}));
    CHECK(read(create(index, terms, 0, FFSSW_MATCH_IGNORE_CASE, FFSSW_QUERY_OR)).size() == 3);

    const std::wstring limit(FFSSW_QUERY_MAX_PATTERN_UNITS - 1, L'a');
    CHECK(match(L"^" + limit) == (Ids{6}));
    const std::wstring excess(FFSSW_QUERY_MAX_PATTERN_UNITS + 1, L'a');
    const std::wstring_view invalid[] = {L"a**", L"+a", L"a?+", L"a^b", L"a$b", L"\\", L"\\q",
        L"a|b", L"(a)", L"[ab]", L"a{2}", L"a\\1", L"(?=a)", L"\\d", excess,
        std::wstring_view(L"a\0b", 3)};
    for (const auto expression : invalid) {
        const auto needle = term(expression);
        CHECK(!create(index, std::span{&needle, 1}, 0, FFSSW_MATCH_EXACT,
                      FFSSW_QUERY_AND, FFSSW_INVALID_ARGUMENT));
    }
    std::wstring repeated;
    for (unsigned i = 0; i < 127; ++i)
        repeated += L"a*";
    repeated += L"b$";
    const auto expensive = term(repeated);
    const auto compiled = QueryPattern::regex({expensive.text, expensive.units}, MatchMode::exact);
    CHECK(compiled);
    const std::u16string largest_target(QueryPattern::max_target_units, u'a');
    CHECK(!compiled->matches(largest_target, [] { return false; }).value());
    unsigned checkpoints = 0;
    const auto interrupted = compiled->matches(largest_target, [&] { return ++checkpoints == 5; });
    CHECK(!interrupted && interrupted.error() == MatchError::cancelled && checkpoints == 5);

    const auto broad = term(L".*");
    auto cancelled = create(index, std::span{&broad, 1}, FFSSW_QUERY_FULL_PATH);
    ffssw_entry_id id{};
    size_t written{};
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_OK && written == 1);
    ffssw_query_cancel(cancelled.get());
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_CANCELLED && !written);
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
