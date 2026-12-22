#include "support/journal_fixture.h"
#include "windows/ntfs/checkpoint.h"
#include "windows/ntfs/publication.h"

namespace {
struct Trace : Fixture {
    std::vector<DWORD> calls;
    std::expected<size_t, Error> control(HANDLE handle, DWORD code,
                                         std::span<const std::byte> in,
                                         std::span<std::byte> out) override {
        calls.push_back(code);
        return Fixture::control(handle, code, in, out);
    }
};

void seal(std::vector<std::byte> &bytes) {
    put(bytes, 72, uint64_t{});
    uint64_t checksum = 14695981039346656037ull;
    for (auto byte : bytes) {
        checksum ^= std::to_integer<unsigned>(byte);
        checksum *= 1099511628211ull;
    }
    put(bytes, 72, checksum);
}

std::vector<std::byte> legacy_windows(std::vector<std::byte> bytes) {
    // Schema 2 embedded the journal ID and cursor in the envelope.
    bytes.resize(bytes.size() - 24);
    put(bytes, 8, uint32_t{2});
    put(bytes, 16, uint64_t(bytes.size()));
    put(bytes, 32, uint64_t{7});
    put(bytes, 40, uint64_t{0});
    seal(bytes);
    return bytes;
}
} // namespace

int main() try {
    auto source = std::make_shared<Trace>();
    auto &trace = *source;
    const std::wstring root = L"\\\\?\\D:\\";
    trace.pages[root] = {{{u"before", {42, 20, 0}}}};
    trace.records = {{20, 5, {}, 0, u"before"}};
    auto view = open_volume(L'D', trace, trace);
    CHECK(view);
    const auto bytes = encode_checkpoint(*view->snapshot, {42, 7, 0}, view->skipped);
    const auto other_volume = encode_checkpoint(*view->snapshot, {99, 7, 0}, view->skipped);

    trace.pages[root].entries = {{u"after", {42, 20, 0}}};
    trace.records[0].name = u"after";
    trace.event(20, 5, u"after", USN_REASON_FILE_CREATE);
    trace.calls.clear();
    auto resumed = restore(L'D', bytes, trace, trace);
    CHECK(resumed && !resumed->rebuilt && resumed->view.journal.next.value == 100);
    CHECK(std::ranges::count(trace.calls, FSCTL_READ_USN_JOURNAL) == 1);
    CHECK(std::ranges::count(trace.calls, FSCTL_ENUM_USN_DATA) == 0);

    trace.calls.clear();
    const auto clean = restore(L'D', {}, trace, trace);
    CHECK(clean && clean->rebuilt);
    CHECK(manifest(*clean->view.snapshot) == manifest(*resumed->view.snapshot));
    CHECK(manifest(*clean->view.snapshot).contains(u"after"));
    const auto cold_calls = trace.calls;
    auto check_rebuild = [&](std::span<const std::byte> invalid) {
        trace.calls.clear();
        const auto result = restore(L'D', invalid, trace, trace);
        CHECK(result && result->rebuilt && trace.calls == cold_calls);
        CHECK(manifest(*result->view.snapshot) == manifest(*clean->view.snapshot));
    };

    // Unknown provider, token schema, name policy, corrupt length, and token
    // cursor outside the NTFS range, with a matching corruption check.
    for (size_t offset : {32u, 36u, 40u, 44u}) {
        auto invalid = bytes;
        put(invalid, offset, uint32_t{0xffffffff});
        seal(invalid);
        check_rebuild(invalid);
    }
    auto bad_cursor = bytes;
    put(bad_cursor, bad_cursor.size() - 8, uint64_t{1} << 63);
    seal(bad_cursor);
    check_rebuild(bad_cursor);
    check_rebuild(other_volume);
    check_rebuild(legacy_windows(bytes));
    check_rebuild(std::span(bytes).first(bytes.size() - 1));

    trace.volume = 99; // The opened handle identifies a different volume than the directory.
    trace.calls.clear();
    auto foreign = replay(L'D', {*view}, trace, trace);
    CHECK(!foreign && foreign.error().native == ERROR_JOURNAL_ENTRY_DELETED);
    CHECK(trace.calls == std::vector<DWORD>{FSCTL_GET_NTFS_VOLUME_DATA});
    trace.volume = 42;

    // Failed recovery leaves the prior published generation and token usable.
    auto index = make_live_index(L'D', resumed->view, source, source);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
    ffssw_generation prior{};
    CHECK(ffssw_get_generation(index.get(), &prior) == FFSSW_OK);
    const auto prior_snapshot = index->snapshot;
    const auto prior_token = index->token;
    trace.fail_enum = true;
    auto failed = restore(L'D', other_volume, trace, trace);
    CHECK(!failed && failed.error().native == ERROR_ACCESS_DENIED);
    ffssw_generation preserved{};
    CHECK(ffssw_get_generation(index.get(), &preserved) == FFSSW_OK);
    CHECK(preserved.generation == prior.generation && preserved.state == prior.state &&
          index->snapshot == prior_snapshot && index->token == prior_token);

    trace.pages[root].entries = {{u"later", {42, 20, 0}}};
    trace.records[0].name = u"later";
    trace.event(20, 5, u"later", USN_REASON_FILE_CREATE);
    CHECK(ffssw_refresh(index.get(), nullptr, nullptr) == FFSSW_OK);
    ffssw_generation updated{};
    CHECK(ffssw_get_generation(index.get(), &updated) == FFSSW_OK);
    CHECK(updated.generation == prior.generation + 1 && updated.cursor.next_usn == 200);
    CHECK(manifest(*index->snapshot).contains(u"later"));
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
