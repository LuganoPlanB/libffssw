#include <libwinsearch.h>
#include <memory>
#include <string_view>
#include <cstdio>
int wmain(int argc, wchar_t **argv) {
    if (argc != 2) return 1;
    const std::wstring_view root(argv[1]);
    winsearch_index *raw = nullptr;
    uint64_t skipped = 0;
    if (winsearch_open_folder(reinterpret_cast<const uint16_t *>(root.data()),
        root.size(), nullptr, nullptr, &raw, &skipped) != WINSEARCH_OK) return 2;
    std::unique_ptr<winsearch_index, decltype(&winsearch_index_release)> index(raw, winsearch_index_release);
    winsearch_query *cursor = nullptr;
    if (winsearch_query_create(index.get(), nullptr, 0, WINSEARCH_MATCH_EXACT, &cursor) != WINSEARCH_OK) return 3;
    std::unique_ptr<winsearch_query, decltype(&winsearch_query_release)> query(cursor, winsearch_query_release);
    index.reset(); // The query pins its snapshot independently.
    winsearch_entry_id id = 0;
    size_t written = 0;
    if (winsearch_query_next(query.get(), &id, 1, &written) != WINSEARCH_OK || written != 1) return 4;
    size_t required = 0;
    if (winsearch_path_copy(query.get(), id, nullptr, 0, &required) != WINSEARCH_BUFFER_TOO_SMALL || required == 0) return 5;
    if (winsearch_query_next(query.get(), &id, 1, &written) != WINSEARCH_OK || written != 0) return 6;
    std::puts("query passed");
}
