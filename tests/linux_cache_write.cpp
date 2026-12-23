#include "linux/cache_file.h"
#include "linux/codec.h"
#include <atomic>
#include <barrier>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <fcntl.h>
#include <sys/wait.h>
#include <poll.h>

namespace fs = std::filesystem;
using namespace ffssw::linux_fs;
using Step = CacheWriteProbe::Step;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)
std::u16string path(const fs::path& p) { return *ffssw::linux_names::decode(p.native(), ffssw::linux_names::NameForm::path); }
std::vector<std::byte> bytes(char c, size_t count = 8192) { return std::vector<std::byte>(count, std::byte(c)); }
void put(int parent, std::string_view name, std::string_view data) {
    std::string owned(name);
    int fd = ::openat(parent, owned.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); CHECK(fd >= 0);
    CHECK(::write(fd, data.data(), data.size()) == ssize_t(data.size())); CHECK(::close(fd) == 0);
}
size_t names(const fs::path& p) { return std::distance(fs::directory_iterator(p), fs::directory_iterator{}); }
struct Fault {
    Step fail;
    bool seen{};
    bool throwing{};
};
bool fault(Step step, int directory, std::string_view, int file, void* raw) {
    auto& f = *static_cast<Fault*>(raw);
    CHECK(::fcntl(directory, F_GETFD) & FD_CLOEXEC);
    if (file >= 0) CHECK(::fcntl(file, F_GETFD) & FD_CLOEXEC);
    if (step != f.fail) return false;
    f.seen = true;
    if (f.throwing) throw 1;
    return true;
}
struct ShortWrites { unsigned calls{}; int mode{}; };
ssize_t short_write(int fd, std::span<const std::byte> b, void* raw) {
    auto& s = *static_cast<ShortWrites*>(raw); ++s.calls;
    if (s.mode == 1) return 0;
    if (s.mode == 2) return ssize_t(b.size() + 1);
    if (s.calls == 1) { errno = EINTR; return -1; }
    return ::write(fd, b.data(), std::min<size_t>(b.size(), 4093));
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    auto pattern = (fs::absolute(argv[1]).parent_path() / "cache-write-XXXXXX").native();
    auto* raw = ::mkdtemp(pattern.data()); CHECK(raw); fs::path root(raw);
    struct Cleanup { fs::path p; ~Cleanup(){ fs::remove_all(p); } } cleanup{root};
    auto parent = root / "private"; fs::create_directory(parent); CHECK(::chmod(parent.c_str(), 0700) == 0);
    auto file = parent / "checkpoint"; auto target = path(file);
    auto old = bytes('a'), fresh = bytes('b', 2 * 1024 * 1024 + 19);
    auto reset = [&] { CHECK(write_cache_file(target, old)); };
    auto check_old = [&] { auto r = read_cache_file(target); CHECK(r && *r == old); };
    reset(); check_old();
    for (auto step : {Step::candidate, Step::created, Step::write, Step::file_sync, Step::rename}) {
        Fault f{step}; auto result = write_cache_file(target, fresh, {fault, &f});
        CHECK(f.seen && !result && result.error() == CacheWriteError::io); check_old(); CHECK(names(parent) == 1);
        Fault throwing{step, false, true}; bool caught = false;
        try { (void)write_cache_file(target, fresh, {fault, &throwing}); } catch (int) { caught = true; }
        CHECK(caught && throwing.seen); check_old(); CHECK(names(parent) == 1);
    }
    Fault durability{Step::directory_sync}; auto uncertain = write_cache_file(target, fresh, {fault, &durability});
    CHECK(durability.seen && !uncertain && uncertain.error() == CacheWriteError::durability_uncertain);
    auto installed = read_cache_file(target); CHECK(installed && *installed == fresh); CHECK(names(parent) == 1);
    struct stat mode{}; CHECK(::stat(file.c_str(), &mode) == 0); CHECK((mode.st_mode & 07777) == 0600 && mode.st_nlink == 1);
    reset();
    ShortWrites short_writes; CHECK(write_cache_file(target, fresh, {nullptr, &short_writes, short_write}));
    CHECK(short_writes.calls > 500); installed = read_cache_file(target); CHECK(installed && *installed == fresh);
    for (int bad : {1, 2}) {
        reset(); ShortWrites s{0, bad}; auto result = write_cache_file(target, fresh, {nullptr, &s, short_write});
        CHECK(!result && result.error() == CacheWriteError::io && s.calls == 1); check_old(); CHECK(names(parent) == 1);
    }
    CHECK(write_cache_file(target, {})); CHECK(fs::file_size(file) == 0); reset();
    // O_EXCL collisions are never adopted or removed by cleanup.
    unsigned collisions = 0;
    auto collide = [](Step step, int directory, std::string_view name, int, void* raw) {
        if (step == Step::candidate) { put(directory, name, "unrelated"); ++*static_cast<unsigned*>(raw); }
        return false;
    };
    auto collision = write_cache_file(target, fresh, {collide, &collisions});
    CHECK(!collision && collisions == 64 && names(parent) == 65); check_old();
    for (auto& entry : fs::directory_iterator(parent)) if (entry.path() != file) fs::remove(entry.path());
    // A substituted temporary name must survive cleanup, as must the moved
    // original (we never search for an inode under another name).
    struct Substitute { std::string name; bool done{}; } substitution;
    auto substitute = [](Step step, int directory, std::string_view name, int, void* raw) {
        auto& s = *static_cast<Substitute*>(raw);
        if (step != Step::created) return false;
        s.name = name; CHECK(::renameat(directory, s.name.c_str(), directory, "moved-temp") == 0);
        put(directory, name, "unrelated"); s.done = true; return true;
    };
    auto substituted = write_cache_file(target, fresh, {substitute, &substitution});
    CHECK(substitution.done && !substituted && names(parent) == 3); check_old();
    { std::ifstream in(parent / substitution.name); std::string text; in >> text; CHECK(text == "unrelated"); }
    fs::remove(parent / substitution.name); fs::remove(parent / "moved-temp");
    // Deterministic identity alias equivalent to an absent casefold target:
    // expose the created inode as the destination before any write is issued.
    struct Alias { std::string leaf; unsigned writes{}; bool seen{}; } alias{"alias-destination"};
    auto alias_probe = [](Step step, int directory, std::string_view name, int, void* raw) {
        auto& a = *static_cast<Alias*>(raw);
        if (step == Step::created) { std::string sibling(name); CHECK(::renameat(directory, sibling.c_str(), directory, a.leaf.c_str()) == 0); a.seen = true; }
        if (step == Step::write) ++a.writes;
        return false;
    };
    auto aliased = write_cache_file(path(parent / alias.leaf), fresh, {alias_probe, &alias});
    CHECK(alias.seen && alias.writes == 0 && !aliased && aliased.error() == CacheWriteError::unsafe_location);
    CHECK(fs::file_size(parent / alias.leaf) == 0); fs::remove(parent / alias.leaf); check_old();
    // Substitution without an injected failure must also be rejected before rename.
    substitution = {};
    auto substitute_continue = [](Step step, int directory, std::string_view name, int, void* raw) {
        auto& s = *static_cast<Substitute*>(raw);
        if (step == Step::created) { s.name = name; CHECK(::renameat(directory, s.name.c_str(), directory, "moved-temp") == 0); put(directory, name, "unrelated"); s.done = true; }
        return false;
    };
    substituted = write_cache_file(target, fresh, {substitute_continue, &substitution});
    CHECK(substitution.done && !substituted && substituted.error() == CacheWriteError::unsafe_location); check_old(); CHECK(names(parent) == 3);
    fs::remove(parent / substitution.name); fs::remove(parent / "moved-temp");
    // Existing unsafe destinations fail closed, without touching their referents.
    auto outside = root / "outside"; auto outside_path = path(outside); CHECK(write_cache_file(outside_path, old));
    fs::remove(file); fs::create_symlink(outside, file);
    auto unsafe = write_cache_file(target, fresh); CHECK(!unsafe && unsafe.error() == CacheWriteError::unsafe_location);
    auto outside_read = read_cache_file(outside_path); CHECK(outside_read && *outside_read == old); fs::remove(file); reset();
    fs::create_hard_link(file, parent / "hard"); unsafe = write_cache_file(target, fresh);
    CHECK(!unsafe && unsafe.error() == CacheWriteError::unsafe_location); fs::remove(parent / "hard"); check_old();
    CHECK(::chmod(parent.c_str(), 0755) == 0); unsafe = write_cache_file(target, fresh);
    CHECK(!unsafe && unsafe.error() == CacheWriteError::unsafe_location); CHECK(::chmod(parent.c_str(), 0700) == 0); check_old();
    struct TargetSwap { fs::path file, outside; bool seen{}; } target_swap{file, outside};
    auto swap_target = [](Step step, int, std::string_view, int, void* raw) {
        auto& s = *static_cast<TargetSwap*>(raw);
        if (step == Step::rename) { fs::remove(s.file); fs::create_symlink(s.outside, s.file); s.seen = true; }
        return false;
    };
    unsafe = write_cache_file(target, fresh, {swap_target, &target_swap});
    CHECK(target_swap.seen && !unsafe && unsafe.error() == CacheWriteError::unsafe_location);
    outside_read = read_cache_file(outside_path); CHECK(outside_read && *outside_read == old);
    fs::remove(file); reset(); CHECK(names(parent) == 1);
    struct ParentSwap { fs::path parent, moved, outside; bool seen{}; } parent_swap{parent, root / "moved-parent", root / "outside-dir"};
    fs::create_directory(parent_swap.outside); CHECK(::chmod(parent_swap.outside.c_str(), 0700) == 0);
    CHECK(write_cache_file(path(parent_swap.outside / "checkpoint"), old));
    auto swap_parent = [](Step step, int, std::string_view, int, void* raw) {
        auto& s = *static_cast<ParentSwap*>(raw);
        if (step == Step::created) { fs::rename(s.parent, s.moved); fs::create_directory_symlink(s.outside, s.parent); s.seen = true; }
        return false;
    };
    CHECK(write_cache_file(target, fresh, {swap_parent, &parent_swap})); CHECK(parent_swap.seen);
    auto moved = read_cache_file(path(parent_swap.moved / "checkpoint")); CHECK(moved && *moved == fresh);
    outside_read = read_cache_file(path(parent_swap.outside / "checkpoint")); CHECK(outside_read && *outside_read == old);
    fs::remove(parent); fs::rename(parent_swap.moved, parent); reset();
    std::cout << "fault boundaries, exception cleanup, directory durability, short/EINTR/invalid writes, collision/substitution ownership, zero-write inode alias, pinned parent/target swaps and unsafe targets passed\n";
    // Concurrent writers each publish one complete sibling. Readers may retain
    // an unlinked old inode and must still obtain one complete generation.
    auto a = bytes('x', 128 * 1024), b = bytes('y', 128 * 1024);
    CHECK(write_cache_file(target, a)); std::barrier start(3);
    std::atomic<unsigned> done{}, failures{}, reads{};
    auto writer = [&](const std::vector<std::byte>& data) {
        start.arrive_and_wait();
        for (int i = 0; i < 24; ++i) if (!write_cache_file(target, data)) ++failures;
        ++done;
    };
    std::thread first(writer, std::cref(a)), second(writer, std::cref(b));
    start.arrive_and_wait();
    while (done.load() != 2 || reads.load() < 50) {
        auto read = read_cache_file(target);
        if (!read || (*read != a && *read != b)) ++failures;
        ++reads;
    }
    first.join(); second.join(); CHECK(failures == 0 && names(parent) == 1);
    std::cout << "concurrent writers=2 saves=48 reads=" << reads << "; all complete old/new\n";
    // Kill only our child after its probe reports the exact held boundary.
    // A killed process cannot clean its temporary; it remains private and is
    // never consumed by a future save. Post-rename death leaves complete new.
    for (auto hold : {Step::created, Step::directory_sync}) {
        reset(); int pipefd[2]; CHECK(::pipe2(pipefd, O_CLOEXEC) == 0);
        pid_t child = ::fork(); CHECK(child >= 0);
        if (child == 0) {
            ::close(pipefd[0]);
            struct Hold { Step at; int fd; } state{hold, pipefd[1]};
            auto pause = [](Step step, int, std::string_view, int, void* raw) {
                auto& s = *static_cast<Hold*>(raw);
                if (step == s.at) { char ready = 'R'; if (::write(s.fd, &ready, 1) != 1) ::_exit(3); for (;;) ::pause(); }
                return false;
            };
            (void)write_cache_file(target, fresh, {pause, &state}); ::_exit(2);
        }
        ::close(pipefd[1]); char ready{};
        pollfd observed{pipefd[0], POLLIN, 0};
        bool held = ::poll(&observed, 1, 5000) == 1 && ::read(pipefd[0], &ready, 1) == 1 && ready == 'R';
        ::close(pipefd[0]);
        CHECK(::kill(child, SIGKILL) == 0); int status{}; CHECK(::waitpid(child, &status, 0) == child);
        CHECK(held);
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        auto read = read_cache_file(target); CHECK(read && *read == (hold == Step::created ? old : fresh));
        CHECK(names(parent) == (hold == Step::created ? 2u : 1u));
        for (auto& entry : fs::directory_iterator(parent)) if (entry.path() != file) {
            CHECK(::stat(entry.path().c_str(), &mode) == 0 && (mode.st_mode & 07777) == 0600 && mode.st_uid == ::geteuid());
            fs::remove(entry.path());
        }
    }
    std::cout << "SIGKILL before rename preserves old/private leftover; after rename preserves complete new\n";
}
