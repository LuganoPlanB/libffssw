#include "name_policy.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <optional>

namespace ffssw {
std::expected<bool, MatchError> WindowsOrdinalCase::equal(
    std::u16string_view left, std::u16string_view right) {
    static_assert(sizeof(wchar_t) == sizeof(char16_t));
    const auto length = static_cast<int>(right.size()); // checked at creation
    const auto result = CompareStringOrdinal(
        reinterpret_cast<const wchar_t*>(left.data()), length,
        reinterpret_cast<const wchar_t*>(right.data()), length, TRUE);
    if (result == 0) return std::unexpected(MatchError::comparison_failed);
    return result == CSTR_EQUAL;
}

namespace {
struct WindowsPath {
    static constexpr std::uint16_t terminator = 0;

    static constexpr std::optional<std::uint16_t> prefix(EntryId parent) {
        if (parent == root_id) return std::nullopt;
        return u'\\';
    }
};
}

std::expected<PathCopy, CatalogError> copy_windows_path(
    const Snapshot& snapshot, EntryId id, std::span<std::uint16_t> buffer) {
    return copy_path<WindowsPath>(snapshot, id, buffer);
}
}
