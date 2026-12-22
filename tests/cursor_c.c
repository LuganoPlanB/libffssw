#include "libwinsearch.h"

int main(void) {
    winsearch_query *query = NULL;
    size_t count = 99;
    if (winsearch_query_create(NULL, NULL, 0, WINSEARCH_MATCH_EXACT, &query)
        != WINSEARCH_INVALID_ARGUMENT || query != NULL) return 1;
    if (winsearch_query_next(NULL, NULL, 0, &count) != WINSEARCH_INVALID_ARGUMENT
        || count != 0) return 2;
    if (winsearch_path_copy(NULL, 0, NULL, 0, &count) != WINSEARCH_INVALID_ARGUMENT
        || count != 0) return 3;
    winsearch_query_cancel(NULL);
    winsearch_query_release(NULL);
    winsearch_index_release(NULL);
    return 0;
}
