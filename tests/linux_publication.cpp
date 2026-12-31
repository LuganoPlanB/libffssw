#include "linux/source.h"
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <set>
#include <thread>
#include <optional>
#include <fcntl.h>
#include <unistd.h>
namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return false; } } while (0)
struct Tree { fs::path path; ~Tree() { fs::remove_all(path); } };
struct RepeatSource : Source {
    std::unique_ptr<Source> inner;
    std::optional<SourceChanges> last;
    bool repeat{};
    SourceCapabilities capabilities() const noexcept override { return inner->capabilities(); }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation cancel) override { return inner->scan(cancel); }
    std::expected<SourceChanges, ffssw_status> changes(const SourceSnapshot& before, ScanCancellation cancel) override {
        if (repeat && last) return *last;
        auto candidate = inner->changes(before, cancel);
        if (candidate) last = *candidate;
        return candidate;
    }
};
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
Query query(ffssw_index* index) {
    ffssw_query* raw{};
    if (ffssw_query_create(index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) != FFSSW_OK) std::abort();
    return {raw, ffssw_query_release};
}
std::set<std::u16string> listing(ffssw_query* q) {
    std::set<std::u16string> result;
    ffssw_entry_id id; size_t written;
    for (;;) {
        if (ffssw_query_next(q, &id, 1, &written) != FFSSW_OK) std::abort();
        if (!written) break;
        uint16_t text[256]; size_t required;
        if (ffssw_path_copy(q, id, text, 256, &required) != FFSSW_OK) std::abort();
        if (!result.emplace(text, text + required - 1).second) std::abort();
    }
    return result;
}
std::set<std::u16string> independent(const fs::path& root) {
    std::set<std::u16string> result;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        result.insert(entry.path().lexically_relative(root).u16string());
    return result;
}
ffssw_generation generation(ffssw_index* index) {
    ffssw_generation value{};
    if (ffssw_get_generation(index, &value) != FFSSW_OK) std::abort();
    return value;
}
bool coherent(ffssw_index* index, uint64_t number, uint32_t state, uint64_t skipped) {
    const auto value = generation(index);
    ffssw_stats stats{}; stats.size = sizeof(stats);
    CHECK(ffssw_get_stats(index, &stats) == FFSSW_OK);
    CHECK(value.generation == number && value.state == state && value.skipped == skipped);
    CHECK(stats.generation == number && stats.state == state);
    CHECK(stats.entries == listing(query(index).get()).size());
    CHECK(!value.cursor.volume_serial && !value.cursor.journal_id && !value.cursor.next_usn);
    return true;
}
bool publication(const fs::path& root) {
    fs::create_directory(root / "dir"); std::ofstream(root / "old").put('x');
    int fd = open(root.c_str(), O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    ffssw_index* public_index{}; uint64_t skipped; ffssw_volume_cursor cursor;
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), nullptr, nullptr, &public_index, &skipped, &cursor) == FFSSW_OK);
    std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> public_owner(public_index, ffssw_index_release);
    auto old = query(public_index); const auto old_names = independent(root);
    fs::rename(root / "old", root / "dir/new"); fs::create_hard_link(root / "dir/new", root / "alias");
    CHECK(ffssw_refresh(public_index, nullptr, nullptr) == FFSSW_OK);
    CHECK(listing(query(public_index).get()) == independent(root));
    CHECK(coherent(public_index, 1, FFSSW_GENERATION_FRESH, 0));
    fs::remove(root / "alias");
    CHECK(ffssw_rebuild(public_index, nullptr, nullptr) == FFSSW_OK);
    CHECK(listing(query(public_index).get()) == independent(root));
    CHECK(coherent(public_index, 2, FFSSW_GENERATION_FRESH, 0));
    public_owner.reset(); CHECK(listing(old.get()) == old_names);

    int fault = 0; bool stop = false;
    WalkOptions options;
    options.fault = [&](WalkOptions::Operation, int, std::string_view) { return fault; };
    options.directory = [&](int, const DirectoryInfo&, bool) { if (fault == -1) stop = true; };
    auto owned = make_live_index(fd, {}, options); CHECK(owned); auto& index = **owned;
    auto foreign = make_live_index(fd, {}); close(fd); CHECK(foreign);
    CHECK(index.source->capabilities().incremental && index.source->capabilities().resume);
    auto initial = SourceSnapshot{index.snapshot, index.generation.skipped, index.token};
    CHECK(initial.token.size() >= 32);
    auto candidate = index.source->changes(initial, {});
    CHECK(candidate && candidate->from == initial.token && candidate->next.token != initial.token);
    CHECK(index.token == initial.token && generation(&index).generation == 0);
    auto bad = initial; bad.token = (*foreign)->token;
    auto rejected = index.source->changes(bad, {}); CHECK(!rejected && rejected.error() == FFSSW_REBUILD_REQUIRED);
    bad = initial; bad.token[8] ^= std::byte{1};
    rejected = index.source->changes(bad, {}); CHECK(!rejected && rejected.error() == FFSSW_REBUILD_REQUIRED);
    bad.token.clear(); rejected = index.source->changes(bad, {}); CHECK(!rejected && rejected.error() == FFSSW_REBUILD_REQUIRED);
    fs::create_hard_link(root / "dir/new", root / "second");
    fs::create_hard_link(root / "dir/new", root / "dir/same-directory");
    auto repeating = std::make_unique<RepeatSource>(); auto* replay = repeating.get();
    repeating->inner = std::move(index.source); index.source = std::move(repeating);
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    CHECK(listing(query(&index).get()) == independent(root));
    std::optional<ObjectKey> hardlink;
    unsigned same_directory_links = 0;
    std::optional<uint64_t> cross_directory_inode;
    for (EntryId id = 1; id < index.snapshot->entries().size(); ++id) {
        const auto name = index.snapshot->name(id);
        if (name == u"new" || name == u"same-directory") {
            const auto key = index.snapshot->entries()[id].identity;
            if (hardlink) CHECK(*hardlink == key); else hardlink = key;
            ++same_directory_links;
        }
        if (name == u"second") cross_directory_inode = index.snapshot->entries()[id].identity.low;
    }
    CHECK(hardlink && same_directory_links == 2 && cross_directory_inode && *cross_directory_inode == hardlink->low);
    replay->repeat = true;
    auto published = index.token;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    CHECK(index.token == published && coherent(&index, 1, FFSSW_GENERATION_FRESH, 0));
    replay->repeat = false;
    auto saved = index.snapshot; auto token = index.token;
    // The scan's first directory callback sets cancellation after the core precheck.
    fault = -1;
    const auto cancelled = [](void* context) { return *static_cast<bool*>(context) ? 1 : 0; };
    CHECK(ffssw_refresh(&index, cancelled, &stop) == FFSSW_CANCELLED);
    CHECK(index.snapshot == saved && index.token == token && coherent(&index, 1, FFSSW_GENERATION_STALE, 0));
    replay->repeat = true;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_STALE);
    CHECK(index.snapshot == saved && index.token == token && coherent(&index, 1, FFSSW_GENERATION_STALE, 0));
    replay->repeat = false;
    stop = false; fault = EIO;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_IO_ERROR);
    CHECK(index.snapshot == saved && index.token == token && coherent(&index, 1, FFSSW_GENERATION_STALE, 0));
    fault = EACCES;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_PARTIAL);
    CHECK(coherent(&index, 2, FFSSW_GENERATION_FRESH, 2));
    fault = 0;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_OK);
    CHECK(coherent(&index, 3, FFSSW_GENERATION_FRESH, 0));
    CHECK(listing(query(&index).get()) == independent(root));
    // A foreign installed token models a continuity gap. Only explicit rebuild repairs it.
    index.token = (*foreign)->token;
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(coherent(&index, 3, FFSSW_GENERATION_REBUILD_REQUIRED, 0));
    CHECK(ffssw_rebuild(&index, [](void*) { return 1; }, nullptr) == FFSSW_CANCELLED);
    CHECK(coherent(&index, 3, FFSSW_GENERATION_REBUILD_REQUIRED, 0));
    CHECK(ffssw_refresh(&index, nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(ffssw_rebuild(&index, nullptr, nullptr) == FFSSW_OK);
    CHECK(coherent(&index, 4, FFSSW_GENERATION_FRESH, 0));
    CHECK(listing(query(&index).get()) == independent(root));
    return true;
}
struct Block {
    std::mutex mutex; std::condition_variable changed;
    bool enabled{}, entered{}, released{};
    std::future<ffssw_status> refresh, shutdown;
    void release() { std::lock_guard lock(mutex); released = true; changed.notify_all(); }
    ~Block() { release(); if (refresh.valid()) refresh.wait(); if (shutdown.valid()) shutdown.wait(); }
    void directory() {
        std::unique_lock lock(mutex);
        if (!enabled) return;
        entered = true; changed.notify_all();
        changed.wait(lock, [&] { return released; });
    }
};
bool inventory_during_publication(const fs::path& root) {
    std::unique_ptr<ffssw_index> index;
    Block block;
    WalkOptions options;
    options.directory = [&](int, const DirectoryInfo&, bool) { block.directory(); };
    const int fd = open(root.c_str(), O_RDONLY | O_DIRECTORY);
    CHECK(fd >= 0);
    auto opened = make_live_index(fd, {}, options);
    close(fd);
    CHECK(opened);
    index = std::move(*opened);
    const auto original = independent(root);
    std::ofstream(root / "inventory-new") << "new";
    { std::lock_guard lock(block.mutex); block.enabled = true; }
    block.refresh = std::async(std::launch::async, [&] {
        return ffssw_refresh(index.get(), nullptr, nullptr);
    });
    { std::unique_lock lock(block.mutex);
      CHECK(block.changed.wait_for(lock, std::chrono::seconds(2), [&] { return block.entered; })); }
    ffssw_inventory_info info{};
    info.size = sizeof(info);
    ffssw_query* raw{};
    CHECK(ffssw_inventory_open(index.get(), &info, &raw) == FFSSW_OK);
    Query pinned{raw, ffssw_query_release};
    CHECK(info.state == FFSSW_GENERATION_STALE && info.generation == 0);
    CHECK(info.entries == original.size() && info.skipped == 0);
    block.release();
    CHECK(block.refresh.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    CHECK(block.refresh.get() == FFSSW_OK);
    CHECK(ffssw_inventory_open(index.get(), &info, &raw) == FFSSW_OK);
    Query next{raw, ffssw_query_release};
    CHECK(info.state == FFSSW_GENERATION_FRESH && info.generation == 1);
    CHECK(info.entries == original.size() + 1);
    index.reset();
    CHECK(listing(pinned.get()) == original);
    CHECK(listing(next.get()) == independent(root));
    return true;
}

bool shutdown_blocked(const fs::path& root) {
    int fd = open(root.c_str(), O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    // Declare the owner before the harness: destructor must settle both calls before release.
    std::unique_ptr<ffssw_index> index;
    Block block; WalkOptions options;
    options.directory = [&](int, const DirectoryInfo&, bool) { block.directory(); };
    auto opened = make_live_index(fd, {}, options); close(fd); CHECK(opened); index = std::move(*opened);
    auto old = query(index.get()); const auto names = listing(query(index.get()).get());
    const auto token = index->token;
    { std::lock_guard lock(block.mutex); block.enabled = true; }
    block.refresh = std::async(std::launch::async, [&] { return ffssw_refresh(index.get(), nullptr, nullptr); });
    { std::unique_lock lock(block.mutex);
      CHECK(block.changed.wait_for(lock, std::chrono::seconds(2), [&] { return block.entered; })); }
    block.shutdown = std::async(std::launch::async, [&] { return ffssw_shutdown(index.get()); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (generation(index.get()).state != FFSSW_GENERATION_SHUTDOWN && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
    CHECK(generation(index.get()).state == FFSSW_GENERATION_SHUTDOWN);
    CHECK(block.shutdown.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout);
    block.release();
    CHECK(block.refresh.get() == FFSSW_SHUTDOWN && block.shutdown.get() == FFSSW_OK);
    CHECK(index->token == token && coherent(index.get(), 0, FFSSW_GENERATION_SHUTDOWN, 0));
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_SHUTDOWN);
    CHECK(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_SHUTDOWN);
    index.reset(); CHECK(listing(old.get()) == names);
    return true;
}
int main() {
    char pattern[] = "publication-XXXXXX"; if (!mkdtemp(pattern)) return 1; Tree tree{pattern};
    return publication(tree.path) && inventory_during_publication(tree.path) &&
        shutdown_blocked(tree.path) ? 0 : 1;
}
