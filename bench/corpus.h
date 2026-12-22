#pragma once
#include "core/catalog.h"
#include "windows/name_policy.h"
#include <string_view>

namespace ffssw::bench {
inline constexpr std::uint64_t frozen_seed = 42;
struct Workload {
    std::string_view category;
    std::u16string term;
    MatchMode mode;
    std::size_t expected_hits;
};
struct Corpus {
    Snapshot snapshot;
    std::uint64_t checksum;
    std::vector<Workload> queries;
    std::vector<std::u16string> typing_trace;
};
// Version 1: noncryptographic FNV-1a over LE uint32 version, uint64 seed/count,
// then each uint32 ID, uint64 UTF-16 length, and LE uint16 code units (no NUL).
// Synthetic root is excluded. No locale or implementation-defined RNG is used.
Corpus make_corpus(std::size_t count, std::uint64_t seed = frozen_seed);
// Pure per-entry generation also supports small independent oracle fixtures.
std::u16string corpus_name(EntryId id, std::size_t count, std::uint64_t seed);
// Hierarchical performance workload. Each edited group renames and moves
// one hard-link entry while retaining both aliases' file identity.
Corpus make_fixture(std::size_t count, std::uint64_t seed, std::size_t edited_groups = 0);
}
