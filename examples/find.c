#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include "libwinsearch.h"

/* Console output stays UTF-16. Redirected streams contain UTF-8 without a BOM.
 * Treat conversion failures, closed pipes and short writes as hard errors. */
static int write_text(DWORD stream, const wchar_t *text, size_t units) {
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
        char *bytes;
        size_t position = 0;
        if (!units) return 1;
        count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units, NULL, 0, NULL, NULL);
        if (!count) return 0;
        bytes = (char *)malloc((size_t)count);
        if (!bytes) return 0;
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units, bytes, count, NULL, NULL) != count) {
            free(bytes); return 0;
        }
        while (position < (size_t)count) {
            DWORD written = 0;
            if (!WriteFile(handle, bytes + position, (DWORD)((size_t)count - position), &written, NULL) || !written) {
                free(bytes); return 0;
            }
            position += written;
        }
        free(bytes); return 1;
    }
}
static int diagnostic(const wchar_t *message) {
    return write_text(STD_ERROR_HANDLE, message, wcslen(message));
}
int wmain(int argc, wchar_t **argv) {
    winsearch_index *index = NULL;
    winsearch_query *query = NULL;
    uint16_t *path = NULL;
    uint64_t skipped = 0;
    winsearch_status status;
    int result = 1, incomplete = 0;
    if (argc != 3) {
        return diagnostic(L"Usage: winsearch_find \"C:\\absolute\\folder\" \"literal\"\n") ? 2 : 1;
    }
    status = winsearch_open_folder((const uint16_t *)argv[1], wcslen(argv[1]), NULL, NULL, &index, &skipped);
    if (status != WINSEARCH_OK && status != WINSEARCH_PARTIAL) {
        diagnostic(L"Cannot scan root: use a readable absolute local drive directory (no reparse root).\n");
        goto cleanup;
    }
    incomplete = status == WINSEARCH_PARTIAL;
    if (incomplete) {
        wchar_t message[128];
        int count = swprintf(message, 128, L"Incomplete scan: skipped %llu subtree(s), entry(s), or listing(s).\n", (unsigned long long)skipped);
        if (count < 0 || !write_text(STD_ERROR_HANDLE, message, (size_t)count)) goto cleanup;
    }
    status = winsearch_query_create(index, (const uint16_t *)argv[2], wcslen(argv[2]), WINSEARCH_MATCH_EXACT, &query);
    if (status != WINSEARCH_OK) { diagnostic(L"Cannot create query.\n"); goto cleanup; }
    for (;;) {
        winsearch_entry_id ids[2];
        size_t count = 0, i;
        if (winsearch_query_next(query, ids, 2, &count) != WINSEARCH_OK) {
            diagnostic(L"Query failed.\n"); goto cleanup;
        }
        if (!count) break;
        for (i = 0; i < count; ++i) {
            size_t required = 0;
            if (winsearch_path_copy(query, ids[i], NULL, 0, &required) != WINSEARCH_BUFFER_TOO_SMALL ||
                !required || required > SIZE_MAX / sizeof(*path)) {
                diagnostic(L"Cannot measure result path.\n"); goto cleanup;
            }
            path = (uint16_t *)malloc(required * sizeof(*path));
            if (!path) { diagnostic(L"Cannot allocate result path.\n"); goto cleanup; }
            if (winsearch_path_copy(query, ids[i], path, required, &required) != WINSEARCH_OK) {
                diagnostic(L"Cannot copy result path.\n"); goto cleanup;
            }
            if (!write_text(STD_OUTPUT_HANDLE, (const wchar_t *)path, required - 1) ||
                !write_text(STD_OUTPUT_HANDLE, L"\n", 1)) {
                diagnostic(L"Cannot write stdout (or encode a path as UTF-8).\n"); goto cleanup;
            }
            free(path); path = NULL;
        }
    }
    result = incomplete ? 3 : 0;
cleanup:
    free(path);
    winsearch_query_release(query);
    winsearch_index_release(index);
    return result;
}
