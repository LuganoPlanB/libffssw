#include "core/handles.h"
#include <array>
#include <iostream>
#include <set>
#include <limits>
#include <deque>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
using namespace ffssw;
static ffssw_query_term term(std::u16string_view text) {
    // Keep ABI storage alive without aliasing char16_t through uint16_t.
    static std::deque<std::vector<uint16_t>> storage;
    storage.emplace_back(text.begin(), text.end());
    return {storage.back().data(), text.size()};
}
static std::set<std::u16string> collect(ffssw_query *query) {
    std::set<std::u16string> result;
    ffssw_entry_id id;
    size_t written;
    for (;;) {
        if (ffssw_query_next(query, &id, 1, &written) != FFSSW_OK)
            std::abort();
        if (!written)
            break;
        std::array<uint16_t, 100> path{};
        size_t required;
        if (ffssw_path_copy(query, id, path.data(), path.size(), &required) != FFSSW_OK)
            std::abort();
        result.emplace(path.begin(), path.begin() + required - 1);
    }
    ffssw_query_release(query);
    return result;
}
int main() {
    CatalogBuilder builder;
    auto dir = builder.add(0, {1, 1, 0}, u"dir", EntryKind::directory);
    CHECK(dir);
    CHECK(builder.add(*dir, {1, 2, 0}, u"Alpha.txt", EntryKind::file));
    CHECK(builder.add(0, {1, 3, 0}, u"beta.TXT", EntryKind::file));
    CHECK(builder.add(0, {1, 4, 0}, u"literal\\name.x\\y", EntryKind::file));
    CHECK(builder.add(0, {1, 5, 0}, u"\u00c4", EntryKind::file));
    const std::u16string escaped{char16_t(0xdcff)};
    CHECK(builder.add(0, {1, 6, 0}, escaped, EntryKind::file));
    auto frozen = std::move(builder).freeze();
    CHECK(frozen);
    ffssw_index index(std::make_shared<const Snapshot>(std::move(*frozen)));
    ffssw_query *query{};
    auto alpha = term(u"alpha");
    CHECK(ffssw_query_create(&index, alpha.text, alpha.units, FFSSW_MATCH_IGNORE_CASE, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"dir/Alpha.txt"});
    auto lower = term(u"\u00e4");
    CHECK(ffssw_query_create(&index, lower.text, lower.units, FFSSW_MATCH_IGNORE_CASE, &query) == FFSSW_OK);
    CHECK(collect(query).empty());
    ffssw_query_options options{};
    options.size = sizeof(options);
    options.flags = FFSSW_QUERY_FILES_ONLY | FFSSW_QUERY_DIRECTORIES_ONLY;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_INVALID_ARGUMENT && !query);
    options.flags = FFSSW_QUERY_FILES_ONLY;
    options.mode = FFSSW_MATCH_IGNORE_CASE;
    std::array terms{term(u"alpha"), term(u"beta")};
    options.terms = terms.data(); options.term_count = terms.size();
    options.combination = FFSSW_QUERY_OR;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK((collect(query) == std::set<std::u16string>{u"dir/Alpha.txt", u"beta.TXT"}));
    options.combination = FFSSW_QUERY_AND;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query).empty());
    options.terms = nullptr; options.term_count = 0;
    options.flags = FFSSW_QUERY_DIRECTORIES_ONLY;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"dir"});
    options.flags = FFSSW_QUERY_FILES_ONLY;
    auto extension = term(u"txt");
    options.extension = extension.text; options.extension_units = extension.units;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK((collect(query) == std::set<std::u16string>{u"dir/Alpha.txt", u"beta.TXT"}));
    extension = term(u"x\\y"); options.extension = extension.text; options.extension_units = extension.units;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"literal\\name.x\\y"});
    options.extension = nullptr; options.extension_units = 0;
    auto pattern = term(u"dir/*.txt");
    options.terms = &pattern; options.term_count = 1;
    options.flags = FFSSW_QUERY_WILDCARD | FFSSW_QUERY_FULL_PATH;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"dir/Alpha.txt"});
    pattern = term(u"*.txt");
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"beta.TXT"});
    pattern = term(u"^Alpha.*txt$"); options.flags = FFSSW_QUERY_REGEX;
#ifdef FFSSW_ENABLE_REGEX
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{u"dir/Alpha.txt"});
#else
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_UNSUPPORTED && !query);
#endif
    options.flags = FFSSW_QUERY_FILES_ONLY;
    options.size = 0;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_INVALID_ARGUMENT && !query);
    options.size = sizeof(options);
    options.extension = reinterpret_cast<const uint16_t *>(1);
    options.extension_units = std::numeric_limits<size_t>::max();
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_INVALID_ARGUMENT && !query);
    options.extension = nullptr; options.extension_units = 0;
    for (const auto &invalid : {std::u16string{char16_t(0xd800)}, std::u16string{char16_t(0xdc00)},
             std::u16string{char16_t(0xdcc3), char16_t(0xdca9)}, std::u16string{u'a', 0}}) {
        const auto bad = term(invalid);
        CHECK(ffssw_query_create(&index, bad.text, bad.units, 0, &query) == FFSSW_INVALID_ARGUMENT && !query);
        pattern = bad;
        for (const auto flags : {FFSSW_QUERY_FILES_ONLY, FFSSW_QUERY_WILDCARD, FFSSW_QUERY_REGEX}) {
            options.flags = flags;
            CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_INVALID_ARGUMENT && !query);
        }
        options.flags = FFSSW_QUERY_FILES_ONLY; options.term_count = 0;
        options.extension = bad.text; options.extension_units = bad.units;
        CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_INVALID_ARGUMENT && !query);
        options.term_count = 1; options.extension = nullptr; options.extension_units = 0;
    }
    auto raw = term(escaped);
    CHECK(ffssw_query_create(&index, raw.text, raw.units, 0, &query) == FFSSW_OK);
    CHECK(collect(query) == std::set<std::u16string>{escaped});
    CHECK(ffssw_query_create(&index, nullptr, 0, 0, &query) == FFSSW_OK);
    std::array<uint16_t, 4> short_path{123, 123, 123, 123}; size_t required = 99;
    CHECK(ffssw_path_copy(query, 2, short_path.data(), short_path.size(), &required) == FFSSW_BUFFER_TOO_SMALL);
    CHECK(required == 14 && short_path[0] == 123 && short_path[3] == 123);
    CHECK(ffssw_name_copy(query, 2, short_path.data(), short_path.size(), &required) == FFSSW_BUFFER_TOO_SMALL);
    CHECK(required == 10 && short_path[0] == 123);
    CHECK(ffssw_path_copy(query, UINT32_MAX, nullptr, 0, &required) == FFSSW_INVALID_ARGUMENT && required == 0);
    CHECK(ffssw_name_copy(query, UINT32_MAX, nullptr, 0, &required) == FFSSW_INVALID_ARGUMENT && required == 0);
    ffssw_query_cancel(query);
    ffssw_entry_id id; size_t written = 99;
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_CANCELLED && written == 0);
    ffssw_query_release(query);
    options.flags = FFSSW_QUERY_FILES_ONLY; options.term_count = 0;
    CHECK(ffssw_query_create_ex(&index, &options, &query) == FFSSW_OK);
    ffssw_query_cancel(query); written = 99;
    CHECK(ffssw_query_next(query, &id, 1, &written) == FFSSW_CANCELLED && written == 0);
    ffssw_query_release(query);
    ffssw_generation generation{};
    index.token.resize(24, std::byte{1});
    CHECK(ffssw_get_generation(&index, &generation) == FFSSW_OK);
    CHECK(generation.cursor.volume_serial == 0 && generation.cursor.journal_id == 0 && generation.cursor.next_usn == 0);
}
