#include "core/handles.h"
#include <algorithm>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

#define CHECK(condition) do { if (!(condition)) \
    throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition); } while (false)

namespace {
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
using Ids = std::vector<ffssw_entry_id>;

ffssw_query_term term(std::wstring_view text) {
    return {reinterpret_cast<const uint16_t *>(text.data()), text.size()};
}

Ids read(Query query, size_t capacity) {
    Ids result;
    for (;;) {
        ffssw_entry_id ids[12]{};
        size_t count{};
        CHECK(capacity <= std::size(ids));
        CHECK(ffssw_query_next(query.get(), ids, capacity, &count) == FFSSW_OK);
        CHECK(count <= capacity);
        result.insert(result.end(), ids, ids + count);
        if (!count)
            return result;
    }
}

Ids literal(const ffssw_index &index, ffssw_query_term needle, uint32_t mode) {
    ffssw_query *raw{};
    CHECK(ffssw_query_create(&index, needle.text, needle.units, mode, &raw) == FFSSW_OK);
    return read(Query(raw, ffssw_query_release), 2);
}

Ids reference(const ffssw_index &index, std::span<const ffssw_query_term> terms,
              uint32_t mode, uint32_t combine) {
    const auto ordered = literal(index, {}, mode);
    if (terms.empty())
        return ordered;
    std::set<ffssw_entry_id> combined;
    if (combine == FFSSW_QUERY_AND)
        combined.insert(ordered.begin(), ordered.end());
    for (const auto needle : terms) {
        auto hits = literal(index, needle, mode);
        if (combine == FFSSW_QUERY_OR) {
            combined.insert(hits.begin(), hits.end());
        } else {
            std::ranges::sort(hits);
            std::set<ffssw_entry_id> intersection;
            std::ranges::set_intersection(combined, hits,
                                          std::inserter(intersection, intersection.end()));
            combined = std::move(intersection);
        }
    }
    Ids result;
    std::ranges::copy_if(ordered, std::back_inserter(result),
                         [&](auto id) { return combined.contains(id); });
    return result;
}

Query create(const ffssw_index &index, std::span<const ffssw_query_term> terms,
             uint32_t mode, uint32_t combine, uint32_t flags = 0,
             ffssw_query_term extension = {}) {
    const ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE, flags, mode, 0,
        terms.data(), static_cast<uint32_t>(terms.size()), combine, extension.text, extension.units};
    ffssw_query *raw{};
    CHECK(ffssw_query_create_ex(&index, &options, &raw) == FFSSW_OK);
    return Query(raw, ffssw_query_release);
}

void check_invalid(const ffssw_index &index) {
    ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE};
    const auto reject = [&] {
        auto *raw = reinterpret_cast<ffssw_query *>(uintptr_t{1});
        CHECK(ffssw_query_create_ex(&index, &options, &raw) == FFSSW_INVALID_ARGUMENT);
        CHECK(!raw);
    };
    options.combination = 99;
    reject();
    options.combination = FFSSW_QUERY_AND;
    options.term_count = 1;
    reject();
    ffssw_query_term needle{nullptr, 1};
    options.terms = &needle;
    reject();
    needle = term(L"x");
    options.term_count = FFSSW_QUERY_MAX_TERMS + 1;
    reject();
    options.term_count = 1;
    needle.units = FFSSW_QUERY_MAX_TERM_UNITS + 1;
    reject();
    needle.units = SIZE_MAX;
    reject();
}
}

int main() try {
    using namespace ffssw;
    CatalogBuilder builder;
    CHECK(builder.add(root_id, {1, 1}, u"Docs", EntryKind::directory) == 1);
    CHECK(builder.add(1, {1, 2}, u"Alpha-Ä.txt", EntryKind::file) == 2);
    CHECK(builder.add(root_id, {1, 3}, u"beta.txt", EntryKind::file) == 3);
    CHECK(builder.add(root_id, {1, 4}, u"ALPHA-beta.log", EntryKind::file) == 4);
    CHECK(builder.add(root_id, {1, 5}, u"Alpha-beta.txt", EntryKind::file) == 5);
    CHECK(builder.add(1, {1, 5}, u"Alpha-beta.txt", EntryKind::file) == 6);
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    auto index = std::make_unique<ffssw_index>(std::make_shared<const Snapshot>(std::move(*snapshot)));

    const std::vector<std::vector<ffssw_query_term>> cases{
        {}, {{}}, {term(L"alpha")}, {term(L"alpha"), term(L"beta")},
        {term(L"Alpha"), term(L"Alpha"), term(L".txt")},
        {term(L"ä"), term(L"ALPHA"), term(L"absent")}, {term(L"absent"), {}},
        std::vector<ffssw_query_term>(FFSSW_QUERY_MAX_TERMS, term(L"beta")),
    };
    for (auto mode : {FFSSW_MATCH_EXACT, FFSSW_MATCH_IGNORE_CASE}) {
        for (auto combine : {FFSSW_QUERY_AND, FFSSW_QUERY_OR}) {
            for (const auto &needles : cases) {
                for (auto page : {1u, 2u, 12u}) {
                    CHECK(read(create(*index, needles, mode, combine), page) ==
                          reference(*index, needles, mode, combine));
                }
            }
        }
    }
    check_invalid(*index);
    const ffssw_query_term paths[] = {term(L"docs\\"), term(L"ALPHA")};
    CHECK(read(create(*index, paths, FFSSW_MATCH_IGNORE_CASE, FFSSW_QUERY_AND,
                      FFSSW_QUERY_FULL_PATH | FFSSW_QUERY_FILES_ONLY, term(L"TXT")), 1) == (Ids{6, 2}));

    auto cancelled = create(*index, paths, FFSSW_MATCH_IGNORE_CASE, FFSSW_QUERY_OR,
                            FFSSW_QUERY_FULL_PATH);
    ffssw_entry_id id{};
    size_t written{};
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_OK && written == 1);
    ffssw_query_cancel(cancelled.get());
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_CANCELLED && !written);
    CHECK(ffssw_query_next(cancelled.get(), &id, 1, &written) == FFSSW_CANCELLED && !written);

    Query owned(nullptr, ffssw_query_release);
    {
        std::wstring alpha = L"ALPHA";
        std::wstring beta = L"beta";
        std::wstring extension = L"txt";
        ffssw_query_term needles[] = {term(alpha), term(beta)};
        owned = create(*index, needles, FFSSW_MATCH_IGNORE_CASE, FFSSW_QUERY_AND, 0, term(extension));
        std::ranges::fill(alpha, L'x');
        std::ranges::fill(beta, L'x');
        std::ranges::fill(extension, L'x');
    }
    index.reset();
    CHECK(read(std::move(owned), 1) == (Ids{5, 6}));
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
