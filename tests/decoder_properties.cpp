#include "cache/codec.h"
#include "support/cache_fixture.h"
#include "support/journal_fixture.h"
#include "windows/ntfs/checkpoint.h"

#include <array>
#include <limits>
#include <random>

namespace {
constexpr size_t cache_budget = 8 * 1024;
constexpr size_t page_budget = 64 * 1024;
constexpr unsigned default_case_count = 8;
constexpr unsigned extended_case_count = 128;
constexpr std::array seeds{0x0000002au, 0x8c3ce07fu, 0xa52931bdu, 0xf6dce429u};

std::u16string name_for(std::mt19937 &random, unsigned index) {
    std::u16string name(1, char16_t(u'A' + index));
    const auto suffix_length = random() % 16;
    for (unsigned i = 0; i < suffix_length; ++i)
        name.push_back(char16_t(u'\u03b1' + random() % 16));
    return name;
}

void check_records(std::mt19937 &random) {
    std::array<std::byte, 1024> page{};
    const auto count = 2 + random() % 7;
    const uint64_t cursor = random();
    put(page, 0, cursor);
    std::vector<Event> expected;
    size_t written = 8;
    size_t last_record = written;
    for (unsigned i = 0; i < count; ++i) {
        expected.push_back({{(uint64_t{random()} << 32) | random(), random(),
                             {random()}, FILE_ATTRIBUTE_NORMAL, name_for(random, i)},
                            USN_REASON_FILE_CREATE});
        last_record = written;
        written += encode(std::span(page).subspan(written), expected.back());
    }

    auto packet = std::span(page).first(written);
    const auto decoded = parse_enumeration(packet);
    CHECK(decoded && decoded->next.value == cursor && decoded->records.size() == count);
    for (size_t i = 0; i < count; ++i) {
        const auto &actual = decoded->records[i];
        const auto &event = expected[i];
        CHECK(actual.file == event.record.file && actual.parent == event.record.parent);
        CHECK(actual.usn.value == event.record.usn.value && actual.name == event.record.name);
        CHECK(actual.attributes == event.record.attributes && actual.reason == event.reason);
    }

    for (size_t cut : {size_t{0}, size_t{7}, last_record + 1, written - 1}) {
        auto truncated = parse_enumeration(packet.first(cut));
        CHECK(!truncated && truncated.error().code == Code::malformed);
    }
    // Break the final record after at least one well-formed record.
    const auto reject = [&](size_t offset, auto value, Code error) {
        auto variant = page;
        put(variant, last_record + offset, value);
        auto result = parse_enumeration(std::span(variant).first(written));
        CHECK(!result && result.error().code == error);
    };
    reject(0, uint32_t{0}, Code::malformed);
    reject(0, uint32_t{63}, Code::malformed);
    reject(0, uint32_t{0xfffffff8}, Code::malformed);
    reject(4, uint16_t{3}, Code::unsupported);
    reject(6, uint16_t{1}, Code::unsupported);
    reject(56, uint16_t{1}, Code::malformed);
    reject(56, uint16_t{65534}, Code::malformed);
    reject(58, uint16_t{61}, Code::malformed);
    reject(58, uint16_t{58}, Code::malformed);
    reject(58, uint16_t{65534}, Code::malformed);
}

void check_page_budget() {
    constexpr size_t record_size = 64;
    const Event event{{1, 5, {}, 0, u"x"}, 0};
    std::vector<std::byte> page(page_budget + 8);
    for (size_t pos = 8; pos < page.size(); pos += record_size)
        CHECK(encode(std::span(page).subspan(pos), event) == record_size);
    auto oversized = parse_enumeration(page);
    CHECK(!oversized && oversized.error().code == Code::malformed);
    auto exact = std::span(page).first(page_budget);
    auto tail = exact.last(120);
    CHECK(encode(tail, {{2, 5, {}, 0, std::u16string(29, u'x')}, 0}) == tail.size());
    auto within_budget = parse_enumeration(exact);
    CHECK(within_budget && within_budget->records.size() == page_budget / record_size - 1);
}

void check_checkpoint(std::mt19937 &random) {
    CatalogBuilder builder;
    const auto parent = builder.add(root_id, {42, 5, 0}, u"parent", EntryKind::directory);
    CHECK(parent);
    const auto count = 1 + random() % 8;
    const auto object = uint64_t{random()};
    for (unsigned i = 0; i < count; ++i)
        CHECK(builder.add(*parent, {42, object, 0}, name_for(random, i), EntryKind::file));
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);

    const ffssw_volume_cursor cursor{42, random(), random()};
    const uint64_t skipped = random() % 4;
    auto bytes = encode_checkpoint(*snapshot, cursor, skipped, cache_budget);
    auto decoded = decode_checkpoint(bytes, cache_budget, cursor.volume_serial);
    CHECK(decoded && decoded->cursor.journal_id == cursor.journal_id &&
          decoded->cursor.next_usn == cursor.next_usn && decoded->skipped == skipped);
    CHECK(encode_checkpoint(decoded->snapshot, decoded->cursor, decoded->skipped, cache_budget) == bytes);
    CHECK(decoded->snapshot.entries().size() == snapshot->entries().size());
    for (EntryId id = 0; id < snapshot->entries().size(); ++id) {
        CHECK(decoded->snapshot.key(id) == snapshot->key(id));
        CHECK(decoded->snapshot.entries()[id].identity == snapshot->entries()[id].identity);
        CHECK(decoded->snapshot.entries()[id].kind == snapshot->entries()[id].kind);
    }

    const auto expect_invalid = [](auto result) {
        CHECK(!result && result.error() == cache::Error::invalid);
    };
    for (size_t cut : {size_t{0}, size_t{79}, bytes.size() - 1})
        expect_invalid(decode_checkpoint(std::span(bytes).first(cut), cache_budget));
    expect_invalid(decode_checkpoint(bytes, cache_budget, cursor.volume_serial + 1));

    const auto reject = [&](size_t offset, auto value) {
        auto variant = bytes;
        put(variant, offset, value);
        test::seal_checkpoint(variant);
        expect_invalid(decode_checkpoint(variant, cache_budget));
    };
    constexpr size_t header_size = 80;
    constexpr size_t record_size = 41;
    constexpr size_t child_record = header_size + 2 * record_size;
    reject(8, uint32_t{4});                           // Version.
    reject(16, uint64_t{bytes.size() + 1});            // Payload length.
    reject(44, uint32_t{4097});                       // Token length.
    reject(56, std::numeric_limits<uint64_t>::max());   // Entry count.
    reject(64, std::numeric_limits<uint64_t>::max());   // Name arena length.
    reject(child_record, uint64_t{43});               // Foreign object.
    reject(child_record + 24, uint64_t{1});            // Noncanonical name offset.
    reject(child_record + 32, uint32_t{0xffffffff});    // Name length.
    reject(child_record + 36, uint32_t{2});            // Parent cycle.
    reject(child_record + 36, uint32_t{0xffffffff});    // Parent outside catalogue.
    reject(child_record + 40, uint8_t{0xff});           // Unknown entry kind.
    for (size_t limit : {bytes.size() - 1, bytes.size()}) {
        auto limited = decode_checkpoint(bytes, limit);
        CHECK(!limited && limited.error() == cache::Error::too_large);
    }
}

struct MalformedJournal : Fixture {
    bool truncate = true;

    std::expected<size_t, Error> control(HANDLE handle, DWORD code, std::span<const std::byte> input,
                                         std::span<std::byte> output) override {
        auto read = Fixture::control(handle, code, input, output);
        if (truncate && read && code == FSCTL_READ_USN_JOURNAL)
            return *read - 1;
        return read;
    }
};

void check_transaction() {
    MalformedJournal source;
    const std::wstring root = L"\\\\?\\D:\\";
    source.records = {{20, 5, {}, 0, u"old"}};
    source.pages[root] = {{{u"old", {42, 20, 0}, EntryKind::file}}};
    auto initial = open_volume(L'D', source, source);
    CHECK(initial && initial->snapshot->name(1) == u"old");
    const ReplayState saved{*initial};
    source.pages[root].entries = {{u"new", {42, 21, 0}, EntryKind::file}};
    source.event(21, 5, u"new", USN_REASON_FILE_CREATE);
    const auto listings = source.lists;
    const auto rejected = replay(L'D', saved, source, source);
    CHECK(!rejected && rejected.error().code == Code::malformed && source.lists == listings);
    CHECK(saved.view.snapshot == initial->snapshot && saved.view.snapshot->name(1) == u"old" &&
          saved.view.journal.next.value == initial->journal.next.value);
    source.truncate = false;
    const auto resumed = replay(L'D', saved, source, source);
    CHECK(resumed && resumed->view.snapshot->name(1) == u"new" &&
          resumed->view.journal.next.value > saved.view.journal.next.value);

    auto invalid_checkpoint = encode_checkpoint(*saved.view.snapshot, {42, 7, 0}, 0, cache_budget);
    constexpr size_t first_child_parent = 80 + 41 + 36;
    put(invalid_checkpoint, first_child_parent, uint32_t{1});
    test::seal_checkpoint(invalid_checkpoint);
    source.records = {{21, 5, {}, 0, u"new"}};
    source.fail_enum = true;
    CHECK(!restore(L'D', invalid_checkpoint, source, source));
    source.fail_enum = false;
    const auto restored = restore(L'D', invalid_checkpoint, source, source);
    CHECK(restored && restored->rebuilt && restored->view.snapshot->name(1) == u"new");
    CHECK(saved.view.snapshot->name(1) == u"old");
}
}

int main() {
    wchar_t extent[2]{};
    const bool extended = GetEnvironmentVariableW(L"FFSSW_TEST_DECODER_EXTENDED", extent, 2) == 1 &&
                          extent[0] == L'1';
    const auto trials = extended ? extended_case_count : default_case_count;
    try {
        check_page_budget();
        check_transaction();
    } catch (const std::exception &error) {
        std::cerr << "Fixed decoder regression: " << error.what() << '\n';
        return 1;
    }
    for (const auto seed : seeds) {
        std::mt19937 random(seed);
        for (unsigned trial = 0; trial < trials; ++trial) {
            try {
                check_records(random);
                check_checkpoint(random);
            } catch (const std::exception &error) {
                std::cerr << "Decoder seed " << seed << ", trial " << trial << ": " << error.what() << '\n';
                return 1;
            }
        }
    }
    std::cout << seeds.size() * trials << " seeded cases plus fixed decoder regressions passed\n";
}
