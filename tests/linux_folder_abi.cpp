#include "libffssw.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <optional>
#include <set>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
using Text = std::vector<uint16_t>;
struct Tree {
    std::string path;
    ~Tree() {
        chmod((path + "/denied").c_str(), 0700);
        std::filesystem::remove_all(path);
    }
};
struct Fd {
    int value;
    ~Fd() { if (value >= 0) close(value); }
};
static Text ascii(std::string_view text) { return {text.begin(), text.end()}; }
static uint16_t byte_unit(unsigned byte) { return byte < 128 ? byte : 0xdc00 + byte; }
// Test-only inverse, independent of library codec and never used by production.
static std::string bytes(std::span<const uint16_t> text) {
    std::string result;
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t cp = text[i];
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) std::abort();
            cp = 0x10000 + ((cp - 0xd800) << 10) + text[i] - 0xdc00;
        } else if (cp >= 0xdc80 && cp <= 0xdcff) {
            result.push_back(static_cast<char>(cp - 0xdc00)); continue;
        } else if (cp >= 0xdc00 && cp <= 0xdfff) std::abort();
        if (cp < 128) result.push_back(static_cast<char>(cp));
        else {
            const int extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            result.push_back(static_cast<char>((extra == 1 ? 0xc0 : extra == 2 ? 0xe0 : 0xf0) | (cp >> (6 * extra))));
            for (int j = extra - 1; j >= 0; --j)
                result.push_back(static_cast<char>(0x80 | ((cp >> (6 * j)) & 63)));
        }
    }
    return result;
}
static int create(int parent, const std::string &name) {
    Fd fd{openat(parent, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)};
    return fd.value >= 0 ? 0 : -1;
}
int main() {
    std::string pattern = "folder-XXXXXX";
    CHECK(mkdtemp(pattern.data())); Tree tree{pattern};
    Fd root{open(tree.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)}; CHECK(root.value >= 0);
    std::set<std::string> oracle;
    for (unsigned byte = 1; byte <= 255; ++byte) {
        if (byte == '/') continue;
        std::string name = "n."; name += static_cast<char>(byte);
        CHECK(create(root.value, name) == 0); oracle.insert(name);
    }
    const std::array extra{std::string("pair.\xf0\x90\x82\x80"), std::string("unicode.\xc3\xa9")};
    for (const auto &name : extra) { CHECK(create(root.value, name) == 0); oracle.insert(name); }
    auto input = ascii(tree.path);
    ffssw_index *c_raw{}; uint64_t c_skipped{};
    CHECK(ffssw_open_folder(input.data(), input.size(), nullptr, nullptr, &c_raw, &c_skipped) == FFSSW_OK);
    std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> c_index(c_raw, ffssw_index_release);
    std::optional<ffssw::query> pinned;
    {
        auto opened = ffssw::index::open_folder(input); CHECK(opened);
        auto owner = std::move(*opened);
        auto replacement = ffssw::index::open_folder(input); CHECK(replacement);
        *replacement = std::move(owner);
        CHECK(replacement->opening().status == FFSSW_OK && replacement->opening().skipped == 0);
        const auto generation = replacement->generation(); CHECK(generation);
        CHECK(!generation->generation && generation->state == FFSSW_GENERATION_STATIC);
        const auto refresh = replacement->refresh();
        const auto rebuild = replacement->rebuild();
        const auto shutdown = replacement->shutdown();
        CHECK(!refresh && refresh.error() == FFSSW_UNSUPPORTED);
        CHECK(!rebuild && rebuild.error() == FFSSW_UNSUPPORTED);
        CHECK(!shutdown && shutdown.error() == FFSSW_UNSUPPORTED);
        const Text supplementary{'p', 'a', 'i', 'r', '.', 0xd800, 0xdc80};
        auto pair_query = replacement->search(supplementary); CHECK(pair_query);
        std::array<ffssw_entry_id, 1> pair_page{};
        auto pair_ids = pair_query->next_page(pair_page); CHECK(pair_ids && pair_ids->size() == 1);
        Text pair_storage;
        auto pair_name = pair_query->name(pair_ids->front(), pair_storage); CHECK(pair_name);
        CHECK(bytes(*pair_name) == extra[0]);
        // Every legal filename byte passes through C and C++ query inputs and copies.
        for (unsigned byte = 1; byte <= 255; ++byte) {
            if (byte == '/') continue;
            Text needle{'n', '.', byte_unit(byte)};
            ffssw_query *c_query_raw{};
            CHECK(ffssw_query_create(c_index.get(), needle.data(), needle.size(), FFSSW_MATCH_EXACT, &c_query_raw) == FFSSW_OK);
            std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> c_query(c_query_raw, ffssw_query_release);
            ffssw_entry_id c_id{}; size_t written{}, required{};
            CHECK(ffssw_query_next(c_query.get(), &c_id, 1, &written) == FFSSW_OK && written == 1);
            CHECK(ffssw_name_copy(c_query.get(), c_id, nullptr, 0, &required) == FFSSW_BUFFER_TOO_SMALL && required == 4);
            std::array<uint16_t, 4> c_name{123, 123, 123, 123};
            CHECK(ffssw_name_copy(c_query.get(), c_id, c_name.data(), 3, &required) == FFSSW_BUFFER_TOO_SMALL);
            CHECK((c_name == std::array<uint16_t, 4>{123, 123, 123, 123}));
            CHECK(ffssw_name_copy(c_query.get(), c_id, c_name.data(), 4, &required) == FFSSW_OK && c_name[3] == 0);
            CHECK(std::ranges::equal(needle, std::span(c_name).first(3)));
            auto query = replacement->search(needle); CHECK(query);
            std::array<ffssw_entry_id, 2> page{};
            auto ids = query->next_page(page); CHECK(ids && ids->size() == 1);
            Text copied;
            auto name = query->name(ids->front(), copied); CHECK(name);
            CHECK(std::ranges::equal(*name, needle) && copied.back() == 0);
            const auto native = bytes(*name);
            CHECK(native == std::string("n.") + static_cast<char>(byte));
            Fd reopened{openat(root.value, native.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)};
            CHECK(reopened.value >= 0);
            if (byte != '.') {
                uint16_t extension = byte_unit(byte);
                ffssw_query_options options{}; options.size = sizeof(options);
                options.extension = &extension; options.extension_units = 1;
                auto filtered = replacement->search(options); CHECK(filtered);
                auto found = filtered->next_page(page); CHECK(found && found->size() == 1);
            }
            // Folder path inputs also round-trip the byte through an empty directory.
            std::string directory = "d"; directory += static_cast<char>(byte);
            CHECK(mkdirat(root.value, directory.c_str(), 0700) == 0);
            auto directory_input = input; directory_input.push_back('/');
            directory_input.push_back('d'); directory_input.push_back(byte_unit(byte));
            auto scanned = ffssw::index::open_folder(directory_input); CHECK(scanned);
        }
        CHECK(create(root.value, "added-after-open") == 0);
        CHECK(replacement->generation()->generation == 0);
        auto query = replacement->search(); CHECK(query);
        auto moved = std::move(*query);
        auto other = replacement->search(); CHECK(other);
        *other = std::move(moved);
        pinned.emplace(std::move(*other));
    }
    // The pinned snapshot survives all index and query-owner moves/destruction.
    std::set<std::string> actual;
    std::array<ffssw_entry_id, 7> page{};
    Text path;
    for (;;) {
        auto ids = pinned->next_page(page); CHECK(ids);
        if (ids->empty()) break;
        for (const auto id : *ids) {
            auto text = pinned->path(id, path); CHECK(text);
            const auto native = bytes(*text); actual.insert(native);
            Fd reopened{openat(root.value, native.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)};
            CHECK(reopened.value >= 0);
        }
    }
    CHECK(actual == oracle && actual.size() == 256);
    pinned->cancel(); const auto stopped_page = pinned->next_page(page);
    CHECK(!stopped_page && stopped_page.error() == FFSSW_CANCELLED);
    auto stop = ffssw::update::create(); CHECK(stop); CHECK(stop->request_stop());
    auto cancelled = ffssw::index::open_folder(input, stop->token());
    CHECK(!cancelled && cancelled.error() == FFSSW_CANCELLED);
    for (const auto &bad : {Text{0xd800}, Text{0xdc00}, Text{0xdcc3, 0xdca9}, Text{'a', 0}}) {
        auto malformed = ffssw::index::open_folder(bad);
        CHECK(!malformed && malformed.error() == FFSSW_INVALID_ARGUMENT);
    }
    // Private permission fixture exercises real partial ownership on this non-root host.
    CHECK(geteuid() != 0);
    CHECK(mkdirat(root.value, "denied", 0700) == 0);
    CHECK(chmod((tree.path + "/denied").c_str(), 0) == 0);
    auto partial = ffssw::index::open_folder(input); CHECK(partial);
    CHECK(partial->opening().status == FFSSW_PARTIAL && partial->opening().skipped == 1);
    CHECK(partial->generation()->skipped == 1);
    ffssw_index *raw{}; uint64_t skipped{};
    CHECK(ffssw_open_folder(input.data(), input.size(), nullptr, nullptr, &raw, &skipped) == FFSSW_PARTIAL);
    CHECK(raw && skipped == 1); ffssw_index_release(raw);
    CHECK(chmod((tree.path + "/denied").c_str(), 0700) == 0);
    std::cout << "254 legal bytes: folder/query/extension/copy/reopen; 256 pinned paths; partial ownership; stop/moves\n";
}
