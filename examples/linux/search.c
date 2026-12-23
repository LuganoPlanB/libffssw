/* Search a borrowed Linux directory root. Output paths as UTF-16 hex code units
 * so invalid UTF-8 bytes remain reversible rather than being replaced. */
#define _POSIX_C_SOURCE 200809L
#include <libffssw.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    ffssw_volume_cursor cursor = {0};
    uint64_t skipped = 0;
    uint16_t *term = NULL, *path = NULL;
    size_t units = 0, capacity = 0;
    int fd = -1, result = 1;
    ffssw_status status = FFSSW_INVALID_ARGUMENT;
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s ROOT [ASCII_SUBSTRING]\n", argv[0]);
        return 2;
    }
    if (argc == 3) {
        units = strlen(argv[2]);
        term = malloc((units + 1) * sizeof(*term));
        if (!term) goto done;
        for (size_t i = 0; i < units; ++i) {
            unsigned char byte = (unsigned char)argv[2][i];
            if (byte > 127) {
                fprintf(stderr, "the example accepts an ASCII search term\n");
                goto done;
            }
            term[i] = byte;
        }
    }
    fd = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) { perror("open root"); goto done; }
    status = ffssw_open_volume(ffssw_root_directory_fd(fd), NULL, NULL,
        &index, &skipped, &cursor);
    fprintf(stderr, "open=%s skipped=%" PRIu64 "\n", ffssw_status_string(status), skipped);
    if (status != FFSSW_OK && status != FFSSW_PARTIAL) goto done;
    if (!index || fcntl(fd, F_GETFD) < 0) goto done;
    /* The library retains its own reference. The caller still owns fd. */
    close(fd); fd = -1;
    status = ffssw_query_create(index, term, units, FFSSW_MATCH_EXACT, &query);
    if (status != FFSSW_OK) goto done;
    ffssw_index_release(index); index = NULL;
    for (;;) {
        ffssw_entry_id ids[32];
        size_t count = 0;
        status = ffssw_query_next(query, ids, 32, &count);
        if (status != FFSSW_OK) goto done;
        if (!count) break;
        for (size_t i = 0; i < count; ++i) {
            size_t required = 0;
            status = ffssw_path_copy(query, ids[i], path, capacity, &required);
            if (status == FFSSW_BUFFER_TOO_SMALL) {
                if (required > SIZE_MAX / sizeof(*path)) goto done;
                uint16_t *grown = realloc(path, required * sizeof(*path));
                if (!grown) goto done;
                path = grown; capacity = required;
                status = ffssw_path_copy(query, ids[i], path, capacity, &required);
            }
            if (status != FFSSW_OK) goto done;
            fputs("PATH ", stdout);
            for (size_t j = 0; j + 1 < required; ++j) printf("%04x", (unsigned)path[j]);
            putchar('\n');
        }
    }
    result = fflush(stdout) == EOF || ferror(stdout) ? 1 : 0;
done:
    if (result) fprintf(stderr, "search failed: %s\n", ffssw_status_string(status));
    free(path); free(term);
    ffssw_query_release(query);
    ffssw_index_release(index);
    if (fd >= 0) close(fd);
    return result;
}
