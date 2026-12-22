#include "core/handles.h"
#include "corpus.h"
#include "libwinsearch.h"
#include <future>
#include <iostream>
#include <memory>

using namespace winsearch;
// Parallel evaluation was rejected. The sole retained policy is paged serial
// scanning at every size and density, including overlapping independent cursors.
bool verify(winsearch_index &index, const bench::Workload &workload, std::size_t capacity) {
    auto matcher = *LiteralMatcher::create(workload.term, workload.mode);
    const auto expected = scalar_scan(*index.snapshot, matcher);
    winsearch_query *raw{};
    if (winsearch_query_create(
            &index, reinterpret_cast<const uint16_t *>(workload.term.data()), workload.term.size(),
            workload.mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT : WINSEARCH_MATCH_IGNORE_CASE,
            &raw) != WINSEARCH_OK)
        return false;
    std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)> cursor(
        raw, winsearch_query_release);
    std::vector<EntryId> actual, page(capacity);
    for (;;) {
        std::size_t written{};
        if (winsearch_query_next(raw, page.data(), page.size(), &written) != WINSEARCH_OK)
            return false;
        if (!written)
            break;
        actual.insert(actual.end(), page.begin(), page.begin() + written);
    }
    if (!expected || actual != *expected)
        return false;
    winsearch_query_cancel(raw);
    std::size_t written{};
    return winsearch_query_next(raw, page.data(), page.size(), &written) == WINSEARCH_CANCELLED &&
           written == 0;
}
int main() {
    for (auto size : {257u, 4097u}) {
        auto corpus = bench::make_corpus(size);
        winsearch_index index{std::make_shared<const Snapshot>(std::move(corpus.snapshot))};
        for (const auto &query : corpus.queries) {
            for (auto capacity : {1u, 50u, 257u})
                if (!verify(index, query, capacity))
                    return 1;
            auto a = std::async(std::launch::async, [&] { return verify(index, query, 1); });
            auto b = std::async(std::launch::async, [&] { return verify(index, query, 50); });
            if (!a.get() || !b.get())
                return 2;
        }
    }
    std::cout
        << "serial policy: all densities, page sizes, cancellation, concurrent cursors passed\n";
}
