#include "linux/watch_source.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <array>
namespace fs=std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do { if(!(x)){std::cerr<<__LINE__<<": " #x "\n";return 1;} }while(false)
struct Events : WatchEvents {
    WatchHints pending{{},false,{},true};
    bool gap{},available{true};
    std::function<void()> after;
    int drains{},resets{},adds{};
    void stop() override {}
    bool reset() override {++resets;gap=false;pending={{},false,{},true};return available;}
    bool add(int) override {++adds;return true;}
    std::expected<bool,ffssw_status> drain() override {auto h=changes();if(!h)return std::unexpected(h.error());return h->reconcile||!h->dirty.empty();}
    std::expected<WatchHints,ffssw_status> changes() override {
        ++drains;if(gap)return std::unexpected(FFSSW_REBUILD_REQUIRED);
        auto h=std::exchange(pending,{{},false,{},true});if(after)after();return h;
    }
};
static bool contains(const Snapshot& s,std::u16string_view name){for(EntryId i=1;i<s.entries().size();++i)if(s.name(i)==name)return true;return false;}
struct ReturnGate : Source {
    std::unique_ptr<Source> inner;
    bool returned{};
    SourceCapabilities capabilities() const noexcept override {return inner->capabilities();}
    std::expected<SourceSnapshot,ffssw_status> scan(ScanCancellation cancel) override {
        returned=false;auto result=inner->scan(cancel);returned=result.has_value();return result;
    }
    std::expected<SourceChanges,ffssw_status> changes(const SourceSnapshot& before,ScanCancellation cancel) override {
        returned=false;auto result=inner->changes(before,cancel);returned=result.has_value();return result;
    }
    static int cancel(void* p){return static_cast<ReturnGate*>(p)->returned;}
};
struct Cancel {bool armed{};static int check(void* p){return static_cast<Cancel*>(p)->armed;}};
int main(int argc,char**argv){
    CHECK(argc==2);std::string path=std::string(argv[1])+"/commit-XXXXXX";CHECK(mkdtemp(path.data()));
    struct Cleanup{fs::path p;~Cleanup(){fs::remove_all(p);}}cleanup{path};
    fs::create_directories(path+"/a/quiet");
    int root=open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);CHECK(root>=0);
    struct Close{int fd;~Close(){close(fd);}}close_root{root};
    auto events=std::make_unique<Events>();auto* io=events.get();
    Cancel cancellation;
    bool fail_alloc{}, fail_stage{}, failed_stage{};
    WalkOptions options;options.directory=[&](int,const auto&,bool){if(fail_alloc)throw std::bad_alloc();};
    auto source=make_watch_source(root,options,std::move(events),[]()->std::expected<std::string,ffssw_status>{return "stable";},[&]{if(fail_stage){fail_stage=false;failed_stage=true;throw std::bad_alloc();}});CHECK(source);
    auto initial=(*source)->scan({});CHECK(initial);
    std::array<uint64_t,3> initial_receipt{};CHECK(initial->token.size()>=sizeof(initial_receipt));
    std::memcpy(initial_receipt.data(),initial->token.data(),sizeof(initial_receipt));
    CHECK(initial_receipt[0] && initial_receipt[1] && initial_receipt[0]!=initial_receipt[1]);
    auto index=std::make_unique<ffssw_index>(initial->snapshot);
    index->token=initial->token;
    auto gate=std::make_unique<ReturnGate>();auto* returned=gate.get();gate->inner=std::move(*source);index->source=std::move(gate);
    auto pinned=initial->snapshot;
    ffssw_query* old_query{};CHECK(ffssw_query_create(index.get(),nullptr,0,FFSSW_MATCH_EXACT,&old_query)==FFSSW_OK);
    std::unique_ptr<ffssw_query,decltype(&ffssw_query_release)> query_owner(old_query,ffssw_query_release);
    auto edit=[&](std::string name){
        std::ofstream(path+"/"+name).put('x');
        struct stat parent{};auto selected=fs::path(path)/fs::path(name).parent_path();
        if(stat(selected.c_str(),&parent))std::abort();
        io->pending.dirty.insert({static_cast<uint64_t>(parent.st_dev),static_cast<uint64_t>(parent.st_ino)});
    };
    // Initial receipt is installed but has never been acknowledged by changes.
    // Throw per instance just before staging, after rebuild drained and scanned.
    edit("a/quiet/pre-stage");
    fail_stage=true;
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OUT_OF_MEMORY);
    CHECK(failed_stage && index->token==initial->token);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    CHECK(contains(*index->snapshot,u"pre-stage"));
    CHECK(!contains(*pinned,u"pre-stage"));
    edit("a/quiet/after-drain");io->after=[&]{cancellation.armed=true;};
    CHECK(index->refresh(false,Cancel::check,&cancellation)==FFSSW_CANCELLED);
    io->after={};cancellation.armed=false;
    CHECK(!contains(*index->snapshot,u"after-drain"));
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    CHECK(contains(*index->snapshot,u"after-drain"));
    // Force final core cancellation after Source::changes has returned.
    auto no_op_token=index->token;
    ffssw_generation no_op_before{},no_op_after{};
    CHECK(ffssw_get_generation(index.get(),&no_op_before)==FFSSW_OK);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    CHECK(ffssw_get_generation(index.get(),&no_op_after)==FFSSW_OK);
    CHECK(index->token!=no_op_token && no_op_after.generation==no_op_before.generation+1);
    auto previous=index->token;
    returned->returned=false;CHECK(index->refresh(false,ReturnGate::cancel,returned)==FFSSW_CANCELLED);CHECK(returned->returned && index->token==previous);
    edit("a/quiet/after-final");CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);CHECK(contains(*index->snapshot,u"after-final"));
    fail_alloc=true;edit("a/quiet/allocation");CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OUT_OF_MEMORY);fail_alloc=false;
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);CHECK(contains(*index->snapshot,u"allocation"));
    // An edit arriving after drain remains queued for the next refresh.
    bool second{};io->after=[&]{if(!second){second=true;edit("a/quiet/second-edit");}};
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);io->after={};
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);CHECK(contains(*index->snapshot,u"second-edit"));
    // Overflow queued after a cancelled refresh wins over forced reconciliation.
    io->after=[&]{cancellation.armed=true;};CHECK(index->refresh(false,Cancel::check,&cancellation)==FFSSW_CANCELLED);
    io->after={};cancellation.armed=false;io->gap=true;
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_REBUILD_REQUIRED);
    auto gap_token=index->token;
    cancellation.armed=true;CHECK(index->refresh(true,Cancel::check,&cancellation)==FFSSW_CANCELLED);cancellation.armed=false;
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_REBUILD_REQUIRED);CHECK(index->token==gap_token);
    // Rebuild can return a candidate but core cancellation still cannot clear gap.
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OK);
    io->gap=true;CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_REBUILD_REQUIRED);
    returned->returned=false;
    CHECK(index->refresh(true,ReturnGate::cancel,returned)==FFSSW_CANCELLED);CHECK(returned->returned);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_REBUILD_REQUIRED);
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OK);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    // Overflow first observed inside rebuild must survive its final rollback.
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OK);
    io->gap=true;
    returned->returned=false;
    CHECK(index->refresh(true,ReturnGate::cancel,returned)==FFSSW_CANCELLED);CHECK(returned->returned);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_REBUILD_REQUIRED);
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OK);
    // Several returned rebuild candidates can be rolled back before any token
    // confirmation; an older installed receipt still forces safe reconciliation.
    CHECK(index->refresh(true,nullptr,nullptr)==FFSSW_OK);
    auto old_rebuild_token=index->token;
    for(int i=0;i<3;++i){returned->returned=false;CHECK(index->refresh(true,ReturnGate::cancel,returned)==FFSSW_CANCELLED);CHECK(returned->returned);}
    CHECK(index->token==old_rebuild_token);CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    // Repeated bounded rollback schedules preserve old snapshots and unique tokens.
    for(int i=0;i<32;++i){
        auto token=index->token;edit("a/quiet/cycle-"+std::to_string(i));
        io->after=[&]{cancellation.armed=true;};CHECK(index->refresh(false,Cancel::check,&cancellation)==FFSSW_CANCELLED);
        io->after={};cancellation.armed=false;CHECK(index->token==token);
        CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);CHECK(index->token!=token);
        auto cycle=std::u16string(u"cycle-");for(char c:std::to_string(i))cycle+=static_cast<char16_t>(c);
        CHECK(contains(*index->snapshot,cycle));
    }
    CHECK(!contains(*pinned,u"cycle-0"));
    // Foreign and never-issued receipts are rejected without mutating state.
    SourceSnapshot foreign{index->snapshot,0,index->token};
    foreign.token[0] ^= std::byte{1};
    CHECK(!index->source->changes(foreign,{}));
    auto never=index->token; auto impossible=std::numeric_limits<std::uint64_t>::max();
    std::memcpy(never.data()+16,&impossible,sizeof(impossible));
    CHECK(!index->source->changes({index->snapshot,0,never},{}));
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_OK);
    // Unavailable event coverage remains a polling source with unique receipts.
    auto unavailable=std::make_unique<Events>();unavailable->available=false;
    auto polling=make_watch_source(root,{},std::move(unavailable),[]()->std::expected<std::string,ffssw_status>{return "stable";});CHECK(polling);
    auto polled=(*polling)->scan({});CHECK(polled);
    auto polled_next=(*polling)->changes(*polled,{});CHECK(polled_next && polled_next->next.token!=polled->token);
    CHECK(index->shutdown()==FFSSW_OK);
    CHECK(index->refresh(false,nullptr,nullptr)==FFSSW_SHUTDOWN);
    std::size_t old_count{};
    for(;;){ffssw_entry_id id{};std::size_t written{};CHECK(ffssw_query_next(old_query,&id,1,&written)==FFSSW_OK);if(!written)break;++old_count;}
    CHECK(old_count==pinned->searchable_entries().size());
    std::cout<<"linux_delta_commit PASS: after-drain/final cancellation, allocation, second edit, no-op unique tokens, overflow-before-retry, cancelled gap rebuild, 32 rollback schedules, pinned snapshot, shutdown\n";
}
