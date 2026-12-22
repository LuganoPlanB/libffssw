#include "corpus.h"
#include "windows/name_policy.h"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ffssw;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void verify_truth(const bench::Corpus& fixture, std::size_t count, bool edited) {
    const auto& snapshot = fixture.snapshot;
    check(snapshot.searchable_entries().size() == count, "entry count");
    const auto& entries = snapshot.entries();
    check(entries[16].parent == 15 && entries[19].parent == 16, "deep chain");
    check(entries[17].parent == (edited ? 4 : 1) && entries[18].parent == 2,
          "alias placement");
    check(entries[17].identity == entries[18].identity &&
          entries[17].identity != entries[19].identity, "hard-link identity");
    check((snapshot.name(17) == snapshot.name(18)) == !edited &&
          snapshot.name(18) == snapshot.name(19), "duplicate basenames");
    const auto path = copy_windows_path(snapshot, 19, {});
    check(path && path->required > 260, "extended-length path");

    check(fixture.queries.size() == 7, "query class count");
    const auto tail = count % 256;
    const auto full = count / 256;
    const auto duplicate_count = 3 * full + (tail > 16) + (tail > 17) + (tail > 18);
    const auto ordinary_count = 236 * full + (tail > 20 ? tail - 20 : 0);
    const auto directory_count = count / 256 + (tail != 0);
    const std::size_t expected[]{0, 1, ordinary_count, duplicate_count - edited,
                                 directory_count, ordinary_count, edited};
    for (std::size_t i = 0; i < fixture.queries.size(); ++i) {
        const auto& query = fixture.queries[i];
        auto matcher = LiteralMatcher::create(query.term, query.mode);
        check(matcher.has_value(), "matcher construction");
        auto hits = scalar_scan(snapshot, *matcher);
        check(hits && hits->size() == expected[i] && query.expected_hits == expected[i],
              "query truth count");
        if (i == 1) check(*hits == std::vector<EntryId>{20}, "rare query truth set");
        if (i == 6 && edited) check(*hits == std::vector<EntryId>{17}, "edit query truth set");
        if (i == 3) {
            std::ranges::sort(*hits);
            std::vector<EntryId> ids;
            for (std::size_t id = 17 + edited; id <= count; ++id) {
                if ((id - 1) % 256 >= 16 && (id - 1) % 256 < 19)
                    ids.push_back(static_cast<EntryId>(id));
            }
            check(*hits == ids, "duplicate query truth set");
        }
    }
}

std::uint64_t verify(std::size_t count, std::uint64_t seed) {
    auto fixture = bench::make_fixture(count, seed);
    verify_truth(fixture, count, false);
    return fixture.checksum;
}
}

int main(int argc, char** argv) try {
    if (argc == 2) {
        std::size_t count{};
        const std::string_view value(argv[1]);
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), count);
        check(error == std::errc{} && end == value.data() + value.size(), "invalid entry count");
        std::uint64_t first_digest{};
        for (auto seed : {42u, 43u}) {
            const auto digest = verify(count, seed);
            check(digest == verify(count, seed), "repeat digest");
            if (seed == 42) first_digest = digest;
            else check(digest != first_digest, "changed-seed digest");
            std::cout << "population=synthetic entries=" << count
                      << " seed=" << seed << " digest=" << digest << '\n';
        }
    } else {
        check(argc == 1, "expected optional entry count");
        const auto digest = verify(513, 42);
        check(digest == verify(513, 42), "repeat digest");
        const auto control = verify(513, 43);
        check(control == verify(513, 43) && digest != control, "changed-seed control");
        auto edited = bench::make_fixture(513, 42, 1);
        verify_truth(edited, 513, true);
        check(edited.checksum != digest, "edited digest");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
