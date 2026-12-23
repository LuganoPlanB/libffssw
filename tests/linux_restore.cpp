#include "linux/watch_source.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <array>
#include <fcntl.h>
#include <unistd.h>
namespace fs=std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if(!(x)){std::cerr<<__LINE__<<": " #x "\n";return 1;} }while(false)
std::set<std::u16string> paths(const Snapshot& snapshot) {
    std::set<std::u16string> result;
    for(auto id:snapshot.ordered_ids()) {
        std::u16string path(snapshot.name(id));
        for(auto parent=snapshot.entries()[id].parent;parent;parent=snapshot.entries()[parent].parent)
            path=std::u16string(snapshot.name(parent))+u"/"+path;
        result.insert(std::move(path));
    }
    return result;
}
struct NoEvents:WatchEvents {
    void stop() override {} bool reset() override { return false; }
    bool add(int) override { return false; }
    std::expected<bool,ffssw_status> drain() override { return false; }
};
struct LateLoss:WatchEvents {
    int added{}; fs::path mutation;
    explicit LateLoss(fs::path p):mutation(std::move(p)){}
    void stop() override {} bool reset() override { return true; }
    bool add(int) override {
        if(++added==2) {std::ofstream(mutation).put('x');return false;} return true;
    }
    std::expected<bool,ffssw_status> drain() override { return false; }
};
struct FakeSubvolume:DirectoryProbe {
    std::uint64_t id{100};
    bool unique{};
    std::expected<long,int> filesystem(int) override {return 0x9123683e;}
    std::expected<StatxFields,int> extended(int fd) override {auto fields=native_directory_probe().extended(fd);if(fields)fields->subvolume.reset();return fields;}
    std::expected<std::uint32_t,int> flags(int) override {return std::unexpected(EOPNOTSUPP);}
    std::expected<std::uint64_t,int> subvolume(int fd) override {struct stat st{};if(unique && fstat(fd,&st)==0)return st.st_ino;return id;}
};
int main(int argc,char** argv) {
    CHECK(argc==2);
    auto scratch=fs::absolute(fs::path(argv[1])/ ("restore-"+std::to_string(getpid()))).lexically_normal();
    CHECK(fs::create_directory(scratch)); CHECK(chmod(scratch.c_str(),0700)==0);
    struct Cleanup {fs::path p;~Cleanup(){fs::remove_all(p);}} cleanup{scratch};
    auto root=scratch/"tree", file=scratch/"cache";
    fs::create_directory(root);fs::create_directory(root/"dir");
    std::ofstream(root/"dir/leaf").put('x');fs::create_hard_link(root/"dir/leaf",root/"alias");
    fs::create_symlink("dir/leaf",root/"link");
    int fd=open(root.c_str(),O_PATH|O_DIRECTORY|O_CLOEXEC); CHECK(fd>=0);
    struct Close {int fd;~Close(){close(fd);}} close_root{fd};
    auto live=make_live_index(fd,{});CHECK(live);
    CHECK(save_checkpoint(**live,file.u16string())==FFSSW_OK);live->reset();
    RestoreCounters warm;
    auto restored=restore_live_index(fd,file.u16string(),{},&warm);CHECK(restored && !restored->rebuilt);
    CHECK(warm.directory_reads==2 && !warm.catalogue_builds && warm.cache_hits==1);
    CHECK(restored->index->source && restored->index->generation.state==FFSSW_GENERATION_FRESH);
    auto original=paths(*restored->index->snapshot);
    // Namespace evidence follows the root prefix, never transient receipts.
    auto bytes=read_cache_file(file.u16string());CHECK(bytes);
    auto binding=checkpoint_root(fd);CHECK(binding);
    auto decoded=decode_checkpoint(*bytes,*binding);CHECK(decoded && decoded->token[8]==std::byte{2});
    auto table=decode_namespaces(std::span(decoded->token).subspan(72));CHECK(table && table->size()==1);
    std::ofstream(root/"after").put('x');
    CHECK(ffssw_refresh(restored->index.get(),nullptr,nullptr)==FFSSW_OK);
    CHECK(paths(*restored->index->snapshot).contains(u"after"));
    restored->index.reset();fs::remove(root/"after");
    RestoreCounters polling;
    restored=restore_live_index(fd,file.u16string(),{},&polling,{},std::make_unique<NoEvents>());
    CHECK(restored && !restored->rebuilt && polling.cache_hits==1 && !polling.catalogue_builds && polling.directory_reads==2);
    CHECK(paths(*restored->index->snapshot)==original);restored->index.reset();
    // Offline create/delete/rename/link all require a cold catalogue.
    RestoreCounters cold_last;
    for(int mutation=0;mutation<4;++mutation) {
        live=make_live_index(fd,{});CHECK(live);CHECK(save_checkpoint(**live,file.u16string())==FFSSW_OK);live->reset();
        if(mutation==0) std::ofstream(root/"offline").put('x');
        if(mutation==1) fs::remove(root/"offline");
        if(mutation==2) fs::rename(root/"alias",root/"renamed");
        if(mutation==3) fs::create_hard_link(root/"dir/leaf",root/"hard");
        RestoreCounters cold;
        restored=restore_live_index(fd,file.u16string(),{},&cold);CHECK(restored && restored->rebuilt);
        CHECK(!cold.cache_hits && cold.catalogue_builds>=1 && cold.directory_reads>=2);
        cold_last=cold;
        TreeSource clean(fcntl(fd,F_DUPFD_CLOEXEC,0));auto scanned=clean.scan({});CHECK(scanned);
        CHECK(paths(*scanned->snapshot)==paths(*restored->index->snapshot));restored->index.reset();
    }
    auto save=[&] {auto current=make_live_index(fd,{});return current && save_checkpoint(**current,file.u16string())==FFSSW_OK;};
    CHECK(save());
    // Renaming the selected root preserves descriptor-selected identity.
    fs::rename(root,scratch/"renamed-tree");root=scratch/"renamed-tree";
    restored=restore_live_index(fd,file.u16string());CHECK(restored && !restored->rebuilt);restored->index.reset();
    // Events during validation invalidate that attempt and force cold recovery.
    bool edited=false;WalkOptions raced;
    raced.listing=[&](int directory) {struct stat st{};fstat(directory,&st);struct stat child{};stat((root/"dir").c_str(),&child);
        if(!edited && st.st_ino==child.st_ino){edited=true;std::ofstream(root/"raced").put('x');}};
    RestoreCounters race;
    restored=restore_live_index(fd,file.u16string(),{},&race,raced);CHECK(edited && restored && restored->rebuilt && !race.cache_hits);
    CHECK(paths(*restored->index->snapshot).contains(u"raced"));restored->index.reset();CHECK(save());
    // A watch loss after an earlier listing must not accept that old listing.
    restored=restore_live_index(fd,file.u16string(),{},nullptr,{},std::make_unique<LateLoss>(root/"late"));
    CHECK(restored && restored->rebuilt && paths(*restored->index->snapshot).contains(u"late"));restored->index.reset();CHECK(save());
    // Permission loss is rechecked and successful partial ownership is explicit.
    CHECK(chmod((root/"dir").c_str(),0)==0);
    restored=restore_live_index(fd,file.u16string());CHECK(restored && restored->rebuilt && restored->index->generation.skipped>0);
    CHECK(!paths(*restored->index->snapshot).contains(u"dir/leaf"));restored->index.reset();
    { auto text=file.u16string();ffssw_index* partial{};uint32_t rebuilt{};
      CHECK(ffssw_restore_volume(ffssw_root_directory_fd(fd),reinterpret_cast<const uint16_t*>(text.data()),text.size(),nullptr,nullptr,&partial,&rebuilt)==FFSSW_PARTIAL);
      CHECK(partial && rebuilt==1);ffssw_index_release(partial); }
    CHECK(chmod((root/"dir").c_str(),0700)==0);CHECK(save());
    // Simulated changed Btrfs subvolume cannot match the saved namespace.
    FakeSubvolume fake;WalkOptions simulated;simulated.probe=&fake;
    live=make_live_index(fd,{},simulated);CHECK(live);CHECK(save_checkpoint(**live,file.u16string())==FFSSW_OK);live->reset();
    ++fake.id;restored=restore_live_index(fd,file.u16string(),{},nullptr,simulated);CHECK(restored && restored->rebuilt);restored->index.reset();CHECK(save());
    // Unknown probes disable reuse but preserve complete cold operation.
    WalkOptions unknown;unknown.optional_probes=false;
    restored=restore_live_index(fd,file.u16string(),{},nullptr,unknown);CHECK(restored && restored->rebuilt);restored->index.reset();
    // Bounded namespace receipt: excess evidence emits a cold-only marker,
    // preserving both refresh and explicit save on large namespace sets.
    fs::create_directory(scratch/"many");for(unsigned i=0;i<checkpoint_namespace_limit+3;++i)fs::create_directory(scratch/"many"/std::to_string(i));
    int many=open((scratch/"many").c_str(),O_RDONLY|O_DIRECTORY);CHECK(many>=0);fake.unique=true;
    live=make_live_index(many,{},simulated);CHECK(live);CHECK((*live)->token.size()==24+8+48);
    CHECK(ffssw_refresh(live->get(),nullptr,nullptr)==FFSSW_OK && (*live)->token.size()==24+8+48);
    CHECK(save_checkpoint(**live,(scratch/"many-cache").u16string())==FFSSW_OK);live->reset();
    restored=restore_live_index(many,(scratch/"many-cache").u16string(),{},nullptr,simulated);CHECK(restored && restored->rebuilt);restored->index.reset();close(many);fake.unique=false;
    { CheckpointNamespace known{1,0xef53,0,2,10,0};
      CHECK(!decode_namespaces(encode_namespaces(std::array{known,known})));
      auto oversized=std::vector<std::byte>(8+(checkpoint_namespace_limit+1)*48);
      CHECK(!decode_namespaces(oversized)); }
    // Cancellation after watches/listing startup must not publish or fall back.
    bool stopping=false;WalkOptions cancelled;
    cancelled.listing=[&](int){stopping=true;};RestoreCounters cancelled_counts;
    auto aborted=restore_live_index(fd,file.u16string(),{[](void* p){return *static_cast<bool*>(p)?1:0;},&stopping},&cancelled_counts,cancelled);
    CHECK(!aborted && aborted.error()==FFSSW_CANCELLED && stopping && !cancelled_counts.cache_hits && !cancelled_counts.catalogue_builds);
    // Identical inode metadata under a changed name must not hide an edit.
    auto inode_file=root/"reused";std::ofstream(inode_file).put('x');CHECK(save());
    struct stat before{},after{};CHECK(stat(inode_file.c_str(),&before)==0);
    fs::rename(inode_file,root/"other-name");CHECK(stat((root/"other-name").c_str(),&after)==0);
    CHECK(before.st_dev==after.st_dev && before.st_ino==after.st_ino);
    restored=restore_live_index(fd,file.u16string());CHECK(restored && restored->rebuilt);restored->index.reset();
    CHECK(save());
    int pinned=open((root/"other-name").c_str(),O_PATH|O_CLOEXEC);CHECK(pinned>=0);
    fs::remove(root/"other-name");std::ofstream(root/"other-name").put('y');
    CHECK(fstat(pinned,&before)==0 && stat((root/"other-name").c_str(),&after)==0);
    CHECK(before.st_dev==after.st_dev && before.st_ino!=after.st_ino);close(pinned);
    restored=restore_live_index(fd,file.u16string());CHECK(restored && restored->rebuilt);restored->index.reset();
    CHECK(save());bytes=read_cache_file(file.u16string());CHECK(bytes);
    for(int kind=0;kind<4;++kind) {
        auto damaged=*bytes;
        if(kind==0) fs::remove(file);
        if(kind==1){damaged[0]^=std::byte{1};CHECK(write_cache_file(file.u16string(),damaged));}
        if(kind==2){CHECK(truncate(file.c_str(),cache::checkpoint_limit+1)==0);}
        if(kind==3){fs::create_directory(scratch/"foreign");int foreign=open((scratch/"foreign").c_str(),O_RDONLY|O_DIRECTORY);CHECK(foreign>=0);
            CHECK(write_cache_file(file.u16string(),*bytes));auto different=restore_live_index(foreign,file.u16string());close(foreign);CHECK(different && different->rebuilt);continue;}
        restored=restore_live_index(fd,file.u16string());CHECK(restored && restored->rebuilt);restored->index.reset();
    }
    CHECK(write_cache_file(file.u16string(),*bytes));
    // Legacy Linux root-only metadata is readable but never a warm hit.
    decoded=decode_checkpoint(*bytes,*binding);CHECK(decoded);
    auto legacy=encode_checkpoint(decoded->snapshot,*binding,decoded->skipped);
    CHECK(write_cache_file(file.u16string(),legacy));
    restored=restore_live_index(fd,file.u16string());CHECK(restored && restored->rebuilt);restored->index.reset();
    CHECK(save());
    auto text=file.u16string();ffssw_index* out=reinterpret_cast<ffssw_index*>(1);uint32_t rebuilt=9;
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(fd),reinterpret_cast<const uint16_t*>(text.data()),text.size(),
        [](void*){return 1;},nullptr,&out,&rebuilt)==FFSSW_CANCELLED && !out && !rebuilt);
    CHECK(chmod(scratch.c_str(),0755)==0);
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(fd),reinterpret_cast<const uint16_t*>(text.data()),text.size(),nullptr,nullptr,&out,&rebuilt)==FFSSW_ACCESS_DENIED && !out && !rebuilt);
    CHECK(chmod(scratch.c_str(),0700)==0);
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(fd),reinterpret_cast<const uint16_t*>(text.data()),text.size(),nullptr,nullptr,&out,&rebuilt)==FFSSW_OK && out && !rebuilt);
    ffssw_index_release(out);
    // Caller descriptor may be closed/reused by the first cancellation probe.
    int borrowed=dup(fd);CHECK(borrowed>=0);bool recycled=false;
    struct Recycle {int fd;bool* done;fs::path other;};Recycle recycle{borrowed,&recycled,scratch};
    restored=restore_live_index(borrowed,file.u16string(),{[](void* raw){auto& r=*static_cast<Recycle*>(raw);if(!*r.done){close(r.fd);int next=open(r.other.c_str(),O_RDONLY|O_DIRECTORY);if(next!=r.fd)std::abort();*r.done=true;}return 0;},&recycle});
    close(borrowed);CHECK(recycled && restored && !restored->rebuilt);
    std::cout<<"warm reads="<<warm.directory_reads<<" catalogue_builds="<<warm.catalogue_builds<<" hits="<<warm.cache_hits
        <<" polling reads="<<polling.directory_reads<<" builds="<<polling.catalogue_builds<<" hits="<<polling.cache_hits
        <<" cold reads="<<cold_last.directory_reads<<" builds="<<cold_last.catalogue_builds<<" hits="<<cold_last.cache_hits<<"\n";
}
