#include "linux/source.h"
#include "linux/watch_source.h"
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <set>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <linux/magic.h>
#if __has_include(<linux/fs.h>)
#include <linux/fs.h>
#endif

namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
using Index = std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)>;
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
using Changes = std::unique_ptr<ffssw_change_cursor, decltype(&ffssw_changes_release)>;
static uint64_t seed;
static unsigned phase;
static std::string mode_name;
#define REQUIRE(x) do { if (!(x)) throw std::runtime_error(std::string(#x) + " line=" + std::to_string(__LINE__)); } while (false)

// Independent output encoder: the oracle never calls the provider's name codec,
// walker, catalogue, or a second API scan to obtain its expected byte paths.
static std::string bytes(std::u16string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t c = text[i];
        if (c >= 0xd800 && c <= 0xdbff) {
            REQUIRE(i + 1 < text.size()); uint32_t low = text[++i];
            REQUIRE(low >= 0xdc00 && low <= 0xdfff);
            c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
        } else if (c >= 0xdc80 && c <= 0xdcff) { out += char(c - 0xdc00); continue; }
        else REQUIRE(c < 0xd800 || c > 0xdfff);
        if (c < 0x80) out += char(c);
        else {
            if (c >= 0x10000) out += char(0xf0 | (c >> 18));
            if (c >= 0x800) out += char((c >= 0x10000 ? 0x80 : 0xe0) | ((c >> 12) & 63));
            out += char((c >= 0x800 ? 0x80 : 0xc0) | ((c >> 6) & (c >= 0x800 ? 63 : 31)));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}
using Paths = std::multiset<std::string>;
static Paths oracle(const fs::path& root, unsigned flags) {
    Paths result;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        auto type = entry.symlink_status().type();
        bool dir = type == fs::file_type::directory;
        // The Linux provider classifies every non-directory leaf as a file.
        if ((flags == FFSSW_QUERY_FILES_ONLY && dir) ||
            (flags == FFSSW_QUERY_DIRECTORIES_ONLY && !dir)) continue;
        result.insert(entry.path().lexically_relative(root).native());
    }
    return result;
}
static Query query(ffssw_index* index, unsigned flags = 0) {
    ffssw_query_options options{}; options.size = sizeof(options); options.flags = flags;
    ffssw_query* raw{}; REQUIRE(ffssw_query_create_ex(index, &options, &raw) == FFSSW_OK);
    return {raw, ffssw_query_release};
}
static std::u16string copy(ffssw_query* q, ffssw_entry_id id, bool name) {
    auto fn = name ? ffssw_name_copy : ffssw_path_copy;
    size_t n{}; REQUIRE(fn(q, id, nullptr, 0, &n) == FFSSW_BUFFER_TOO_SMALL);
    std::vector<uint16_t> buffer(n); REQUIRE(fn(q, id, buffer.data(), n, &n) == FFSSW_OK);
    return {buffer.begin(), buffer.end() - 1};
}
static Paths read(ffssw_query* q) {
    Paths result; std::u16string previous; ffssw_entry_id previous_id{}; bool first = true;
    for (;;) {
        ffssw_entry_id ids[7]; size_t n{};
        REQUIRE(ffssw_query_next(q, ids, 7, &n) == FFSSW_OK);
        if (!n) break;
        for (size_t i = 0; i < n; ++i) {
            auto name = copy(q, ids[i], true);
            REQUIRE(first || previous < name || (previous == name && previous_id < ids[i]));
            first = false; previous = name; previous_id = ids[i];
            auto path = bytes(copy(q, ids[i], false));
            REQUIRE(path.substr(path.find_last_of('/') + 1) == bytes(name));
            result.insert(path);
        }
    }
    return result;
}
static Query inventory(ffssw_index* index) {
    ffssw_inventory_info info{};
    info.size = sizeof(info);
    ffssw_query* raw{};
    REQUIRE(ffssw_inventory_open(index, &info, &raw) == FFSSW_OK);
    return {raw, ffssw_query_release};
}
static void check_changes(ffssw_index* index, ffssw_query* prior, const fs::path& root,
                          Paths expected, bool gap) {
    ffssw_change_info info{};
    info.size = sizeof(info);
    ffssw_query* raw{};
    ffssw_change_cursor* hints{};
    REQUIRE(ffssw_changes_open(index, prior, nullptr, nullptr, &info, &raw, &hints) == FFSSW_OK);
    Query current(raw, ffssw_query_release);
    Changes changes(hints, ffssw_changes_release);
    REQUIRE(info.flags & FFSSW_CHANGES_VERIFY_CONTENT);
    REQUIRE(!info.inventory.skipped);
    if (gap) {
        REQUIRE((info.flags & (FFSSW_CHANGES_RECONCILE | FFSSW_CHANGES_GAP)) ==
            (FFSSW_CHANGES_RECONCILE | FFSSW_CHANGES_GAP));
        REQUIRE(info.hints == 0);
    } else {
        REQUIRE(!(info.flags & FFSSW_CHANGES_RECONCILE));
    }
    size_t read_hints{};
    ffssw_change page[2];
    for (size_t count;; read_hints += count) {
        REQUIRE(ffssw_changes_next(changes.get(), page, std::size(page), &count) == FFSSW_OK);
        if (!count) break;
        for (size_t i = 0; i < count; ++i) {
            if (page[i].before) {
                const auto old = expected.find(bytes(copy(prior, page[i].before, false)));
                REQUIRE(old != expected.end());
                expected.erase(old);
            }
            if (page[i].after)
                expected.insert(bytes(copy(current.get(), page[i].after, false)));
        }
    }
    REQUIRE(read_hints == info.hints);
    const auto cold = oracle(root, 0);
    if (!gap)
        REQUIRE(expected == cold);
    if (info.inventory.state == FFSSW_GENERATION_FRESH)
        REQUIRE(read(current.get()) == cold);
}
static void compare(ffssw_index* index, const fs::path& root) {
    for (unsigned flags : {0u, FFSSW_QUERY_FILES_ONLY, FFSSW_QUERY_DIRECTORIES_ONLY})
        REQUIRE(read(query(index, flags).get()) == oracle(root, flags));
    auto wide = root.u16string(); std::vector<uint16_t> text(wide.begin(), wide.end()); ffssw_index* raw{}; uint64_t skipped{};
    REQUIRE(ffssw_open_folder(text.data(), text.size(), nullptr, nullptr, &raw, &skipped) == FFSSW_OK);
    Index clean(raw, ffssw_index_release); REQUIRE(skipped == 0);
    REQUIRE(read(query(raw).get()) == oracle(root, 0));
}
static size_t descriptors() { size_t n{}; for (const auto& e : fs::directory_iterator("/proc/self/fd")) { (void)e; ++n; } return n; }
struct Events : WatchEvents {
    bool gap{}; unsigned gaps{}, resets{};
    void stop() override {}
    bool reset() override { ++resets; gap = false; return true; }
    bool add(int) override { return true; }
    std::expected<bool, ffssw_status> drain() override { return false; }
    std::expected<WatchHints, ffssw_status> changes() override {
        if (gap) { ++gaps; return std::unexpected(FFSSW_REBUILD_REQUIRED); }
        return WatchHints{{}, true, {}, true};
    }
};
struct Probe : DirectoryProbe {
    bool btrfs{}; unsigned calls{}, subvolumes{}, flags_read{}; uint64_t epoch{};
    std::expected<long, int> filesystem(int) override { ++calls; return btrfs ? BTRFS_SUPER_MAGIC : EXT4_SUPER_MAGIC; }
    std::expected<StatxFields, int> extended(int) override { return std::unexpected(ENOSYS); }
    std::expected<uint32_t, int> flags(int) override {
        ++flags_read;
#ifdef FS_CASEFOLD_FL
        return FS_CASEFOLD_FL;
#else
        return std::unexpected(ENOTTY);
#endif
    }
    std::expected<uint64_t, int> subvolume(int fd) override { ++subvolumes; struct stat st{}; REQUIRE(fstat(fd, &st) == 0); return st.st_ino + epoch; }
};
static int cancel(void*) { return 1; }
static void child(const fs::path& tree, const fs::path& cache) {
    int fd = open(tree.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); REQUIRE(fd >= 0);
    auto wide = cache.u16string(); std::vector<uint16_t> text(wide.begin(), wide.end()); ffssw_index* raw{}; uint32_t rebuilt{};
    auto status = ffssw_restore_volume(ffssw_root_directory_fd(fd), text.data(), text.size(), nullptr, nullptr, &raw, &rebuilt);
    close(fd); Index index(raw, ffssw_index_release);
    REQUIRE(status == FFSSW_OK && rebuilt == 1); compare(raw, tree);
    REQUIRE(ffssw_refresh(raw, nullptr, nullptr) == FFSSW_OK); compare(raw, tree);
    REQUIRE(ffssw_rebuild(raw, nullptr, nullptr) == FFSSW_OK); compare(raw, tree);
}
static void run(const fs::path& base, const char* executable, const std::string& mode) {
    fs::path tree = base / mode; fs::create_directories(tree);
    std::mt19937_64 random(seed);
    std::vector<fs::path> dirs{tree};
    for (unsigned i = 0; i < 12; ++i) { auto p = dirs[random() % dirs.size()] / ("dir-" + std::to_string(i)); fs::create_directory(p); dirs.push_back(p); }
    for (const auto& dir : dirs) std::ofstream(dir / "same-basename").put('x');
    const std::vector<std::string> suffixes{".txt", "\\raw", "-\xff", "-\xc3\xa9", "-e\xcc\x81", "-\xf0\x9f\x98\x80", "-\xed\xa0\x80"};
    for (unsigned i = 0; i < 72; ++i) std::ofstream(dirs[random() % dirs.size()] / ("file-" + std::to_string(i) + suffixes[random() % suffixes.size()])).put('x');
    std::ofstream(tree / "anchor").put('x'); fs::create_hard_link(tree / "anchor", dirs.back() / "hard-link");
    fs::create_symlink("missing", tree / "dangling"); fs::create_directory_symlink(".", tree / "loop");
    REQUIRE(mkfifo((tree / "fifo").c_str(), 0600) == 0);
    const auto before = descriptors(); int fd = open(tree.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); REQUIRE(fd >= 0);
    struct Close { int fd; ~Close() { close(fd); } } close_fd{fd};
    Probe probe; probe.btrfs = mode == "btrfs";
    WalkOptions options; options.optional_probes = mode != "off";
    if (mode == "off" || mode == "ext4" || mode == "btrfs") options.probe = &probe;
    size_t listings{}, disabled_seen{}, ext4_seen{}, btrfs_seen{}; std::set<uint64_t> namespaces;
    options.listing = [&](int) { ++listings; };
    options.directory = [&](int, const DirectoryInfo& info, bool) {
        if (!info.filesystem_type) ++disabled_seen;
        if (info.casefold == Casefold::enabled) ++ext4_seen;
        if (info.subvolume) { ++btrfs_seen; namespaces.insert(*info.subvolume); }
    };
    Events* events{}; std::unique_ptr<ffssw_index> made;
    if (mode == "gap") {
        auto injected = std::make_unique<Events>(); events = injected.get();
        auto source = make_watch_source(fd, options, std::move(injected), []()->std::expected<std::string,ffssw_status>{ return "stable"; }); REQUIRE(source);
        auto initial = (*source)->scan({}); REQUIRE(initial);
        made = std::make_unique<ffssw_index>(initial->snapshot); made->token = initial->token; made->source = std::move(*source);
        made->generation.state = FFSSW_GENERATION_FRESH;
    } else { auto result = make_live_index(fd, {}, options); REQUIRE(result); made = std::move(*result); }
    Index index(made.release(), ffssw_index_release); compare(index.get(), tree);
    for (phase = 0; phase < 8; ++phase) {
        if (mode == "native" || mode == "off") {
            auto wide = (base / (mode + ".cache")).u16string(); std::vector<uint16_t> text(wide.begin(), wide.end());
            REQUIRE(ffssw_checkpoint(index.get(), text.data(), text.size()) == FFSSW_OK);
        }
        auto expected = oracle(tree, 0);
        auto prior = inventory(index.get());
        std::vector<Query> pinned; for (int i = 0; i < 3; ++i) pinned.push_back(query(index.get()));
        auto edit = dirs[random() % dirs.size()] / ("edit-" + std::to_string(phase)); std::ofstream(edit).put('x');
        if (phase % 2) {
            fs::rename(edit, edit.string() + "-intermediate");
            fs::rename(edit.string() + "-intermediate", edit.string() + "-renamed");
        }
        const auto same_name = tree / "same-basename";
        const auto previous_time = fs::last_write_time(same_name);
        std::ofstream(same_name).put(static_cast<char>('0' + phase));
        fs::last_write_time(same_name, previous_time);
        if (phase % 2 == 0) {
            const auto temp = tree / "replace-temp";
            std::ofstream(temp).put(static_cast<char>('0' + phase));
            fs::last_write_time(temp, previous_time);
            fs::rename(temp, same_name);
        }
        if (phase == 4) fs::remove(tree / "anchor");
        if (phase == 2) fs::rename(dirs.back() / "hard-link", dirs[1] / "moved-link");
        if (mode == "btrfs") probe.epoch += 100000;
        REQUIRE(ffssw_refresh(index.get(), cancel, nullptr) == FFSSW_CANCELLED);
        if (events) {
            events->gap = true;
            REQUIRE(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
            check_changes(index.get(), prior.get(), tree, expected, true);
            REQUIRE(ffssw_rebuild(index.get(), cancel, nullptr) == FFSSW_CANCELLED);
            REQUIRE(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
            REQUIRE(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_OK);
        } else REQUIRE(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
        check_changes(index.get(), prior.get(), tree, expected, events != nullptr);
        REQUIRE(std::ifstream(same_name).get() == '0' + static_cast<int>(phase));
        compare(index.get(), tree);
        std::vector<std::future<Paths>> readers;
        for (auto& q : pinned) readers.push_back(std::async(std::launch::async, [p = q.get()] { return read(p); }));
        REQUIRE(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_OK);
        for (auto& reader : readers) REQUIRE(reader.get() == expected);
        compare(index.get(), tree);
    }
    if (mode == "native" || mode == "off") {
        auto cache = base / (mode + ".cache"); auto wide = cache.u16string(); std::vector<uint16_t> text(wide.begin(), wide.end());
        REQUIRE(ffssw_checkpoint(index.get(), text.data(), text.size()) == FFSSW_OK);
        index.reset(); std::ofstream(tree / "offline").put('x');
        pid_t pid = fork(); REQUIRE(pid >= 0);
        if (!pid) { execl(executable, executable, "--restore", tree.c_str(), cache.c_str(), nullptr); _exit(127); }
        int status{}; REQUIRE(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    if (mode == "off") REQUIRE(probe.calls == 0 && disabled_seen > 0 && listings > 0);
    if (mode == "ext4") {
#ifdef FS_CASEFOLD_FL
        REQUIRE(probe.flags_read > 0 && ext4_seen > 0);
#else
        std::cout << "casefold hint SKIP: FS_CASEFOLD_FL unavailable\n";
#endif
    }
    if (mode == "btrfs") REQUIRE(probe.subvolumes > 0 && btrfs_seen > 0 && namespaces.size() >= 26);
    const unsigned gaps = events ? events->gaps : 0;
    if (events) REQUIRE(gaps >= 8 && events->resets >= 8);
    index.reset();
    for (int i = 0; i < 16; ++i) {
        ffssw_index* raw{}; uint64_t skipped{}; ffssw_volume_cursor cursor{};
        REQUIRE(ffssw_open_volume(ffssw_root_directory_fd(fd), cancel, nullptr, &raw, &skipped, &cursor) == FFSSW_CANCELLED && raw == nullptr);
        REQUIRE(ffssw_open_volume(ffssw_root_directory_fd(fd), nullptr, nullptr, &raw, &skipped, &cursor) == FFSSW_OK);
        Index cycle(raw, ffssw_index_release); REQUIRE(skipped == 0);
        REQUIRE(read(query(raw).get()) == oracle(tree, 0));
        auto q = query(raw); ffssw_query_cancel(q.get());
        ffssw_entry_id id{}; size_t n{}; REQUIRE(ffssw_query_next(q.get(), &id, 1, &n) == FFSSW_CANCELLED && n == 0);
    }
    REQUIRE(descriptors() == before + 1);
    std::cout << "seed=" << seed << " mode=" << mode << " phases=8 readers=24 cycles=16 listings=" << listings << " probes=" << probe.calls << " gaps=" << gaps << " ext4=" << ext4_seen << " subvolumes=" << btrfs_seen << " PASS\n";
}
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--restore") { child(argv[2], argv[3]); return 0; }
        REQUIRE(argc == 3 || argc == 4); seed = argc == 4 ? std::stoull(argv[3]) : 145983;
        REQUIRE(std::set<std::string>({"native", "off", "gap", "ext4", "btrfs"}).contains(argv[2]));
        mode_name = argv[2];
        std::string path = (fs::absolute(argv[1]).lexically_normal() / "differential-XXXXXX").string(); REQUIRE(mkdtemp(path.data()));
        struct Cleanup { fs::path p; ~Cleanup() { fs::remove_all(p); } } cleanup{path};
        fs::permissions(path, fs::perms::owner_all);
        run(path, argv[0], argv[2]);
    } catch (const std::exception& e) { std::cerr << "reproduce: linux_differential <scratch> " << mode_name << ' ' << seed << " phase=" << phase << ": " << e.what() << '\n'; return 1; }
}
