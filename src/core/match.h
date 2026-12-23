#ifndef FFSSW_CORE_MATCH_H
#define FFSSW_CORE_MATCH_H

#include "catalog.h"
#include <utility>

namespace ffssw {
enum class MatchMode { exact, ordinal_ignore_case };
enum class MatchError { invalid_mode, term_too_long, comparison_failed, cancelled, target_too_long };

// Literal basename substring. Case-insensitive policies compare fixed-size
// windows in the source's native units. Empty terms match every entry.
template <typename Unit, typename CasePolicy>
class BasicLiteralMatcher {
public:
    static std::expected<BasicLiteralMatcher, MatchError> create(
        std::basic_string<Unit> term, MatchMode mode) {
        if (mode != MatchMode::exact && mode != MatchMode::ordinal_ignore_case)
            return std::unexpected(MatchError::invalid_mode);
        if (mode == MatchMode::ordinal_ignore_case && term.size() > CasePolicy::max_units)
            return std::unexpected(MatchError::term_too_long);
        return BasicLiteralMatcher(std::move(term), mode);
    }

    std::expected<bool, MatchError> contains(std::basic_string_view<Unit> name) const {
        if (term_.empty()) return true;
        if (name.size() < term_.size()) return false;
        if (mode_ == MatchMode::exact) return name.find(term_) != name.npos;
        for (std::size_t offset = 0; offset <= name.size() - term_.size(); ++offset) {
            const auto equal = CasePolicy::equal(name.substr(offset, term_.size()), term_);
            if (!equal || *equal) return equal;
        }
        return false;
    }

private:
    BasicLiteralMatcher(std::basic_string<Unit> term, MatchMode mode)
        : term_(std::move(term)), mode_(mode) {}
    std::basic_string<Unit> term_;
    MatchMode mode_;
};

// Consume the snapshot's precomputed order without rendering paths.
template <typename Catalog, typename Matcher>
std::expected<std::vector<EntryId>, MatchError> scalar_scan(
    const Catalog& snapshot, const Matcher& matcher) {
    std::vector<EntryId> result;
    for (const auto id : snapshot.ordered_ids()) {
        const auto matches = matcher.contains(snapshot.name(id));
        if (!matches) return std::unexpected(matches.error());
        if (*matches) result.push_back(id);
    }
    return result;
}
}
#endif
