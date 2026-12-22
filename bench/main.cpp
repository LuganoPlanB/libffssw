#include "corpus.h"
#include "core/handles.h"
#include "libwinsearch.h"
#define NOMINMAX
#include <Windows.h>
#include <Psapi.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <latch>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
using namespace winsearch;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
std::uint64_t number(std::string_view text) {
    std::uint64_t result{};
    auto [end, error] = std::from_chars(text.data(), text.data()+text.size(), result);
    require(error == std::errc{} && end == text.data()+text.size(), "invalid number");
    return result;
}
double cpu_ms() {
    FILETIME create{}, exit{}, kernel{}, user{};
    require(GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user), "process times");
    auto ticks = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10000.;
}
PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX value{};
    require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&value),
        sizeof(value)), "process memory");
    return value;
}
using Query = std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)>;
Query query(winsearch_index& index, const bench::Workload& workload) {
    winsearch_query* raw{};
    require(winsearch_query_create(&index,
        reinterpret_cast<const std::uint16_t*>(workload.term.data()), workload.term.size(),
        workload.mode == MatchMode::exact ? WINSEARCH_MATCH_EXACT : WINSEARCH_MATCH_IGNORE_CASE,
        &raw) == WINSEARCH_OK, "create query");
    return Query(raw, winsearch_query_release);
}
std::uint64_t checksum(std::span<const EntryId> ids) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (auto id : ids) for (unsigned shift = 0; shift < 32; shift += 8)
        hash = (hash ^ ((id >> shift) & 255)) * 1099511628211ULL;
    return hash;
}
struct Sample { double first{}, all{}, cpu{}; };
Sample scan(winsearch_index& index, const bench::Workload& workload,
            std::vector<EntryId>& output) {
    // Output storage is sized before timing; next writes directly into it.
    std::size_t offset{}, written{};
    const auto cpu_start = cpu_ms();
    const auto start = Clock::now();
    auto cursor = query(index, workload);
    require(winsearch_query_next(cursor.get(), output.data(), 50, &written) == WINSEARCH_OK, "first page");
    const double first = elapsed(start);
    offset += written;
    while (written) {
        require(offset + 50 <= output.size(), "output capacity");
        require(winsearch_query_next(cursor.get(), output.data() + offset, 50, &written) == WINSEARCH_OK, "next page");
        require(offset + written <= output.size(), "excess results");
        offset += written;
    }
    const double all = elapsed(start);
    const double cpu = cpu_ms() - cpu_start;
    output.resize(offset); // no allocation, outside timed region
    return {first, all, cpu};
}
double cancel_latency(winsearch_index& index, const bench::Workload& workload) {
    auto cursor = query(index, workload);
    std::latch started(1);
    winsearch_status status{};
    std::jthread reader([&] {
        std::array<EntryId, 50> ids{};
        std::size_t written{};
        started.count_down();
        status = winsearch_query_next(cursor.get(), ids.data(), ids.size(), &written);
    });
    started.wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const auto start = Clock::now();
    winsearch_query_cancel(cursor.get());
    reader.join();
    const auto latency = elapsed(start);
    require(status == WINSEARCH_OK || status == WINSEARCH_CANCELLED, "cancel status");
    // -1 explicitly records readers that completed before cancellation.
    return status == WINSEARCH_CANCELLED ? latency : -1.;
}
double percentile(std::vector<double> values, std::size_t percent) {
    std::ranges::sort(values);
    return values[(values.size()*percent + 99)/100 - 1];
}
struct Fixture {
    std::filesystem::path root;
    std::vector<std::filesystem::path> files;
    ~Fixture() {
        std::error_code error;
        for (const auto& file : files) std::filesystem::remove(file, error);
        std::filesystem::remove(root, error);
    }
};
void ingestion(const std::filesystem::path& path) {
    require(std::filesystem::create_directory(path), "fixture directory must not exist");
    Fixture fixture{path};
    for (EntryId id = 1; id <= 1000; ++id) {
        const auto name = bench::corpus_name(id, 1000, 42);
        auto file = path / std::filesystem::path(name);
        fixture.files.push_back(file);
        std::ofstream stream(file, std::ios::binary);
        require(stream.good(), "fixture file");
    }
    const auto root = std::filesystem::absolute(path).wstring();
    winsearch_index* raw{};
    std::uint64_t skipped{};
    const auto cpu = cpu_ms();
    const auto start = Clock::now();
    auto status = winsearch_open_folder(reinterpret_cast<const std::uint16_t*>(root.data()),
        root.size(), nullptr, nullptr, &raw, &skipped);
    const auto milliseconds = elapsed(start);
    const auto cpu_used = cpu_ms()-cpu;
    std::unique_ptr<winsearch_index, decltype(&winsearch_index_release)> index(raw, winsearch_index_release);
    require(status == WINSEARCH_OK && skipped == 0 && raw &&
        raw->snapshot->searchable_entries().size() == 1000, "fixture inventory");
    for (EntryId id = 1; id <= 1000; ++id) {
        auto name = bench::corpus_name(id, 1000, 42);
        bool found = false;
        for (auto actual : raw->snapshot->ordered_ids())
            if (raw->snapshot->name(actual) == name) { found = true; break; }
        require(found, "fixture name parity");
    }
    std::cout << "directory_fixture_entries=1000 ingestion_ms=" << milliseconds
              << " ingestion_cpu_ms=" << cpu_used << " cache_state=uncontrolled\n";
}
}
int main(int argc, char** argv) try {
    std::size_t count = 1000000, runs = 30;
    std::uint64_t seed = 42;
    std::filesystem::path output = "baseline.csv", fixture = "baseline-fixture";
    for (int i = 1; i < argc; i += 2) {
        require(i + 1 < argc, "missing option value");
        const std::string_view option(argv[i]);
        if (option == "--entries") count = number(argv[i+1]);
        else if (option == "--seed") seed = number(argv[i+1]);
        else if (option == "--runs") runs = number(argv[i+1]);
        else if (option == "--output") output = argv[i+1];
        else if (option == "--fixture") fixture = argv[i+1];
        else throw std::runtime_error("unknown option");
    }
    require(count > 0 && count < UINT32_MAX && runs > 0 && runs <= 100000, "invalid size/runs");
    const auto build_cpu = cpu_ms();
    const auto build_start = Clock::now();
    auto corpus = bench::make_corpus(count, seed);
    const auto build_ms = elapsed(build_start);
    const auto build_cpu_ms = cpu_ms() - build_cpu;
    auto queries = std::move(corpus.queries);
    const auto corpus_hash = corpus.checksum;
    winsearch_index index{std::make_shared<const Snapshot>(std::move(corpus.snapshot))};
    std::size_t logical_bytes = index.snapshot->entries().size()*sizeof(Entry) + count*sizeof(EntryId);
    for (auto id : index.snapshot->ordered_ids()) logical_bytes += index.snapshot->name(id).size()*2;
    auto build_memory = memory();
    std::ofstream csv(output);
    require(csv.good(), "CSV output");
    csv << "variant,seed,entries,corpus_hash,term_class,trial,first_ms,all_ms,cpu_ms,peak_working_set_bytes,private_bytes,hits,ordered_id_checksum,cancel_ms,build_ms,build_cpu_ms,logical_bytes_per_entry\n";
    std::cout << "compiler=" << _MSC_FULL_VER << " cplusplus=" << _MSVC_LANG
              << " processors=" << std::thread::hardware_concurrency()
              << " build_ms=" << build_ms << " build_cpu_ms=" << build_cpu_ms
              << " build_peak_working_set=" << build_memory.PeakWorkingSetSize
              << " build_private_bytes=" << build_memory.PrivateUsage
              << " logical_bytes_per_entry=" << double(logical_bytes)/count << '\n';
    for (const auto& workload : queries) {
        auto matcher = LiteralMatcher::create(workload.term, workload.mode);
        auto expected = scalar_scan(*index.snapshot, *matcher);
        require(expected && expected->size() == workload.expected_hits, "scalar expected count");
        const auto expected_hash = checksum(*expected);
        std::vector<EntryId> ids(count + 50);
        scan(index, workload, ids); // one untimed warmup per class
        require(ids == *expected, "warmup ordered IDs");
        std::vector<double> first, all, cpu;
        for (std::size_t trial = 1; trial <= runs; ++trial) {
            ids.resize(count + 50);
            const auto sample = scan(index, workload, ids);
            require(ids == *expected && checksum(ids) == expected_hash, "trial ordered IDs");
            const auto cancel = cancel_latency(index, queries.front());
            const auto mem = memory();
            csv << "scalar-paged," << seed << ',' << count << ',' << corpus_hash << ','
                << workload.category << ',' << trial << ',' << sample.first << ',' << sample.all
                << ',' << sample.cpu << ',' << mem.PeakWorkingSetSize << ',' << mem.PrivateUsage
                << ',' << ids.size() << ',' << expected_hash << ',' << cancel << ',' << build_ms
                << ',' << build_cpu_ms << ',' << double(logical_bytes)/count << '\n';
            first.push_back(sample.first); all.push_back(sample.all); cpu.push_back(sample.cpu);
        }
        std::cout << workload.category << " hits=" << expected->size() << " ids=" << expected_hash
            << " first_p50=" << percentile(first, 50) << " first_p95=" << percentile(first, 95)
            << " all_p50=" << percentile(all, 50) << " all_p95=" << percentile(all, 95)
            << " all_min=" << *std::ranges::min_element(all) << " all_max=" << *std::ranges::max_element(all)
            << " cpu_p50=" << percentile(cpu, 50) << '\n';
    }
    csv.close();
    require(csv.good(), "CSV write");
    ingestion(fixture);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}
