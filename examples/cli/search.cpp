#include <libffssw.hpp>

#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr int empty = 1;
constexpr int usage_error = 2;
constexpr int failure = 3;
constexpr int interrupted = 130;

constexpr auto usage =
    "Usage: ffssw_search [--folder PATH | --ntfs DRIVE] [--files | --dirs]\n"
    "                    [--extension EXT] [--path] [--ignore-case]\n"
    "                    [--limit N] [--] SUBSTRING\n"
    "The current folder is the default. Use an empty substring to list all entries.\n"
    "NTFS requires a local NTFS drive and permission to read the volume.\n";

struct options {
    std::wstring_view folder;
    std::wstring_view term;
    std::wstring_view extension;
    wchar_t drive{};
    uint32_t flags{};
    uint32_t mode{FFSSW_MATCH_EXACT};
    size_t limit{std::numeric_limits<size_t>::max()};
};

bool parse_limit(std::wstring_view value, size_t &limit) {
    limit = 0;
    for (auto digit : value) {
        if (digit < L'0' || digit > L'9')
            return false;
        const auto n = static_cast<size_t>(digit - L'0');
        if (limit > (std::numeric_limits<size_t>::max() - n) / 10)
            return false;
        limit = limit * 10 + n;
    }
    return limit != 0;
}

std::optional<options> parse(int argc, wchar_t **argv) {
    options result;
    bool positional = false;
    bool have_term = false;
    bool have_limit = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (!positional && arg == L"--") {
            positional = true;
        } else if (!positional && arg.starts_with(L'-')) {
            if (arg == L"--path") {
                result.flags |= FFSSW_QUERY_FULL_PATH;
            } else if (arg == L"--ignore-case") {
                result.mode = FFSSW_MATCH_IGNORE_CASE;
            } else if (arg == L"--files" || arg == L"--dirs") {
                const auto kind = arg == L"--files" ? FFSSW_QUERY_FILES_ONLY : FFSSW_QUERY_DIRECTORIES_ONLY;
                if (result.flags & (FFSSW_QUERY_FILES_ONLY | FFSSW_QUERY_DIRECTORIES_ONLY))
                    return std::nullopt;
                result.flags |= kind;
            } else {
                if (++i == argc)
                    return std::nullopt;
                const std::wstring_view value = argv[i];
                if (arg == L"--folder" && result.folder.empty() && !result.drive && !value.empty()) {
                    result.folder = value;
                } else if (arg == L"--ntfs" && !result.drive && result.folder.empty()) {
                    if (value.empty() || value.size() > 2 || (value.size() == 2 && value[1] != L':'))
                        return std::nullopt;
                    auto letter = value[0];
                    if (letter >= L'a' && letter <= L'z')
                        letter -= L'a' - L'A';
                    if (letter < L'A' || letter > L'Z')
                        return std::nullopt;
                    result.drive = letter;
                } else if (arg == L"--extension" && result.extension.empty()) {
                    if (value.empty() || value.find_first_of(L".\\/") != value.npos)
                        return std::nullopt;
                    result.extension = value;
                } else if (arg == L"--limit" && !have_limit && parse_limit(value, result.limit)) {
                    have_limit = true;
                } else {
                    return std::nullopt;
                }
            }
        } else {
            if (have_term || arg.size() > FFSSW_QUERY_MAX_TERM_UNITS)
                return std::nullopt;
            result.term = arg;
            have_term = true;
        }
    }
    return have_term ? std::optional{result} : std::nullopt;
}

std::atomic<bool> control_requested{false};
static_assert(decltype(control_requested)::is_always_lock_free);

BOOL WINAPI on_control(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
        return FALSE;
    control_requested.store(true);
    return TRUE;
}

struct control_handler {
    const bool registered = SetConsoleCtrlHandler(on_control, TRUE) != 0;
    ~control_handler() {
        if (registered)
            SetConsoleCtrlHandler(on_control, FALSE);
    }
};

int report_error(const char *action, ffssw_status status) {
    if (status == FFSSW_CANCELLED || control_requested.load())
        return interrupted;
    std::fprintf(stderr, "%s (%s).\n", action, ffssw_status_string(status));
    return failure;
}

std::vector<uint16_t> utf16(std::wstring_view value) {
    return {value.begin(), value.end()};
}

class output {
public:
    bool write(std::span<const uint16_t> path) {
        if (path.size() > INT_MAX - 2)
            return false;
        text_.assign(path.begin(), path.end());
        if (console_) {
            text_.append(L"\r\n");
            DWORD written{};
            return WriteConsoleW(handle_, text_.data(), static_cast<DWORD>(text_.size()), &written, nullptr) &&
                   written == text_.size();
        }
        text_.push_back(L'\n');
        const auto units = static_cast<int>(text_.size());
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            text_.data(), units, nullptr, 0, nullptr, nullptr);
        if (size == 0)
            return false;
        bytes_.resize(size);
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text_.data(), units,
                               bytes_.data(), size, nullptr, nullptr) != size)
            return false;
        DWORD written{};
        return WriteFile(handle_, bytes_.data(), static_cast<DWORD>(size), &written, nullptr) &&
               written == static_cast<DWORD>(size);
    }

private:
    HANDLE handle_ = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode_{};
    bool console_ = GetConsoleMode(handle_, &mode_) != 0;
    std::wstring text_;
    std::string bytes_;
};

std::expected<ffssw::index, ffssw_status> open(const options &opt, std::stop_token stop) {
    if (opt.drive)
        return ffssw::index::open_volume(static_cast<uint16_t>(opt.drive), stop);
    std::error_code error;
    auto path = std::filesystem::absolute(opt.folder.empty() ? L"." : opt.folder, error);
    if (error)
        return std::unexpected(FFSSW_IO_ERROR);
    return ffssw::index::open_folder(utf16(path.native()), stop);
}

int run(const options &opt, std::stop_token stop) {
    auto index = open(opt, stop);
    if (!index) {
        const auto action = opt.drive ? "Could not open NTFS volume. Check the drive and volume read permissions"
                                      : "Could not open folder";
        return report_error(action, index.error());
    }
    if (index->opening().status == FFSSW_PARTIAL)
        std::fputs("Scan incomplete. Some names may be missing.\n", stderr);

    const auto term = utf16(opt.term);
    const auto extension = utf16(opt.extension);
    const ffssw_query_term filter{term.data(), term.size()};
    const ffssw_query_options query_options{sizeof(ffssw_query_options), opt.flags, opt.mode, 0,
        &filter, 1, FFSSW_QUERY_AND, extension.data(), extension.size()};
    auto query = index->search(query_options);
    if (!query)
        return report_error("Could not create query", query.error());
    const std::stop_callback cancel{stop, [&] { query->cancel(); }};

    output stdout_paths;
    std::array<ffssw_entry_id, 64> ids{};
    std::vector<uint16_t> path_buffer;
    size_t emitted = 0;
    while (emitted < opt.limit) {
        if (control_requested.load())
            return interrupted;
        const auto page = query->next_page(std::span(ids).first(std::min(ids.size(), opt.limit - emitted)));
        if (!page)
            return report_error("Could not read query", page.error());
        if (page->empty())
            break;
        for (auto id : *page) {
            if (control_requested.load())
                return interrupted;
            const auto path = query->path(id, path_buffer);
            if (!path)
                return report_error("Could not read path", path.error());
            if (!stdout_paths.write(*path)) {
                if (control_requested.load())
                    return interrupted;
                std::fputs("Could not write result path.\n", stderr);
                return failure;
            }
            ++emitted;
        }
    }
    return control_requested.load() ? interrupted : emitted ? 0 : empty;
}

} // namespace

int wmain(int argc, wchar_t **argv) try {
    if (argc == 2 && std::wstring_view(argv[1]) == L"--help") {
        std::fputs(usage, stdout);
        return 0;
    }
    const auto opt = parse(argc, argv);
    if (!opt) {
        std::fputs(usage, stderr);
        return usage_error;
    }
    const control_handler handler;
    if (!handler.registered) {
        std::fputs("Could not install console control handler.\n", stderr);
        return failure;
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> main_thread{
        OpenThread(THREAD_TERMINATE, FALSE, GetCurrentThreadId()), CloseHandle};
    if (!main_thread) {
        std::fputs("Could not enable console cancellation.\n", stderr);
        return failure;
    }
    std::stop_source cancellation;
    // The Windows control thread only sets the flag. The watcher cancels active API calls.
    std::jthread watcher([&](std::stop_token done) {
        while (!done.stop_requested()) {
            if (control_requested.load()) {
                cancellation.request_stop();
                // Retry to cover a write submitted just after an earlier cancellation attempt.
                CancelSynchronousIo(main_thread.get());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    return run(*opt, cancellation.get_token());
} catch (const std::exception &error) {
    std::fprintf(stderr, "Search failed (%s).\n", error.what());
    return failure;
}
