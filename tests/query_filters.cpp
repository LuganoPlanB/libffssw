#include "support/journal_fixture.h"
#include "support/reference.h"
#include "windows/folder.h"
#include "windows/ntfs/checkpoint.h"
#include "windows/ntfs/publication.h"

namespace {
struct Example {
    std::wstring_view path;
    EntryKind kind;
    std::wstring_view extension;
};

constexpr Example examples[] = {
    {L".hidden", EntryKind::file, L""},
    {L".hidden.TxT", EntryKind::file, L"TxT"},
    {L"A", EntryKind::directory, L""},
    {L"A\\item.txt", EntryKind::file, L"txt"},
    {L"archive.tar.gz", EntryKind::file, L"gz"},
    {L"folder.txt", EntryKind::directory, L"txt"},
    {L"trail.", EntryKind::file, L""},
    {L"Ä.TXT", EntryKind::file, L"TXT"},
};

const uint16_t *units(std::wstring_view text) {
    return reinterpret_cast<const uint16_t *>(text.data());
}

using Query = std::unique_ptr<ffssw_query, decltype(&ffssw_query_release)>;

std::vector<std::wstring> consume(Query query) {
    std::vector<std::wstring> result;
    for (;;) {
        ffssw_entry_id id{};
        size_t written{};
        CHECK(ffssw_query_next(query.get(), &id, 1, &written) == FFSSW_OK);
        if (!written)
            return result;
        CHECK(id != 0 && written == 1);
        size_t required{};
        CHECK(ffssw_path_copy(query.get(), id, nullptr, 0, &required) ==
              FFSSW_BUFFER_TOO_SMALL);
        std::vector<uint16_t> path(required);
        CHECK(ffssw_path_copy(query.get(), id, path.data(), path.size(), &required) == FFSSW_OK);
        result.emplace_back(path.begin(), path.end() - 1);
    }
}

std::wstring_view basename(std::wstring_view path) {
    const auto slash = path.find_last_of(L'\\');
    return slash == path.npos ? path : path.substr(slash + 1);
}

std::vector<std::wstring> expected(const std::vector<std::wstring> &order,
                                   std::span<const Example> truth, uint32_t flags,
                                   uint32_t mode, std::wstring_view term,
                                   std::wstring_view extension) {
    std::vector<std::wstring> result;
    for (const auto &path : order) {
        const auto row = std::ranges::find(truth, std::wstring_view(path), &Example::path);
        CHECK(row != truth.end());
        if ((flags & FFSSW_QUERY_FILES_ONLY) && row->kind != EntryKind::file)
            continue;
        if ((flags & FFSSW_QUERY_DIRECTORIES_ONLY) && row->kind != EntryKind::directory)
            continue;
        if (!extension.empty()) {
            if (row->extension.size() != extension.size())
                continue;
            const auto length = static_cast<int>(extension.size());
            if (CompareStringOrdinal(row->extension.data(), length, extension.data(), length,
                                     mode == FFSSW_MATCH_IGNORE_CASE) != CSTR_EQUAL)
                continue;
        }
        const auto text = flags & FFSSW_QUERY_FULL_PATH ? row->path : basename(row->path);
        const reference::Name name{1, std::wstring(text)};
        const auto match = reference::scan(std::span(&name, 1), term,
            mode == FFSSW_MATCH_EXACT ? MatchMode::exact : MatchMode::ordinal_ignore_case);
        CHECK(match);
        if (!match->empty())
            result.push_back(path);
    }
    return result;
}

void check_queries(const ffssw_index &index, std::span<const Example> truth) {
    ffssw_query *raw{};
    CHECK(ffssw_query_create(&index, nullptr, 0, FFSSW_MATCH_EXACT, &raw) == FFSSW_OK);
    const auto order = consume(Query(raw, ffssw_query_release));
    CHECK(order.size() == truth.size());
    for (uint32_t flag : {0u, FFSSW_QUERY_FILES_ONLY, FFSSW_QUERY_DIRECTORIES_ONLY}) {
        for (auto target : {0u, FFSSW_QUERY_FULL_PATH}) {
            for (auto mode : {FFSSW_MATCH_EXACT, FFSSW_MATCH_IGNORE_CASE}) {
                for (std::wstring_view term : {L"", L".", L"A\\", L"Ä", L"ä"}) {
                    for (std::wstring_view ext : {L"", L"txt", L"TXT", L"gz", L"tar"}) {
                        const ffssw_query_term needle{units(term), term.size()};
                        const ffssw_query_options options{FFSSW_QUERY_OPTIONS_V1_SIZE,
                            flag | target, mode, 0, &needle, 1, FFSSW_QUERY_AND, units(ext), ext.size()};
                        CHECK(ffssw_query_create_ex(&index, &options, &raw) == FFSSW_OK);
                        CHECK(consume(Query(raw, ffssw_query_release)) ==
                              expected(order, truth, flag | target, mode, term, ext));
                    }
                }
            }
        }
    }
}

void check_invalid(const ffssw_index &index) {
    const ffssw_query_options valid{FFSSW_QUERY_OPTIONS_V1_SIZE};
    auto invalid = [&](const ffssw_query_options *options) {
        auto *raw = reinterpret_cast<ffssw_query *>(uintptr_t{1});
        CHECK(ffssw_query_create_ex(&index, options, &raw) == FFSSW_INVALID_ARGUMENT);
        CHECK(raw == nullptr);
    };
    invalid(nullptr);
    alignas(ffssw_query_options) uint32_t short_size = sizeof(short_size);
    invalid(reinterpret_cast<const ffssw_query_options *>(&short_size));
    auto options = valid;
    options.flags = FFSSW_QUERY_FILES_ONLY | FFSSW_QUERY_DIRECTORIES_ONLY;
    invalid(&options);
    options.flags = UINT32_C(0x80000000);
    invalid(&options);
    options = valid;
    options.mode = 2;
    invalid(&options);
    options = valid;
    options.reserved = 1;
    invalid(&options);
    options = valid;
    options.term_count = 1;
    invalid(&options);
    options = valid;
    options.extension_units = 1;
    invalid(&options);
    for (const auto ext : std::initializer_list<std::wstring_view>{
             L".txt", L"tar.gz", L"x/y", L"x\\y", {L"x\0y", 3}}) {
        options.extension = units(ext);
        options.extension_units = ext.size();
        invalid(&options);
    }
    struct Extended { ffssw_query_options base; uint64_t tail; };
    Extended extended{valid, UINT64_MAX};
    extended.base.size = sizeof(extended);
    ffssw_query *raw{};
    CHECK(ffssw_query_create_ex(&index, &extended.base, &raw) == FFSSW_OK);
    ffssw_query_release(raw);
}

struct Folder : folder::Source {
    folder::Listing list(const std::wstring &path, ffssw_scan_cancel, void *) override {
        std::vector<folder::Item> items;
        for (const auto &row : examples) {
            const auto name = basename(row.path);
            if ((name == row.path) != (path == L"root"))
                continue;
            items.push_back({std::u16string(name.begin(), name.end()), {}, row.kind, false});
        }
        if (path == L"root\\folder.txt")
            return {};
        return {std::move(items), false};
    }
};

std::shared_ptr<Fixture> ntfs_fixture() {
    auto fixture = std::make_shared<Fixture>();
    const std::wstring root = L"\\\\?\\D:\\";
    uint64_t file = 20;
    for (const auto &row : examples) {
        const auto name = basename(row.path);
        const bool at_root = name == row.path;
        const auto id = row.path == L"A" ? uint64_t{10} : file++;
        const DWORD attributes = row.kind == EntryKind::directory ? FILE_ATTRIBUTE_DIRECTORY : 0;
        const std::u16string text(name.begin(), name.end());
        fixture->records.push_back({id, at_root ? uint64_t{5} : uint64_t{10}, {}, attributes, text});
        fixture->pages[at_root ? root : root + L"A"].entries.push_back({text, {42, id, 0}, row.kind});
    }
    return fixture;
}
}

int main() try {
    Folder folder;
    std::shared_ptr<const Snapshot> snapshot;
    uint64_t skipped{};
    CHECK(folder::walk(L"root", folder, nullptr, nullptr, snapshot, skipped) == FFSSW_OK);
    const ffssw_index folder_index(snapshot);
    check_queries(folder_index, examples);
    check_invalid(folder_index);

    auto fixture = ntfs_fixture();
    const auto fresh = open_volume(L'D', *fixture, *fixture);
    CHECK(fresh);
    auto live = make_live_index(L'D', *fresh, fixture, fixture);
    check_queries(*live, examples);
    const auto bytes = encode_checkpoint(*fresh->snapshot, {42, 7, 0}, fresh->skipped);
    const auto restored = restore(L'D', bytes, *fixture, *fixture);
    CHECK(restored && !restored->rebuilt);
    auto resumed = make_live_index(L'D', restored->view, fixture, fixture);
    check_queries(*resumed, examples);

    CatalogBuilder builder;
    CHECK(builder.add(root_id, {}, u"entry.txt"));
    auto unknown = std::move(builder).freeze();
    CHECK(unknown);
    const ffssw_index unknown_index(std::make_shared<const Snapshot>(std::move(*unknown)));
    constexpr Example unknown_row{L"entry.txt", EntryKind::unknown, L"txt"};
    check_queries(unknown_index, std::span(&unknown_row, 1));
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
