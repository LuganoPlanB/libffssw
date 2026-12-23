#include <stdio.h>
#include <stdlib.h>

static size_t allocations;

static void *counted_malloc(size_t size) {
    ++allocations;
    return malloc(size);
}

static void *counted_realloc(void *old, size_t size) {
    ++allocations;
    return realloc(old, size);
}

#define malloc counted_malloc
#define realloc counted_realloc
#define wmain find_main
#include "../examples/find.c"
#undef wmain
#undef realloc
#undef malloc

int wmain(int argc, wchar_t **argv) {
    const int status = find_main(argc, argv);
    if (status != 0) return status;
    // Both the UTF-16 and redirected UTF-8 buffers grow twice. The fixture
    // then has 128 shorter results across the remaining pages.
    if (allocations != 4) {
        fprintf(stderr, "Expected 4 result buffer allocations, observed %zu\n", allocations);
        return 88;
    }
    return 0;
}
