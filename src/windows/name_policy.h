#ifndef FFSSW_WINDOWS_NAME_POLICY_H
#define FFSSW_WINDOWS_NAME_POLICY_H

#include "core/match.h"
#include "core/path.h"
#include <limits>

namespace ffssw {
struct WindowsOrdinalCase {
    static constexpr std::size_t max_units = std::numeric_limits<int>::max();
    static std::expected<bool, MatchError> equal(std::u16string_view left,
                                                 std::u16string_view right);
};

using LiteralMatcher = BasicLiteralMatcher<char16_t, WindowsOrdinalCase>;

std::expected<PathCopy, CatalogError> copy_windows_path(
    const Snapshot& snapshot, EntryId id, std::span<std::uint16_t> buffer);

std::expected<std::u16string_view, CatalogError> render_windows_path(
    const Snapshot& snapshot, EntryId id, std::u16string& scratch,
    std::size_t max_units = std::numeric_limits<std::size_t>::max());
}
#endif
