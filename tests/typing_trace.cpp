#include "core/handles.h"
#include "corpus.h"
#include "libwinsearch.h"
#include <algorithm>
#include <iostream>

using namespace winsearch;
#define CHECK(x)                                                               \
    do {                                                                       \
        if (!(x)) {                                                            \
            std::cerr << __LINE__ << ": " #x "\n";                             \
            return 1;                                                          \
        }                                                                      \
    } while (false)

int main() {
    auto corpus = bench::make_corpus(1001, 42);
    auto original = std::make_shared<Snapshot>(std::move(corpus.snapshot));
    CatalogBuilder builder;
    for (EntryId id = 1; id < original->entries().size(); ++id)
        CHECK(builder.add(root_id, original->entries()[id].identity,
                          original->name(id)));
    auto inserted = builder.add(root_id, {}, u"abc_arc_new");
    CHECK(inserted);
    auto refreshed = std::make_shared<Snapshot>(*std::move(builder).freeze());
    winsearch_index index(original);
    for (int trace = 0; trace < 2; ++trace) {
        auto terms = trace ? std::vector<std::u16string>{u"a", u"ab", u"abc",
                                                         u"ab", u"ax"}
                           : corpus.typing_trace;
        for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
            for (std::size_t step = 0; step < terms.size(); ++step) {
                index.snapshot = step >= 2 ? refreshed : original;
                auto &term = terms[step];
                winsearch_query *query{};
                CHECK(
                    winsearch_query_create(
                        &index, reinterpret_cast<const uint16_t *>(term.data()),
                        term.size(),
                        mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT
                                                 : WINSEARCH_MATCH_IGNORE_CASE,
                        &query) == WINSEARCH_OK);
                EntryId page[2];
                std::size_t n{};
                CHECK(winsearch_query_next(query, page, 2, &n) == WINSEARCH_OK);
                if (!step) {
                    // Retire an incomplete response. The next keystroke must
                    // scan fresh candidates, including IDs beyond this tiny
                    // page.
                    winsearch_query_cancel(query);
                    CHECK(winsearch_query_next(query, page, 2, &n) ==
                              WINSEARCH_CANCELLED &&
                          n == 0);
                } else {
                    std::vector<EntryId> actual(page, page + n);
                    while (n) {
                        CHECK(winsearch_query_next(query, page, 2, &n) ==
                              WINSEARCH_OK);
                        actual.insert(actual.end(), page, page + n);
                    }
                    auto expected = scalar_scan(
                        *index.snapshot, *LiteralMatcher::create(term, mode));
                    CHECK(expected && actual == *expected);
                    if (step == 2)
                        CHECK(std::find(actual.begin(), actual.end(),
                                        *inserted) != actual.end());
                }
                winsearch_query_release(query);
            }
        }
    }
    // Rapid retirement does not require completing requests or retaining
    // results.
    for (int i = 0; i < 100; ++i) {
        winsearch_query *query{};
        CHECK(winsearch_query_create(&index, nullptr, 0, WINSEARCH_MATCH_EXACT,
                                     &query) == WINSEARCH_OK);
        winsearch_query_cancel(query);
        EntryId page;
        std::size_t n{99};
        CHECK(winsearch_query_next(query, &page, 1, &n) ==
                  WINSEARCH_CANCELLED &&
              n == 0);
        winsearch_query_release(query);
    }
    std::cout << "typing_trace: complete responses equal fresh scan, "
                 "cancellation and inserted generation passed\n";
}
