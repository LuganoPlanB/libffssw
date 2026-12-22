#include "core/handles.h"
#include "corpus.h"
#include "libffssw.h"
#include <algorithm>
#include <iostream>

using namespace ffssw;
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
    ffssw_index index(original);
    for (int trace = 0; trace < 2; ++trace) {
        auto terms = trace ? std::vector<std::u16string>{u"a", u"ab", u"abc",
                                                         u"ab", u"ax"}
                           : corpus.typing_trace;
        for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
            for (std::size_t step = 0; step < terms.size(); ++step) {
                index.snapshot = step >= 2 ? refreshed : original;
                auto &term = terms[step];
                ffssw_query *query{};
                CHECK(
                    ffssw_query_create(
                        &index, reinterpret_cast<const uint16_t *>(term.data()),
                        term.size(),
                        mode == MatchMode::exact ? FFSSW_MATCH_EXACT
                                                 : FFSSW_MATCH_IGNORE_CASE,
                        &query) == FFSSW_OK);
                EntryId page[2];
                std::size_t n{};
                CHECK(ffssw_query_next(query, page, 2, &n) == FFSSW_OK);
                if (!step) {
                    // Retire an incomplete response. The next keystroke must
                    // scan fresh candidates, including IDs beyond this tiny
                    // page.
                    ffssw_query_cancel(query);
                    CHECK(ffssw_query_next(query, page, 2, &n) ==
                              FFSSW_CANCELLED &&
                          n == 0);
                } else {
                    std::vector<EntryId> actual(page, page + n);
                    while (n) {
                        CHECK(ffssw_query_next(query, page, 2, &n) ==
                              FFSSW_OK);
                        actual.insert(actual.end(), page, page + n);
                    }
                    auto expected = scalar_scan(
                        *index.snapshot, *LiteralMatcher::create(term, mode));
                    CHECK(expected && actual == *expected);
                    if (step == 2)
                        CHECK(std::find(actual.begin(), actual.end(),
                                        *inserted) != actual.end());
                }
                ffssw_query_release(query);
            }
        }
    }
    // Rapid retirement does not require completing requests or retaining
    // results.
    for (int i = 0; i < 100; ++i) {
        ffssw_query *query{};
        CHECK(ffssw_query_create(&index, nullptr, 0, FFSSW_MATCH_EXACT,
                                     &query) == FFSSW_OK);
        ffssw_query_cancel(query);
        EntryId page;
        std::size_t n{99};
        CHECK(ffssw_query_next(query, &page, 1, &n) ==
                  FFSSW_CANCELLED &&
              n == 0);
        ffssw_query_release(query);
    }
    std::cout << "typing_trace: complete responses equal fresh scan, "
                 "cancellation and inserted generation passed\n";
}
