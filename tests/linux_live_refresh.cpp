#include "linux/source.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <set>
#include <fcntl.h>
#include <unistd.h>
namespace fs=std::filesystem;
using namespace ffssw;
using namespace ffssw::linux_fs;
#define CHECK(x) do {if(!(x)){std::cerr<<__LINE__<<": " #x "\n";return false;}}while(false)
using Index=std::unique_ptr<ffssw_index,decltype(&ffssw_index_release)>;
using Query=std::unique_ptr<ffssw_query,decltype(&ffssw_query_release)>;
static Query query(ffssw_index* index) {
    ffssw_query* q{};if(ffssw_query_create(index,nullptr,0,FFSSW_MATCH_EXACT,&q)!=FFSSW_OK)return {nullptr,ffssw_query_release};
    return {q,ffssw_query_release};
}
static bool names(ffssw_query* q,std::set<std::u16string>& result) {
    if(!q)return false;
    for(;;){ffssw_entry_id id{};size_t written{};if(ffssw_query_next(q,&id,1,&written)!=FFSSW_OK)return false;if(!written)return true;
        size_t required{};if(ffssw_path_copy(q,id,nullptr,0,&required)!=FFSSW_BUFFER_TOO_SMALL)return false;
        std::vector<uint16_t> path(required);if(ffssw_path_copy(q,id,path.data(),path.size(),&required)!=FFSSW_OK)return false;
        if(!result.emplace(path.begin(),path.end()-1).second)return false;
    }
}
static bool matches(ffssw_index* index,const fs::path& path) {
    auto text=path.u16string();ffssw_index* raw{};uint64_t skipped{};
    if(ffssw_open_folder(reinterpret_cast<const uint16_t*>(text.data()),text.size(),nullptr,nullptr,&raw,&skipped)!=FFSSW_OK)return false;
    Index folder(raw,ffssw_index_release);
    std::set<std::u16string> actual,expected;
    return !skipped && names(query(index).get(),actual) && names(query(raw).get(),expected) && actual==expected;
}
static size_t watches() {
    size_t count{};
    for(const auto& e:fs::directory_iterator("/proc/self/fdinfo")) {
        std::ifstream input(e.path());std::string line;
        while(std::getline(input,line))if(line.starts_with("inotify wd:"))++count;
    }
    return count;
}
static size_t descriptors(){size_t n{};for(const auto&e:fs::directory_iterator("/proc/self/fd")){(void)e;++n;}return n;}
static bool run(const fs::path& path,bool fallback,bool& native_covered) {
    fs::create_directories(path/"left/deep");fs::create_directories(path/"quiet/deep");
    std::ofstream(path/"quiet/deep/original").put('x');
    const auto fd_before=descriptors(),watch_before=watches();
    int root=open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);CHECK(root>=0);
    size_t reads{},registrations{};
    WalkOptions options;options.force_reconciliation=fallback;
    options.listing=[&](int){++reads;};options.directory=[&](int,const auto&,bool){++registrations;};
    auto made=make_live_index(root,{},options);CHECK(made);
    Index index(made->release(),ffssw_index_release);
    CHECK(close(root)==0); // source retains its independent private reference
    const auto startup_reads=reads;
    const auto watched=watches()-watch_before;
    if(fallback)CHECK(watched==0 && startup_reads==5);else native_covered=watched>0;
    auto old=query(index.get());CHECK(old);
    std::set<std::u16string> initial;CHECK(names(query(index.get()).get(),initial));
    auto refresh=[&]{auto s=ffssw_refresh(index.get(),nullptr,nullptr);if(s==FFSSW_REBUILD_REQUIRED)s=ffssw_rebuild(index.get(),nullptr,nullptr);return s==FFSSW_OK;};
    reads=0;CHECK(refresh());const auto noop_reads=reads;
    reads=0;std::ofstream(path/"left/deep/leaf").put('x');CHECK(refresh());const auto leaf_reads=reads;
    CHECK(matches(index.get(),path));
    reads=0;CHECK(ffssw_rebuild(index.get(),nullptr,nullptr)==FFSSW_OK);const auto rebuild_reads=reads;
    CHECK(matches(index.get(),path));
    if(watched && !fallback)CHECK(noop_reads==1 && leaf_reads==3 && rebuild_reads==5);
    if(fallback)CHECK(noop_reads==5 && leaf_reads==5 && rebuild_reads==5);
    // Real kernel event delivery follows completed filesystem operations; every
    // settled operation is immediately reconciled and compared with a new scan.
    std::ofstream(path/"root-file").put('x');CHECK(refresh() && matches(index.get(),path));
    fs::rename(path/"root-file",path/"left/moved");CHECK(refresh() && matches(index.get(),path));
    fs::create_hard_link(path/"left/moved",path/"quiet/link");CHECK(refresh() && matches(index.get(),path));
    fs::create_directories(path/"incoming/sub");std::ofstream(path/"incoming/sub/new").put('x');CHECK(refresh() && matches(index.get(),path));
    fs::rename(path/"incoming",path/"renamed");CHECK(refresh() && matches(index.get(),path));
    fs::remove_all(path/"renamed");CHECK(refresh() && matches(index.get(),path));
    std::ofstream(path/std::string("bad-\xff",5)).put('x');CHECK(refresh() && matches(index.get(),path));
    fs::remove(path/"left/moved");CHECK(refresh() && matches(index.get(),path));
    // Start the reader before issuing writes; it pins each query while the
    // single writer publishes candidates, with no sleeping synchronization.
    std::set<std::u16string> baseline;CHECK(names(query(index.get()).get(),baseline));
    std::atomic<bool> stop{},reader_ok{true};std::atomic<size_t> query_count{};std::promise<void> started;auto ready=started.get_future();
    auto reader=std::async(std::launch::async,[&]{bool announced{};while(!stop){std::set<std::u16string> result;if(!names(query(index.get()).get(),result) || result.size()<baseline.size() || result.size()>baseline.size()+32)reader_ok=false;
        if(reader_ok){auto expected=baseline;for(size_t i=0;i<result.size()-baseline.size();++i){std::u16string name=u"left/deep/concurrent-";for(char c:std::to_string(i))name+=static_cast<char16_t>(c);expected.insert(std::move(name));}if(result!=expected)reader_ok=false;}
        ++query_count;if(!announced){started.set_value();announced=true;}if(!reader_ok)break;}});
    ready.wait();bool writes=true;
    for(int i=0;i<32 && writes;++i){std::ofstream(path/"left/deep"/("concurrent-"+std::to_string(i))).put('x');writes=refresh();}
    stop=true;reader.get();CHECK(writes && reader_ok && query_count>0 && matches(index.get(),path));
    CHECK(ffssw_shutdown(index.get())==FFSSW_OK);
    std::set<std::u16string> retained;CHECK(names(old.get(),retained) && retained==initial);
    old.reset();index.reset();CHECK(descriptors()==fd_before && watches()==watch_before);
    std::cout<<(fallback?"forced fallback":"normal")<<" watches="<<watched<<" startup reads="<<startup_reads<<" no-op reads="<<noop_reads<<" leaf reads="<<leaf_reads<<" rebuild reads="<<rebuild_reads<<" registration calls="<<registrations<<" concurrent writes=32 queries="<<query_count<<" cleanup=PASS\n";
    if(!fallback && !watched)std::cout<<"native watch path SKIP: host coverage unavailable; polling verified\n";
    return true;
}
int main(int argc,char**argv){
    if(argc!=2)return 1;std::string pattern=std::string(argv[1])+"/live-refresh-XXXXXX";if(!mkdtemp(pattern.data()))return 1;
    struct Cleanup{fs::path p;~Cleanup(){fs::remove_all(p);}}cleanup{pattern};
    bool native_covered{},unused{};
    if(!run(fs::path(pattern)/"normal",false,native_covered)||!run(fs::path(pattern)/"fallback",true,unused))return 1;
    // Verify the ordinary ABI 2 open path selects a functioning live source.
    auto public_before=watches(),public_fds=descriptors();
    int root=open((fs::path(pattern)/"normal").c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(root<0)return 1;
    ffssw_index* raw{};uint64_t skipped{};ffssw_volume_cursor cursor{};
    auto status=ffssw_open_volume(ffssw_root_directory_fd(root),nullptr,nullptr,&raw,&skipped,&cursor);close(root);
    Index index(raw,ffssw_index_release);
    if(status!=FFSSW_OK||skipped||cursor.next_usn||!matches(raw,fs::path(pattern)/"normal"))return 1;
    auto public_watches=watches()-public_before;if(native_covered && public_watches!=5)return 1;
    std::ofstream(fs::path(pattern)/"normal/public-edit").put('x');
    if(ffssw_refresh(raw,nullptr,nullptr)!=FFSSW_OK||!matches(raw,fs::path(pattern)/"normal"))return 1;
    index.reset();if(watches()!=public_before || descriptors()!=public_fds)return 1;
    std::cout<<"public ABI 2 open/refresh/folder comparison PASS watches="<<public_watches<<" cleanup=PASS\n";
}
