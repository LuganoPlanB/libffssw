#ifndef FFSSW_CORE_QUERY_FILTER_H
#define FFSSW_CORE_QUERY_FILTER_H

#include "match.h"
#include <optional>

namespace ffssw {
template <typename CasePolicy>
struct EntryFilter {
    std::optional<EntryKind> kind;
    std::u16string extension;
    MatchMode mode;

    std::expected<bool, MatchError> matches(EntryKind candidate, std::u16string_view name) const {
        if (kind && *kind != candidate)
            return false;
        if (extension.empty())
            return true;
        const auto dot = name.find_last_of(u'.');
        if (dot == 0 || dot == name.npos)
            return false;
        const auto suffix = name.substr(dot + 1);
        if (suffix.size() != extension.size())
            return false;
        if (mode == MatchMode::exact)
            return suffix == extension;
        return CasePolicy::equal(suffix, extension);
    }
};

template <typename Matcher, typename Compare>
std::expected<bool, MatchError> match_terms(
    std::span<const Matcher> terms, bool any, Compare compare) {
    if (terms.empty())
        return true;
    for (const auto &term : terms) {
        const auto match = compare(term);
        if (!match || *match == any)
            return match;
    }
    return !any;
}
}
#endif
