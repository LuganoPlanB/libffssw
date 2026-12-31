#include "libffssw.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#define CHECK(expression) do { if (!(expression)) { \
    std::cerr << __LINE__ << ": " #expression "\n"; return false; \
} } while (false)

namespace {
struct Scratch {
    fs::path path;
    ~Scratch() { std::error_code error; fs::remove_all(path, error); }
};

struct Row {
    std::u16string name;
    ffssw_entry_id id;
    ffssw_inventory_entry entry;
};

using Rows = std::map<std::u16string, Row>;
using Reference = std::map<std::u16string, fs::directory_entry>;

std::vector<uint16_t> units(const fs::path &path) {
    const auto text = path.u16string();
    return {text.begin(), text.end()};
}

std::u16string utf16(std::span<const uint16_t> text) {
    return {text.begin(), text.end()};
}

Reference walk(const fs::path &root) {
    Reference paths;
    for (const auto &current : fs::recursive_directory_iterator(root)) {
        const auto relative = current.path().lexically_relative(root);
#ifndef _WIN32
        if (relative.native() == "raw-\\-\xff") {
            std::u16string encoded = u"raw-\\-";
            encoded.push_back(0xdcff);
            paths.emplace(encoded, current);
            continue;
        }
#endif
        paths.emplace(relative.u16string(), current);
    }
    return paths;
}

bool compare(ffssw::inventory_view &view, const Reference &reference, Rows &rows) {
    CHECK(view.info.entries == reference.size());
    CHECK(view.info.skipped == 0);
    std::array<ffssw_entry_id, 2> page;
    std::vector<uint16_t> storage;
    std::pair<std::u16string, ffssw_entry_id> previous;
    for (;;) {
        auto next = view.entries.next_page(page);
        CHECK(next);
        if (next->empty())
            break;
        for (auto id : *next) {
            auto path = view.entries.path(id, storage);
            CHECK(path);
            const auto relative = utf16(*path);
            auto expected = reference.find(relative);
            CHECK(expected != reference.end());
            auto name = view.entries.name(id, storage);
            CHECK(name);
            const auto basename = utf16(*name);
            const auto separator = relative.find_last_of(fs::path::preferred_separator);
            CHECK(basename == relative.substr(separator == relative.npos ? 0 : separator + 1));
            const auto ordinal = std::pair{basename, id};
            CHECK(previous < ordinal);
            previous = ordinal;
            auto entry = view.entries.entry(id);
            CHECK(entry && entry->name_units == basename.size());
            CHECK(entry->flags & FFSSW_INVENTORY_HAS_IDENTITY);
            CHECK(entry->flags & FFSSW_INVENTORY_HAS_NATIVE_ATTRIBUTES);
            CHECK(entry->flags & FFSSW_INVENTORY_HAS_MODIFIED_TIME);
            CHECK(entry->modified_nanoseconds < 1'000'000'000);
            const auto type = expected->second.symlink_status().type();
            const bool regular = type == fs::file_type::regular;
            CHECK(entry->kind == (type == fs::file_type::directory ?
                FFSSW_INVENTORY_KIND_DIRECTORY : FFSSW_INVENTORY_KIND_FILE));
            CHECK(bool(entry->flags & FFSSW_INVENTORY_REGULAR_FILE) == regular);
            CHECK(bool(entry->flags & FFSSW_INVENTORY_HAS_FILE_SIZE) == regular);
            if (regular)
                CHECK(entry->file_size == expected->second.file_size());
            CHECK(rows.emplace(relative, Row{basename, id, *entry}).second);
        }
    }
    CHECK(rows.size() == reference.size());
    for (const auto &[path, row] : rows) {
        const auto separator = path.find_last_of(fs::path::preferred_separator);
        const auto parent = separator == path.npos ? 0 : rows.at(path.substr(0, separator)).id;
        CHECK(row.entry.parent == parent);
    }
    const auto &a = rows.at(u"alias").entry.identity;
    const auto &b = rows.at(u"plain").entry.identity;
    CHECK(a.scope == b.scope && a.low == b.low && a.high == b.high);
    return true;
}

bool exercise(const fs::path &root) {
    fs::create_directory(root / "nested");
    std::ofstream(root / "plain") << "hello";
    fs::create_hard_link(root / "plain", root / "alias");
    std::ofstream(root / "nested" / fs::path{u8"\u00c9-\U0001f600"}) << "unicode";
    std::ofstream(root / "nested" / "plain") << "duplicate basename";
#ifndef _WIN32
    std::ofstream(root / "raw-\\-\xff") << "raw bytes";
    fs::create_symlink("nested", root / "symlink");
#endif
    const auto before_reference = walk(root);

    auto static_index = ffssw::index::open_folder(units(root));
    CHECK(static_index);
    auto fixed = static_index->inventory();
    CHECK(fixed && fixed->info.state == FFSSW_GENERATION_STATIC);
    auto latest = static_index->changes(&fixed->entries);
    CHECK(latest && (latest->info.flags & FFSSW_CHANGES_STATIC));
    CHECK(latest->info.flags & FFSSW_CHANGES_RECONCILE);
    CHECK(latest->info.inventory.entries == fixed->info.entries);
    std::array<ffssw_change, 1> hints;
    auto page_without_hints = latest->hints.next_page(hints);
    CHECK(page_without_hints && page_without_hints->empty());
    static_index = std::unexpected(FFSSW_SHUTDOWN);
    Rows static_rows;
    CHECK(compare(*fixed, before_reference, static_rows));

    auto cancelled_index = ffssw::index::open_folder(units(root));
    CHECK(cancelled_index);
    auto cancelled = cancelled_index->inventory();
    CHECK(cancelled);
    cancelled->entries.cancel();
    std::array<ffssw_entry_id, 1> page;
    auto stopped = cancelled->entries.next_page(page);
    CHECK(!stopped && stopped.error() == FFSSW_CANCELLED);

#ifndef _WIN32
    const int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(fd >= 0);
    auto live = ffssw::index::open_volume(ffssw::directory_fd(fd));
    ::close(fd);
    CHECK(live);
    auto pinned = live->inventory();
    CHECK(pinned && pinned->info.generation == 0);
    std::ofstream(root / "added") << "after pin";
    std::expected<ffssw::coverage, ffssw_status> refreshed;
    std::jthread writer([&] { refreshed = live->refresh(); });
    Rows old_rows;
    const bool old_matches = compare(*pinned, before_reference, old_rows);
    writer.join();
    CHECK(old_matches && refreshed == ffssw::coverage::complete);
    CHECK(pinned->info.generation == 0 && !old_rows.contains(u"added"));
    auto updated = live->inventory();
    CHECK(updated && updated->info.generation == 1 && updated->info.state == FFSSW_GENERATION_FRESH);
    Rows updated_rows;
    CHECK(compare(*updated, walk(root), updated_rows));
    CHECK(updated_rows.contains(u"added"));
#endif
    return true;
}
}

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = fs::path(argv[1]) / ("inventory-" + std::to_string(unique));
    if (!fs::create_directory(path))
        return 2;
    const Scratch scratch{path};
    return exercise(path) ? 0 : 1;
}
