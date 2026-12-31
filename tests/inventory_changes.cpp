#include "core/handles.h"

#include <array>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace ffssw;
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
using Changes = std::unique_ptr<ffssw_change_cursor, decltype(&ffssw_changes_release)>;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x); } while (false)

using Rows = std::initializer_list<std::pair<std::u16string_view, uint64_t>>;
SourceSnapshot snapshot(Rows rows, unsigned revision, uint64_t skipped = 0) {
    CatalogBuilder builder;
    for (const auto &[name, id] : rows)
        CHECK(builder.add(root_id, {1, id, 0}, name, EntryKind::file));
    auto frozen = std::move(builder).freeze();
    CHECK(frozen);
    return {std::make_shared<const Snapshot>(std::move(*frozen)), skipped, {std::byte(revision)}};
}

struct FakeSource : Source {
    SourceSnapshot next;
    bool gap{};
    SourceCapabilities capabilities() const noexcept override { return {true, true, true}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation) override { return next; }
    std::expected<SourceChanges, ffssw_status> changes(const SourceSnapshot &before,
                                                      ScanCancellation) override {
        if (gap)
            return std::unexpected(FFSSW_REBUILD_REQUIRED);
        // A journal records file 10 was written, although the two inventories
        // contain identical metadata for both of its hard links.
        return SourceChanges{before.token, next, {{10}, false}};
    }
};

struct Transition {
    Query current;
    Changes hints;
    ffssw_change_info info;
};

Transition change(ffssw_index &index, const ffssw_query *before) {
    struct Output { ffssw_change_info info; uint64_t canary; } output{{}, UINT64_MAX};
    output.info.size = sizeof(output);
    ffssw_query *current{};
    ffssw_change_cursor *hints{};
    CHECK(ffssw_changes_open(&index, before, nullptr, nullptr, &output.info, &current, &hints) == FFSSW_OK);
    CHECK(output.info.size == sizeof(output) && output.canary == UINT64_MAX);
    CHECK(current && hints);
    return {{current, ffssw_query_release}, {hints, ffssw_changes_release}, output.info};
}

std::pair<std::u16string, uint64_t> row(ffssw_query *query, ffssw_entry_id id) {
    std::array<uint16_t, 64> name;
    size_t units{};
    CHECK(ffssw_path_copy(query, id, name.data(), name.size(), &units) == FFSSW_OK);
    ffssw_inventory_entry entry{};
    entry.size = sizeof(entry);
    CHECK(ffssw_inventory_get_entry(query, id, &entry) == FFSSW_OK);
    return {{name.data(), name.data() + units - 1}, entry.identity.low};
}

void empty(Transition &result, uint32_t reason) {
    CHECK((result.info.flags & (FFSSW_CHANGES_RECONCILE | reason)) ==
        (FFSSW_CHANGES_RECONCILE | reason));
    CHECK(result.info.hints == 0);
    ffssw_change event{};
    size_t written = 1;
    CHECK(ffssw_changes_next(result.hints.get(), &event, 1, &written) == FFSSW_OK && written == 0);
}

void exercise() {
    const Rows old{{u"alias", 10}, {u"same", 10}, {u"first", 20}, {u"replace", 30}, {u"gone", 40}};
    const Rows updated{{u"alias", 10}, {u"same", 10}, {u"last", 20}, {u"replace", 31}, {u"new", 41}};
    auto start = snapshot(old, 1);
    ffssw_index index(start.snapshot);
    index.token = start.token;
    index.generation.state = FFSSW_GENERATION_FRESH;
    auto fake = std::make_unique<FakeSource>();
    auto &source = *fake;
    index.source = std::move(fake);

    auto pinned = change(index, nullptr);
    empty(pinned, FFSSW_CHANGES_GAP);
    ffssw_change_info tiny{};
    tiny.size = FFSSW_CHANGE_INFO_V1_SIZE - 1;
    auto *current = pinned.current.get();
    auto *hints = pinned.hints.get();
    CHECK(ffssw_changes_open(&index, current, nullptr, nullptr, &tiny, &current, &hints) ==
          FFSSW_INVALID_ARGUMENT);
    CHECK(!current && !hints && tiny.size == FFSSW_CHANGE_INFO_V1_SIZE - 1);
    tiny.size = sizeof(tiny);
    CHECK(ffssw_changes_open(&index, pinned.current.get(), [](void *) { return 1; }, nullptr,
          &tiny, &current, &hints) == FFSSW_CANCELLED);
    CHECK(!current && !hints && !tiny.flags);

    auto same = change(index, pinned.current.get());
    CHECK(same.info.flags == 0 && same.info.hints == 0);
    source.next = snapshot(updated, 2);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    auto replay = change(index, pinned.current.get());
    CHECK(!replay.info.flags && replay.info.from_generation == 0 &&
          replay.info.inventory.generation == 1 && replay.info.hints == 6);
    std::map<std::u16string, uint64_t> manifest{old.begin(), old.end()};
    constexpr std::array expected{FFSSW_CHANGE_REMOVE, FFSSW_CHANGE_RENAME, FFSSW_CHANGE_CREATE,
                                  FFSSW_CHANGE_WRITE, FFSSW_CHANGE_WRITE, FFSSW_CHANGE_WRITE};
    for (auto kind : expected) {
        ffssw_change hint{};
        size_t written{};
        CHECK(ffssw_changes_next(replay.hints.get(), &hint, 1, &written) == FFSSW_OK);
        CHECK(written == 1 && hint.kind == kind && hint.reserved == 0);
        if (hint.before)
            CHECK(manifest.erase(row(pinned.current.get(), hint.before).first) == 1);
        if (hint.after)
            CHECK(manifest.insert(row(replay.current.get(), hint.after)).second);
    }
    CHECK((manifest == std::map<std::u16string, uint64_t>{updated.begin(), updated.end()}));
    auto stopped = change(index, pinned.current.get());
    ffssw_changes_cancel(stopped.hints.get());
    ffssw_change unused{};
    size_t written = 1;
    CHECK(ffssw_changes_next(stopped.hints.get(), &unused, 1, &written) == FFSSW_CANCELLED && !written);

    source.next = snapshot({{u"same", 10}}, 3, 5);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_PARTIAL);
    auto partial = change(index, replay.current.get());
    CHECK(partial.info.inventory.skipped == 5);
    empty(partial, FFSSW_CHANGES_PARTIAL);
    source.next = snapshot(updated, 4);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    auto recovery = change(index, partial.current.get());
    CHECK(recovery.info.inventory.skipped == 0);
    empty(recovery, FFSSW_CHANGES_PARTIAL);
    auto missed = change(index, pinned.current.get());
    empty(missed, FFSSW_CHANGES_GAP);
    source.gap = true;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    auto gap = change(index, recovery.current.get());
    empty(gap, FFSSW_CHANGES_GAP);
    CHECK(gap.info.inventory.state == FFSSW_GENERATION_REBUILD_REQUIRED);
    CHECK(ffssw_rebuild(&index, nullptr, nullptr) == FFSSW_OK);
    auto rebuilt = change(index, recovery.current.get());
    empty(rebuilt, FFSSW_CHANGES_GAP);
    CHECK(rebuilt.info.inventory.state == FFSSW_GENERATION_FRESH);
    ffssw_index foreign(start.snapshot);
    auto other = change(foreign, rebuilt.current.get());
    empty(other, FFSSW_CHANGES_GAP | FFSSW_CHANGES_STATIC);
}

void ambiguous_links() {
    auto start = snapshot({{u"before-a", 20}, {u"before-b", 20}}, 1);
    ffssw_index index(start.snapshot);
    index.token = start.token;
    index.generation.state = FFSSW_GENERATION_FRESH;
    auto source = std::make_unique<FakeSource>();
    source->next = snapshot({{u"after-a", 20}, {u"after-b", 20}}, 2);
    index.source = std::move(source);
    auto pinned = change(index, nullptr);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    auto replay = change(index, pinned.current.get());
    CHECK(replay.info.flags == 0 && replay.info.hints == 4);
    std::array<ffssw_change, 4> hints;
    size_t written{};
    CHECK(ffssw_changes_next(replay.hints.get(), hints.data(), hints.size(), &written) == FFSSW_OK);
    CHECK(written == hints.size());
    CHECK(hints[0].kind == FFSSW_CHANGE_REMOVE && hints[1].kind == FFSSW_CHANGE_REMOVE);
    CHECK(hints[2].kind == FFSSW_CHANGE_CREATE && hints[3].kind == FFSSW_CHANGE_CREATE);
}
}

int main() try {
    exercise();
    ambiguous_links();
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
