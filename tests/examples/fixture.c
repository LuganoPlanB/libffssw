#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "libffssw.h"

static int report(const char *operation, ffssw_status status, ffssw_status expected)
{
    if (status == expected)
        return 1;
    fprintf(stderr, "%s: %s (%d)\n", operation, ffssw_status_string(status), (int)status);
    return 0;
}

static int write_name(const ffssw_query *query, ffssw_entry_id id)
{
    size_t units = 0;
    if (!report("measure basename", ffssw_name_copy(query, id, NULL, 0, &units),
            FFSSW_BUFFER_TOO_SMALL))
        return 0;

    uint16_t *name = malloc(units * sizeof(*name));
    if (!name)
        return 0;
    int ok = report("copy basename", ffssw_name_copy(query, id, name, units, &units), FFSSW_OK);
    int bytes = ok ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        (const wchar_t *)name, -1, NULL, 0, NULL, NULL) : 0;
    char *utf8 = bytes ? malloc((size_t)bytes) : NULL;
    ok = utf8 && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        (const wchar_t *)name, -1, utf8, bytes, NULL, NULL) == bytes &&
        puts(utf8) >= 0;
    free(utf8);
    free(name);
    return ok;
}

static int search(const wchar_t *root, const wchar_t *needle, uint32_t flags)
{
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    uint64_t skipped = 0;
    int ok = report("open folder", ffssw_open_folder((const uint16_t *)root,
        wcslen(root), NULL, NULL, &index, &skipped), FFSSW_OK);
    if (ok) {
        ffssw_query_term term = {(const uint16_t *)needle, wcslen(needle)};
        ffssw_query_options options = {0};
        options.size = sizeof(options);
        options.flags = flags;
        options.terms = &term;
        options.term_count = 1;
        ok = report("create query", ffssw_query_create_ex(index, &options, &query), FFSSW_OK);
    }
    ffssw_index_release(index);

    while (ok) {
        ffssw_entry_id ids[64];
        size_t written = 0;
        ok = report("read query", ffssw_query_next(query, ids, 64, &written), FFSSW_OK);
        if (!ok || !written)
            break;
        for (size_t i = 0; i < written && ok; ++i)
            ok = write_name(query, ids[i]);
    }
    ffssw_query_release(query);
    return ok;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 4 || _setmode(_fileno(stdout), _O_BINARY) < 0)
        return 2;
    uint32_t flags = FFSSW_QUERY_FILES_ONLY;
    int repeat = 1;
    if (argc == 5 && wcscmp(argv[4], L"--invalid-options") == 0)
        flags |= FFSSW_QUERY_DIRECTORIES_ONLY;
    else if (argc == 6 && wcscmp(argv[4], L"--repeat") == 0)
        repeat = _wtoi(argv[5]);
    else if (argc != 4)
        return 2;
    for (int i = 0; i < repeat; ++i) {
        if (!search(argv[2], argv[3], flags))
            return 1;
    }
    return 0;
}
