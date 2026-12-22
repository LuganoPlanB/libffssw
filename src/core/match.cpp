#include "match.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <limits>

namespace winsearch {
std::expected<LiteralMatcher, MatchError> LiteralMatcher::create(
    std::u16string term, MatchMode mode) {
    if (mode != MatchMode::exact && mode != MatchMode::ordinal_ignore_case)
        return std::unexpected(MatchError::invalid_mode);
    if (mode == MatchMode::ordinal_ignore_case &&
        term.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return std::unexpected(MatchError::term_too_long);
    return LiteralMatcher(std::move(term), mode);
}

std::expected<bool, MatchError> LiteralMatcher::contains(std::u16string_view name) const {
    if (term_.empty()) return true;
    if (name.size() < term_.size()) return false;
    if (mode_ == MatchMode::exact) return name.find(term_) != name.npos;
    static_assert(sizeof(wchar_t) == sizeof(char16_t));
    const auto length = static_cast<int>(term_.size()); // checked at creation
    for (std::size_t offset = 0; offset <= name.size() - term_.size(); ++offset) {
        const auto result = CompareStringOrdinal(
            reinterpret_cast<const wchar_t*>(name.data() + offset), length,
            reinterpret_cast<const wchar_t*>(term_.data()), length, TRUE);
        if (result == 0) return std::unexpected(MatchError::comparison_failed);
        if (result == CSTR_EQUAL) return true;
    }
    return false;
}

std::expected<std::vector<EntryId>, MatchError> scalar_scan(
    const Snapshot& snapshot, const LiteralMatcher& matcher) {
    std::vector<EntryId> result;
    for (const auto id : snapshot.ordered_ids()) {
        const auto matches = matcher.contains(snapshot.name(id));
        if (!matches) return std::unexpected(matches.error());
        if (*matches) result.push_back(id);
    }
    return result;
}
}
