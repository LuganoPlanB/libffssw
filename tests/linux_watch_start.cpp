#include "linux/watch.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while(false)
struct Script : WatchEvents {
    bool enabled{true}, denied{}, dirty{}, churn{}, stopped{};
    int adds{}, resets{};
    std::function<void(int)> registration;
    std::function<void()> observation;
    void stop() override { stopped = true; }
    bool reset() override { ++resets; stopped = false; return enabled; }
    bool add(int fd) override { ++adds; if (registration) registration(fd); return !denied; }
    std::expected<bool, ffssw_status> drain() override {
        if (observation) observation();
        return churn || std::exchange(dirty, false);
    }
};
struct ThrowCopy {
    bool* armed;
    explicit ThrowCopy(bool* value) : armed(value) {}
    ThrowCopy(const ThrowCopy& other) : armed(other.armed) {
        if (*armed) throw std::bad_alloc();
    }
    int operator()(WalkOptions::Operation, int, std::string_view) const { return 0; }
};
static int descriptors() {
    auto* directory = opendir("/proc/self/fd");
    if (!directory) return -1;
    int count{}; while(readdir(directory)) ++count;
    closedir(directory); return count;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::string pattern = std::string(argv[1]) + "/watch-XXXXXX";
    CHECK(mkdtemp(pattern.data()));
    struct Cleanup { fs::path path; ~Cleanup(){fs::remove_all(path);} } cleanup{pattern};
    const fs::path path(pattern);
    fs::create_directory(path / "child");
    int root = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(root >= 0);
    const int before = descriptors();
    CHECK(before > 0);
    auto script = std::make_unique<Script>(); auto* io = script.get();
    WatchSession session(std::move(script), []() -> std::expected<std::string, ffssw_status> {
        return "stable-scripted-topology";
    });
    // Before registration and inside registration, before listing.
    std::ofstream(path / "before").put('x');
    io->registration = [&](int) { if(io->adds == 1) std::ofstream(path / "during").put('x'); };
    auto initial = session.scan(root);
    CHECK(initial && initial->covered && initial->candidate.snapshot->entries().size() == 4);
    // The drain seam models an edit after enumeration, including a moved-in tree.
    io->observation = [&] {
        if(io->resets == 2) {
            fs::create_directories(path / "staging/sub");
            std::ofstream(path / "staging/sub/file").put('x');
            fs::rename(path / "staging", path / "incoming"); io->dirty = true;
        }
    };
    auto moved = session.scan(root);
    CHECK(moved && moved->covered && moved->attempts == 2);
    CHECK(moved->candidate.snapshot->entries().size() == 7);
    io->observation = {};
    // At the second empty sibling registration, the first listing is complete.
    // Exercise both an observed edit and an edit hidden by a late denial.
    fs::create_directories(path / "siblings/one");
    fs::create_directory(path / "siblings/two");
    int siblings = open((path / "siblings").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(siblings >= 0);
    for (bool deny : {false, true}) {
        int registrations{}, completed{-1};
        bool edited{};
        io->registration = [&](int fd) {
            ++registrations;
            if (registrations == 2) completed = fcntl(fd, F_DUPFD_CLOEXEC, 0);
            if (registrations == 3 && completed >= 0) {
                int file = openat(completed, "late", O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
                if (file >= 0) { close(file); edited = true; }
                io->dirty = true; io->denied = deny;
            }
        };
        auto late = session.scan(siblings);
        CHECK(late && edited && late->covered == !deny);
        CHECK(late->candidate.snapshot->entries().size() == 4);
        CHECK(deny ? io->stopped : late->attempts == 2);
        CHECK(unlinkat(completed, "late", 0) == 0);
        close(completed);
        io->denied = false; io->dirty = false;
    }
    close(siblings); fs::remove_all(path / "siblings");
    io->registration = {}; io->denied = false; io->enabled = false;
    std::size_t disabled_reads{}, expected_directories{1};
    for (const auto& entry : fs::recursive_directory_iterator(path)) if (entry.is_directory()) ++expected_directories;
    WalkOptions disabled_options;disabled_options.listing = [&](int){++disabled_reads;};
    auto disabled = session.scan(root, {}, disabled_options);
    CHECK(disabled_reads == expected_directories);
    CHECK(disabled && !disabled->covered && io->stopped);
    io->enabled = true; io->churn = true;
    auto churn = session.scan(root, {}, {}, 2);
    CHECK(!churn && churn.error() == FFSSW_IO_ERROR && io->stopped);
    auto excessive = session.scan(root, {}, {}, SIZE_MAX);
    CHECK(!excessive && excessive.error() == FFSSW_INVALID_ARGUMENT);
    io->churn = false;
    bool armed{};
    WalkOptions throwing;
    throwing.fault = ThrowCopy(&armed);
    int allocation_registrations{};
    // Lose coverage after root enumeration has begun, so fallback copies options.
    io->registration = [&](int) { if (++allocation_registrations == 2) { io->denied = true; armed = true; } };
    auto allocation = session.scan(root, {}, throwing);
    CHECK(!allocation && allocation.error() == FFSSW_OUT_OF_MEMORY && io->stopped);
    CHECK(descriptors() == before);
    armed = false; io->denied = false; io->registration = {};
    WalkOptions inaccessible;
    inaccessible.fault = [](auto op, int, std::string_view name) {
        return op == WalkOptions::Operation::open_directory && name == "child" ? EACCES : 0;
    };
    auto partial = session.scan(root, {}, inaccessible);
    CHECK(partial && !partial->covered && partial->candidate.skipped == 1);
    bool cancelled{};
    WalkOptions cancelling;
    cancelling.directory = [&](int, const auto&, bool) { cancelled = true; };
    ScanCancellation cancel{[](void* p) { return *static_cast<bool*>(p) ? 1 : 0; }, &cancelled};
    auto aborted = session.scan(root, cancel, cancelling);
    CHECK(!aborted && aborted.error() == FFSSW_CANCELLED && io->stopped);
    CHECK(descriptors() == before);
    // Real kernel registration and mutation of an already enumerated parent.
    {
        auto aliases = native_watch_events();
        const bool aliases_available = aliases->reset() && aliases->add(root) && aliases->add(root);
        if (aliases_available) {
            auto empty = aliases->drain();
            CHECK(empty && !*empty);
            std::cout << "native alias subcase PASS\n";
        } else std::cout << "native alias subcase SKIP: root watch unavailable\n";
        aliases->stop();
        WatchSession native;
        bool edited{}, metadata_ok = true;
        WalkOptions options;
        options.directory = [&](int fd, const auto&, bool) {
            struct stat st{}, selected{};
            if (fstat(fd, &st) < 0 || fstat(root, &selected) < 0) { metadata_ok = false; return; }
            if((st.st_dev != selected.st_dev || st.st_ino != selected.st_ino) && !edited) {
                std::ofstream(path / "kernel-late").put('x'); edited = true;
            }
        };
        auto live = native.scan(root, {}, options);
        CHECK(live && edited && metadata_ok && live->candidate.snapshot->entries().size() == 8);
        if (live->covered) {
            CHECK(live->attempts >= 2);
            std::cout << "native kernel edit retry PASS: attempts=" << live->attempts << '\n';
        } else {
            CHECK(!live->epoch && native.observe(0)->reconcile);
            std::cout << "native kernel edit retry SKIP: full watch/topology coverage unavailable; edited fallback verified\n";
        }
        // Rename/replacement of the root path retains the selected descriptor.
        fs::rename(path, path.string() + "-moved");
        fs::create_directory(path);
        auto pinned = native.scan(root);
        CHECK(pinned && pinned->candidate.snapshot->entries().size() == 8);
        fs::remove(path); fs::rename(path.string() + "-moved", path);
        cancelled = false;
        auto native_cancel = native.scan(root, cancel, cancelling);
        CHECK(!native_cancel && native_cancel.error() == FFSSW_CANCELLED);
        CHECK(descriptors() == before);
        std::cout << "native pinned root and cancelled stream cleanup PASS\n";
    }
    CHECK(descriptors() == before);
    close(root);
    std::cout << "deterministic startup, completed sibling edits, fallback, allocation/cancellation cleanup and bounded churn PASS\n";
}
