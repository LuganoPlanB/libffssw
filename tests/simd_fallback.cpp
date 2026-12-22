#include "core/handles.h"
#include "core/match.h"
#include "corpus.h"
#include "libwinsearch.h"
#include "support/reference.h"
#include <iostream>

using namespace winsearch;
// The measured AVX2 experiment was discarded. All CPUs use this same scalar
// path, including CPUs without OS YMM state support. No feature switch remains.
int main() {
    auto corpus = bench::make_corpus(4097, 42);
    std::vector<reference::Name> names;
    for (EntryId id = 1; id < corpus.snapshot.entries().size(); ++id) {
        auto name = corpus.snapshot.name(id);
        names.push_back({id, {name.begin(), name.end()}});
    }
    winsearch_index index{
        std::make_shared<const Snapshot>(std::move(corpus.snapshot))};
    for (const auto &query : corpus.queries) {
        for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
            auto matcher = LiteralMatcher::create(query.term, mode);
            if (!matcher)
                return 1;
            auto actual = scalar_scan(*index.snapshot, *matcher);
            auto expected = reference::scan(
                names, std::wstring(query.term.begin(), query.term.end()),
                mode);
            if (!actual || !expected || *actual != *expected)
                return 2;
            winsearch_query *raw{};
            if (winsearch_query_create(
                    &index,
                    reinterpret_cast<const uint16_t *>(query.term.data()),
                    query.term.size(),
                    mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT
                                             : WINSEARCH_MATCH_IGNORE_CASE,
                    &raw) != WINSEARCH_OK)
                return 3;
            std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)>
                cursor(raw, winsearch_query_release);
            std::vector<EntryId> pages;
            EntryId page[3];
            for (;;) {
                std::size_t written{};
                if (winsearch_query_next(raw, page, 3, &written) !=
                    WINSEARCH_OK)
                    return 4;
                if (!written)
                    break;
                pages.insert(pages.end(), page, page + written);
            }
            if (pages != *expected)
                return 5;
        }
    }
    std::cout << "simd_fallback: unconditional scalar, 14 ordered oracle "
                 "comparisons passed\n";
}
