#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <libffssw.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static int __cdecl count_poll(void *context)
{
    ++*(unsigned *)context;
    return 0;
}

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "ABI client line %d: %s\n", __LINE__, #condition); goto cleanup; } \
} while (0)

int wmain(int argc, wchar_t **argv)
{
    wchar_t loaded[32768], expected[32768];
    HMODULE module = GetModuleHandleW(L"ffssw.dll");
    const wchar_t term[] = L"needle";
    const wchar_t relative[] = L"nested\\needle.txt";
    uint16_t path[sizeof(relative) / sizeof(*relative)];
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    ffssw_generation generation;
    ffssw_entry_id id;
    uint32_t version = 0;
    uint64_t skipped = UINT64_MAX;
    size_t written, required;
    unsigned polls = 0;
    int result = 1;
    DWORD loaded_length, expected_length;

    CHECK(argc == 3 && module);
    loaded_length = GetModuleFileNameW(module, loaded, ARRAYSIZE(loaded));
    expected_length = GetFullPathNameW(argv[1], ARRAYSIZE(expected), expected, NULL);
    CHECK(loaded_length && loaded_length < ARRAYSIZE(loaded));
    CHECK(expected_length && expected_length < ARRAYSIZE(expected));
    CHECK(CompareStringOrdinal(loaded, -1, expected, -1, TRUE) == CSTR_EQUAL);

#define ABI_FUNCTION(name, ...) \
    if (!GetProcAddress(module, #name)) { \
        fprintf(stderr, "Missing ABI export: %s\n", #name); \
        return 2; \
    }
#include "floor_exports.inc"
#undef ABI_FUNCTION

    CHECK(ffssw_get_abi_version(&version) == FFSSW_OK);
    if (version != FFSSW_ABI_VERSION) {
        /* Reject before calling any ABI-dependent signature. */
        CHECK(FFSSW_ABI_VERSION == 1 && version == 2);
        return 0;
    }
    CHECK(ffssw_open_folder((const uint16_t *)argv[2], wcslen(argv[2]), count_poll,
                           &polls, &index, &skipped) == FFSSW_OK);
    CHECK(index && skipped == 0 && polls > 0);
    CHECK(ffssw_get_generation(index, &generation) == FFSSW_OK);
    CHECK(generation.state == FFSSW_GENERATION_STATIC && generation.skipped == 0);
    CHECK(ffssw_query_create(index, (const uint16_t *)term, ARRAYSIZE(term) - 1,
                             FFSSW_MATCH_EXACT, &query) == FFSSW_OK && query);
    ffssw_index_release(index);
    index = NULL;
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 1);
    CHECK(ffssw_path_copy(query, id, NULL, 0, &required) == FFSSW_BUFFER_TOO_SMALL);
    CHECK(required == ARRAYSIZE(path));
    CHECK(ffssw_path_copy(query, id, path, ARRAYSIZE(path), &required) == FFSSW_OK);
    CHECK(required == ARRAYSIZE(path) && memcmp(path, relative, sizeof(path)) == 0);
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_OK && written == 0);
    ffssw_query_cancel(query);
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_CANCELLED && written == 0);
    result = 0;

cleanup:
    ffssw_query_release(query);
    ffssw_index_release(index);
    return result;
}
