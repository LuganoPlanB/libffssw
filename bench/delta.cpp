#include "support/delta_fixture.h"

#include <Psapi.h>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <thread>

using namespace ffssw::test_delta;

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::u16string_view marker = u"new-visibility-marker";
constexpr std::size_t directories = 160;

std::size_t integer(std::string_view text) {
    std::size_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    CHECK(error == std::errc{} && end == text.data() + text.size() && value);
    return value;
}

std::u16string number(std::size_t value) {
    const auto text = std::to_string(value);
    return {text.begin(), text.end()};
}

PROCESS_MEMORY_COUNTERS_EX memory() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    CHECK(GetProcessMemoryInfo(GetCurrentProcess(),
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)));
    return counters;
}

std::uint64_t digest(const Snapshot& snapshot) {
    std::uint64_t hash = 14695981039346656037ULL;
    auto add = [&](std::uint64_t value) { hash = (hash ^ value) * 1099511628211ULL; };
    for (auto id : snapshot.ordered_ids()) {
        uint16_t path[128];
        const auto copied = copy_windows_path(snapshot, id, path);
        CHECK(copied && copied->copied);
        for (auto unit : std::span{path}.first(copied->required)) add(unit);
        const auto& entry = snapshot.entries()[id];
        add(entry.identity.scope);
        add(entry.identity.low);
        add(entry.identity.high);
        add(static_cast<uint64_t>(entry.kind));
    }
    return hash;
}
}

int main(int argc, char** argv) try {
    CHECK(argc == 5 || argc == 6);
    const auto entries = integer(argv[1]);
    const auto edits = integer(argv[2]);
    const auto warm = integer(argv[3]);
    const std::string_view mode = argv[4];
    const std::string_view control = argc == 6 ? argv[5] : "";
    CHECK(entries >= directories && entries <= 100000 && edits <= 10000 && warm <= 1000);
    CHECK(mode == "refresh" || mode == "rebuild");
    CHECK(control.empty() || control == "wrong" || control == "slow");
    auto volume = std::make_shared<Volume>();
    std::vector<std::wstring> paths;
    for (std::size_t i = 0; i < directories; ++i) {
        const auto name = u"group-" + number(i);
        volume->add(root, 5, 10 + i, name, EntryKind::directory);
        paths.push_back(root + std::wstring(name.begin(), name.end()));
    }
    for (std::size_t i = 0; i < entries; ++i) {
        const auto parent = i % directories;
        volume->add(paths[parent], 10 + parent, 1000 + i, u"old-" + number(i));
    }
    const auto initial = open_volume(L'D', *volume, *volume);
    CHECK(initial && initial->snapshot->searchable_entries().size() == entries + directories);
    const auto before_digest = digest(*initial->snapshot);
    for (std::size_t i = 0; i < edits; ++i) {
        const auto parent = i % directories;
        auto name = i == 0 ? std::u16string(marker) : u"new-" + number(i);
        volume->add(paths[parent], 10 + parent, 300000 + i, name);
        volume->event(300000 + i, 10 + parent, std::move(name), USN_REASON_FILE_CREATE);
    }
    const auto setup = memory();
    std::cout << std::setprecision(17);
    std::cout << "fixture " << entries << ' ' << edits << ' ' << before_digest << '\n';
    std::cout << "setup " << setup.PrivateUsage << ' ' << setup.PeakPagefileUsage << '\n';
    for (std::size_t sample = 0; sample <= warm; ++sample) {
        auto index = make_live_index(L'D', *initial, volume, volume);
        auto pinned = query(*index);
        auto before = memory();
        const auto enumerations = volume->enums;
        const auto start = Clock::now();
        if (control == "slow") std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto status = mode == "refresh" ? ffssw_refresh(index.get(), nullptr, nullptr)
                                               : ffssw_rebuild(index.get(), nullptr, nullptr);
        CHECK(status == FFSSW_OK);
        auto visible = query(*index, marker);
        EntryId id{};
        std::size_t written{};
        CHECK(ffssw_query_next(visible.get(), &id, 1, &written) == FFSSW_OK && written == 1);
        const auto milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const auto after = memory();
        CHECK(visible->snapshot->entries()[id].identity.low == 300000);
        CHECK(generation(*index).generation == 1 && pinned->snapshot != visible->snapshot);
        CHECK(pinned->snapshot->searchable_entries().size() == entries + directories);
        CHECK((volume->enums != enumerations) == (mode == "rebuild"));
        const auto count = visible->snapshot->searchable_entries().size();
        CHECK(count == entries + directories + edits);
        const auto signature = digest(*visible->snapshot) + (control == "wrong" ? 1 : 0);
        std::cout << (sample == 0 ? "first" : "warm") << ' ' << milliseconds << ' '
                  << before.PrivateUsage << ' ' << after.PrivateUsage << ' ' << after.PeakPagefileUsage
                  << ' ' << count << ' ' << signature << '\n';
    }
    const auto fresh = open_volume(L'D', *volume, *volume);
    CHECK(fresh && !fresh->skipped);
    CHECK(digest(*initial->snapshot) == before_digest);
    std::cout << "oracle " << fresh->snapshot->searchable_entries().size() << ' '
              << digest(*fresh->snapshot) << '\n';
#if defined(_M_X64)
    constexpr auto architecture = "x64";
#else
    constexpr auto architecture = "arm64";
#endif
    std::cout << "compiler " << _MSC_FULL_VER << ' ' << _MSVC_LANG << ' '
              << FFSSW_MEASURE_CONFIG << ' ' << architecture << '\n';
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
