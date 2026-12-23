#include "linux/watch.h"
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/inotify.h>
#include <fcntl.h>
#include <unistd.h>
using namespace ffssw;
using namespace ffssw::linux_fs;
namespace fs = std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while(false)
static std::vector<std::byte> record(int wd, uint32_t mask, uint32_t cookie = 0) {
    inotify_event event{}; event.wd = wd; event.mask = mask; event.cookie = cookie;
    event.len = mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_MODIFY) ? 4 : 0;
    std::vector<std::byte> result(sizeof(event) + event.len);
    std::memcpy(result.data(), &event, sizeof(event));
    if(event.len) result[sizeof(event)] = std::byte{'x'};
    return result;
}
struct Script : WatchEvents {
    bool enabled{true}, denied{}, stopped{}, gap{}, fallback{};
    bool reset() override { stopped = false; return enabled; }
    void stop() override { stopped = true; }
    bool add(int) override { return !denied; }
    std::expected<bool, ffssw_status> drain() override { return false; }
    std::expected<WatchHints, ffssw_status> changes() override {
        if (gap) return std::unexpected(FFSSW_REBUILD_REQUIRED);
        return WatchHints{{}, fallback};
    }
};
int main(int argc, char** argv) {
    CHECK(argc == 2);
    const WatchDirectory a{1, 2}, b{1, 3};
    WatchDecoder decoder;
    CHECK(decoder.add(10,a) && decoder.add(11,b) && decoder.add(10,a));
    // Coalescing and cookies do not erase either parent, including unmatched ends.
    for (auto mask : {IN_CREATE, IN_MODIFY, IN_ATTRIB, IN_DELETE, IN_MOVED_FROM})
        CHECK(decoder.parse(record(10,mask,7)));
    CHECK(decoder.parse(record(11,IN_MOVED_TO,7)));
    auto hints = decoder.take(); CHECK(hints && hints->dirty == (std::set<WatchDirectory>{a,b}));
    CHECK(hints->classified && hints->directory_children.empty());
    CHECK(decoder.parse(record(11,IN_CREATE | IN_ISDIR)));
    auto directory_hint = decoder.take();
    CHECK(directory_hint && directory_hint->classified && directory_hint->directory_children == (std::set<WatchDirectory>{b}));
    CHECK(decoder.parse(record(11,IN_MOVED_TO,123)));
    CHECK(decoder.take()->dirty.contains(b));
    CHECK(decoder.parse(record(10,IN_MOVED_FROM,456)));
    CHECK(decoder.parse(record(10,IN_MOVED_FROM,456)));
    CHECK(decoder.take()->dirty == (std::set<WatchDirectory>{a}));
    CHECK(decoder.parse(record(10,IN_MOVE_SELF)));
    CHECK(decoder.take()->reconcile);
    CHECK(decoder.parse(record(10,IN_DELETE_SELF)));
    CHECK(decoder.parse(record(10,IN_IGNORED)));
    CHECK(decoder.take()->reconcile);
    CHECK(!decoder.add(10,a)); // reuse after a known retirement is still ambiguous
    CHECK(!decoder.take());
    for (auto mask : {IN_Q_OVERFLOW, IN_UNMOUNT, IN_IGNORED}) {
        WatchDecoder broken; CHECK(broken.add(10,a));
        CHECK(!broken.parse(record(10,mask)) && !broken.take());
        CHECK(!broken.parse(record(10,IN_CREATE))); // sticky gap
    }
    {
        WatchDecoder reuse; CHECK(reuse.add(10,a)); CHECK(!reuse.add(10,b)); CHECK(!reuse.take());
        WatchDecoder unknown; CHECK(!unknown.parse(record(44,IN_CREATE)));
    }
    // Short header, malformed length, missing NUL and unknown masks.
    for (int kind = 0; kind < 6; ++kind) {
        WatchDecoder malformed; CHECK(malformed.add(10,a));
        auto bytes = record(10,IN_CREATE);
        if (kind == 0) bytes.resize(3);
        if (kind == 1) { uint32_t huge = UINT32_MAX; std::memcpy(bytes.data()+12,&huge,4); }
        if (kind == 2) std::fill(bytes.begin()+sizeof(inotify_event),bytes.end(),std::byte{'x'});
        if (kind == 3) { uint32_t len = 3; std::memcpy(bytes.data()+12,&len,4); }
        if (kind == 4) bytes = record(10,IN_OPEN);
        if (kind == 5) { bytes.resize(sizeof(inotify_event)); uint32_t zero{}; std::memcpy(bytes.data()+12,&zero,4); }
        CHECK(!malformed.parse(bytes) && !malformed.take());
    }
    // Script read boundaries: EINTR, records, EAGAIN; EOF/read loss/budget exhaustion.
    for (int kind = 0; kind < 6; ++kind) {
        WatchDecoder reads; CHECK(reads.add(10,a)); int calls{};
        auto result = collect_watch_events(reads,[&](std::span<std::byte> out)
            -> std::expected<std::size_t,int> {
            ++calls;
            if (kind == 1) return 0;
            if (kind == 2) return std::unexpected(EIO);
            if (kind == 3) return std::unexpected(EINTR);
            if (kind == 4) { out[0] = std::byte{}; return 1; }
            if (kind == 5) { auto bytes = record(10,IN_CREATE); std::copy(bytes.begin(),bytes.end(),out.begin()); return bytes.size(); }
            if (calls == 1) return std::unexpected(EINTR);
            if (calls == 3) return std::unexpected(EAGAIN);
            auto bytes = record(10,IN_CREATE); std::copy(bytes.begin(),bytes.end(),out.begin()); return bytes.size();
        });
        CHECK(kind == 0 ? bool(result) && result->dirty.contains(a) : !result && !reads.take());
    }
    // A rescan hint followed by overflow must remain a gap.
    WatchDecoder combined; CHECK(combined.add(10,a));
    auto bytes = record(10,IN_MOVE_SELF), overflow = record(-1,IN_Q_OVERFLOW);
    bytes.insert(bytes.end(),overflow.begin(),overflow.end());
    CHECK(!combined.parse(bytes) && !combined.take());
    std::string pattern = std::string(argv[1]) + "/events-XXXXXX";
    CHECK(mkdtemp(pattern.data()));
    struct Cleanup { fs::path path; ~Cleanup(){fs::remove_all(path);} } cleanup{pattern};
    int root = open(pattern.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); CHECK(root >= 0);
    std::string topology = "mount-a"; bool topology_known = true;
    auto script = std::make_unique<Script>(); auto* io = script.get();
    WatchSession session(std::move(script), [&]() -> std::expected<std::string,ffssw_status> {
        if (!topology_known) return std::unexpected(FFSSW_IO_ERROR); return topology;
    });
    auto start = session.scan(root); CHECK(start && start->covered && start->epoch);
    CHECK(session.observe(start->epoch));
    io->gap = true; io->fallback = true;
    CHECK(!session.observe(start->epoch) && io->stopped);
    io->gap = false;
    CHECK(!session.observe(start->epoch)); // only successful rebuild clears epoch loss
    auto rebuilt = session.scan(root); CHECK(rebuilt && rebuilt->epoch > start->epoch);
    CHECK(!session.observe(start->epoch));
    CHECK(session.observe(rebuilt->epoch)->reconcile);
    topology = "mount-b"; CHECK(!session.observe(rebuilt->epoch) && io->stopped);
    auto remounted = session.scan(root); CHECK(remounted && remounted->covered);
    topology_known = false; CHECK(!session.observe(remounted->epoch));
    auto unknown = session.scan(root); CHECK(unknown && !unknown->covered && !unknown->epoch);
    CHECK(session.observe(0)->reconcile);
    topology_known = true; io->denied = true;
    auto exhausted = session.scan(root); CHECK(exhausted && !exhausted->covered);
    CHECK(session.observe(0)->reconcile); // exhaustion is coverage fallback, not overflow
    // Real kernel create, link, rename, delete and permission events, no sleeps.
    {
        fs::create_directory(fs::path(pattern)/"one"); fs::create_directory(fs::path(pattern)/"two");
        WatchSession native;
        auto live = native.scan(root); CHECK(live);
        if (!live->covered) std::cout << "native subcase SKIP: local stream unavailable; fallback exercised\n";
        else {
            std::ofstream(fs::path(pattern)/"one/file").put('x');
            fs::create_hard_link(fs::path(pattern)/"one/file",fs::path(pattern)/"one/link");
            fs::rename(fs::path(pattern)/"one/file",fs::path(pattern)/"two/file");
            CHECK(chmod((fs::path(pattern)/"two/file").c_str(),0600)==0);
            fs::remove(fs::path(pattern)/"one/link");
            auto live_hints = native.observe(live->epoch); CHECK(live_hints);
            struct stat one{},two{};
            CHECK(fstatat(root,"one",&one,0)==0 && fstatat(root,"two",&two,0)==0);
            CHECK(live_hints->dirty.contains({static_cast<uint64_t>(one.st_dev),static_cast<uint64_t>(one.st_ino)}));
            CHECK(live_hints->dirty.contains({static_cast<uint64_t>(two.st_dev),static_cast<uint64_t>(two.st_ino)}));
            auto quiet = native.observe(live->epoch); CHECK(quiet && quiet->dirty.empty());
            fs::rename(fs::path(pattern)/"two",fs::path(pattern)/"renamed");
            fs::remove_all(fs::path(pattern)/"renamed");
            auto retired = native.observe(live->epoch); CHECK(retired && retired->reconcile);
            std::cout << "native subcase PASS: create/link/rename/delete/attrib, both parents, self-move and normal retirement\n";
        }
    }
    close(root);
    std::cout << "deterministic parser/read gaps, sticky epochs, exhaustion vs overflow and independent topology PASS\n";
}
