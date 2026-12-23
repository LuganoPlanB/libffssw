#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "libffssw.h"
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)
struct recycle { int fd, calls, failure; const char *other; };
static int recycle(void *opaque) {
    struct recycle *r = opaque;
    if (!r->calls++) {
        int next;
        if (close(r->fd)) r->failure = 1;
        next = open(r->other, O_RDONLY | O_DIRECTORY);
        if (next != r->fd) { if (next >= 0) close(next); r->failure = 1; }
    }
    return 0;
}
static int cancel(void *opaque) { ++*(int *)opaque; return 1; }
static uint64_t entries(ffssw_index *index) {
    ffssw_stats stats = {0}; stats.size = sizeof(stats);
    return ffssw_get_stats(index, &stats) == FFSSW_OK ? stats.entries : UINT64_MAX;
}
int main(void) {
    char first[] = "volume-a-XXXXXX", second[] = "volume-b-XXXXXX", name[128];
    ffssw_index *a = NULL, *b = NULL;
    ffssw_volume_cursor cursor;
    uint64_t skipped = 9;
    int fd, high, polls = 0;
    CHECK(mkdtemp(first) && mkdtemp(second));
    snprintf(name, sizeof(name), "%s/needle", first);
    fd = open(name, O_CREAT | O_WRONLY, 0600); CHECK(fd >= 0); close(fd);
    fd = open(first, O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    { struct recycle r = {fd, 0, 0, second};
      memset(&cursor, 1, sizeof(cursor));
      CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), recycle, &r, &a, &skipped, &cursor) == FFSSW_OK);
      CHECK(r.calls > 0 && !r.failure && entries(a) == 1 && !skipped);
      CHECK(!cursor.volume_serial && !cursor.journal_id && !cursor.next_usn); }
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), NULL, NULL, &b, &skipped, &cursor) == FFSSW_OK);
    CHECK(entries(b) == 0); ffssw_index_release(b); b = NULL; close(fd);
    fd = open(first, O_RDONLY | O_DIRECTORY); CHECK(fd >= 0);
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), cancel, &polls, &b, &skipped, &cursor) == FFSSW_CANCELLED);
    CHECK(!b && !skipped && polls && fcntl(fd, F_GETFD) >= 0);
    high = fcntl(fd, F_DUPFD_CLOEXEC, 65536);
    if (high >= 0) {
        CHECK(ffssw_open_volume(ffssw_root_directory_fd(high), NULL, NULL, &b, &skipped, &cursor) == FFSSW_OK && entries(b) == 1);
        close(high); ffssw_index_release(b); b = NULL;
        puts("real fd above UINT16_MAX exercised");
    } else puts("high fd unavailable; deterministic INT_MAX validation exercised");
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(INT_MAX), NULL, NULL, &b, &skipped, &cursor) == FFSSW_INVALID_ARGUMENT);
    { DIR *stream = fdopendir(fd); struct dirent *entry; off_t position;
      CHECK(stream); entry = readdir(stream); CHECK(entry); position = lseek(fd, 0, SEEK_CUR); CHECK(position >= 0);
      CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), NULL, NULL, &b, &skipped, &cursor) == FFSSW_OK);
      CHECK(entries(b) == 1 && position == lseek(fd, 0, SEEK_CUR)); closedir(stream); }
    ffssw_index_release(b); b = NULL;
    fd = open(name, O_RDONLY); CHECK(fd >= 0);
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(fd), NULL, NULL, &b, &skipped, &cursor) == FFSSW_INVALID_ARGUMENT && !b); close(fd);
    ffssw_index_release(a); unlink(name); rmdir(first); rmdir(second);
    return 0;
}
