#include <libffssw.h>
#include <algorithm>
#include <memory>
#include <string_view>
#include <cstdio>
int wmain(int argc, wchar_t **argv) {
    if (argc != 2) return 1;
    const std::wstring_view root(argv[1]);
    ffssw_index *raw = nullptr;
    uint64_t skipped = 0;
    const auto status = ffssw_open_folder(reinterpret_cast<const uint16_t *>(root.data()),
        root.size(), nullptr, nullptr, &raw, &skipped);
    std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> index(raw, ffssw_index_release);
    if (status != FFSSW_OK) return 2; // The owner also releases partial results.
    ffssw_stats stats{sizeof(ffssw_stats)};
    if (ffssw_get_stats(index.get(), &stats) != FFSSW_OK ||
        stats.entries != 1 || stats.state != FFSSW_GENERATION_STATIC) return 7;
    ffssw_query *cursor = nullptr;
    if (ffssw_query_create(index.get(), nullptr, 0, FFSSW_MATCH_EXACT, &cursor) != FFSSW_OK) return 3;
    std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> query(cursor, ffssw_query_release);
    index.reset(); // The query pins its snapshot independently.
    ffssw_entry_id id = 0;
    size_t written = 0;
    if (ffssw_query_next(query.get(), &id, 1, &written) != FFSSW_OK || written != 1) return 4;
    size_t required = 0;
    if (ffssw_path_copy(query.get(), id, nullptr, 0, &required) != FFSSW_BUFFER_TOO_SMALL || required == 0) return 5;
    constexpr char16_t expected[] = u"needle.txt";
    uint16_t name[std::size(expected)]{};
    if (ffssw_name_copy(query.get(), id, name, std::size(name), &required) != FFSSW_OK ||
        required != std::size(name) || !std::ranges::equal(name, expected)) return 8;
    if (ffssw_query_next(query.get(), &id, 1, &written) != FFSSW_OK || written != 0) return 6;
    std::puts("query passed");
}
