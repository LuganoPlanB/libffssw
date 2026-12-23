#include "cache/file.h"
#include "windows/ntfs/checkpoint.h"
#include "windows/name_policy.h"
#include "corpus.h"
#include "support/cache_directory.h"
#include "support/journal_fixture.h"
#include "windows/ntfs/publication.h"

#include <Psapi.h>
#include <array>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <latch>
#include <locale>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
constexpr auto root = L"\\\\?\\D:\\";

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::uint64_t number(std::string_view text) {
    std::uint64_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    CHECK(error == std::errc{} && end == text.data() + text.size());
    return value;
}

PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(),
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)));
    return counters;
}

Query query(const ffssw_index& index, std::u16string_view term, MatchMode mode = MatchMode::exact) {
    ffssw_query* raw{};
    CHECK(ffssw_query_create(&index, reinterpret_cast<const std::uint16_t*>(term.data()), term.size(),
          mode == MatchMode::exact ? FFSSW_MATCH_EXACT : FFSSW_MATCH_IGNORE_CASE, &raw) == FFSSW_OK);
    return Query(raw, ffssw_query_release);
}

std::uint64_t result_digest(std::span<const EntryId> ids) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (auto id : ids)
        for (unsigned shift = 0; shift < 32; shift += 8)
            hash = (hash ^ ((id >> shift) & 255)) * 1099511628211ULL;
    return hash;
}

std::uint64_t path_digest(std::uint64_t digest, std::size_t size,
                          std::uint16_t first, std::uint16_t last) {
    return (digest * 1099511628211ULL) ^ (std::uint64_t{size} << 32) ^
           (std::uint64_t{first} << 16) ^ last;
}

std::uint64_t verify_paths(const ffssw_index& index, const bench::Workload& workload,
                           std::span<const EntryId> ids) {
    auto cursor = query(index, workload.term, workload.mode);
    std::vector<EntryId> ancestors;
    std::vector<std::uint16_t> reference, rendered;
    std::uint64_t signature{};
    for (auto id : ids) {
        ancestors.clear();
        reference.clear();
        for (auto current = id; current != root_id;
             current = index.snapshot->entries()[current].parent)
            ancestors.push_back(current);
        for (auto component = ancestors.rbegin(); component != ancestors.rend(); ++component) {
            if (component != ancestors.rbegin()) reference.push_back(u'\\');
            const auto name = index.snapshot->name(*component);
            reference.insert(reference.end(), name.begin(), name.end());
        }
        reference.push_back(0);
        rendered.resize(reference.size());
        std::size_t required{};
        CHECK(ffssw_path_copy(cursor.get(), id, rendered.data(), rendered.size(), &required) == FFSSW_OK);
        CHECK(required == reference.size() && rendered == reference);
        signature = path_digest(signature, required, reference.front(), reference[required - 2]);
    }
    return signature;
}

void sample(const ffssw_index& index, const bench::Workload& workload, std::span<EntryId> output,
            std::string_view phase, std::string_view control, bool render_paths) {
    constexpr std::size_t page = 50;
    std::size_t count{}, offset{};
    std::uint64_t paths{};
    std::vector<std::uint16_t> path;
    const auto render = [&](const ffssw_query* cursor, std::size_t start, std::size_t size) {
        if (!render_paths) return;
        for (auto id : output.subspan(start, size)) {
            std::size_t required{};
            auto status = ffssw_path_copy(cursor, id, path.data(), path.size(), &required);
            if (status == FFSSW_BUFFER_TOO_SMALL) {
                path.resize(required);
                status = ffssw_path_copy(cursor, id, path.data(), path.size(), &required);
            }
            CHECK(status == FFSSW_OK && required > 1 && path[required - 1] == 0);
            paths = path_digest(paths, required, path.front(), path[required - 2]);
        }
    };
    const auto start = Clock::now();
    auto cursor = query(index, workload.term, workload.mode);
    if (control == "slow") std::this_thread::sleep_for(std::chrono::milliseconds(3));
    CHECK(ffssw_query_next(cursor.get(), output.data(), page, &count) == FFSSW_OK);
    render(cursor.get(), 0, count);
    const auto first = elapsed(start);
    while (count != 0) {
        offset += count;
        CHECK(offset + page <= output.size());
        CHECK(ffssw_query_next(cursor.get(), output.data() + offset, page, &count) == FFSSW_OK);
        render(cursor.get(), offset, count);
    }
    const auto all = elapsed(start);
    if (control == "wrong" && offset != 0) output[0] = root_id;
    std::cout << phase << ' ' << first << ' ' << all << ' '
              << offset << ' ' << (result_digest(output.first(offset)) ^ paths) << '\n';
}

double cancellation(const ffssw_index& index) {
    auto cursor = query(index, u"absent-needle");
    // Measure request-to-observation with a ready reader. At the gate the
    // reader starts its call, so the cancellation can arrive before scanning.
    std::latch ready(1), go(1);
    ffssw_status status{};
    Clock::time_point observed;
    std::jthread reader([&] {
        std::array<EntryId, 50> output{};
        std::size_t count{};
        ready.count_down();
        go.wait();
        status = ffssw_query_next(cursor.get(), output.data(), output.size(), &count);
        observed = Clock::now();
    });
    ready.wait();
    const auto start = Clock::now();
    ffssw_query_cancel(cursor.get());
    go.count_down();
    reader.join();
    CHECK(status == FFSSW_CANCELLED);
    return std::chrono::duration<double, std::milli>(observed - start).count();
}

struct MeasureIo final : Fixture {
    std::wstring parent_path;
    ObjectKey parent;
    ObjectKey root_identity;
    std::expected<ObjectKey, Error> identity(const std::wstring& path) override {
        if (path == root) return root_identity;
        if (path == parent_path) return parent;
        return std::unexpected(Error{Code::unsupported});
    }
};

std::wstring full_path(const Snapshot& snapshot, EntryId id) {
    auto size = copy_windows_path(snapshot, id, {});
    CHECK(size);
    std::vector<std::uint16_t> storage(size->required);
    CHECK(copy_windows_path(snapshot, id, storage)->copied);
    return root + std::wstring(storage.begin(), storage.end() - 1);
}

void checkpoint_restore(const Snapshot& snapshot, MeasureIo& io) {
    std::vector<std::byte> encoded;
    try {
        encoded = encode_checkpoint(snapshot, {1, io.journal, 0}, 0);
    } catch (const std::length_error&) {
        std::cout << "restore_unavailable checkpoint_size_limit\n";
        return;
    }
    test::PrivateCacheDirectory directory{L"measure-"};
    const auto path = directory.path / L"checkpoint";
    CHECK(cache::write(path, encoded));
    std::vector<std::byte>().swap(encoded);
    for (const auto phase : {"first_restore_ms", "warm_restore_ms"}) {
        const auto start = Clock::now();
        auto bytes = cache::read(path);
        CHECK(bytes);
        auto restored = restore(L'D', *bytes, io, io);
        const auto duration = elapsed(start);
        CHECK(restored && !restored->rebuilt);
        const auto& copy = *restored->view.snapshot;
        CHECK(std::ranges::equal(snapshot.ordered_ids(), copy.ordered_ids()));
        for (EntryId id = 0; id < snapshot.entries().size(); ++id) {
            CHECK(copy.name(id) == snapshot.name(id));
            CHECK(copy.entries()[id].parent == snapshot.entries()[id].parent &&
                  copy.entries()[id].identity == snapshot.entries()[id].identity);
        }
        std::cout << phase << ' ' << duration << '\n';
    }
}

void lifecycle(std::shared_ptr<const Snapshot> snapshot) {
    auto io = std::make_shared<MeasureIo>();
    io->volume = 1;
    constexpr EntryId deepest_parent = 16;
    const auto entries = snapshot->searchable_entries().size();
    io->root_identity = {1, entries + 2, 0};
    io->parent = snapshot->entries()[deepest_parent].identity;
    io->parent_path = full_path(*snapshot, deepest_parent);
    auto& page = io->pages[io->parent_path].entries;
    for (EntryId id = 1; id <= entries; ++id) {
        const auto& entry = snapshot->entries()[id];
        if (entry.parent == deepest_parent)
            page.push_back({std::u16string(snapshot->name(id)), entry.identity, entry.kind});
    }

    checkpoint_restore(*snapshot, *io);

    auto index = make_live_index(L'D', {snapshot, 0, {io->journal, {}, {}, {}}, 1}, io, io);
    constexpr std::u16string_view name = u"visible-after-edit.txt";
    const ObjectKey added{1, entries + 1, 0};
    const auto start = Clock::now();
    page.push_back({std::u16string(name), added, EntryKind::file});
    io->event(added.low, io->parent.low, std::u16string(name), USN_REASON_FILE_CREATE);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
    auto cursor = query(*index, name);
    std::array<EntryId, 2> hits{};
    std::size_t written{};
    CHECK(ffssw_query_next(cursor.get(), hits.data(), hits.size(), &written) == FFSSW_OK);
    const auto duration = elapsed(start);
    CHECK(written == 1 && index->snapshot->searchable_entries().size() == entries + 1);
    CHECK(index->snapshot->entries()[hits[0]].identity == added &&
          full_path(*index->snapshot, hits[0]) == io->parent_path + L"\\visible-after-edit.txt");
    std::cout << "change_to_visible_ms " << duration << '\n';
}
}

int main(int argc, char** argv) try {
    const bool render_paths = argc > 5 && std::string_view(argv[argc - 1]) == "paths";
    if (render_paths) --argc;
    CHECK(argc == 5 || argc == 6);
    const auto entries = number(argv[1]);
    const auto seed = number(argv[2]);
    const auto runs = number(argv[3]);
    const std::string_view category(argv[4]);
    const std::string_view control(argc == 6 ? argv[5] : "");
    CHECK(entries >= 20 && entries < UINT32_MAX && runs > 0 && runs <= 10000);
    CHECK(control.empty() || control == "slow" || control == "wrong");
    std::cout.imbue(std::locale::classic());
    std::cout << std::setprecision(17);
    const auto start = Clock::now();
    auto fixture = bench::make_fixture(entries, seed);
    ffssw_index index{std::make_shared<const Snapshot>(std::move(fixture.snapshot))};
    const auto build = elapsed(start);
    const auto ingestion = memory();
    const auto workload = std::ranges::find(fixture.queries, category, &bench::Workload::category);
    CHECK(workload != fixture.queries.end());
    std::cout << "fixture " << entries << ' ' << seed << ' ' << fixture.checksum << ' '
              << category << '\n';
#if defined(_M_X64)
    constexpr auto architecture = "x64";
#else
    constexpr auto architecture = "arm64";
#endif
    std::cout << "compiler " << _MSC_FULL_VER << ' ' << _MSVC_LANG << ' '
              << FFSSW_MEASURE_CONFIG << ' ' << architecture << '\n';
    std::vector<EntryId> output(entries + 50);
    sample(index, *workload, output, "first", control, render_paths);
    for (std::size_t i = 0; i < runs; ++i)
        sample(index, *workload, output, "warm", control, render_paths);
    const auto steady = memory();
    std::cout << "steady_working_set_bytes " << steady.WorkingSetSize << '\n';
    std::uint64_t logical = index.snapshot->entries().size() * sizeof(Entry) + entries * sizeof(EntryId);
    for (const auto& entry : index.snapshot->entries())
        logical += entry.name_length * sizeof(char16_t);
    std::cout << "build_ms " << build << '\n'
              << "ingestion_peak_private_bytes " << ingestion.PeakPagefileUsage << '\n'
              << "logical_bytes_per_entry " << double(logical) / entries << '\n';
    // The sample checksum establishes agreement between binaries. Validate
    // the underlying matcher independently of page boundaries as well.
    auto matcher = LiteralMatcher::create(workload->term, workload->mode);
    CHECK(matcher);
    auto expected = scalar_scan(*index.snapshot, *matcher);
    CHECK(expected);
    const auto expected_paths = render_paths ? verify_paths(index, *workload, *expected) : 0;
    if (render_paths) std::cout << "paths_verified " << expected->size() << '\n';
    std::cout << "oracle " << workload->expected_hits << ' '
              << (result_digest(*expected) ^ expected_paths) << '\n';
    if (category == "absent") {
        for (std::size_t i = 0; i < runs; ++i)
            std::cout << "cancel_ms " << cancellation(index) << '\n';
        lifecycle(index.snapshot);
    }
    // Windows reports this high-water process commit in bytes.
    std::cout << "peak_private_bytes " << memory().PeakPagefileUsage << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << "measurement failed: " << error.what() << '\n';
    return 1;
}
