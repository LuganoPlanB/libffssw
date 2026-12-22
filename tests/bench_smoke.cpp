#include "corpus.h"
#include "support/reference.h"
#include <iostream>

int main() {
    using namespace winsearch;
    auto corpus = bench::make_corpus(257);
    auto repeated = bench::make_corpus(257);
    auto changed = bench::make_corpus(257, 43);
    if (corpus.checksum != repeated.checksum || corpus.checksum == changed.checksum) return 1;
    std::cout << "corpus-v1 seed=42 entries=257 checksum=" << corpus.checksum << '\n';
    if (corpus.checksum != 1401524490516033859ULL) return 6;
    std::vector<reference::Name> names;
    for (EntryId id = 1; id <= 257; ++id) {
        auto name = bench::corpus_name(id, 257, 42);
        names.push_back({id, std::wstring(name.begin(), name.end())});
        if (corpus.snapshot.name(id) != name || repeated.snapshot.name(id) != name) return 2;
    }
    // Independent literal fixtures freeze counts and prevent generator/query drift.
    const std::size_t expected[]{0, 1, 257, 33, 25, 32, 33};
    if (corpus.queries.size() != std::size(expected)) return 9;
    for (std::size_t i = 0; i < corpus.queries.size(); ++i) {
        const auto& query = corpus.queries[i];
        auto matcher = LiteralMatcher::create(query.term, query.mode);
        auto actual = scalar_scan(corpus.snapshot, *matcher);
        auto oracle = reference::scan(names,
            std::wstring(query.term.begin(), query.term.end()), query.mode);
        if (!actual || !oracle || *actual != *oracle || actual->size() != expected[i] ||
            query.expected_hits != expected[i]) return 3;
    }
    for (const auto& term : corpus.typing_trace) {
        auto matcher = LiteralMatcher::create(term, MatchMode::exact);
        auto actual = scalar_scan(corpus.snapshot, *matcher);
        auto oracle = reference::scan(names, std::wstring(term.begin(), term.end()), MatchMode::exact);
        if (!actual || !oracle || *actual != *oracle) return 4;
    }
    for (const auto size : {0u, 1u, 7u, 8u, 9u, 10u}) {
        auto edge = bench::make_corpus(size);
        for (const auto& query : edge.queries) {
            auto matcher = LiteralMatcher::create(query.term, query.mode);
            auto hits = scalar_scan(edge.snapshot, *matcher);
            if (!hits || hits->size() != query.expected_hits) return 5;
        }
    }
    for (auto count : {100000u, 1000000u}) {
        auto large = bench::make_corpus(count);
        std::cout << "corpus-v1 seed=42 entries=" << count
                  << " checksum=" << large.checksum << '\n';
        if (large.snapshot.searchable_entries().size() != count) return 7;
        auto matcher = LiteralMatcher::create(u"zzzz", MatchMode::exact);
        auto hits = scalar_scan(large.snapshot, *matcher);
        if (!hits || hits->size() != count / 10) return 10;
        const auto golden = count == 100000u ? 2308702602871994704ULL : 13516740262262335517ULL;
        if (large.checksum != golden) return 8;
    }
    return 0;
}
