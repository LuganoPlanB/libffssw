#include "libffssw.h"
#include "windows/folder.h"
#include "core/handles.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
namespace fs = std::filesystem;
void check_impl(bool value, int line) {
    if (!value) throw std::runtime_error("folder_walk check failed at line " + std::to_string(line));
}
#define check(value) check_impl(bool(value), __LINE__)
int cancel(void*) { return 1; }
int cancel_once(void* context) { return ++*static_cast<int*>(context) == 2; }
struct DeleteDuringScan { std::wstring path; int calls{}; bool removed{}; };
int delete_during_scan(void* context) {
    auto& state = *static_cast<DeleteDuringScan*>(context);
    if (++state.calls == 2) state.removed = DeleteFileW(state.path.c_str()) != 0;
    return 0;
}
struct FixtureCleanup {
    fs::path path;
    ~FixtureCleanup() { std::error_code error; fs::remove_all(path, error); }
};
struct Fake final : ffssw::folder::Source {
    int calls{}; bool deny_root{}, cancel_now{};
    ffssw::folder::Listing list(const std::wstring&, ffssw_scan_cancel, void*) override {
        ++calls;
        if (deny_root || calls > 1) return {{}, true};
        // A reparse cycle must never cause another list call. Gone represents a
        // directory removed after the parent's enumeration, denied a denial.
        return {{{u"denied", {}, ffssw::EntryKind::directory, false}, {u"gone", {}, ffssw::EntryKind::directory, false},
            {u"cycle", {}, ffssw::EntryKind::directory, true}, {u"readable", {}, ffssw::EntryKind::file, false}}, false};
    }
};
std::set<std::u16string> paths(ffssw_index* index) {
    ffssw_query* query{};
    check(ffssw_query_create(index, nullptr, 0, 0, &query) == FFSSW_OK);
    std::set<std::u16string> result;
    for (;;) {
        uint32_t ids[2]; size_t count{};
        check(ffssw_query_next(query, ids, 2, &count) == FFSSW_OK);
        if (!count) break;
        for (size_t i = 0; i < count; ++i) {
            size_t required{};
            check(ffssw_path_copy(query, ids[i], nullptr, 0, &required) == FFSSW_BUFFER_TOO_SMALL);
            std::vector<uint16_t> buffer(required);
            check(ffssw_path_copy(query, ids[i], buffer.data(), buffer.size(), &required) == FFSSW_OK);
            std::u16string path; for (size_t j=0; j+1<required; ++j) path.push_back(char16_t(buffer[j]));
            result.insert(std::move(path));
        }
    }
    ffssw_query_release(query);
    return result;
}
int main() {
    // Fixture is below the build tree. Remove only the uniquely created root.
    fs::path fixture = fs::current_path() / (L"folder-fixture-" + std::to_wstring(GetCurrentProcessId()));
    try {
        check(fs::create_directory(fixture));
        auto root = L"\\\\?\\" + fixture.wstring();
        FixtureCleanup cleanup{fs::path(root)};
        fs::create_directory(root + L"\\nested space");
        std::ofstream(fs::path(root + L"\\nested space\\\u03a9.txt")) << "fixture";
        std::ofstream(fs::path(root + L"\\alpha")) << "fixture";
        check(CreateHardLinkW((root + L"\\second").c_str(), (root + L"\\alpha").c_str(), nullptr));
        std::wstring deep = root;
        std::u16string relative;
        std::set<std::u16string> expected{u"nested space", u"nested space\\\u03a9.txt", u"alpha", u"second"};
        for (int i=0; i<12; ++i) {
            deep += L"\\long-directory-component";
            check(CreateDirectoryW(deep.c_str(), nullptr));
            if (!relative.empty()) relative += u'\\';
            relative += u"long-directory-component";
            expected.insert(relative);
        }
        auto plain = fixture.wstring();
        std::vector<uint16_t> input(plain.begin(), plain.end());
        ffssw_index* index{}; uint64_t skipped{};
        check(ffssw_open_folder(input.data(), input.size(), nullptr, nullptr, &index, &skipped) == FFSSW_OK);
        check(skipped == 0 && paths(index) == expected);
        ffssw::ObjectKey alpha{}, second{};
        for (auto id : index->snapshot->ordered_ids()) {
            const auto name = index->snapshot->name(id);
            const bool directory = name == u"nested space" || name == u"long-directory-component";
            check(index->snapshot->entries()[id].kind ==
                  (directory ? ffssw::EntryKind::directory : ffssw::EntryKind::file));
            if (index->snapshot->name(id) == u"alpha") alpha = index->snapshot->entries()[id].identity;
            if (index->snapshot->name(id) == u"second") second = index->snapshot->entries()[id].identity;
        }
        check(alpha == second && alpha.low != 0);
        ffssw_index_release(index);
        std::ofstream(fs::path(root + L"\\vanish")) << "fixture";
        DeleteDuringScan deletion{root + L"\\vanish"};
        auto deletion_status = ffssw_open_folder(input.data(), input.size(), delete_during_scan,
            &deletion, &index, &skipped);
        check(deletion.removed && (deletion_status == FFSSW_OK || deletion_status == FFSSW_PARTIAL));
        check(paths(index) == expected && skipped <= 1);
        ffssw_index_release(index);
        check(CreateDirectoryW((root + L"\\empty").c_str(), nullptr));
        auto empty_path = plain + L"\\empty";
        std::vector<uint16_t> empty_input(empty_path.begin(), empty_path.end());
        check(ffssw_open_folder(empty_input.data(), empty_input.size(), nullptr, nullptr, &index, &skipped) == FFSSW_OK);
        check(paths(index).empty() && skipped == 0);
        ffssw_index_release(index);
        int calls = 0;
        check(ffssw_open_folder(input.data(), input.size(), cancel_once, &calls, &index, &skipped) == FFSSW_CANCELLED && !index);
        check(ffssw_open_folder(input.data(), input.size(), cancel, nullptr, &index, &skipped) == FFSSW_CANCELLED && !index);
        auto bad = input; bad[2] = 0;
        check(ffssw_open_folder(bad.data(), bad.size(), nullptr, nullptr, &index, &skipped) == FFSSW_INVALID_ARGUMENT);
        check(ffssw_open_folder(input.data(), SIZE_MAX, nullptr, nullptr, &index, &skipped) == FFSSW_INVALID_ARGUMENT);
        std::vector<uint16_t> missing = input; missing.push_back('x');
        check(ffssw_open_folder(missing.data(), missing.size(), nullptr, nullptr, &index, &skipped) == FFSSW_IO_ERROR && !index);
        Fake source; std::shared_ptr<const ffssw::Snapshot> snapshot;
        check(ffssw::folder::walk(L"root", source, nullptr, nullptr, snapshot, skipped) == FFSSW_PARTIAL);
        check(source.calls == 3 && skipped == 3 && snapshot->searchable_entries().size() == 4);
        source.calls = 0; source.deny_root = true;
        check(ffssw::folder::walk(L"root", source, nullptr, nullptr, snapshot, skipped) == FFSSW_IO_ERROR && !snapshot);
        source.calls = 0;
        check(ffssw::folder::walk(L"root", source, cancel, nullptr, snapshot, skipped) == FFSSW_CANCELLED && source.calls == 0);
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
