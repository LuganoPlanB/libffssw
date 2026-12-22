#ifndef WINSEARCH_TEST_REFERENCE_H
#define WINSEARCH_TEST_REFERENCE_H
#include "core/match.h"

namespace winsearch::reference {
struct Name {
    EntryId id;
    std::wstring text;
};
// Owning oracle input is built directly from fixtures, independently of arena
// offsets, snapshot ordering and production filtering. Reusable by benchmarks.
std::expected<std::vector<EntryId>, MatchError> scan(
    std::span<const Name> names, std::wstring_view term, MatchMode mode);
}
#endif
