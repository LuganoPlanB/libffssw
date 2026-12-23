#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
/* Linked only by the dedicated restart client, never by libffssw. */
static uint64_t listings, reads, watches, fallbacks, barriers;
void restart_metrics_reset(void) { listings=reads=watches=fallbacks=barriers=0; }
void restart_metrics(uint64_t* out) {
    out[0]=listings;out[1]=reads;out[2]=watches;out[3]=fallbacks;out[4]=barriers;
}
DIR* fdopendir(int fd) {
    DIR* (*real_call)(int)=dlsym(RTLD_NEXT,"fdopendir");
    ++listings;return real_call(fd);
}
struct dirent* readdir(DIR* dir) {
    struct dirent* (*real_call)(DIR*)=dlsym(RTLD_NEXT,"readdir");
    ++reads;return real_call(dir);
}
int inotify_init1(int flags) {
    ++watches;
    if(getenv("FFSSW_RESTART_NO_WATCHES")){++fallbacks;errno=ENOSYS;return -1;}
    int (*real_call)(int)=dlsym(RTLD_NEXT,"inotify_init1");return real_call(flags);
}
int fsync(int fd) {
    const char* channel=getenv("FFSSW_RESTART_BARRIER_FD");struct stat st;
    if(channel && fstat(fd,&st)==0 && S_ISREG(st.st_mode)) {
        ++barriers;int pipe_fd=atoi(channel);char signal='F';
        if(write(pipe_fd,&signal,1)!=1)_exit(91);
        raise(SIGSTOP);_exit(92);
    }
    int (*real_call)(int)=dlsym(RTLD_NEXT,"fsync");return real_call(fd);
}
