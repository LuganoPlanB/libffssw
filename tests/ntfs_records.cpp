#include "windows/ntfs/volume.h"
#include <cstring>
#include <iostream>
using namespace winsearch::ntfs;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::cerr << __LINE__ << ": " #x "\n";                                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)
template <class T> void put(std::vector<std::byte> &b, size_t p, T v) {
    std::memcpy(b.data() + p, &v, sizeof(v));
}
static std::vector<std::byte> sample() {
    std::vector<std::byte> b(72);
    put<uint64_t>(b, 0, 9);
    put<uint32_t>(b, 8, 64);
    put<uint16_t>(b, 12, 2);
    put<uint64_t>(b, 16, 0x1234000000000007);
    put<uint64_t>(b, 24, 5);
    put<int64_t>(b, 32, 12);
    put<uint16_t>(b, 64, 2);
    put<uint16_t>(b, 66, 60);
    put<char16_t>(b, 68, u'x');
    return b;
}
struct Fake : Io {
    int calls{};
    bool denied{}, fail_journal{}, stall{}, corrupt_after_page{};
    int closes{};
    int pages{};
    std::expected<HANDLE, Error> open(wchar_t) override {
        ++calls;
        if (denied)
            return std::unexpected(Error{Code::access_denied, 5});
        return reinterpret_cast<HANDLE>(1);
    }
    void close(HANDLE) noexcept override { ++closes; }
    std::expected<size_t, Error> control(HANDLE, DWORD code, std::span<const std::byte>,
                                         std::span<std::byte> out) override {
        ++calls;
        if (code == FSCTL_GET_NTFS_VOLUME_DATA) {
            NTFS_VOLUME_DATA_BUFFER v{};
            v.VolumeSerialNumber.QuadPart = 42;
            std::memcpy(out.data(), &v, sizeof(v));
            return sizeof(v);
        }
        if (code == FSCTL_QUERY_USN_JOURNAL) {
            if (fail_journal)
                return std::unexpected(Error{Code::io, 1179});
            USN_JOURNAL_DATA_V0 j{};
            j.UsnJournalID = 7;
            j.NextUsn = 20;
            std::memcpy(out.data(), &j, sizeof(j));
            return sizeof(j);
        }
        if (corrupt_after_page) {
            if (pages++ == 0) {
                auto b = sample();
                std::memcpy(out.data(), b.data(), b.size());
                return b.size();
            }
            return 7;
        }
        if (!stall)
            return std::unexpected(Error{Code::end, ERROR_HANDLE_EOF});
        uint64_t zero{};
        std::memcpy(out.data(), &zero, 8);
        return 8;
    }
};
int main() {
    auto b = sample();
    auto good = parse_enumeration(b);
    CHECK(good && good->records.size() == 1 && good->records[0].name == u"x" &&
          good->next.value == 9);
    CHECK(good->records[0].file == 0x1234000000000007);
    auto two = b;
    two.insert(two.end(), b.begin() + 8, b.end());
    auto pair = parse_enumeration(two);
    CHECK(pair && pair->records.size() == 2);
    auto unaligned = b;
    unaligned.insert(unaligned.begin(), std::byte{});
    CHECK(parse_enumeration(std::span{unaligned}.subspan(1)));
    std::vector<std::byte> empty(8);
    auto empty_page = parse_enumeration(empty);
    CHECK(empty_page && empty_page->records.empty());
    for (size_t n = 0; n < 72; ++n) {
        auto short_b = b;
        short_b.resize(n);
        if (n != 8)
            CHECK(!parse_enumeration(short_b));
    }
    auto bad = b;
    put<uint32_t>(bad, 8, 0);
    CHECK(!parse_enumeration(bad));
    bad = b;
    put<uint32_t>(bad, 8, 128);
    CHECK(!parse_enumeration(bad));
    bad = b;
    put<uint32_t>(bad, 8, 63);
    CHECK(!parse_enumeration(bad));
    bad = b;
    put<uint16_t>(bad, 12, 3);
    CHECK(!parse_enumeration(bad) && parse_enumeration(bad).error().code == Code::unsupported);
    bad = b;
    put<uint16_t>(bad, 64, 3);
    CHECK(!parse_enumeration(bad));
    bad = b;
    put<uint16_t>(bad, 66, 58);
    CHECK(!parse_enumeration(bad));
    bad = b;
    put<uint16_t>(bad, 66, 64);
    CHECK(!parse_enumeration(bad));
    bad = b;
    bad.push_back(std::byte{});
    CHECK(!parse_enumeration(bad));
    Fake denied;
    denied.denied = true;
    auto denied_result = enumerate(L'D', denied);
    CHECK(!denied_result && denied_result.error().code == Code::access_denied &&
          denied_result.error().native == ERROR_ACCESS_DENIED && denied.calls == 1 &&
          denied.closes == 0);
    Fake journal;
    journal.fail_journal = true;
    auto journal_result = enumerate(L'D', journal);
    CHECK(!journal_result && journal_result.error().code == Code::io &&
          journal_result.error().native == 1179 && journal.calls == 3 && journal.closes == 1);
    Fake ok;
    auto inventory = enumerate(L'D', ok);
    CHECK(inventory && inventory->volume == 42 && inventory->journal.id == 7 &&
          inventory->journal.next.value == 20 && ok.closes == 1);
    Fake stall;
    stall.stall = true;
    auto stalled = enumerate(L'D', stall);
    CHECK(!stalled && stalled.error().code == Code::no_progress && stall.closes == 1);
    Fake corrupt;
    corrupt.corrupt_after_page = true;
    auto corrupted = enumerate(L'D', corrupt);
    CHECK(!corrupted && corrupted.error().code == Code::malformed && corrupt.pages == 2 &&
          corrupt.closes == 1);
    Fake invalid;
    auto invalid_result = enumerate(L'1', invalid);
    CHECK(!invalid_result && invalid_result.error().code == Code::invalid_argument &&
          invalid.calls == 0);
}
