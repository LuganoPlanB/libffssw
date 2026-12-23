#include "linux/source.h"
#include "linux/watch_source.h"
#include "linux/cache_file.h"
#include "cache/boundary.h"
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
namespace fs = std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while(false)
ffssw_status save(ffssw_index* index, const fs::path& path) {
    const auto text = path.u16string();
    auto result = ffssw_checkpoint(index, reinterpret_cast<const uint16_t*>(text.data()), text.size());
    if (result != FFSSW_OK) std::cerr << "save status " << result << " path " << path << '\n';
    return result;
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    auto scratch = fs::absolute(fs::path(argv[1]) / ("checkpoint-" + std::to_string(getpid()))).lexically_normal();
    CHECK(fs::create_directory(scratch)); CHECK(chmod(scratch.c_str(),0700) == 0);
    struct Cleanup { fs::path p; ~Cleanup(){ fs::remove_all(p); } } cleanup{scratch};
    fs::create_directory(scratch / "tree");
    fs::create_directory(scratch / "private"); CHECK(chmod((scratch / "private").c_str(),0700) == 0);
    auto root = scratch / "tree", file = scratch / "private/cache";
    std::ofstream(root / "old").put('x');
    int fd = open(root.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC); CHECK(fd >= 0);
    auto binding = checkpoint_root(fd); CHECK(binding);
    auto opened = make_live_index(fd, {}); close(fd); CHECK(opened);
    auto& index = **opened;
    CHECK(index.source->capabilities().resume);
    ffssw_query* pinned{};
    CHECK(ffssw_query_create(&index,nullptr,0,FFSSW_MATCH_EXACT,&pinned) == FFSSW_OK);
    CHECK(save(&index,file) == FFSSW_OK);
    auto bytes = read_cache_file(file.u16string()); CHECK(bytes);
    auto decoded = decode_checkpoint(*bytes,*binding); CHECK(decoded && !decoded->skipped);
    CHECK(decoded->snapshot.name(1) == u"old");
    // Hold the writer after snapshot capture. Refresh must finish while disk
    // I/O is blocked, and the saved file must retain the old generation.
    struct Gate { std::promise<void> entered; std::shared_future<void> release; bool unlocked{}; ffssw_index* index; };
    std::promise<void> release;
    Gate gate{{},release.get_future().share(),false,&index};
    CacheWriteProbe probe;
    probe.context = &gate;
    probe.visit = [](CacheWriteProbe::Step step,int,std::string_view,int,void* raw) {
        if (step != CacheWriteProbe::Step::created) return false;
        auto& gate = *static_cast<Gate*>(raw);
        gate.unlocked = gate.index->mutex.try_lock();
        if (gate.unlocked) gate.index->mutex.unlock();
        gate.entered.set_value(); gate.release.wait(); return false;
    };
    auto blocked = std::async(std::launch::async,[&] { return save_checkpoint(index,file.u16string(),cache::checkpoint_limit,probe); });
    auto entered = gate.entered.get_future();
    if (entered.wait_for(std::chrono::seconds(5)) != std::future_status::ready) { release.set_value(); blocked.wait(); CHECK(false); }
    std::ofstream(root / "new").put('x');
    auto refresh = std::async(std::launch::async,[&] { return ffssw_refresh(&index,nullptr,nullptr); });
    bool finished = refresh.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    release.set_value(); auto saved_status = blocked.get(); auto refreshed_status = refresh.get();
    CHECK(finished && gate.unlocked && saved_status == FFSSW_OK && refreshed_status == FFSSW_OK);
    bytes = read_cache_file(file.u16string()); CHECK(bytes);
    decoded = decode_checkpoint(*bytes,*binding); CHECK(decoded && decoded->snapshot.ordered_ids().size() == 1 && decoded->snapshot.name(1) == u"old");
    // Alternate entire published generations; each saved file must contain
    // exactly one immutable catalogue and the matching skipped count.
    auto writer = std::async(std::launch::async,[&] {
        for (int i=0;i<30;++i) {
            std::lock_guard lock(index.mutex);
            CatalogBuilder builder;
            (void)builder.add(root_id,{1,2,1},i%2 ? u"odd" : u"even",EntryKind::file);
            index.snapshot = std::make_shared<const Snapshot>(std::move(*std::move(builder).freeze()));
            index.generation.skipped = i%2 ? 7 : 2;
            ++index.generation.generation;
        }
    });
    for (int i=0;i<30;++i) {
        CHECK(save(&index,file) == FFSSW_OK);
        bytes = read_cache_file(file.u16string()); CHECK(bytes);
        decoded = decode_checkpoint(*bytes,*binding); CHECK(decoded);
        const auto name = decoded->snapshot.name(1);
        CHECK((!decoded->skipped && decoded->snapshot.ordered_ids().size() == 2) || (name == u"odd" && decoded->skipped == 7) || (name == u"even" && decoded->skipped == 2));
    }
    writer.get();
    ffssw_entry_id id{}; size_t written{};
    CHECK(ffssw_query_next(pinned,&id,1,&written) == FFSSW_OK && written == 1);
    uint16_t name[16]; size_t required{};
    CHECK(ffssw_name_copy(pinned,id,name,16,&required) == FFSSW_OK && required == 4 && name[0] == 'o' && name[1] == 'l' && name[2] == 'd' && !name[3]);
    ffssw_query_release(pinned);
    CHECK(ffssw_refresh(&index,nullptr,nullptr) == FFSSW_OK);
    CHECK(save(&index,file) == FFSSW_OK);
    // Real refresh concurrently with explicit saves.
    auto refreshing = std::async(std::launch::async,[&] {
        for (int i=0;i<15;++i) {
            std::ofstream(root / ("edit" + std::to_string(i))).put('x');
            if (ffssw_refresh(&index,nullptr,nullptr) != FFSSW_OK) return false;
        }
        return true;
    });
    for (int i=0;i<15;++i) {
        auto result = save(&index,file); CHECK(result == FFSSW_OK || result == FFSSW_STALE);
        bytes = read_cache_file(file.u16string()); CHECK(bytes && decode_checkpoint(*bytes,*binding));
    }
    CHECK(refreshing.get());
    CHECK(save(&index,scratch / "missing/cache") == FFSSW_IO_ERROR);
    CHECK(chmod((scratch / "private").c_str(),0755) == 0);
    CHECK(save(&index,file) == FFSSW_ACCESS_DENIED);
    CHECK(chmod((scratch / "private").c_str(),0700) == 0);
    for (auto state : {FFSSW_GENERATION_STALE,FFSSW_GENERATION_REBUILD_REQUIRED,FFSSW_GENERATION_SHUTDOWN}) {
        index.generation.state = state; CHECK(save(&index,file) == FFSSW_STALE);
    }
    index.generation.state = FFSSW_GENERATION_FRESH;
    auto token = index.token; index.token.clear(); CHECK(save(&index,file) == FFSSW_STALE); index.token = token;
    ffssw_index folder(index.snapshot); CHECK(save(&folder,file) == FFSSW_UNSUPPORTED);
    CHECK(ffssw_checkpoint(nullptr,nullptr,0) == FFSSW_INVALID_ARGUMENT);
    CHECK(ffssw_checkpoint(&index,nullptr,0) == FFSSW_INVALID_ARGUMENT);
    bytes = read_cache_file(file.u16string()); CHECK(bytes);
    CHECK(save_checkpoint(index,file.u16string(),1) == FFSSW_INVALID_ARGUMENT);
    auto unchanged = read_cache_file(file.u16string()); CHECK(unchanged && *unchanged == *bytes);
    probe.visit = [](CacheWriteProbe::Step step,int,std::string_view,int,void*) { return step == CacheWriteProbe::Step::write; };
    CHECK(save_checkpoint(index,file.u16string(),cache::checkpoint_limit,probe) == FFSSW_IO_ERROR);
    unchanged = read_cache_file(file.u16string()); CHECK(unchanged && *unchanged == *bytes);
    CHECK(save(&index,file) == FFSSW_OK);
    // A checkpoint within the selected root produces normal watch events;
    // the next publication includes the file, with no silent exclusion.
    CHECK(chmod(root.c_str(),0700) == 0);
    CHECK(save(&index,root / "inside") == FFSSW_OK);
    CHECK(ffssw_refresh(&index,nullptr,nullptr) == FFSSW_OK);
    bool found=false; for (auto n : index.snapshot->ordered_ids()) found |= index.snapshot->name(n) == u"inside";
    CHECK(found);
    CHECK(ffssw_shutdown(&index) == FFSSW_OK && save(&index,file) == FFSSW_STALE);
    std::cout << "linux_checkpoint: pinned, concurrent, partial, errors, bounds, O_PATH, self events passed\n";
}
