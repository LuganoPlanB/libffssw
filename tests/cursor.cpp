#include "libwinsearch.h"
#include "core/handles.h"
#include "support/reference.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <latch>
#include <memory>
#include <new>
#include <limits>
#include <thread>
#include <utility>

// Test-only executable-wide allocation failure; the real ABI is linked here.
static std::atomic<int> allocation_budget{-1};
static std::atomic<bool> fail_query_allocation{false};
static std::atomic<int> large_allocations{-1};
void* operator new(std::size_t size) {
    if (size >= 400 && large_allocations.load() >= 0) ++large_allocations;
    if (size == sizeof(winsearch_query) && fail_query_allocation.exchange(false)) throw std::bad_alloc{};
    const auto budget = allocation_budget.load();
    if (budget >= 0 && allocation_budget.fetch_sub(1) == 0) throw std::bad_alloc{};
    if (auto* value = std::malloc(size ? size : 1)) return value;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value, std::size_t) noexcept { std::free(value); }
void operator delete[](void* value, std::size_t) noexcept { std::free(value); }

using namespace winsearch;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

int main() {
    CatalogBuilder builder;
    CHECK(builder.add(0, {}, u"A"));
    CHECK(builder.add(0, {}, u"B"));
    CHECK(builder.add(1, {1, 2, 3}, u"a.txt"));
    CHECK(builder.add(2, {1, 2, 3}, u"a.txt"));
    CHECK(builder.add(1, {}, u"A.txt"));
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    auto shared = std::make_shared<const Snapshot>(std::move(*snapshot));
    auto* index = new winsearch_index{shared};
    winsearch_query* query = nullptr;
    CHECK(winsearch_query_create(index, nullptr, 1, 0, &query) == WINSEARCH_INVALID_ARGUMENT);
    CHECK(winsearch_query_create(index, nullptr, 0, 99, &query) == WINSEARCH_INVALID_ARGUMENT);
    CHECK(winsearch_query_create(index, nullptr, 0, 0, nullptr) == WINSEARCH_INVALID_ARGUMENT);
    CHECK(winsearch_query_create(index, nullptr, 0, 0, &query) == WINSEARCH_OK);
    size_t written = 99;
    winsearch_entry_id id = 0;
    CHECK(winsearch_query_next(query, &id, 0, &written) == WINSEARCH_INVALID_ARGUMENT && !written);
    std::vector<EntryId> actual;
    for (;;) {
        allocation_budget = 0;
        auto status = winsearch_query_next(query, &id, 1, &written);
        allocation_budget = -1;
        CHECK(status == WINSEARCH_OK);
        if (!written) break;
        actual.push_back(id);
    }
    const std::vector<reference::Name> names{{1,L"A"},{2,L"B"},{3,L"a.txt"},{4,L"a.txt"},{5,L"A.txt"}};
    auto expected = reference::scan(names, L"", MatchMode::exact);
    CHECK(expected && actual == *expected);
    CHECK(winsearch_query_next(query, &id, 1, &written) == WINSEARCH_OK && !written);
    std::weak_ptr<const Snapshot> original = shared;
    shared.reset();
    winsearch_index_release(index); // query keeps the generation alive
    index = nullptr;
    CHECK(!original.expired());
    size_t required = 0;
    CHECK(winsearch_path_copy(query, 3, nullptr, 0, &required) == WINSEARCH_BUFFER_TOO_SMALL);
    CHECK(required == 8);
    uint16_t path[8];
    std::fill(std::begin(path), std::end(path), 0xeeee);
    CHECK(winsearch_path_copy(query, 3, path, 7, &required) == WINSEARCH_BUFFER_TOO_SMALL);
    for (auto unit : path) CHECK(unit == 0xeeee);
    allocation_budget = 0;
    auto status = winsearch_path_copy(query, 3, path, 8, &required);
    allocation_budget = -1;
    CHECK(status == WINSEARCH_OK && path[0] == u'A' && path[1] == u'\\' && path[7] == 0);
    CHECK(winsearch_path_copy(query, 4, path, 8, &required) == WINSEARCH_OK && path[0] == u'B');
    CHECK(winsearch_path_copy(query, 0, path, 8, &required) == WINSEARCH_OK && required == 1 && path[0] == 0);
    CHECK(winsearch_path_copy(query, 99, path, 8, &required) == WINSEARCH_INVALID_ARGUMENT && !required);
    CHECK(winsearch_path_copy(query, 3, nullptr, 8, &required) == WINSEARCH_INVALID_ARGUMENT);
    winsearch_query_cancel(query);
    CHECK(winsearch_query_next(query, &id, 1, &written) == WINSEARCH_CANCELLED && !written);
    // Retain a distinct generation for subsequent tests, leaving the original
    // snapshot owned exclusively by the query being released.
    shared = std::make_shared<const Snapshot>(*query->snapshot);
    winsearch_query_release(query);
    CHECK(original.expired());

    index = new winsearch_index{shared};
    uint16_t term[] = {u'A'};
    CHECK(winsearch_query_create(index, term, 1, WINSEARCH_MATCH_IGNORE_CASE, &query) == WINSEARCH_OK);
    term[0] = u'Z'; // query owns its literal
    winsearch_entry_id ids[9];
    CHECK(winsearch_query_next(query, ids, 9, &written) == WINSEARCH_OK && written == 4);
    CHECK(ids[0] == 1 && ids[1] == 5 && ids[2] == 3 && ids[3] == 4);
    winsearch_query_release(query);

    // Fail the real handle allocation. Target it by size so MSVC's debug STL
    // noexcept iterator-proxy constructors are not artificial failure targets.
    std::vector<uint16_t> long_term(200, u'a');
    CHECK(winsearch_query_create(index, long_term.data(), std::numeric_limits<size_t>::max(),
        WINSEARCH_MATCH_EXACT, &query) == WINSEARCH_INVALID_ARGUMENT && !query);
    large_allocations = 0;
    status = winsearch_query_create(index, long_term.data(), long_term.size(), 0, &query);
    const auto term_allocations = large_allocations.exchange(-1);
    CHECK(status == WINSEARCH_OK && term_allocations == 1);
    winsearch_query_release(query);
    const auto owners = shared.use_count();
    fail_query_allocation = true;
    query = nullptr;
    status = winsearch_query_create(index, long_term.data(), long_term.size(), 0, &query);
    CHECK(!fail_query_allocation && status == WINSEARCH_OUT_OF_MEMORY && query == nullptr);
    CHECK(shared.use_count() == owners);
    CHECK(winsearch_query_create(index, nullptr, 0, 0, &query) == WINSEARCH_OK);
    CHECK(winsearch_query_next(query, &id, 1, &written) == WINSEARCH_OK && written == 1);
    CHECK(query->position < query->snapshot->ordered_ids().size());
    winsearch_query_cancel(query);
    CHECK(winsearch_query_next(query, &id, 1, &written) == WINSEARCH_CANCELLED && !written);
    winsearch_query_release(query);
    CHECK(winsearch_query_create(index, nullptr, 0, 0, &query) == WINSEARCH_OK);
    std::latch started(1);
    std::atomic<winsearch_status> reader_status{WINSEARCH_OK};
    std::jthread reader([&] {
        started.count_down();
        size_t count;
        winsearch_entry_id hit;
        while (true) {
            auto result = winsearch_query_next(query, &hit, 1, &count);
            if (result != WINSEARCH_OK) { reader_status = result; return; }
            std::this_thread::yield();
        }
    });
    started.wait();
    winsearch_query_cancel(query);
    reader.join();
    CHECK(reader_status == WINSEARCH_CANCELLED);
    winsearch_query_release(query);
    winsearch_index_release(index);
    CHECK(shared.use_count() == 1);
    CatalogBuilder unicode_builder;
    CHECK(unicode_builder.add(0, {}, u"\u4e2d\U0001f600"));
    const std::u16string long_name(100000, u'\u00e9');
    CHECK(unicode_builder.add(1, {}, long_name));
    auto unicode_snapshot = std::move(unicode_builder).freeze();
    CHECK(unicode_snapshot);
    auto unicode_shared = std::make_shared<const Snapshot>(std::move(*unicode_snapshot));
    winsearch_index unicode_index{unicode_shared};
    CHECK(winsearch_query_create(&unicode_index, nullptr, 0, 0, &query) == WINSEARCH_OK);
    const auto measured = unicode_shared->copy_path(2, {});
    CHECK(measured && measured->required == long_name.size() + 5);
    std::vector<uint16_t> core_path(measured->required);
    CHECK(unicode_shared->copy_path(2, core_path)->copied);
    std::vector<uint16_t> abi_path(measured->required, 0xeeee);
    CHECK(winsearch_path_copy(query, 2, abi_path.data(), abi_path.size() - 1, &required)
        == WINSEARCH_BUFFER_TOO_SMALL && required == measured->required);
    for (auto unit : abi_path) CHECK(unit == 0xeeee);
    allocation_budget = 0;
    status = winsearch_path_copy(query, 2, abi_path.data(), abi_path.size(), &required);
    allocation_budget = -1;
    CHECK(status == WINSEARCH_OK && abi_path == core_path);
    CHECK(abi_path[0] == 0x4e2d && abi_path[1] == 0xd83d && abi_path[2] == 0xde00
        && abi_path[3] == u'\\' && abi_path[4] == 0x00e9 && abi_path.back() == 0);
    winsearch_query_release(query);
    std::cout << "cursor: pages, lifetime, paths, cancellation and " << 1
              << " allocation failures passed\n";
}
