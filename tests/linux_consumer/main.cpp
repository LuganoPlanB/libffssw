// This fixture intentionally has no includes from the producer source tree.
#include <libffssw.hpp>
#include <array>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #x); } while (false)
using Paths = std::set<std::u16string>;
using Index = std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)>;
using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;
struct Descriptor {
    int fd;
    ~Descriptor() { if (fd >= 0) close(fd); }
};
static std::vector<uint16_t> from_hex(const char *text) {
    std::vector<uint16_t> result;
    const std::string hex(text);
    CHECK(hex.size() % 4 == 0);
    for (size_t i = 0; i < hex.size(); i += 4) {
        uint16_t unit{};
        for (size_t j = 0; j < 4; ++j) {
            const auto digit = std::string("0123456789abcdef").find(hex[i+j]);
            CHECK(digit != std::string::npos);
            unit = uint16_t(unit * 16 + digit);
        }
        result.push_back(unit);
    }
    return result;
}
static Paths paths(ffssw::query &query) {
    Paths result;
    std::array<ffssw_entry_id, 2> ids{};
    std::vector<uint16_t> text;
    for (;;) {
        auto page = query.next_page(ids); CHECK(page);
        if (page->empty()) break;
        for (auto id : *page) {
            auto path = query.path(id, text); CHECK(path);
            std::u16string value(path->begin(), path->end());
            CHECK(result.insert(value).second);
            auto name = query.name(id, text); CHECK(name);
            CHECK(std::u16string(name->begin(), name->end()) == value.substr(value.find_last_of(u'/') + 1));
        }
    }
    return result;
}
static Paths paths(ffssw_index *index) {
    ffssw_query *raw{};
    CHECK(ffssw_query_create(index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    Query query(raw, ffssw_query_release);
    Paths result;
    ffssw_entry_id id{};
    for (;;) {
        size_t count{};
        CHECK(ffssw_query_next(query.get(), &id, 1, &count) == FFSSW_OK);
        if (!count) return result;
        size_t required{};
        CHECK(ffssw_path_copy(query.get(), id, nullptr, 0, &required) == FFSSW_BUFFER_TOO_SMALL);
        std::vector<uint16_t> value(required);
        CHECK(ffssw_path_copy(query.get(), id, value.data(), value.size(), &required) == FFSSW_OK);
        CHECK(result.emplace(value.begin(), value.end() - 1).second);
    }
}
int main(int argc, char **argv) try {
    CHECK(argc == 5);
    uint32_t abi{};
    CHECK(ffssw_get_abi_version(&abi) == FFSSW_OK && abi == FFSSW_ABI_VERSION);
    CHECK(ffssw_get_version() && *ffssw_get_version());
    CHECK(std::string(ffssw_status_string(FFSSW_PARTIAL)) == "FFSSW_PARTIAL");
    const bool partial = std::string(argv[3]) == "partial";
    const auto expected_status = partial ? FFSSW_PARTIAL : FFSSW_OK;
    std::u16string raw_name = u"nested/raw-"; raw_name += char16_t(0xdcff);
    Paths expected{u"denied", u"nested", raw_name, u"plain"};
    if (!partial) expected.insert(u"denied/hidden");
    Descriptor root{open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC)}; CHECK(root.fd >= 0);
    const auto position = lseek(root.fd, 0, SEEK_CUR); CHECK(position >= 0);
    {
        const auto folder_path = from_hex(argv[4]);
        auto folder = ffssw::index::open_folder(folder_path); CHECK(folder);
        CHECK(folder->opening().status == expected_status);
        auto static_query = folder->search(); CHECK(static_query && paths(*static_query) == expected);
        auto index = ffssw::index::open_volume(ffssw_root_directory_fd(root.fd)); CHECK(index);
        CHECK(index->opening().status == expected_status);
        CHECK(index->opening().skipped == (partial ? 1u : 0u));
        CHECK(!index->opening().cursor.next_usn);
        auto query = index->search(); CHECK(query);
        auto pinned = index->search(); CHECK(pinned);
        CHECK(paths(*query) == expected);
        const std::array<uint16_t, 1> escaped{0xdcff};
        auto raw_query = index->search(escaped); CHECK(raw_query);
        CHECK(paths(*raw_query) == Paths{raw_name});
        auto before = index->generation(); CHECK(before);
        std::ofstream(std::string(argv[1]) + "/added").put('x');
        auto update = index->refresh(); CHECK(update);
        CHECK(static_cast<ffssw_status>(*update) == expected_status);
        auto after = index->generation(); CHECK(after && after->generation > before->generation);
        CHECK(paths(*pinned) == expected);
        expected.insert(u"added");
        auto current = index->search(); CHECK(current && paths(*current) == expected);
        auto rebuild = index->rebuild(); CHECK(rebuild);
        CHECK(static_cast<ffssw_status>(*rebuild) == expected_status);
        auto survivor = index->search(); CHECK(survivor);
        CHECK(index->shutdown());
        CHECK(paths(*survivor) == expected);
    }
    CHECK(fcntl(root.fd, F_GETFD) >= 0 && lseek(root.fd, 0, SEEK_CUR) == position);
    ffssw_index *raw{};
    ffssw_volume_cursor cursor{};
    uint64_t skipped{};
    CHECK(ffssw_open_volume(ffssw_root_directory_fd(root.fd), nullptr, nullptr,
        &raw, &skipped, &cursor) == expected_status);
    Index live(raw, ffssw_index_release);
    CHECK(live && skipped == (partial ? 1u : 0u));
    const auto cache = from_hex(argv[2]);
    const auto saved = ffssw_checkpoint(live.get(), cache.data(), cache.size());
    if (saved != FFSSW_OK) std::cerr << "checkpoint: " << ffssw_status_string(saved) << '\n';
    CHECK(saved == FFSSW_OK);
    CHECK(ffssw_shutdown(live.get()) == FFSSW_OK);
    live.reset();
    uint32_t rebuilt = 9;
    raw = nullptr;
    CHECK(ffssw_restore_volume(ffssw_root_directory_fd(root.fd), cache.data(), cache.size(),
        nullptr, nullptr, &raw, &rebuilt) == expected_status);
    Index restored(raw, ffssw_index_release);
    CHECK(restored && rebuilt == (partial ? 1u : 0u) && paths(restored.get()) == expected);
    ffssw_query_options options{}; options.size = sizeof(options);
    ffssw_query *raw_query{};
    CHECK(ffssw_query_create_ex(restored.get(), &options, &raw_query) == FFSSW_OK);
    Query cancelled(raw_query, ffssw_query_release);
    ffssw_query_cancel(cancelled.get());
    ffssw_entry_id cancelled_id{}; size_t cancelled_count = 9;
    CHECK(ffssw_query_next(cancelled.get(), &cancelled_id, 1, &cancelled_count) == FFSSW_CANCELLED);
    CHECK(!cancelled_count);
    CHECK(fcntl(root.fd, F_GETFD) >= 0 && lseek(root.fd, 0, SEEK_CUR) == position);
    close(root.fd); root.fd = -1;
    // Both restored ownership and future updates survive the borrowed fd closing.
    std::ofstream(std::string(argv[1]) + "/after-restore").put('x');
    CHECK(ffssw_refresh(restored.get(), nullptr, nullptr) == expected_status);
    expected.insert(u"after-restore");
    CHECK(paths(restored.get()) == expected);
    ffssw_stats stats{}; stats.size = sizeof(stats);
    CHECK(ffssw_get_stats(restored.get(), &stats) == FFSSW_OK && stats.entries == expected.size());
    CHECK(ffssw_shutdown(restored.get()) == FFSSW_OK);
    for (const auto &path : expected) {
        std::cout << "PATH ";
        constexpr char hex[] = "0123456789abcdef";
        for (const auto unit : path)
            for (int shift = 12; shift >= 0; shift -= 4) std::cout << hex[(unit >> shift) & 15];
        std::cout << '\n';
    }
    std::cout << "ownership=" << (partial ? "partial" : "complete") << " refresh checkpoint restore passed\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
