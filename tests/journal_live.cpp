#include "support/journal_fixture.h"
#include "windows/ntfs/publication.h"
#include <chrono>
#include <future>
#include <latch>
#include <thread>
static winsearch_generation generation(winsearch_index *index) {
    winsearch_generation result{};
    CHECK(winsearch_get_generation(index, &result) == WINSEARCH_OK);
    return result;
}
static winsearch_query *query(winsearch_index *index) {
    winsearch_query *result{};
    CHECK(winsearch_query_create(index, nullptr, 0, WINSEARCH_MATCH_EXACT,
                                 &result) == WINSEARCH_OK);
    return result;
}
static std::set<std::u16string> paths(winsearch_query *query) {
    std::set<std::u16string> result;
    winsearch_entry_id ids[16];
    size_t count{};
    do {
        CHECK(winsearch_query_next(query, ids, 16, &count) == WINSEARCH_OK);
        for (size_t i = 0; i < count; ++i) {
            size_t required{};
            CHECK(winsearch_path_copy(query, ids[i], nullptr, 0, &required) ==
                  WINSEARCH_BUFFER_TOO_SMALL);
            std::vector<uint16_t> buffer(required);
            CHECK(winsearch_path_copy(query, ids[i], buffer.data(),
                                      buffer.size(),
                                      &required) == WINSEARCH_OK);
            result.emplace(buffer.begin(), buffer.end() - 1);
        }
    } while (count);
    return result;
}
static void synthetic() {
    auto fixture = std::make_shared<Fixture>();
    const std::wstring root = L"\\\\?\\D:\\";
    fixture->pages[root] = {{{u"old", {42, 20, 0}}}};
    fixture->records = {{20, 5, {}, 0, u"old"}};
    auto view =
        reconcile(root, {42, {7, {}, {}, {}}, fixture->records}, *fixture);
    CHECK(view);
    auto index = make_live_index(L'D', *view, fixture, fixture);
    auto *old = query(index.get());
    fixture->pages[root].entries = {{u"new", {42, 20, 0}}};
    fixture->records[0].name = u"new";
    fixture->event(20, 5, u"new", USN_REASON_RENAME_NEW_NAME);
    std::latch entered(1), proceed(1);
    fixture->during = [&] {
        entered.count_down();
        proceed.wait();
    };
    auto refresh = std::async(std::launch::async, [&] {
        return winsearch_refresh(index.get(), nullptr, nullptr);
    });
    entered.wait();
    CHECK(generation(index.get()).state == WINSEARCH_GENERATION_STALE);
    auto *during = query(index.get());
    CHECK(paths(during).contains(u"old"));
    winsearch_query_release(during);
    proceed.count_down();
    CHECK(refresh.get() == WINSEARCH_OK);
    CHECK(paths(old).contains(u"old"));
    auto *fresh = query(index.get());
    CHECK(paths(fresh).contains(u"new"));
    winsearch_query_release(fresh);
    auto saved = generation(index.get());
    CHECK(saved.state == WINSEARCH_GENERATION_FRESH);
    CHECK(winsearch_refresh(
              index.get(), [](void *) { return 1; }, nullptr) ==
          WINSEARCH_CANCELLED);
    CHECK(generation(index.get()).cursor.next_usn == saved.cursor.next_usn);
    ++fixture->journal;
    CHECK(winsearch_refresh(index.get(), nullptr, nullptr) ==
          WINSEARCH_REBUILD_REQUIRED);
    CHECK(generation(index.get()).state ==
          WINSEARCH_GENERATION_REBUILD_REQUIRED);
    CHECK(generation(index.get()).cursor.journal_id == saved.cursor.journal_id);
    CHECK(winsearch_rebuild(index.get(), nullptr, nullptr) == WINSEARCH_OK);
    CHECK(generation(index.get()).cursor.journal_id == fixture->journal);
    fixture->event(20, 5, u"new", USN_REASON_CLOSE);
    std::latch cancel_entered(1), cancel_proceed(1);
    std::atomic<bool> cancel_requested{};
    fixture->during = [&] {
        cancel_entered.count_down();
        cancel_proceed.wait();
    };
    auto canceled_refresh = std::async(std::launch::async, [&] {
        return winsearch_refresh(
            index.get(),
            [](void *value) {
                return static_cast<std::atomic<bool> *>(value)->load() ? 1 : 0;
            },
            &cancel_requested);
    });
    cancel_entered.wait();
    auto before_cancel = generation(index.get());
    auto *cancel_reader = query(index.get());
    cancel_requested.store(true);
    cancel_proceed.count_down();
    CHECK(canceled_refresh.get() == WINSEARCH_CANCELLED);
    CHECK(generation(index.get()).generation == before_cancel.generation);
    CHECK(paths(cancel_reader).contains(u"new"));
    winsearch_query_release(cancel_reader);
    // Shutdown wins against a writer paused in directory I/O; queries remain
    // pinned.
    fixture->event(20, 5, u"new", USN_REASON_CLOSE);
    std::latch blocked(1), unblock(1);
    fixture->during = [&] {
        blocked.count_down();
        unblock.wait();
    };
    auto in_flight = std::async(std::launch::async, [&] {
        return winsearch_refresh(index.get(), nullptr, nullptr);
    });
    blocked.wait();
    auto shutdown = std::async(std::launch::async,
                               [&] { return winsearch_shutdown(index.get()); });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (generation(index.get()).state != WINSEARCH_GENERATION_SHUTDOWN &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    auto stopped =
        generation(index.get()).state == WINSEARCH_GENERATION_SHUTDOWN;
    // A canceled concurrent refresh is serialized behind the active writer.
    auto canceled = std::async(std::launch::async, [&] {
        return winsearch_refresh(
            index.get(), [](void *) { return 1; }, nullptr);
    });
    unblock.count_down();
    auto status = in_flight.get();
    CHECK(status == WINSEARCH_SHUTDOWN && stopped);
    CHECK(shutdown.get() == WINSEARCH_OK);
    CHECK(canceled.get() == WINSEARCH_SHUTDOWN);
    CHECK(generation(index.get()).state == WINSEARCH_GENERATION_SHUTDOWN);
    CHECK(winsearch_refresh(index.get(), nullptr, nullptr) ==
          WINSEARCH_SHUTDOWN);
    auto *survivor = query(index.get());
    index.reset();
    CHECK(paths(survivor).contains(u"new"));
    winsearch_query_release(survivor);
    winsearch_query_release(old);
}
static void partial_parents() {
    auto fixture = std::make_shared<Fixture>();
    const std::wstring root = L"\\\\?\\D:\\";
    fixture->pages[root] = {{{u"A", {42, 10, 0}, true},
                             {u"B", {42, 11, 0}, true}}};
    auto &partial = fixture->pages[root + L"A"];
    partial.entries = {{u"old", {42, 20, 0}}};
    partial.skipped = 1;
    fixture->records = {{10, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"A"},
                        {11, 5, {}, FILE_ATTRIBUTE_DIRECTORY, u"B"},
                        {20, 10, {}, 0, u"old"}};
    auto view = reconcile(root, {42, {7, {}, {}, {}}, fixture->records},
                          *fixture);
    CHECK(view && view->skipped == 1);
    auto index = make_live_index(L'D', *view, fixture, fixture);
    using Query =
        std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)>;
    auto pin = [&] {
        return Query(query(index.get()), winsearch_query_release);
    };
    auto old = pin();
    auto saved = generation(index.get());

    partial.entries.push_back({u"new", {42, 21, 0}});
    fixture->records.push_back({21, 10, {}, 0, u"new"});
    fixture->event(21, 10, u"new", USN_REASON_FILE_CREATE);
    auto &unrelated = fixture->pages[root + L"B"];
    unrelated.entries = {{u"other", {42, 22, 0}}};
    fixture->records.push_back({22, 11, {}, 0, u"other"});
    fixture->event(22, 11, u"other", USN_REASON_FILE_CREATE);

    const std::set<std::u16string> old_paths{u"A", u"B", u"A\\old"};
    auto check_preserved = [&] {
        auto current = generation(index.get());
        CHECK(current.state == WINSEARCH_GENERATION_STALE);
        CHECK(current.cursor.next_usn == saved.cursor.next_usn);
        CHECK(current.generation == saved.generation);
        CHECK(current.skipped == saved.skipped);
        CHECK(paths(pin().get()) == old_paths);
    };

    unrelated.failed = true;
    CHECK(winsearch_refresh(index.get(), nullptr, nullptr) == WINSEARCH_IO_ERROR);
    CHECK(fixture->enums == 0);
    check_preserved();
    unrelated.failed = false;

    fixture->fail_enum = true;
    CHECK(winsearch_refresh(index.get(), nullptr, nullptr) == WINSEARCH_IO_ERROR);
    CHECK(fixture->enums == 1);
    check_preserved();
    fixture->fail_enum = false;

    CHECK(winsearch_refresh(index.get(), nullptr, nullptr) == WINSEARCH_PARTIAL);
    auto fresh = generation(index.get());
    CHECK(fresh.state == WINSEARCH_GENERATION_FRESH && fresh.skipped == 1);
    CHECK(fresh.cursor.next_usn == 200 &&
          fresh.generation == saved.generation + 1);
    const std::set<std::u16string> fresh_paths{
        u"A", u"B", u"A\\old", u"A\\new", u"B\\other"};
    CHECK(paths(pin().get()) == fresh_paths);
    CHECK(paths(old.get()) == old_paths);
}
static int live() {
    wchar_t designated[8]{};
    if (GetEnvironmentVariableW(L"WINSEARCH_TEST_NTFS_DRIVE", designated, 8) !=
            1 ||
        designated[0] != L'D')
        return 77;
    namespace fs = std::filesystem;
    auto root = fs::path(L"D:/libwinsearch-fixture") /
                (L"publish-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                 std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{root};
    {
        std::ofstream file(root / "old");
        file << "x";
    }
    auto io = std::make_shared<test_pipe::PipeIo>();
    auto dirs = std::make_shared<WindowsDirectories>();
    auto view = open_volume(L'D', *io, *dirs);
    CHECK(view);
    auto index = make_live_index(L'D', *view, io, dirs);
    auto *old = query(index.get());
    auto start = std::chrono::steady_clock::now();
    fs::rename(root / "old", root / "new");
    auto status = winsearch_refresh(index.get(), nullptr, nullptr);
    CHECK(status == WINSEARCH_OK || status == WINSEARCH_PARTIAL);
    auto latency = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - start)
                       .count();
    auto *fresh = query(index.get());
    auto new_paths = paths(fresh);
    auto old_paths = paths(old);
    auto relative = root.lexically_relative(L"D:/").u16string();
    std::replace(relative.begin(), relative.end(), u'/', u'\\');
    CHECK(old_paths.contains(relative + u"\\old") &&
          !old_paths.contains(relative + u"\\new"));
    CHECK(new_paths.contains(relative + u"\\new") &&
          !new_paths.contains(relative + u"\\old"));
    CHECK(winsearch_rebuild(index.get(), nullptr, nullptr) == status);
    auto *rebuilt = query(index.get());
    CHECK(paths(rebuilt) == new_paths);
    auto gen = generation(index.get());
    CHECK(gen.state == WINSEARCH_GENERATION_FRESH);
    std::cout << "LIVE change_to_visible_ms=" << latency
              << " skipped_volume=" << gen.skipped << " rebuild_parity=1\n";
    CHECK(winsearch_shutdown(index.get()) == WINSEARCH_OK);
    index.reset();
    winsearch_query_release(old);
    winsearch_query_release(fresh);
    winsearch_query_release(rebuilt);
    return 0;
}
int main(int argc, char **) {
    try {
        if (argc > 1)
            return live();
        synthetic();
        partial_parents();
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
