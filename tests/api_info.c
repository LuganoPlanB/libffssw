#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "libffssw.h"

#define STATUS_CASE(code) {code, #code}
static const struct {
    ffssw_status value;
    const char *text;
} cases[] = {
    STATUS_CASE(FFSSW_OK),
    STATUS_CASE(FFSSW_INVALID_ARGUMENT),
    STATUS_CASE(FFSSW_OUT_OF_MEMORY),
    STATUS_CASE(FFSSW_INTERNAL_ERROR),
    STATUS_CASE(FFSSW_BUFFER_TOO_SMALL),
    STATUS_CASE(FFSSW_CANCELLED),
    STATUS_CASE(FFSSW_IO_ERROR),
    STATUS_CASE(FFSSW_PARTIAL),
    STATUS_CASE(FFSSW_UNSUPPORTED),
    STATUS_CASE(FFSSW_ACCESS_DENIED),
    STATUS_CASE(FFSSW_STALE),
    STATUS_CASE(FFSSW_REBUILD_REQUIRED),
    STATUS_CASE(FFSSW_SHUTDOWN),
    {INT32_MIN, "FFSSW_UNKNOWN_STATUS"},
    {INT32_MAX, "FFSSW_UNKNOWN_STATUS"},
};
#undef STATUS_CASE

struct check_context {
    HANDLE start;
    const char *version;
};

static DWORD WINAPI check_strings(void *argument) {
    const struct check_context *context = argument;
    if (WaitForSingleObject(context->start, 5000) != WAIT_OBJECT_0)
        return 1;
    const char *version = ffssw_get_version();
    const char *status = ffssw_status_string(FFSSW_OK);
    for (unsigned repeat = 0; repeat < 1000; ++repeat) {
        const char *current = ffssw_get_version();
        if (!current || strcmp(current, context->version))
            return 2;
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            const char *text = ffssw_status_string(cases[i].value);
            if (!text || strcmp(text, cases[i].text))
                return (DWORD)(10 + i);
        }
        if (!version || strcmp(version, context->version) ||
            !status || strcmp(status, "FFSSW_OK"))
            return 3;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2 || !*argv[1])
        return 1;
    struct check_context context = {CreateEventW(NULL, TRUE, FALSE, NULL), argv[1]};
    if (!context.start)
        return 1;
    HANDLE threads[4];
    DWORD count = 0;
    while (count < sizeof(threads) / sizeof(threads[0])) {
        HANDLE worker = CreateThread(NULL, 0, check_strings, &context, 0, NULL);
        if (!worker)
            break;
        threads[count++] = worker;
    }
    int failed = count != sizeof(threads) / sizeof(threads[0]);
    if (!SetEvent(context.start) || (count &&
        WaitForMultipleObjects(count, threads, TRUE, 10000) != WAIT_OBJECT_0)) {
        fprintf(stderr, "api_info: could not complete concurrent reads\n");
        return 1;
    }
    for (DWORD i = 0; i < count; ++i) {
        DWORD result = 0;
        if (!GetExitCodeThread(threads[i], &result) || result) {
            fprintf(stderr, "api_info reader %lu failed at check %lu\n", i, result);
            failed = 1;
        }
        CloseHandle(threads[i]);
    }
    CloseHandle(context.start);
    return failed;
}
