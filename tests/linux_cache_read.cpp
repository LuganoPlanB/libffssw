#include "linux/cache_file.h"
#include "linux/codec.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <limits>

namespace fs = std::filesystem;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)
std::u16string path(const fs::path& p) { return *ffssw::linux_names::decode(p.native(), ffssw::linux_names::NameForm::path); }
void put(const fs::path& p, std::string_view text = "checkpoint") {
    std::ofstream out(p, std::ios::binary); out << text; out.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
struct Mutation { fs::path file, parent, other; int kind; bool done{}; };
void mutate(CacheReadProbe::Step step, int, void* raw) {
    auto& m = *static_cast<Mutation*>(raw);
    if (m.done) return;
    if (m.kind == 0 && step == CacheReadProbe::Step::before_read) {
        CHECK(::truncate(m.file.c_str(), 1) == 0); m.done = true;
    } else if (m.kind == 1 && step == CacheReadProbe::Step::after_read) {
        std::ofstream out(m.file, std::ios::app); out << "growing"; m.done = true;
    } else if (m.kind == 2 && step == CacheReadProbe::Step::parent_opened) {
        fs::rename(m.parent, m.other); fs::create_directory(m.parent);
        fs::create_symlink(m.other / "outside", m.file); m.done = true;
    } else if (m.kind == 3 && step == CacheReadProbe::Step::parent_opened) {
        fs::remove(m.file); fs::create_symlink(m.other, m.file); m.done = true;
    } else if (m.kind == 4 && step == CacheReadProbe::Step::file_opened) {
        put(m.other, "new"); fs::rename(m.other, m.file); m.done = true;
    }
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    // Keep private fixtures beside B: a build tree may intentionally be group
    // writable, which is not an acceptable cache ancestor.
    std::string pattern = (fs::absolute(argv[1]).parent_path() / "cache-read-XXXXXX").native();
    auto* raw = ::mkdtemp(pattern.data()); CHECK(raw);
    fs::path root(raw);
    struct Cleanup { fs::path p; ~Cleanup(){ fs::remove_all(p); } } cleanup{root};
    auto parent = root / "private"; fs::create_directory(parent); CHECK(::chmod(parent.c_str(), 0700) == 0);
    auto file = parent / "checkpoint";
    for (bool fallback : {false, true}) {
        struct Counts { int native{}, fallback{}; } counts;
        CacheReadProbe probe{fallback, [](CacheReadProbe::Step step, int fd, void* raw) {
            auto& c = *static_cast<Counts*>(raw);
            if (step == CacheReadProbe::Step::openat2_open) ++c.native;
            if (step == CacheReadProbe::Step::fallback_open) ++c.fallback;
            if (step == CacheReadProbe::Step::openat2_open || step == CacheReadProbe::Step::fallback_open)
                CHECK(::fcntl(fd, F_GETFD) & FD_CLOEXEC);
        }, &counts};
        auto read = [&](const fs::path& p, size_t limit = 100) { return read_cache_file(path(p), limit, probe); };
        auto expect = [&](const fs::path& p, CacheReadError e) { auto r = read(p); CHECK(!r && r.error() == e); };
        put(file); auto good = read(file); CHECK(good && good->size() == 10);
        expect(parent / "missing", CacheReadError::missing);
        auto small = read(file, 3); CHECK(!small && small.error() == CacheReadError::too_large);
        for (auto spelling : {u"relative", u"/", u"//bad", u"/tmp/../bad", u"/tmp/./bad", u"/tmp/"}) {
            auto result = read_cache_file(spelling, 100, probe); CHECK(!result && result.error() == CacheReadError::unsafe_location);
        }
        auto invalid = path(parent) + u"/" + char16_t(0xd800); CHECK(!read_cache_file(invalid, 100, probe));
        CHECK(::chmod(parent.c_str(), 0755) == 0); expect(file, CacheReadError::unsafe_location);
        CHECK(::chmod(parent.c_str(), 0700) == 0);
        auto writable = root / "writable"; fs::create_directory(writable); CHECK(::chmod(writable.c_str(), 0777) == 0);
        fs::create_directory(writable / "nested"); CHECK(::chmod((writable / "nested").c_str(), 0700) == 0);
        put(writable / "nested/cache"); expect(writable / "nested/cache", CacheReadError::unsafe_location); fs::remove_all(writable);
        CHECK(::chmod(file.c_str(), 0640) == 0); expect(file, CacheReadError::unsafe_location); CHECK(::chmod(file.c_str(), 0600) == 0);
        fs::create_hard_link(file, parent / "hard"); expect(file, CacheReadError::unsafe_location); fs::remove(parent / "hard");
        fs::create_symlink(file, parent / "link"); expect(parent / "link", CacheReadError::unsafe_location); fs::remove(parent / "link");
        fs::create_directory_symlink(parent, root / "alias"); expect(root / "alias/checkpoint", CacheReadError::unsafe_location); fs::remove(root / "alias");
        CHECK(::mkfifo((parent / "fifo").c_str(), 0600) == 0); expect(parent / "fifo", CacheReadError::unsafe_location); fs::remove(parent / "fifo");
        int socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); CHECK(socket >= 0);
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        int directory = ::open(parent.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC); CHECK(directory >= 0);
        auto socket_path = "/proc/self/fd/" + std::to_string(directory) + "/socket";
        CHECK(socket_path.size() < sizeof(address.sun_path));
        socket_path.copy(address.sun_path, socket_path.size());
        CHECK(::bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
        expect(parent / "socket", CacheReadError::unsafe_location);
        ::close(directory); ::close(socket); fs::remove(parent / "socket");
        expect(parent, CacheReadError::unsafe_location);
        auto odd = parent / std::string("raw-\xff\\name"); put(odd); CHECK(read(odd)); fs::remove(odd);
        for (int kind : {0, 1, 3}) {
            put(file); Mutation m{file, parent, root / "outside", kind}; put(m.other, "SECRET");
            auto result = read_cache_file(path(file), 100, {fallback, mutate, &m});
            CHECK(m.done && !result && result.error() == (kind == 3 ? CacheReadError::unsafe_location : CacheReadError::invalid));
            fs::remove(file); fs::remove(m.other);
        }
        put(file); Mutation m{file, parent, root / "moved", 2};
        auto pinned = read_cache_file(path(file), 100, {fallback, mutate, &m});
        CHECK(m.done && pinned && pinned->size() == 10);
        fs::remove_all(parent); fs::rename(m.other, parent);
        Mutation replace{file, parent, root / "new", 4};
        auto old = read_cache_file(path(file), 100, {fallback, mutate, &replace});
        CHECK(replace.done && old && old->size() == 10); put(file);
        CHECK(::truncate(file.c_str(), ffssw::cache::checkpoint_limit + 1) == 0);
        auto clamped = read(file, std::numeric_limits<size_t>::max());
        CHECK(!clamped && clamped.error() == CacheReadError::too_large); put(file);
        struct stat st{}; CHECK(::stat(file.c_str(), &st) == 0);
        CHECK(private_cache_metadata(st, ::geteuid(), false));
        CHECK(!private_cache_metadata(st, ::geteuid() + 1, false));
        auto descriptors = [] { return std::distance(fs::directory_iterator("/proc/self/fd"), fs::directory_iterator{}); };
        auto count = descriptors(); bool caught = false;
        try {
            (void)read_cache_file(path(file), 100, {fallback, [](CacheReadProbe::Step step, int, void*) {
                if (step == CacheReadProbe::Step::openat2_open || step == CacheReadProbe::Step::fallback_open) throw 1;
            }});
        } catch (int) { caught = true; }
        CHECK(caught && count == descriptors());
        put(file, std::string(2 * 1024 * 1024 + 17, 'x'));
        auto large = read(file, 3 * 1024 * 1024); CHECK(large && large->size() == 2 * 1024 * 1024 + 17);
        put(file);
        CHECK(counts.native + counts.fallback > 0);
        if (fallback) CHECK(counts.native == 0 && counts.fallback > 0);
        std::cout << (fallback ? "component fallback" : "native openat2 when supported")
                  << ": openat2=" << counts.native << " fallback=" << counts.fallback
                  << "; permissions, owner metadata, symlinks, swaps, hard links, FIFO, byte names, bounds, chunked reads, truncation/growth passed\n";
    }
}
