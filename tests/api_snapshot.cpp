#include "core/handles.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <iostream>
#include <source_location>
#include <stdexcept>

namespace {
using namespace ffssw;
using namespace std::chrono_literals;

void check(bool value, const std::source_location where = std::source_location::current()) {
    if (!value)
        throw std::runtime_error("api_snapshot line " + std::to_string(where.line()));
}

constexpr std::u16string_view old_name = u"\u03bb\U0001f408.txt";
constexpr std::u16string_view new_name = u"renamed";

SourceSnapshot fixture(bool updated) {
    CatalogBuilder builder;
    check(builder.add(root_id, {1, 1, 0}, u"dir", EntryKind::directory).value() == 1);
    check(builder.add(1, {1, 2, 0}, updated ? new_name : old_name, EntryKind::file).value() == 2);
    if (updated)
        check(builder.add(1, {1, 3, 0}, u"added", EntryKind::file).value() == 3);
    auto snapshot = std::move(builder).freeze();
    check(snapshot.has_value());
    return {std::make_shared<const Snapshot>(std::move(*snapshot)), 0,
            {updated ? std::byte{2} : std::byte{1}}};
}

struct Script : Source {
    std::promise<void> entered;
    std::future<void> proceed;

    SourceCapabilities capabilities() const noexcept override { return {true, false}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation) override {
        return fixture(false);
    }
    std::expected<SourceChanges, ffssw_status>
    changes(const SourceSnapshot &before, ScanCancellation) override {
        entered.set_value();
        if (proceed.wait_for(5s) != std::future_status::ready)
            return std::unexpected(FFSSW_CANCELLED);
        return SourceChanges{before.token, fixture(true)};
    }
};

auto query(const ffssw_index *index) {
    ffssw_query *raw = nullptr;
    check(ffssw_query_create(index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    return std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>(raw, ffssw_query_release);
}

void check_name(const ffssw_query *handle, ffssw_entry_id id, std::u16string_view expected) {
    size_t required = 0;
    check(ffssw_name_copy(handle, id, nullptr, 0, &required) == FFSSW_BUFFER_TOO_SMALL);
    check(required == expected.size() + 1);

    std::array<uint16_t, 16> buffer;
    buffer.fill(0xface);
    check(ffssw_name_copy(handle, id, buffer.data(), expected.size(), &required)
          == FFSSW_BUFFER_TOO_SMALL);
    check(required == expected.size() + 1);
    check(std::ranges::all_of(buffer, [](uint16_t unit) { return unit == 0xface; }));
    check(ffssw_name_copy(handle, id, buffer.data(), required, &required) == FFSSW_OK);
    check(required == expected.size() + 1);
    check(std::ranges::equal(expected, std::span(buffer).first(expected.size())));
    check(buffer[expected.size()] == 0 && buffer[required] == 0xface);
}

void check_invalid_names(const ffssw_query *handle) {
    uint16_t buffer = 0xface;
    size_t required = 100;
    check(ffssw_name_copy(nullptr, 1, &buffer, 1, &required) == FFSSW_INVALID_ARGUMENT);
    check(required == 0 && buffer == 0xface);
    required = 100;
    check(ffssw_name_copy(handle, 1, nullptr, 1, &required) == FFSSW_INVALID_ARGUMENT);
    check(required == 0);
    required = 100;
    check(ffssw_name_copy(handle, UINT32_MAX, &buffer, 1, &required) == FFSSW_INVALID_ARGUMENT);
    check(required == 0 && buffer == 0xface);
    check(ffssw_name_copy(handle, 1, &buffer, 1, nullptr) == FFSSW_INVALID_ARGUMENT);
    check(buffer == 0xface);
}

ffssw_stats check_sizes(const ffssw_index *index) {
    static_assert(sizeof(ffssw_stats) == FFSSW_STATS_V1_SIZE);
    struct Extended {
        ffssw_stats stats;
        uint64_t canary;
    };
    constexpr uint64_t sentinel = UINT64_C(0x123456789abcdef0);
    Extended output{{sizeof(Extended), 42, sentinel, sentinel, sentinel}, sentinel};
    check(ffssw_get_stats(index, nullptr) == FFSSW_INVALID_ARGUMENT);
    check(ffssw_get_stats(nullptr, &output.stats) == FFSSW_INVALID_ARGUMENT);
    check(output.stats.size == sizeof(Extended));
    for (uint32_t size = 0; size < FFSSW_STATS_V1_SIZE; ++size) {
        output.stats.size = size;
        check(ffssw_get_stats(index, &output.stats) == FFSSW_INVALID_ARGUMENT);
        check(output.stats.size == size && output.stats.state == 42 &&
              output.stats.generation == sentinel && output.stats.entries == sentinel &&
              output.stats.logical_storage_bytes == sentinel && output.canary == sentinel);
    }
    struct alignas(ffssw_stats) Short {
        uint32_t size;
        uint32_t canary;
    } short_output{sizeof(Short), 0x1234abcd};
    check(ffssw_get_stats(index, reinterpret_cast<ffssw_stats *>(&short_output))
          == FFSSW_INVALID_ARGUMENT);
    check(short_output.size == sizeof(Short) && short_output.canary == 0x1234abcd);

    output.stats.size = sizeof(Extended);
    check(ffssw_get_stats(index, &output.stats) == FFSSW_OK);
    check(output.stats.size == sizeof(Extended) && output.canary == sentinel);
    return output.stats;
}

ffssw_stats stats(const ffssw_index *index) {
    ffssw_stats result{FFSSW_STATS_V1_SIZE};
    check(ffssw_get_stats(index, &result) == FFSSW_OK);
    check(result.size == FFSSW_STATS_V1_SIZE);
    return result;
}

void check_stats(const ffssw_stats &value, uint32_t state, uint64_t generation, bool updated) {
    // Record size, name units and ID counts from the fixture, independent of production accounting.
    constexpr uint64_t initial_bytes = 3 * 40 + (3 + 7) * 2 + 2 * 4;
    constexpr uint64_t updated_bytes = 4 * 40 + (3 + 7 + 5) * 2 + 3 * 4;
    check(value.state == state && value.generation == generation);
    check(value.entries == (updated ? 3 : 2));
    check(value.logical_storage_bytes == (updated ? updated_bytes : initial_bytes));
}

void test_snapshot() {
    auto index = std::make_unique<ffssw_index>(fixture(false).snapshot);
    check_stats(check_sizes(index.get()), FFSSW_GENERATION_STATIC, 0, false);
    auto script = std::make_unique<Script>();
    std::promise<void> proceed;
    script->proceed = proceed.get_future();
    auto entered = script->entered.get_future();
    index->source = std::move(script);
    check(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_OK);
    check_stats(stats(index.get()), FFSSW_GENERATION_FRESH, 1, false);

    auto pinned = query(index.get());
    std::array<ffssw_entry_id, 2> ids{};
    size_t written = 0;
    check(ffssw_query_next(pinned.get(), ids.data(), ids.size(), &written) == FFSSW_OK);
    check(written == ids.size() && ids[1] == 2);
    check_name(pinned.get(), ids[1], old_name);
    check_name(pinned.get(), root_id, u"");
    check_invalid_names(pinned.get());

    auto refresh = std::async(std::launch::async, [&] {
        return ffssw_refresh(index.get(), nullptr, nullptr);
    });
    const auto waiting = entered.wait_for(3s);
    try {
        if (waiting == std::future_status::ready) {
            check_stats(stats(index.get()), FFSSW_GENERATION_STALE, 1, false);
            check_name(pinned.get(), ids[1], old_name);
        }
    } catch (...) {
        proceed.set_value();
        throw;
    }
    proceed.set_value();
    const auto refreshed = refresh.get();
    check(waiting == std::future_status::ready && refreshed == FFSSW_OK);
    check_stats(stats(index.get()), FFSSW_GENERATION_FRESH, 2, true);

    auto current = query(index.get());
    std::array<ffssw_entry_id, 3> current_ids{};
    check(ffssw_query_next(current.get(), current_ids.data(), current_ids.size(), &written) == FFSSW_OK);
    check(written == current_ids.size() && current_ids[2] == 2);
    check(ffssw_shutdown(index.get()) == FFSSW_OK);
    check_stats(stats(index.get()), FFSSW_GENERATION_SHUTDOWN, 2, true);
    index.reset();
    check_name(current.get(), current_ids[2], new_name);
    check_name(pinned.get(), ids[1], old_name);
    written = 0;
    const uint16_t guard = 0xface;
    uint16_t buffer = guard;
    check(ffssw_name_copy(pinned.get(), 3, &buffer, 1, &written) == FFSSW_INVALID_ARGUMENT);
    check(written == 0 && buffer == guard);
}
}

int main() try {
    test_snapshot();
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
