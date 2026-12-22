#ifndef WINSEARCH_CORE_MATCH_H
#define WINSEARCH_CORE_MATCH_H

#include "catalog.h"
#include <utility>

namespace winsearch {
enum class MatchMode { exact, ordinal_ignore_case };
enum class MatchError { invalid_mode, term_too_long, comparison_failed };

// Literal basename substring, no normalization. Empty matches every entry.
// Windows ordinal ignore-case compares fixed UTF-16 windows of term.size().
class LiteralMatcher {
public:
    static std::expected<LiteralMatcher, MatchError> create(
        std::u16string term, MatchMode mode);
    std::expected<bool, MatchError> contains(std::u16string_view name) const;
private:
    LiteralMatcher(std::u16string term, MatchMode mode) : term_(std::move(term)), mode_(mode) {}
    std::u16string term_;
    MatchMode mode_;
};

// Raw unsigned UTF-16 basename order, then unique snapshot-local entry ID.
// The snapshot precomputes this order; scanning builds no candidate paths.
std::expected<std::vector<EntryId>, MatchError> scalar_scan(
    const Snapshot& snapshot, const LiteralMatcher& matcher);
}
#endif
