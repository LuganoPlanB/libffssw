#include <libffssw.hpp>

#include "core/handles.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {

static_assert(!std::is_invocable_v<decltype(&ffssw::query::next_page), ffssw::query &,
                                  std::vector<ffssw_entry_id>>);
static_assert(!std::is_invocable_v<decltype(&ffssw::query::path), const ffssw::query &,
                                  ffssw_entry_id, std::vector<uint16_t>>);
static_assert(!std::is_invocable_v<decltype(&ffssw::query::name), const ffssw::query &,
                                  ffssw_entry_id, std::vector<uint16_t>>);

void check(bool value, const std::source_location where = std::source_location::current()) {
    if (!value)
        throw std::runtime_error("cpp_iteration line " + std::to_string(where.line()));
}

constexpr std::u16string_view old_name = u"\u03bb\U0001f408.txt";
constexpr std::u16string_view new_name = u"renamed.txt";

ffssw::SourceSnapshot snapshot(bool updated) {
    ffssw::CatalogBuilder builder;
    check(builder.add(ffssw::root_id, {1, 1, 0}, u"dir", ffssw::EntryKind::directory).value() == 1);
    check(builder.add(1, {1, 2, 0}, updated ? new_name : old_name, ffssw::EntryKind::file).value() == 2);
    if (updated)
        check(builder.add(1, {1, 3, 0}, u"another.txt", ffssw::EntryKind::file).value() == 3);
    auto frozen = std::move(builder).freeze();
    check(frozen.has_value());
    return {std::make_shared<const ffssw::Snapshot>(std::move(*frozen)), 0,
            {updated ? std::byte{2} : std::byte{1}}};
}

struct Script : ffssw::Source {
    ffssw::SourceCapabilities capabilities() const noexcept override { return {true, false}; }
    std::expected<ffssw::SourceSnapshot, ffssw_status> scan(ffssw::ScanCancellation) override {
        return snapshot(false);
    }
    std::expected<ffssw::SourceChanges, ffssw_status>
    changes(const ffssw::SourceSnapshot &before, ffssw::ScanCancellation) override {
        return ffssw::SourceChanges{before.token, snapshot(true)};
    }
};

} // namespace

// Inject a deterministic source at acquisition. Query, refresh and release
// all use the production C ABI implementation.
extern "C" ffssw_status ffssw_open_volume(ffssw_root, ffssw_scan_cancel cancel,
    void *context, ffssw_index **out, uint64_t *skipped, ffssw_volume_cursor *cursor) {
    *out = nullptr;
    *skipped = 0;
    *cursor = {};
    auto index = std::make_unique<ffssw_index>();
    index->source = std::make_unique<Script>();
    const auto status = ffssw_rebuild(index.get(), cancel, context);
    if (status == FFSSW_OK)
        *out = index.release();
    return status;
}

namespace {

using row = std::pair<ffssw_entry_id, std::u16string>;

std::vector<row> collect_c(const ffssw_index *index) {
    ffssw_query *raw{};
    check(ffssw_query_create(index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    const std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)> cursor(raw, ffssw_query_release);
    std::vector<row> rows;
    for (;;) {
        ffssw_entry_id id{};
        size_t written{};
        check(ffssw_query_next(cursor.get(), &id, 1, &written) == FFSSW_OK);
        if (written == 0)
            return rows;
        uint16_t path[64]{};
        size_t required{};
        check(ffssw_path_copy(cursor.get(), id, path, std::size(path), &required) == FFSSW_OK);
        rows.emplace_back(id, std::u16string(path, path + required - 1));
    }
}

std::vector<row> collect_cpp(ffssw::query &cursor) {
    std::array<ffssw_entry_id, 1> ids{};
    std::vector<uint16_t> storage;
    std::vector<row> rows;
    for (;;) {
        auto page = cursor.next_page(ids);
        check(page.has_value());
        if (page->empty())
            return rows;
        check(page->data() == ids.data());
        const auto path = cursor.path(page->front(), storage);
        check(path && path->data() == storage.data() && storage[path->size()] == 0);
        rows.emplace_back(page->front(), std::u16string(path->begin(), path->end()));
    }
}

void pinned_and_unicode() {
    auto cpp_index = ffssw::index::open_volume(ffssw::drive_letter('D'));
    check(cpp_index.has_value());
    auto pinned = cpp_index->search();
    check(pinned.has_value());
    const auto before = cpp_index->generation();
    check(before && before->generation == 1);

    ffssw_index *raw{};
    uint64_t skipped{};
    ffssw_volume_cursor journal{};
    check(ffssw_open_volume(ffssw_root_drive_letter('D'), nullptr, nullptr, &raw, &skipped, &journal) == FFSSW_OK);
    const std::unique_ptr<ffssw_index, decltype(&ffssw_index_release)> c_index(raw, ffssw_index_release);
    const auto old_rows = collect_c(c_index.get());
    check(old_rows.size() == 2 && old_rows.back().second == u"dir\\\u03bb\U0001f408.txt");

    check(cpp_index->refresh() == ffssw::coverage::complete);
    check(ffssw_refresh(c_index.get(), nullptr, nullptr) == FFSSW_OK);
    const auto after = cpp_index->generation();
    check(after && after->generation == 2);
    auto current = cpp_index->search();
    check(current.has_value());
    check(cpp_index->shutdown().has_value());
    cpp_index = std::unexpected(FFSSW_SHUTDOWN);

    check(collect_cpp(*pinned) == old_rows);
    check(collect_cpp(*current) == collect_c(c_index.get()));
    std::vector<uint16_t> text(64);
    const auto *const buffer = text.data();
    const auto name = pinned->name(old_rows.back().first, text);
    check(name && std::ranges::equal(*name, old_name) && name->data() == buffer);
    const auto renamed = current->name(old_rows.back().first, text);
    check(renamed && std::ranges::equal(*renamed, new_name) && renamed->data() == buffer);
    const auto invalid = pinned->path(std::numeric_limits<ffssw_entry_id>::max(), text);
    check(!invalid && invalid.error() == FFSSW_INVALID_ARGUMENT);
    const auto root = pinned->path(0, text);
    check(root && root->empty() && text[0] == 0);
}

void empty_and_interrupted() {
    auto index = ffssw::index::open_volume(ffssw::drive_letter('D'));
    check(index.has_value());
    constexpr uint16_t missing[]{'x', 'y', 'z'};
    auto empty = index->search(missing);
    check(empty.has_value());
    std::array<ffssw_entry_id, 1> ids{};
    const auto end = empty->next_page(ids);
    check(end && end->empty());

    ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE};
    auto cursor = index->search(options);
    check(cursor.has_value());
    const auto invalid = cursor->next_page({});
    check(!invalid && invalid.error() == FFSSW_INVALID_ARGUMENT);
    const auto page = cursor->next_page(ids);
    check(page && page->size() == 1);
    cursor->cancel();
    const auto cancelled = cursor->next_page(ids);
    check(!cancelled && cancelled.error() == FFSSW_CANCELLED);
}

} // namespace

int main() try {
    pinned_and_unicode();
    empty_and_interrupted();
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
