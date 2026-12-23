#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
namespace fs=std::filesystem;
#define CHECK(x) do{if(!(x)){std::cerr<<__LINE__<<": " #x "\n";std::exit(1);}}while(false)
std::vector<char> bytes(const fs::path& path) {std::ifstream in(path,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
pid_t launch(const std::string& executable,const char* mode,const fs::path& root,const fs::path& cache,
    const char* rebuilt="0",const char* post="0",bool fallback=false,int barrier=-1) {
    pid_t pid=fork();CHECK(pid>=0);
    if(!pid) {
        if(fallback)CHECK(setenv("FFSSW_RESTART_NO_WATCHES","1",1)==0);else unsetenv("FFSSW_RESTART_NO_WATCHES");
        if(barrier>=0)CHECK(setenv("FFSSW_RESTART_BARRIER_FD",std::to_string(barrier).c_str(),1)==0);else unsetenv("FFSSW_RESTART_BARRIER_FD");
        execl(executable.c_str(),executable.c_str(),mode,root.c_str(),cache.c_str(),rebuilt,post,static_cast<char*>(nullptr));_exit(90);
    }
    return pid;
}
void finish(pid_t pid) {int status{};CHECK(waitpid(pid,&status,0)==pid);CHECK(WIFEXITED(status) && WEXITSTATUS(status)==0);}
int main(int argc,char** argv) {
    CHECK(argc==3);std::string executable=argv[2];
    auto scratch=fs::absolute(fs::path(argv[1])/("restart-"+std::to_string(getpid()))).lexically_normal();
    CHECK(fs::create_directory(scratch));CHECK(chmod(scratch.c_str(),0700)==0);
    struct Cleanup{fs::path p;~Cleanup(){fs::remove_all(p);}} cleanup{scratch};
    auto root=scratch/"tree",cache=scratch/"cache";fs::create_directories(root/"dir/nested");
    // Nontrivial catalogue makes allocation peaks and repeated directory work
    // observable while keeping the fixture bounded and independent of timing.
    for(unsigned i=0;i<600;++i)std::ofstream(root/"dir/nested"/("leaf-"+std::to_string(i))).put('x');
    fs::create_hard_link(root/"dir/nested/leaf-0",root/"alias");fs::create_symlink("dir/nested",root/"link");
    finish(launch(executable,"save",root,cache));
    finish(launch(executable,"restore",root,cache));
    finish(launch(executable,"restore",root,cache,"0","1"));
    finish(launch(executable,"restore",root,cache,"1"));
    finish(launch(executable,"save",root,cache));
    finish(launch(executable,"restore",root,cache,"0","1",true));
    fs::rename(root/"alias",root/"renamed");fs::remove(root/"dir/nested/leaf-1");
    fs::create_hard_link(root/"dir/nested/leaf-0",root/"offline-link");std::ofstream(root/"offline-create").put('x');
    finish(launch(executable,"restore",root,cache,"1","0",true));
    finish(launch(executable,"save",root,cache));
    fs::rename(root,scratch/"renamed-root");root=scratch/"renamed-root";
    finish(launch(executable,"restore",root,cache));
    auto original=bytes(cache);CHECK(!original.empty());std::ofstream(root/"interrupted").put('x');
    int channel[2];CHECK(pipe(channel)==0);pid_t interrupted=launch(executable,"save",root,cache,"0","0",false,channel[1]);
    close(channel[1]);pollfd pending{channel[0],POLLIN,0};
    int observed=poll(&pending,1,10000);char marker{};bool at_barrier=observed==1 && read(channel[0],&marker,1)==1 && marker=='F';
    // Always kill and reap the owned process, even on a failed barrier check.
    CHECK(kill(interrupted,SIGKILL)==0);int status{};CHECK(waitpid(interrupted,&status,0)==interrupted);close(channel[0]);
    CHECK(at_barrier && WIFSIGNALED(status) && WTERMSIG(status)==SIGKILL);CHECK(bytes(cache)==original);
    std::cout<<"interrupted_process="<<interrupted<<" barrier=regular_file_fsync old_checkpoint_bytes="<<original.size()<<" unchanged=1\n";
    finish(launch(executable,"restore",root,cache,"1"));
    finish(launch(executable,"save",root,cache));finish(launch(executable,"restore",root,cache));
    fs::create_directory(scratch/"foreign");std::ofstream(scratch/"foreign/other").put('x');
    finish(launch(executable,"restore",scratch/"foreign",cache,"1"));
    fs::remove(cache);finish(launch(executable,"restore",root,cache,"1"));
    std::cout<<"linux_restart: fresh exec/descriptors, unchanged/mutated native+polling, root rename, post-restore edits, interrupted pre-rename save and foreign/missing cache passed\n";
}
