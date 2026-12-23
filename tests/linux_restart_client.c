#define _POSIX_C_SOURCE 200809L
#include "libffssw.h"
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
extern void restart_peak_begin(void);
extern void restart_peak_end(uint64_t*);
extern int restart_peak_selftest(void);
extern void restart_metrics_reset(void);
extern void restart_metrics(uint64_t*);
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%d: %s\n",__LINE__,#x);exit(1);}}while(0)
static uint16_t* spelling(const char* s) {
    size_t n=strlen(s);uint16_t* p=calloc(n+1,sizeof(*p));CHECK(p);
    for(size_t i=0;i<n;++i){CHECK((unsigned char)s[i]<128);p[i]=(unsigned char)s[i];}return p;
}
struct paths { uint16_t** values;size_t count; };
static int compare(const void* a,const void* b) {
    const uint16_t* x=*(const uint16_t* const*)a;const uint16_t* y=*(const uint16_t* const*)b;
    while(*x && *x==*y){++x;++y;}return (*x>*y)-(*x<*y);
}
static struct paths listing(ffssw_index* index) {
    struct paths result={0};ffssw_query* q=NULL;ffssw_entry_id id;size_t written,units;
    CHECK(ffssw_query_create(index,NULL,0,FFSSW_MATCH_EXACT,&q)==FFSSW_OK);
    for(;;) {
        CHECK(ffssw_query_next(q,&id,1,&written)==FFSSW_OK);if(!written)break;
        CHECK(ffssw_path_copy(q,id,NULL,0,&units)==FFSSW_BUFFER_TOO_SMALL);
        uint16_t* path=calloc(units,sizeof(*path));CHECK(path);
        CHECK(ffssw_path_copy(q,id,path,units,&units)==FFSSW_OK);
        result.values=realloc(result.values,(result.count+1)*sizeof(*result.values));CHECK(result.values);
        result.values[result.count++]=path;
    }
    ffssw_query_release(q);qsort(result.values,result.count,sizeof(*result.values),compare);return result;
}
static void discard(struct paths p){for(size_t i=0;i<p.count;++i)free(p.values[i]);free(p.values);}
static void compare_clean(ffssw_index* index,const uint16_t* root,size_t units) {
    ffssw_index* clean=NULL;uint64_t skipped;
    CHECK(ffssw_open_folder(root,units,NULL,NULL,&clean,&skipped)==FFSSW_OK && !skipped);
    struct paths current=listing(index),fresh=listing(clean);CHECK(current.count==fresh.count);
    for(size_t i=0;i<current.count;++i)CHECK(compare(&current.values[i],&fresh.values[i])==0);
    discard(current);discard(fresh);ffssw_index_release(clean);
}
int main(int argc,char** argv) {
    CHECK(argc==6);CHECK(restart_peak_selftest());
    const char* mode=argv[1];uint16_t* root=spelling(argv[2]);uint16_t* cache=spelling(argv[3]);
    int expected=atoi(argv[4]),post=atoi(argv[5]);int fd=open(argv[2],O_RDONLY|O_DIRECTORY|O_CLOEXEC);CHECK(fd>=0);
    uint32_t version=0,rebuilt=99;uint64_t skipped=99,peak[3],work[5];ffssw_index* index=NULL;ffssw_volume_cursor cursor;
    CHECK(ffssw_get_abi_version(&version)==FFSSW_OK && version==2);
    CHECK(ffssw_get_version() && !strcmp(ffssw_status_string(FFSSW_OK),"FFSSW_OK"));
    restart_metrics_reset();restart_peak_begin();
    if(!strcmp(mode,"save")) {
        CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd),NULL,NULL,&index,&skipped,&cursor)==FFSSW_OK && !skipped);
        CHECK(!cursor.volume_serial && !cursor.journal_id && !cursor.next_usn);
        CHECK(ffssw_checkpoint(index,cache,strlen(argv[3]))==FFSSW_OK);
    } else {
        CHECK(ffssw_restore_volume(ffssw_root_directory_fd(fd),cache,strlen(argv[3]),NULL,NULL,&index,&rebuilt)==FFSSW_OK);
        CHECK(index && rebuilt==(uint32_t)expected);
    }
    restart_peak_end(peak);restart_metrics(work);close(fd);
    /* A nonzero measured live set proves calls in the shared library reach
       the dedicated tracker; malloc/C allocations and allocator overhead are
       excluded. Peak requested C++ storage stays within the codec budget. */
    CHECK(peak[0]>0 && peak[1]>0 && peak[0]>=peak[1] && peak[2]>0 && peak[0]<UINT64_C(512)*1024*1024);
    CHECK(work[0]>0 && work[1]>0 && work[2]>0);
    if(getenv("FFSSW_RESTART_NO_WATCHES"))CHECK(work[3]>0);
    else CHECK(!work[3]);
    ffssw_stats measured_stats={0};measured_stats.size=sizeof(measured_stats);
    CHECK(ffssw_get_stats(index,&measured_stats)==FFSSW_OK);
    compare_clean(index,root,strlen(argv[2]));
    if(post) {
        char* edit=malloc(strlen(argv[2])+32);CHECK(edit);
        sprintf(edit,"%s/post-restart-%ld",argv[2],(long)getpid());
        int created=open(edit,O_WRONLY|O_CREAT|O_EXCL,0600);CHECK(created>=0);CHECK(close(created)==0);free(edit);
        CHECK(ffssw_refresh(index,NULL,NULL)==FFSSW_OK);compare_clean(index,root,strlen(argv[2]));
        CHECK(ffssw_rebuild(index,NULL,NULL)==FFSSW_OK);compare_clean(index,root,strlen(argv[2]));
    }
    ffssw_stats stats={0};stats.size=sizeof(stats);ffssw_generation generation;
    CHECK(ffssw_get_stats(index,&stats)==FFSSW_OK && ffssw_get_generation(index,&generation)==FFSSW_OK);
    CHECK(generation.state==FFSSW_GENERATION_FRESH && !generation.cursor.volume_serial && !generation.cursor.journal_id && !generation.cursor.next_usn);
    ffssw_query_options options={0};options.size=sizeof(options);ffssw_query* query=NULL;
    CHECK(ffssw_query_create_ex(index,&options,&query)==FFSSW_OK);
    ffssw_entry_id id;size_t written;CHECK(ffssw_query_next(query,&id,1,&written)==FFSSW_OK && written==1);
    uint16_t name[256];size_t required;CHECK(ffssw_name_copy(query,id,name,256,&required)==FFSSW_OK);
    ffssw_query_cancel(query);CHECK(ffssw_query_next(query,&id,1,&written)==FFSSW_CANCELLED);ffssw_query_release(query);
    CHECK(ffssw_shutdown(index)==FFSSW_OK);ffssw_index_release(index);
    printf("process=%ld mode=%s rebuilt=%s measured_entries=%" PRIu64 " final_entries=%" PRIu64 " listings=%" PRIu64 " readdir_calls=%" PRIu64 " inotify_init_attempts=%" PRIu64 " forced_fallback_hits=%" PRIu64 " peak_cpp_bytes=%" PRIu64 " live_cpp_bytes=%" PRIu64 " allocations=%" PRIu64 " codec_limit=536870912\n",
        (long)getpid(),mode,!strcmp(mode,"save")?"n/a":rebuilt?"1":"0",measured_stats.entries,stats.entries,work[0],work[1],work[2],work[3],peak[0],peak[1],peak[2]);
    free(root);free(cache);return 0;
}
