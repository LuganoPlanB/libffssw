#include "reference.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <limits>

namespace winsearch::reference {
std::expected<std::vector<EntryId>, MatchError> scan(
    std::span<const Name> names, std::wstring_view term, MatchMode mode) {
    if (mode != MatchMode::exact && mode != MatchMode::ordinal_ignore_case)
        return std::unexpected(MatchError::invalid_mode);
    if (mode == MatchMode::ordinal_ignore_case &&
        term.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return std::unexpected(MatchError::term_too_long);
    std::vector<Name> hits;
    for (const auto& name : names) {
        bool matches = term.empty();
        // Deliberately enumerate all windows without the production matcher.
        for (std::size_t start = 0; !matches && start < name.text.size(); ++start) {
            if (term.size() > name.text.size() - start) continue;
            if (mode == MatchMode::exact) {
                matches = true;
                for (std::size_t i = 0; i < term.size(); ++i)
                    if (name.text[start + i] != term[i]) matches = false;
            } else {
                const auto result = CompareStringOrdinal(name.text.data() + start,
                    static_cast<int>(term.size()), term.data(), static_cast<int>(term.size()), TRUE);
                if (!result) return std::unexpected(MatchError::comparison_failed);
                matches = result == CSTR_EQUAL;
            }
        }
        if (matches) hits.push_back(name);
    }
    std::ranges::sort(hits, [](const Name& a, const Name& b) {
        return a.text == b.text ? a.id < b.id : a.text < b.text;
    });
    std::vector<EntryId> result;
    for (const auto& hit : hits) result.push_back(hit.id);
    return result;
}
}
