#include "support/journal_fixture.h"
#include "windows/ntfs/publication.h"

namespace {
struct Script : Source {
    bool incremental{};
    SourceSnapshot scanned;
    SourceChanges batch;
    unsigned reads{};
    bool *cancel_on_read{};

    SourceCapabilities capabilities() const noexcept override { return {incremental, false}; }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation) override {
        return scanned;
    }
    std::expected<SourceChanges, ffssw_status>
    changes(const SourceSnapshot &before, ScanCancellation) override {
        ++reads;
        CHECK(before.snapshot);
        if (cancel_on_read)
            *cancel_on_read = true;
        return batch;
    }
};

SourceSnapshot snapshot(std::u16string_view name, SourceToken token = {}, uint64_t skipped = 0) {
    CatalogBuilder builder;
    CHECK(builder.add(root_id, {1, 1, 0}, name, EntryKind::file));
    auto frozen = std::move(builder).freeze();
    CHECK(frozen);
    return {std::make_shared<const Snapshot>(std::move(*frozen)), skipped, std::move(token)};
}

ffssw_generation generation(const ffssw_index &index) {
    ffssw_generation value{};
    CHECK(ffssw_get_generation(&index, &value) == FFSSW_OK);
    return value;
}

auto query(const ffssw_index &index) {
    ffssw_query *raw{};
    CHECK(ffssw_query_create(&index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    return std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>(raw, ffssw_query_release);
}

std::u16string query_name(ffssw_query *query) {
    ffssw_entry_id id{};
    size_t written{};
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 1);
    uint16_t name[32]{};
    size_t required{};
    CHECK(ffssw_path_copy(query, id, name, std::size(name), &required) == FFSSW_OK);
    return {name, name + required - 1};
}

void scan_only() {
    ffssw_index index(snapshot(u"old").snapshot);
    auto source = std::make_unique<Script>();
    source->scanned = snapshot(u"scanned", {}, 1);
    index.source = std::move(source);
    auto pinned = query(index);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_UNSUPPORTED);
    CHECK(ffssw_rebuild(&index, nullptr, nullptr) == FFSSW_PARTIAL);
    CHECK(generation(index).generation == 1 && generation(index).skipped == 1);
    CHECK(generation(index).state == FFSSW_GENERATION_STATIC);
    CHECK(query_name(query(index).get()) == u"scanned");
    CHECK(query_name(pinned.get()) == u"old");
}

void scripted_changes() {
    const SourceToken first{std::byte{1}}, second{std::byte{2}}, third{std::byte{3}};
    const SourceToken old_epoch{std::byte{20}}, new_epoch{std::byte{21}};
    ffssw_index index;
    auto source = std::make_unique<Script>();
    auto &script = *source;
    script.incremental = true;
    script.scanned = snapshot(u"first", first);
    index.source = std::move(source);
    CHECK(ffssw_rebuild(&index, nullptr, nullptr) == FFSSW_OK);
    auto pinned = query(index);

    script.batch = {first, snapshot(u"second", second, 2)};
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_PARTIAL);
    CHECK(generation(index).generation == 2 && generation(index).skipped == 2);
    CHECK(query_name(query(index).get()) == u"second");
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_PARTIAL);
    CHECK(generation(index).generation == 2 && index.token == second);

    bool stop = false;
    script.cancel_on_read = &stop;
    const auto cancel = [](void *context) { return *static_cast<bool *>(context) ? 1 : 0; };
    script.batch = {second, snapshot(u"third", third)};
    CHECK(ffssw_refresh(&index, cancel, &stop) == FFSSW_CANCELLED);
    CHECK(stop && generation(index).state == FFSSW_GENERATION_STALE);
    CHECK(generation(index).generation == 2 && index.token == second);
    script.cancel_on_read = nullptr;
    script.batch = {first, snapshot(u"second", second, 2)};
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_STALE);
    CHECK(generation(index).state == FFSSW_GENERATION_STALE);

    script.batch = {third, snapshot(u"gapped", old_epoch)};
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(generation(index).state == FFSSW_GENERATION_REBUILD_REQUIRED);
    const auto reads = script.reads;
    script.batch = {second, snapshot(u"untrusted", new_epoch)};
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(script.reads == reads && index.token == second);
    CHECK(query_name(query(index).get()) == u"second");
    script.scanned = snapshot(u"reset", new_epoch);
    CHECK(ffssw_rebuild(&index, nullptr, nullptr) == FFSSW_OK);
    CHECK(generation(index).generation == 3 && index.token == new_epoch);
    CHECK(query_name(query(index).get()) == u"reset");
    CHECK(query_name(pinned.get()) == u"first");

    script.batch = {old_epoch, snapshot(u"unproven", new_epoch)};
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(generation(index).state == FFSSW_GENERATION_REBUILD_REQUIRED);
    CHECK(query_name(query(index).get()) == u"reset");
}

void cancelled_ntfs_rebuild() {
    auto fixture = std::make_shared<Fixture>();
    const std::wstring root = L"\\\\?\\D:\\";
    fixture->records = {{20, 5, {}, 0, u"original"}};
    fixture->pages[root] = {{{u"original", {42, 20, 0}, EntryKind::file},
                            {u"alias", {42, 20, 0}, EntryKind::file}}};
    const auto view = reconcile(root, {42, {7, {}, {}, {}}, fixture->records}, *fixture);
    CHECK(view);
    auto index = make_live_index(L'D', *view, fixture, fixture);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
    ffssw_inventory_info inventory{};
    inventory.size = sizeof(inventory);
    ffssw_query* raw{};
    CHECK(ffssw_inventory_open(index.get(), &inventory, &raw) == FFSSW_OK);
    std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> before(raw, ffssw_query_release);
    auto changes = [&](const ffssw_query *previous, ffssw_change_info &info) {
        ffssw_change_cursor* hints{};
        ffssw_query* next{};
        info.size = sizeof(info);
        CHECK(ffssw_changes_open(index.get(), previous, nullptr, nullptr, &info, &next, &hints) == FFSSW_OK);
        return std::pair{std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>(next, ffssw_query_release),
                         std::unique_ptr<ffssw_change_cursor, decltype(&ffssw_changes_release)>(hints, ffssw_changes_release)};
    };
    fixture->event(20, 5, u"original", USN_REASON_DATA_OVERWRITE);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
    ffssw_change_info info{};
    auto [after, page] = changes(before.get(), info);
    CHECK(!info.flags && info.hints == 2);
    for (unsigned i = 0; i < 2; ++i) {
        ffssw_change hint{};
        size_t written{};
        CHECK(ffssw_changes_next(page.get(), &hint, 1, &written) == FFSSW_OK && written == 1);
        CHECK(hint.kind == FFSSW_CHANGE_WRITE);
    }
    ++fixture->journal;
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    auto gap = changes(after.get(), info);
    CHECK(info.hints == 0 && (info.flags & FFSSW_CHANGES_GAP));
    CHECK(info.inventory.state == FFSSW_GENERATION_REBUILD_REQUIRED);
    CHECK(ffssw_rebuild(index.get(), [](void *) { return 1; }, nullptr) == FFSSW_CANCELLED);
    CHECK(generation(*index).state == FFSSW_GENERATION_REBUILD_REQUIRED);
    CHECK(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_OK);
    CHECK(generation(*index).cursor.journal_id == fixture->journal);
}
} // namespace

int main() try {
    scan_only();
    scripted_changes();
    cancelled_ntfs_rebuild();
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
