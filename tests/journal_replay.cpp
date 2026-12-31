#include "support/journal_fixture.h"
#include "support/live_fixture.h"

static void write_between_replay_and_enumeration() {
    Fixture fixture;
    const std::wstring root = L"\\\\?\\D:\\";
    const EntryMetadata metadata{12, 100, 0, FILE_ATTRIBUTE_NORMAL, true, true, true, true};
    fixture.pages[root].entries = {{u"old", {42, 20, 0}, EntryKind::file},
        {u"same", {42, 30, 0}, EntryKind::file, false, metadata}};
    fixture.records = {{20, 5, {}, 0, u"old"}, {30, 5, {}, 0, u"same"}};
    auto initial = reconcile(root, {42, {7, {}, {}, {}}, fixture.records}, fixture);
    CHECK(initial);

    fixture.pages[root].entries[0].name = u"renamed";
    fixture.records[0].name = u"renamed";
    fixture.event(20, 5, u"renamed", USN_REASON_RENAME_NEW_NAME);
    fixture.after_read = [&] {
        fixture.event(30, 5, u"same", USN_REASON_DATA_OVERWRITE);
    };

    auto refreshed = replay(L'D', {*initial}, fixture, fixture);
    CHECK(refreshed && !fixture.after_read && fixture.enums > 0);
    CHECK(refreshed->view.journal.next.value == 200);
    CHECK(refreshed->content.touched.empty() && refreshed->content.verify_all);
    const auto names = manifest(*refreshed->view.snapshot);
    CHECK(names.contains(u"renamed") && names.contains(u"same") && !names.contains(u"old"));
    for (auto id : refreshed->view.snapshot->ordered_ids())
        if (refreshed->view.snapshot->name(id) == u"same")
            CHECK(refreshed->view.snapshot->metadata(id) == metadata);
}

static void run() {
    Fixture f;
    const std::wstring root = L"\\\\?\\D:\\";
    f.pages[root] = {{{u"A", {42, 10, 0}, EntryKind::directory}, {u"B", {42, 11, 0}, EntryKind::directory}}};
    f.pages[root + L"A"] = {};
    f.pages[root + L"B"] = {};
    f.records = {{10, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"A"},
                 {11, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"B"}};
    auto initial = reconcile(root, {42, {7, {}, {}, {}}, f.records}, f);
    CHECK(initial);
    ReplayState state{*initial};
    auto checkpoint = [&] {
        auto next = replay(L'D', state, f, f);
        CHECK(next);
        auto fresh = reconcile(root, {42, next->view.journal, f.records}, f);
        CHECK(fresh);
        CHECK(manifest(*next->view.snapshot) == manifest(*fresh->snapshot));
        auto repeated = replay(L'D', *next, f, f);
        CHECK(repeated);
        CHECK(manifest(*repeated->view.snapshot) ==
              manifest(*next->view.snapshot));
        state = std::move(*next);
    };
    f.pages[root + L"A"].entries = {{u"x", {42, 20, 0}, EntryKind::file}};
    f.records.push_back({20, 10, {}, 0, u"x"});
    f.event(20, 10, u"x", USN_REASON_FILE_CREATE);
    auto lists_before = f.lists;
    auto ordinary = replay(L'D', state, f, f);
    CHECK(ordinary);
    CHECK(f.lists == lists_before + 1 && f.enums == 0);
    checkpoint();
    CHECK(f.enums == 0);
    // Same-name data changes may retain every catalogue metadata field.
    // The publication still has the full file reference for invalidation.
    f.event(20, 10, u"x", USN_REASON_DATA_OVERWRITE);
    auto content = replay(L'D', state, f, f);
    CHECK(content && !content->content.verify_all &&
          content->content.touched == std::vector<uint64_t>{20});
    CHECK(manifest(*content->view.snapshot) == manifest(*state.view.snapshot));
    checkpoint();
    f.pages[root + L"B"].entries = {{u"y", {42, 20, 0}}};
    f.event(20, 11, u"y", USN_REASON_HARD_LINK_CHANGE);
    checkpoint();
    CHECK(state.content.verify_all);
    f.event(20, 10, u"x", USN_REASON_RENAME_OLD_NAME);
    checkpoint();
    f.pages[root + L"A"].entries[0].name = u"z";
    f.records.back().name = u"z";
    f.event(20, 10, u"z", USN_REASON_RENAME_NEW_NAME);
    checkpoint();
    f.pages[root + L"B"].entries.clear();
    f.event(20, 11, u"y", USN_REASON_HARD_LINK_CHANGE);
    checkpoint();
    CHECK(manifest(*state.view.snapshot).contains(u"A\\z"));
    CHECK(!manifest(*state.view.snapshot).contains(u"B\\y"));
    for (auto id : state.view.snapshot->ordered_ids()) {
        const auto kind = state.view.snapshot->name(id) == u"z" ? EntryKind::file : EntryKind::directory;
        CHECK(state.view.snapshot->entries()[id].kind == kind);
    }
    // Full reference reuse: old incarnation is deleted and replaced in one
    // batch.
    auto before_enums = f.enums;
    f.pages[root + L"A"].entries[0].identity.low = 0x1000000000014;
    f.records.back().file = 0x1000000000014;
    f.event(20, 10, u"z", USN_REASON_FILE_DELETE);
    f.event(0x1000000000014, 10, u"z", USN_REASON_FILE_CREATE);
    checkpoint();
    CHECK(f.enums == before_enums);
    // Mutation during parent reconciliation must trigger another catch-up pass.
    f.event(0x1000000000014, 10, u"z", USN_REASON_BASIC_INFO_CHANGE);
    f.during = [&] {
        f.pages[root + L"A"].entries.push_back({u"new", {42, 30, 0}});
        f.records.push_back({30, 10, {}, 0, u"new"});
        f.event(30, 10, u"new", USN_REASON_FILE_CREATE);
    };
    checkpoint();
    CHECK(manifest(*state.view.snapshot).contains(u"A\\new"));
    // A parent directory move requires conservative inventory reconstruction.
    f.pages[root].entries[0].name = u"C";
    f.pages[root + L"C"] = std::move(f.pages[root + L"A"]);
    f.records[0].name = u"C";
    f.event(10, 5, u"C", USN_REASON_RENAME_NEW_NAME, FILE_ATTRIBUTE_DIRECTORY);
    checkpoint();
    CHECK(manifest(*state.view.snapshot).contains(u"C\\z"));
    auto cursor = state.view.journal.next.value;
    f.event(30, 10, u"new", USN_REASON_CLOSE);
    f.stuck = true;
    CHECK(!replay(L'D', state, f, f));
    f.stuck = false;
    f.fail = true;
    CHECK(!replay(L'D', state, f, f));
    f.fail = false;
    CHECK(state.view.journal.next.value == cursor);
    f.first = cursor + 1;
    CHECK(!replay(L'D', state, f, f));
    f.first = 0;
    ++f.journal;
    CHECK(!replay(L'D', state, f, f));
    --f.journal;
    CHECK(!replay(L'D', state, f, f, [](void *) { return 1; }));
    state.view.skipped = 11;
    checkpoint();
    CHECK(state.view.skipped == 11);
    f.churn = true;
    auto churn = replay(L'D', state, f, f);
    CHECK(!churn && churn.error().code == Code::no_progress);
    f.churn = false;
    auto cursor_before = state.view.journal.next.value;
    f.pages[root + L"C"].failed = true;
    CHECK(!replay(L'D', state, f, f));
    CHECK(state.view.journal.next.value == cursor_before);
    Fixture broad;
    CatalogBuilder large;
    for (uint64_t id = 10; id < 20010; ++id) {
        auto name = std::to_string(id);
        CHECK(large.add(root_id, {42, id, 0},
                        std::u16string(name.begin(), name.end())));
    }
    auto frozen = std::move(large).freeze();
    CHECK(frozen);
    ReplayState wide{{std::make_shared<const Snapshot>(std::move(*frozen)),
                      0,
                      {7, {}, {}, {}},
                      42}};
    auto noop = replay(L'D', wide, broad, broad);
    CHECK(noop);
    CHECK(!noop->content.verify_all && noop->content.touched.empty());
    CHECK(noop->view.snapshot == wide.view.snapshot && broad.lists == 0 &&
          broad.enums == 0);
    broad.event(99, 5, u"new", USN_REASON_FILE_CREATE);
    broad.pages[root] = {};
    auto emptied = replay(L'D', wide, broad, broad);
    CHECK(emptied);
    CHECK(emptied->view.snapshot->ordered_ids().empty() && broad.lists == 1);
    std::cout << "journal_replay: checkpoints paths+identities, duplicates, "
                 "split renames, links, reuse, scan mutation, parent move, "
                 "gap, failures, cancellation PASS\n";
}
static int live() {
    if (!test::live_requested()) {
        std::cout << "SKIP: designated D: required\n";
        return 77;
    }
    namespace fs = std::filesystem;
    test::LiveFixture owned{L"journal"};
    const auto &root = owned.path;
    CHECK(fs::create_directory(root / "A"));
    CHECK(fs::create_directory(root / "B"));
    test_pipe::PipeIo io;
    WindowsDirectories directories;
    auto inventory = enumerate(L'D', io);
    CHECK(inventory);
    auto initial =
        reconcile(L"\\\\?\\D:\\", std::move(*inventory), directories);
    CHECK(initial);
    ReplayState state{*initial};
    auto checkpoint = [&] {
        auto next = replay(L'D', state, io, directories);
        CHECK(next);
        auto all = manifest(*next->view.snapshot);
        std::map<std::u16string, ObjectKey> actual, expected;
        auto prefix = root.lexically_relative(L"D:/").u16string();
        std::replace(prefix.begin(), prefix.end(), u'/', u'\\');
        prefix += u'\\';
        for (const auto &[path, identity] : all)
            if (path.starts_with(prefix))
                actual.emplace(path, identity);
        for (const auto &entry : fs::recursive_directory_iterator(root)) {
            auto identity = directories.identity(entry.path().wstring());
            CHECK(identity);
            auto relative = entry.path().lexically_relative(L"D:/").u16string();
            std::replace(relative.begin(), relative.end(), u'/', u'\\');
            expected.emplace(std::move(relative), *identity);
        }
        CHECK(actual == expected);
        std::cout << "LIVE fixture=" << actual.size()
                  << " skipped_volume=" << next->view.skipped << '\n';
        state = std::move(*next);
    };
    {
        std::ofstream file(root / "A/x");
        file << "x";
        CHECK(file.good());
    }
    checkpoint();
    fs::create_hard_link(root / "A/x", root / "B/y");
    checkpoint();
    fs::rename(root / "A/x", root / "A/z");
    checkpoint();
    CHECK(fs::remove(root / "B/y"));
    checkpoint();
    CHECK(fs::remove(root / "A/z"));
    checkpoint();
    return 0;
}
int main(int argc, char **) {
    try {
        if (argc > 1)
            return live();
        write_between_replay_and_enumeration();
        run();
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
