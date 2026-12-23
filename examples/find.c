#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include "libffssw.h"

struct utf8_buffer {
    char *data;
    size_t capacity;
};

/* Console output stays UTF-16. Redirected streams contain UTF-8 without a BOM.
 * Treat conversion failures, closed pipes and short writes as hard errors. */
static int write_text(DWORD stream, const wchar_t *text, size_t units,
                      struct utf8_buffer *scratch) {
    HANDLE handle = GetStdHandle(stream);
    DWORD mode;
    if (!handle || handle == INVALID_HANDLE_VALUE || units > INT_MAX) return 0;
    if (GetConsoleMode(handle, &mode)) {
        while (units) {
            DWORD written = 0;
            DWORD chunk = units > 16000 ? 16000 : (DWORD)units;
            if (chunk < units && text[chunk - 1] >= 0xd800 && text[chunk - 1] <= 0xdbff) --chunk;
            if (!WriteConsoleW(handle, text, chunk, &written, NULL) || !written) return 0;
            text += written; units -= written;
        }
        return 1;
    } else {
        int count;
        size_t position = 0;
        if (!units) return 1;
        count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units, NULL, 0, NULL, NULL);
        if (!count) return 0;
        if ((size_t)count > scratch->capacity) {
            char *bytes = (char *)realloc(scratch->data, (size_t)count);
            if (!bytes) return 0;
            scratch->data = bytes;
            scratch->capacity = (size_t)count;
        }
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units,
                                scratch->data, count, NULL, NULL) != count) return 0;
        while (position < (size_t)count) {
            DWORD written = 0;
            if (!WriteFile(handle, scratch->data + position, (DWORD)((size_t)count - position),
                           &written, NULL) || !written) return 0;
            position += written;
        }
        return 1;
    }
}
static int diagnostic(const wchar_t *message, struct utf8_buffer *scratch) {
    return write_text(STD_ERROR_HANDLE, message, wcslen(message), scratch);
}
//! [search]
int wmain(int argc, wchar_t **argv) {
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    uint16_t *path = NULL;
    size_t path_capacity = 0;
    struct utf8_buffer scratch = {0};
    ffssw_entry_id ids[64];
    uint64_t skipped = 0;
    ffssw_status status;
    int result = 1, incomplete = 0;
    if (argc != 3) {
        result = diagnostic(L"Usage: ffssw_find \"C:\\absolute\\folder\" \"literal\"\n", &scratch) ? 2 : 1;
        goto cleanup;
    }
    status = ffssw_open_folder((const uint16_t *)argv[1], wcslen(argv[1]), NULL, NULL, &index, &skipped);
    if (status != FFSSW_OK && status != FFSSW_PARTIAL) {
        diagnostic(L"Cannot scan root: use a readable absolute local drive directory (no reparse root).\n", &scratch);
        goto cleanup;
    }
    incomplete = status == FFSSW_PARTIAL;
    if (incomplete) {
        wchar_t message[128];
        int count = swprintf(message, 128, L"Incomplete scan: skipped %llu subtree(s), entry(s), or listing(s).\n", (unsigned long long)skipped);
        if (count < 0 || !write_text(STD_ERROR_HANDLE, message, (size_t)count, &scratch)) goto cleanup;
    }
    status = ffssw_query_create(index, (const uint16_t *)argv[2], wcslen(argv[2]), FFSSW_MATCH_EXACT, &query);
    if (status != FFSSW_OK) { diagnostic(L"Cannot create query.\n", &scratch); goto cleanup; }
    for (;;) {
        size_t count = 0, i;
        if (ffssw_query_next(query, ids, ARRAYSIZE(ids), &count) != FFSSW_OK) {
            diagnostic(L"Query failed.\n", &scratch); goto cleanup;
        }
        if (!count) break;
        for (i = 0; i < count; ++i) {
            size_t required = 0;
            status = ffssw_path_copy(query, ids[i], path, path_capacity, &required);
            if (status == FFSSW_BUFFER_TOO_SMALL) {
                uint16_t *larger;
                if (!required || required > SIZE_MAX / sizeof(*path)) {
                    diagnostic(L"Cannot measure result path.\n", &scratch); goto cleanup;
                }
                larger = (uint16_t *)realloc(path, required * sizeof(*path));
                if (!larger) { diagnostic(L"Cannot allocate result path.\n", &scratch); goto cleanup; }
                path = larger;
                path_capacity = required;
                status = ffssw_path_copy(query, ids[i], path, path_capacity, &required);
            }
            if (status != FFSSW_OK || !required) {
                diagnostic(L"Cannot copy result path.\n", &scratch); goto cleanup;
            }
            path[required - 1] = L'\n';
            if (!write_text(STD_OUTPUT_HANDLE, (const wchar_t *)path, required, &scratch)) {
                diagnostic(L"Cannot write stdout (or encode a path as UTF-8).\n", &scratch); goto cleanup;
            }
        }
    }
    result = incomplete ? 3 : 0;
cleanup:
    free(scratch.data);
    free(path);
    ffssw_query_release(query);
    ffssw_index_release(index);
    return result;
}
//! [search]
