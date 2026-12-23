#include <libffssw.hpp>

#include <Windows.h>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int failure(const char *action, ffssw_status status) {
    std::fprintf(stderr, "%s: %s\n", action, ffssw_status_string(status));
    return 2;
}

std::vector<uint16_t> utf16(std::wstring_view value) {
    return {value.begin(), value.end()};
}

bool print_path(std::wstring_view path, std::string &bytes) {
    if (!std::in_range<int>(path.size()))
        return false;
    const auto units = static_cast<int>(path.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        path.data(), units, nullptr, 0, nullptr, nullptr);
    if (size == 0)
        return false;
    bytes.resize(size);
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), units,
                           bytes.data(), size, nullptr, nullptr) != size)
        return false;
    return std::fwrite(bytes.data(), 1, bytes.size(), stdout) == bytes.size() &&
           std::fputc('\n', stdout) != EOF;
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        std::fputs("Usage: search_cpp23 <absolute folder> <substring>\n", stderr);
        return 1;
    }
    auto index = ffssw::index::open_folder(utf16(argv[1]));
    if (!index)
        return failure("Open folder", index.error());
    if (index->opening().status == FFSSW_PARTIAL)
        std::fputs("Scan incomplete. Some names may be missing.\n", stderr);

    auto query = index->search(utf16(argv[2]));
    if (!query)
        return failure("Create query", query.error());

    std::array<ffssw_entry_id, 64> ids{};
    std::vector<uint16_t> text;
    std::wstring display;
    std::string bytes;
    for (;;) {
        auto page = query->next_page(ids);
        if (!page)
            return failure("Read page", page.error());
        if (page->empty())
            return std::fflush(stdout) == 0 ? 0 : 2;
        for (auto id : *page) {
            auto path = query->path(id, text);
            if (!path)
                return failure("Read path", path.error());
            display.assign(path->begin(), path->end());
            if (!print_path(display, bytes)) {
                std::fputs("Could not write path as UTF-8.\n", stderr);
                return 2;
            }
        }
    }
}
