#include "libffssw.h"

int main(void) {
    ffssw_query *query = NULL;
    size_t count = 99;
    if (ffssw_query_create(NULL, NULL, 0, FFSSW_MATCH_EXACT, &query)
        != FFSSW_INVALID_ARGUMENT || query != NULL) return 1;
    if (ffssw_query_next(NULL, NULL, 0, &count) != FFSSW_INVALID_ARGUMENT
        || count != 0) return 2;
    if (ffssw_path_copy(NULL, 0, NULL, 0, &count) != FFSSW_INVALID_ARGUMENT
        || count != 0) return 3;
    ffssw_query_cancel(NULL);
    ffssw_query_release(NULL);
    ffssw_index_release(NULL);
    return 0;
}
