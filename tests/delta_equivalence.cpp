#include "support/delta_fixture.h"

using namespace ffssw::test_delta;

namespace {
using Contents = std::map<std::u16string, std::pair<ObjectKey, EntryKind>>;

Contents scan(Volume& volume) {
    const auto fresh = open_volume(L'D', volume, volume);
    CHECK(fresh && !fresh->skipped);
    const auto& snapshot = *fresh->snapshot;
    Contents result;
    for (auto id : snapshot.ordered_ids()) {
        std::u16string path(snapshot.name(id));
        const auto& entry = snapshot.entries()[id];
        for (auto parent = entry.parent; parent != root_id; parent = snapshot.entries()[parent].parent)
            path = std::u16string(snapshot.name(parent)) + u'\\' + path;
        CHECK(result.emplace(std::move(path), std::pair{entry.identity, entry.kind}).second);
    }
    return result;
}

Contents read(ffssw_query& reader) {
    Contents result;
    EntryId hits[16];
    std::size_t written{};
    do {
        CHECK(ffssw_query_next(&reader, hits, std::size(hits), &written) == FFSSW_OK);
        for (auto id : std::span{hits}.first(written)) {
            uint16_t buffer[256];
            std::size_t required{};
            CHECK(ffssw_path_copy(&reader, id, buffer, std::size(buffer), &required) == FFSSW_OK);
            const auto& entry = reader.snapshot->entries()[id];
            CHECK(result.emplace(std::u16string(buffer, buffer + required - 1),
                                 std::pair{entry.identity, entry.kind}).second);
        }
    } while (written);
    return result;
}
}

int main(int argc, char** argv) try {
    CHECK(argc == 1 || argc == 2);
    const std::string_view control = argc == 2 ? argv[1] : "";
    CHECK(control.empty() || control == "wrong-oracle" || control == "retained-reader");
    auto volume = std::make_shared<Volume>();
    volume->add(root, 5, 10, u"A", EntryKind::directory);
    volume->add(root, 5, 11, u"B", EntryKind::directory);
    volume->add(root + L"A", 10, 12, u"nested", EntryKind::directory);
    volume->add(root + L"A\\nested", 12, 20, u"old.txt");
    auto initial = open_volume(L'D', *volume, *volume);
    CHECK(initial && !initial->skipped);
    std::weak_ptr<const Snapshot> first = initial->snapshot;
    auto index = make_live_index(L'D', std::move(*initial), volume, volume);
    auto first_reader = query(*index);
    auto retained = control == "retained-reader" ? query(*index) : Query(nullptr, ffssw_query_release);
    const auto first_contents = scan(*volume);
    auto check_refresh = [&](bool fallback) {
        const auto enumerations = volume->enums;
        const auto before = generation(*index);
        CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
        CHECK((volume->enums != enumerations) == fallback);
        CHECK(generation(*index).generation == before.generation + 1);
        auto expected = scan(*volume);
        if (control == "wrong-oracle") expected.erase(u"A\\new.txt");
        CHECK(read(*query(*index)) == expected);
        return expected;
    };

    volume->add(root + L"A", 10, 21, u"new.txt");
    volume->event(21, 10, u"new.txt", USN_REASON_FILE_CREATE);
    const auto second_contents = check_refresh(false);
    auto second_reader = query(*index);
    std::weak_ptr<const Snapshot> second = second_reader->snapshot;

    volume->pages.at(root + L"A\\nested").entries.clear();
    std::erase_if(volume->records, [](const auto& record) { return record.file == 20; });
    volume->event(20, 12, u"old.txt", USN_REASON_FILE_DELETE);
    volume->pages.at(root + L"B").entries.push_back({u"link.txt", {42, 21, 0}, EntryKind::file});
    volume->event(21, 11, u"link.txt", USN_REASON_FILE_CREATE);
    for (uint64_t id = 100; id < 200; ++id) {
        const auto digits = std::to_string(id);
        auto name = u"bulk-" + std::u16string(digits.begin(), digits.end());
        volume->add(root + L"B", 11, id, name);
        volume->event(id, 11, std::move(name), USN_REASON_FILE_CREATE);
    }
    const auto third_contents = check_refresh(false);
    CHECK(!third_contents.contains(u"A\\nested\\old.txt"));
    CHECK(third_contents.at(u"B\\link.txt") == third_contents.at(u"A\\new.txt"));
    auto third_reader = query(*index);
    std::weak_ptr<const Snapshot> third = third_reader->snapshot;

    auto& dir = volume->pages.at(root).entries.front();
    dir.name = u"C";
    volume->records.front().name = u"C";
    for (auto suffix : {L"", L"\\nested"}) {
        auto page = volume->pages.extract(root + L"A" + suffix);
        page.key() = root + L"C" + suffix;
        volume->pages.insert(std::move(page));
        auto identity = volume->identities.extract(root + L"A" + suffix);
        identity.key() = root + L"C" + suffix;
        volume->identities.insert(std::move(identity));
    }
    volume->event(10, 5, u"C", USN_REASON_RENAME_NEW_NAME, FILE_ATTRIBUTE_DIRECTORY);
    const auto fourth_contents = check_refresh(true);
    CHECK(fourth_contents.contains(u"C\\nested") && fourth_contents.contains(u"C\\new.txt"));
    auto fourth_reader = query(*index);
    std::weak_ptr<const Snapshot> fourth = fourth_reader->snapshot;

    volume->add(root + L"C\\nested", 12, 300, u"overflow.txt");
    volume->event(300, 12, u"overflow.txt", USN_REASON_FILE_CREATE);
    volume->first = static_cast<int64_t>(volume->events.size() * 100);
    const auto before_gap = generation(*index);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_REBUILD_REQUIRED);
    CHECK(generation(*index).generation == before_gap.generation);
    CHECK(read(*query(*index)) == fourth_contents);
    CHECK(ffssw_rebuild(index.get(), nullptr, nullptr) == FFSSW_OK);
    CHECK(generation(*index).generation == before_gap.generation + 1);
    const auto fifth_contents = scan(*volume);
    CHECK(fifth_contents.contains(u"C\\nested\\overflow.txt"));
    CHECK(read(*query(*index)) == fifth_contents);

    CHECK(read(*first_reader) == first_contents);
    CHECK(read(*second_reader) == second_contents);
    CHECK(read(*third_reader) == third_contents);
    CHECK(read(*fourth_reader) == fourth_contents);
    CHECK(!first.expired() && !second.expired() && !third.expired() && !fourth.expired());
    second_reader.reset();
    CHECK(second.expired() && !first.expired());
    first_reader.reset();
    third_reader.reset();
    fourth_reader.reset();
    CHECK(first.expired() && third.expired() && fourth.expired());
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
