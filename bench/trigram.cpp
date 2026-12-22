#include "core/trigram.h"
#include "core/handles.h"
#include "corpus.h"
#define NOMINMAX
#include <Windows.h>

#include <Psapi.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace winsearch;
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("benchmark parity or system operation failed");
}
double cpu_ms() {
    FILETIME c{}, e{}, k{}, u{};
    require(GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u));
    auto ticks = [](FILETIME t) {
        return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return static_cast<double>(ticks(k) + ticks(u)) / 10000.;
}
PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    require(GetProcessMemoryInfo(GetCurrentProcess(),
                                 reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m), sizeof(m)));
    return m;
}
std::uint64_t checksum(std::span<const EntryId> ids) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (auto id : ids)
        for (unsigned shift = 0; shift < 32; shift += 8)
            hash = (hash ^ ((id >> shift) & 255)) * 1099511628211ULL;
    return hash;
}
} // namespace

// Removable offline experiment. First-page time includes all eager intersection
// and verification work: this prototype cannot yield before completing scan().
int main(int argc, char **argv) try {
    require(argc == 4);
    auto count = std::stoull(argv[1]);
    auto runs = std::stoull(argv[2]);
    std::ofstream out(argv[3]);
    require(bool(out));
    out << "entries,corpus_checksum,category,run,variant,first_ms,all_ms,cpu_ms,hits,id_checksum,"
           "private_bytes,peak_working_set\n";
    auto start = Clock::now();
    auto corpus = bench::make_corpus(count, 42);
    auto source = std::make_shared<const Snapshot>(std::move(corpus.snapshot));
    auto build_ms = elapsed(start);
    auto before = memory();
    start = Clock::now();
    experimental::TrigramIndex index(source);
    const auto index_ms = elapsed(start);
    auto after = memory();
    std::cout << "entries=" << count << " corpus=" << corpus.checksum
              << " corpus_build_ms=" << build_ms << " index_ms=" << index_ms
              << " index_bytes=" << index.retained_bytes()
              << " before_private=" << before.PrivateUsage
              << " after_private=" << after.PrivateUsage
              << " initial_peak_ws=" << after.PeakWorkingSetSize << '\n';
    corpus.queries.push_back({"common_trigram", u"000", MatchMode::exact, 0});
    corpus.queries.push_back({"absent_trigram", u"QQQ", MatchMode::exact, 0});
    winsearch_index handle(source);
    for (const auto &query : corpus.queries) {
        auto matcher = LiteralMatcher::create(query.term, query.mode);
        require(bool(matcher));
        auto expected = scalar_scan(*source, *matcher);
        require(bool(expected));
        for (std::size_t run = 0; run < runs; ++run) {
            for (auto variant : {"baselineA", "trigram", "baselineB"}) {
                std::vector<EntryId> actual;
                actual.reserve(count);
                const auto cpu_start = cpu_ms();
                start = Clock::now();
                double first{};
                if (std::string_view(variant) == "trigram") {
                    auto result = index.scan(source, query.term, query.mode);
                    require(bool(result));
                    actual = std::move(*result);
                    first = elapsed(start);
                } else {
                    winsearch_query *raw{};
                    require(winsearch_query_create(
                                &handle, reinterpret_cast<const uint16_t *>(query.term.data()),
                                query.term.size(),
                                query.mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT
                                                               : WINSEARCH_MATCH_IGNORE_CASE,
                                &raw) == WINSEARCH_OK);
                    std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)> cursor(
                        raw, winsearch_query_release);
                    EntryId page[50];
                    std::size_t written{};
                    do {
                        require(winsearch_query_next(raw, page, 50, &written) == WINSEARCH_OK);
                        if (actual.empty())
                            first = elapsed(start);
                        actual.insert(actual.end(), page, page + written);
                    } while (written);
                }
                const auto all = elapsed(start);
                const auto cpu = cpu_ms() - cpu_start;
                require(actual == *expected);
                const auto m = memory();
                out << count << ',' << corpus.checksum << ',' << query.category << ',' << run << ','
                    << variant << ',' << first << ',' << all << ',' << cpu << ',' << actual.size()
                    << ',' << checksum(actual) << ',' << m.PrivateUsage << ','
                    << m.PeakWorkingSetSize << '\n';
            }
        }
    }
    // Keep old generation and postings pinned while building a replacement
    // containing one real insertion. No NTFS I/O is included in this CPU cost.
    start = Clock::now();
    CatalogBuilder builder;
    for (EntryId id = 1; id < source->entries().size(); ++id)
        require(bool(builder.add(root_id, source->entries()[id].identity, source->name(id))));
    require(bool(builder.add(root_id, {}, u"new_unique-needle")));
    auto frozen = std::move(builder).freeze();
    require(bool(frozen));
    auto replacement = std::make_shared<const Snapshot>(std::move(*frozen));
    const auto rebuild_ms = elapsed(start);
    start = Clock::now();
    experimental::TrigramIndex replacement_index(replacement);
    const auto refresh_index_ms = elapsed(start);
    const auto m = memory();
    std::cout << "refresh_catalog_ms=" << rebuild_ms << " refresh_index_ms=" << refresh_index_ms
              << " refresh_total_ms=" << rebuild_ms + refresh_index_ms
              << " pinned_old_new_private=" << m.PrivateUsage
              << " pinned_peak_ws=" << m.PeakWorkingSetSize << '\n';
    require(bool(out));
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
