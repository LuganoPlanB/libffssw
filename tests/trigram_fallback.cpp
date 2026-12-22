#include "core/handles.h"
#include "corpus.h"
#include "libwinsearch.h"
#include "support/reference.h"
#include <iostream>

using namespace winsearch;
// Production queries always use the scalar path; the offline trigram target is
// opt-in through its internal C++ interface and never changes the public cursor.
int main() {
    CatalogBuilder builder;
    for (auto name : {u"aaaaa", u"abcXbcd", u"bcdXabc", u"abcd", u"abcabc", u"abc", u"abc",
                      u"\u00e9\u4e2d\u6587x", u"x\U0001f600yz"}) {
        if (!builder.add(root_id, {}, name))
            return 1;
    }
    auto frozen = std::move(builder).freeze();
    if (!frozen)
        return 2;
    winsearch_index index(std::make_shared<const Snapshot>(std::move(*frozen)));
    auto old = index.snapshot;
    std::size_t comparisons{};
    for (int generation = 0; generation < 2; ++generation) {
        std::vector<std::u16string> terms{u"",
                                          u"a",
                                          u"aa",
                                          u"aaa",
                                          u"aaaa",
                                          u"aaaaaa",
                                          u"abcd",
                                          u"abcabc",
                                          u"absent",
                                          u"\u00e9\u4e2d\u6587",
                                          u"\U0001f600y",
                                          u"ABC"};
        if (generation) {
            auto corpus = bench::make_corpus(4097, 42);
            index.snapshot = std::make_shared<const Snapshot>(std::move(corpus.snapshot));
            for (const auto &query : corpus.queries)
                terms.push_back(query.term);
        }
        std::vector<reference::Name> names;
        for (EntryId id = 1; id < index.snapshot->entries().size(); ++id) {
            auto name = index.snapshot->name(id);
            names.push_back({id, std::wstring(name.begin(), name.end())});
        }
        for (const auto &term : terms)
            for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
                auto expected =
                    reference::scan(names, std::wstring(term.begin(), term.end()), mode);
                if (!expected)
                    return 3;
                winsearch_query *raw{};
                if (winsearch_query_create(&index, reinterpret_cast<const uint16_t *>(term.data()),
                                           term.size(),
                                           mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT
                                                                    : WINSEARCH_MATCH_IGNORE_CASE,
                                           &raw) != WINSEARCH_OK)
                    return 4;
                std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)> cursor(
                    raw, winsearch_query_release);
                std::vector<EntryId> actual;
                EntryId page[2];
                std::size_t written{};
                do {
                    if (winsearch_query_next(raw, page, 2, &written) != WINSEARCH_OK)
                        return 5;
                    actual.insert(actual.end(), page, page + written);
                } while (written);
                if (actual != *expected)
                    return 6;
                ++comparisons;
            }
    }
    std::cout << "trigram_fallback: unconditional scalar, " << comparisons
              << " ordered oracle comparisons passed\n";
}
