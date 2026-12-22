#include "support/journal_fixture.h"

namespace {
struct CancelFixture : Fixture {
    int opens{}, controls{};
    int cancel_at;
    bool cancelled;

    explicit CancelFixture(int page) : cancel_at(page), cancelled(page == 0) {
        records.push_back({10, 5, {}, 0, u"file"});
        pages[L"\\\\?\\D:\\"] = {{{u"file", {42, 10, 0}, EntryKind::file, false}}};
    }

    std::expected<HANDLE, Error> open(wchar_t drive) override {
        ++opens;
        return Fixture::open(drive);
    }

    std::expected<size_t, Error> control(HANDLE handle, DWORD code,
                                         std::span<const std::byte> in,
                                         std::span<std::byte> out) override {
        ++controls;
        auto result = Fixture::control(handle, code, in, out);
        if (code == FSCTL_ENUM_USN_DATA && enums == cancel_at)
            cancelled = true;
        return result;
    }

    static int probe(void *context) {
        return static_cast<CancelFixture *>(context)->cancelled;
    }
};

void check_cancel(int page, int requests) {
    CancelFixture io(page);
    auto result = open_volume(L'D', io, io, CancelFixture::probe, &io);
    CHECK(io.enums == page);
    CHECK(io.controls == requests);
    CHECK(io.opens == (page != 0));
    CHECK(io.closes == io.opens);
    CHECK(io.lists == 0);
    CHECK(!result && result.error().code == Code::cancelled);
}

void check_record_batch() {
    std::array<std::byte, 65536> page;
    put(page, 0, uint64_t{999});
    size_t size = 8;
    const Event entry{{10, 5, {}, 0, u"file"}, 0};
    for (int i = 0; i < 128; ++i)
        size += encode(std::span{page}.subspan(size), entry);
    int polls = 0;
    auto result = parse_enumeration(std::span{page}.first(size),
        [](void *context) -> int { return ++*static_cast<int *>(context) == 2; }, &polls);
    CHECK(!result && result.error().code == Code::cancelled);
}
} // namespace

int main() {
    try {
        check_cancel(0, 0);
        check_cancel(1, 3);
        check_cancel(2, 4);
        check_record_batch();
        CancelFixture io(-1);
        auto result = open_volume(L'D', io, io, CancelFixture::probe, &io);
        CHECK(result && result->skipped == 0);
        CHECK(manifest(*result->snapshot).contains(u"file"));
        CHECK(io.enums == 2 && io.controls == 4 && io.closes == 1);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
