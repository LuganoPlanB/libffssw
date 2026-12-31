#define _POSIX_C_SOURCE 200809L
#include "libffssw.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); goto cleanup; } } while (0)
static int cancelled(void *context) { ++*(int *)context; return 1; }
int main(int argc, char **argv) {
    int result = 1, polls = 0, tree_created = 0;
    char *tree = NULL, *nested = NULL, *file = NULL;
    uint16_t *root = NULL;
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    FILE *stream = NULL;
    uint64_t skipped = UINT64_MAX;
    uint32_t version = 0, rebuilt = 99;
    size_t units = 0, required = 0, written = 0;
    ffssw_generation generation;
    ffssw_volume_cursor cursor;
    ffssw_entry_id id;
    uint16_t output[64];
    const uint16_t needle[] = {'n','e','e','d','l','e'};
    const uint16_t expected[] = {'n','e','s','t','e','d','/','n','e','e','d','l','e','.','t','x','t',0};
    const uint16_t checkpoint[] = {'/','u','n','u','s','e','d'};
    ffssw_query_options options = {0};
    ffssw_stats stats = {0};
    CHECK(argc == 2);
    tree = malloc(strlen(argv[1]) + 32);
    CHECK(tree);
    sprintf(tree, "%s/abi-XXXXXX", argv[1]);
    CHECK(mkdtemp(tree));
    tree_created = 1;
    nested = calloc(strlen(tree) + 32, 1); file = calloc(strlen(tree) + 64, 1);
    CHECK(nested && file);
    sprintf(nested, "%s/nested", tree); sprintf(file, "%s/nested/needle.txt", tree);
    CHECK(mkdir(nested, 0700) == 0);
    stream = fopen(file, "w"); CHECK(stream);
    { const int closed = fclose(stream); stream = NULL; CHECK(closed == 0); }
    units = strlen(tree); root = malloc(units * sizeof(*root)); CHECK(root);
    for (size_t i = 0; i < units; ++i) { CHECK((unsigned char)tree[i] < 128); root[i] = (unsigned char)tree[i]; }
    CHECK(ffssw_get_abi_version(&version) == FFSSW_OK && version == 2);
    CHECK(ffssw_get_abi_version(NULL) == FFSSW_INVALID_ARGUMENT);
    CHECK(strlen(ffssw_get_version()) > 0);
    CHECK(strcmp(ffssw_status_string(FFSSW_CANCELLED), "FFSSW_CANCELLED") == 0);
    CHECK(strcmp(ffssw_status_string(-99), "FFSSW_UNKNOWN_STATUS") == 0);
    for (size_t i = 0; i < 5; ++i) {
        const ffssw_root invalid[] = {{0, 0}, {3, 0}, {FFSSW_ROOT_DIRECTORY_FD, -1},
            {FFSSW_ROOT_DIRECTORY_FD, INT_MIN}, {FFSSW_ROOT_DRIVE_LETTER, 'D'}};
        ffssw_index *failed = (ffssw_index *)1;
        skipped = UINT64_MAX; memset(&cursor, 1, sizeof(cursor));
        CHECK(ffssw_open_volume(invalid[i], NULL, NULL, &failed, &skipped, &cursor) == FFSSW_INVALID_ARGUMENT);
        CHECK(!failed && !skipped && !cursor.volume_serial && !cursor.journal_id && !cursor.next_usn);
        failed = (ffssw_index *)1; rebuilt = 99;
        CHECK(ffssw_restore_volume(invalid[i], checkpoint, 7, NULL, NULL, &failed, &rebuilt) == FFSSW_INVALID_ARGUMENT);
        CHECK(!failed && !rebuilt);
    }
    for (size_t i = 0; i < 3; ++i) {
        const int descriptors[] = {0, 65536, INT_MAX};
        ffssw_index *failed = (ffssw_index *)1;
        skipped = UINT64_MAX; memset(&cursor, 1, sizeof(cursor));
        if (descriptors[i] == INT_MAX) {
            CHECK(ffssw_open_volume(ffssw_root_directory_fd(descriptors[i]), NULL, NULL, &failed, &skipped, &cursor) == FFSSW_INVALID_ARGUMENT);
            CHECK(!failed && !skipped && !cursor.volume_serial && !cursor.journal_id && !cursor.next_usn);
        }
        failed = (ffssw_index *)1; rebuilt = 99;
        CHECK(ffssw_restore_volume(ffssw_root_directory_fd(descriptors[i]), NULL, 0, NULL, NULL, &failed, &rebuilt) == FFSSW_INVALID_ARGUMENT);
        CHECK(!failed && !rebuilt);
    }
    CHECK(ffssw_open_folder(root, units, cancelled, &polls, &index, &skipped) == FFSSW_CANCELLED);
    CHECK(!index && !skipped && polls > 0);
    CHECK(ffssw_open_folder(NULL, 1, NULL, NULL, &index, &skipped) == FFSSW_INVALID_ARGUMENT && !index && !skipped);
    skipped = UINT64_MAX; memset(&cursor, 1, sizeof(cursor));
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(0), NULL, NULL, NULL, &skipped, &cursor) == FFSSW_INVALID_ARGUMENT);
    CHECK(!skipped && !cursor.volume_serial && !cursor.journal_id && !cursor.next_usn);
    memset(&cursor, 1, sizeof(cursor));
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(0), NULL, NULL, &index, NULL, &cursor) == FFSSW_INVALID_ARGUMENT);
    CHECK(!index && !cursor.volume_serial && !cursor.journal_id && !cursor.next_usn);
    skipped = UINT64_MAX;
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(0), NULL, NULL, &index, &skipped, NULL) == FFSSW_INVALID_ARGUMENT);
    CHECK(!index && !skipped);
    rebuilt = 99;
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(0), checkpoint, 7, NULL, NULL, NULL, &rebuilt) == FFSSW_INVALID_ARGUMENT && !rebuilt);
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(0), checkpoint, 7, NULL, NULL, &index, NULL) == FFSSW_INVALID_ARGUMENT && !index);
    rebuilt = 99;
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(0), NULL, 0, NULL, NULL, &index, &rebuilt) == FFSSW_INVALID_ARGUMENT);
    CHECK(!index && !rebuilt);
    skipped = UINT64_MAX;
    CHECK(ffssw_open_folder(root, units, NULL, NULL, NULL, &skipped) == FFSSW_INVALID_ARGUMENT && !skipped);
    CHECK(ffssw_open_folder(root, units, NULL, NULL, &index, &skipped) == FFSSW_OK && index && skipped == 0);
    CHECK(ffssw_get_generation(index, &generation) == FFSSW_OK);
    CHECK(generation.state == FFSSW_GENERATION_STATIC && !generation.generation && !generation.skipped);
    stats.size = sizeof(stats);
    CHECK(ffssw_get_stats(index, &stats) == FFSSW_OK && stats.entries == 2 && stats.logical_storage_bytes > 0);
    CHECK(ffssw_refresh(index, NULL, NULL) == FFSSW_UNSUPPORTED);
    CHECK(ffssw_rebuild(index, NULL, NULL) == FFSSW_UNSUPPORTED);
    CHECK(ffssw_checkpoint(index, checkpoint, 7) == FFSSW_UNSUPPORTED);
    CHECK(ffssw_checkpoint(NULL, checkpoint, 7) == FFSSW_INVALID_ARGUMENT);
    {
        struct { ffssw_inventory_info value; uint64_t tail; } info = {{0}, UINT64_MAX};
        struct { ffssw_inventory_entry value; uint64_t tail; } entry = {{0}, UINT64_MAX};
        info.value.size = FFSSW_INVENTORY_INFO_V1_SIZE - 1;
        query = (ffssw_query *)1;
        CHECK(ffssw_inventory_open(index, &info.value, &query) == FFSSW_INVALID_ARGUMENT && !query);
        CHECK(info.value.size == FFSSW_INVENTORY_INFO_V1_SIZE - 1 && info.tail == UINT64_MAX);
        info.value.size = sizeof(info);
        CHECK(ffssw_inventory_open(index, &info.value, &query) == FFSSW_OK && query);
        CHECK(info.value.size == sizeof(info) && info.tail == UINT64_MAX);
        CHECK(info.value.entries == 2 && info.value.generation == 0 &&
              info.value.state == FFSSW_GENERATION_STATIC && info.value.skipped == 0);
        CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 1);
        entry.value.size = FFSSW_INVENTORY_ENTRY_V1_SIZE - 1;
        CHECK(ffssw_inventory_get_entry(query, id, &entry.value) == FFSSW_INVALID_ARGUMENT);
        CHECK(entry.value.size == FFSSW_INVENTORY_ENTRY_V1_SIZE - 1 && entry.tail == UINT64_MAX);
        entry.value.size = sizeof(entry);
        CHECK(ffssw_inventory_get_entry(query, 0, &entry.value) == FFSSW_INVALID_ARGUMENT);
        CHECK(ffssw_inventory_get_entry(query, UINT32_MAX, &entry.value) == FFSSW_INVALID_ARGUMENT);
        CHECK(ffssw_inventory_get_entry(query, id, &entry.value) == FFSSW_OK);
        CHECK(entry.value.size == sizeof(entry) && entry.tail == UINT64_MAX);
        CHECK(entry.value.kind == FFSSW_INVENTORY_KIND_FILE && entry.value.name_units == 10);
        CHECK(entry.value.flags & FFSSW_INVENTORY_REGULAR_FILE);
        ffssw_query_release(query); query = NULL;
    }
    options.size = sizeof(options);
    CHECK(ffssw_query_create_ex(index, &options, &query) == FFSSW_OK);
    ffssw_query_release(query); query = NULL;
    {
        const uint16_t pattern[] = {'^','n','e','e','d','l','e','.','*','t','x','t','$'};
        ffssw_query_term term = {pattern, sizeof(pattern) / sizeof(pattern[0])};
        options.flags = FFSSW_QUERY_REGEX; options.terms = &term; options.term_count = 1;
#if FFSSW_EXPECT_REGEX
        CHECK(ffssw_query_create_ex(index, &options, &query) == FFSSW_OK);
        CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 1);
        CHECK(ffssw_path_copy(query, id, output, 64, &required) == FFSSW_OK && memcmp(output, expected, sizeof(expected)) == 0);
        CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 0);
        ffssw_query_release(query); query = NULL;
        puts("shared ABI regex ON: anchored pattern matched expected path");
#else
        CHECK(ffssw_query_create_ex(index, &options, &query) == FFSSW_UNSUPPORTED && !query);
        puts("shared ABI regex OFF: pattern rejected as unsupported");
#endif
        options.flags = 0; options.terms = NULL; options.term_count = 0;
    }
    CHECK(ffssw_query_create(index, needle, 6, FFSSW_MATCH_EXACT, &query) == FFSSW_OK);
    CHECK(ffssw_shutdown(index) == FFSSW_UNSUPPORTED);
    ffssw_index_release(index); index = NULL;
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 1);
    CHECK(ffssw_path_copy(query, id, NULL, 0, &required) == FFSSW_BUFFER_TOO_SMALL && required == 18);
    output[0] = 123;
    CHECK(ffssw_path_copy(query, id, output, required - 1, &required) == FFSSW_BUFFER_TOO_SMALL && output[0] == 123);
    CHECK(ffssw_path_copy(query, id, output, 64, &required) == FFSSW_OK && memcmp(output, expected, sizeof(expected)) == 0);
    CHECK(ffssw_name_copy(query, id, output, 64, &required) == FFSSW_OK && required == 11);
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 0);
    ffssw_query_cancel(query);
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_CANCELLED && written == 0);
    result = 0;
cleanup:
    ffssw_query_release(query); ffssw_index_release(index);
    if (stream) fclose(stream);
    if (file) unlink(file);
    if (nested) rmdir(nested);
    if (tree_created) rmdir(tree);
    free(root); free(file); free(nested); free(tree);
    return result;
}
