#ifndef FFSSW_LINUX_NAME_POLICY_H
#define FFSSW_LINUX_NAME_POLICY_H

#include "core/match.h"
#include "core/path.h"
#include "core/pattern.h"
#include <optional>

namespace ffssw {
struct LinuxAsciiCase {
    static constexpr std::size_t max_units = std::numeric_limits<std::size_t>::max();
    static constexpr char16_t fold(char16_t unit) {
        return unit >= u'A' && unit <= u'Z' ? unit + (u'a' - u'A') : unit;
    }
    static std::expected<bool, MatchError> equal(
        std::u16string_view left, std::u16string_view right) {
        return std::ranges::equal(left, right, {}, fold, fold);
    }
};

struct LinuxSeparators {
    static constexpr bool is_separator(char16_t unit) { return unit == u'/'; }
    static constexpr char16_t normalize(char16_t unit, bool) { return unit; }
};

using LinuxLiteralMatcher = BasicLiteralMatcher<char16_t, LinuxAsciiCase>;
using LinuxPatternMatcher = BasicPatternMatcher<LinuxAsciiCase, LinuxSeparators>;

struct LinuxPath {
    static constexpr std::uint16_t terminator = 0;
    static constexpr std::optional<std::uint16_t> prefix(EntryId parent) {
        if (parent == root_id) return std::nullopt;
        return u'/';
    }
};

inline std::expected<PathCopy, CatalogError> copy_linux_path(
    const Snapshot& snapshot, EntryId id, std::span<std::uint16_t> buffer) {
    return copy_path<LinuxPath>(snapshot, id, buffer);
}

inline std::expected<std::u16string_view, CatalogError> render_linux_path(
    const Snapshot& snapshot, EntryId id, std::u16string& scratch,
    std::size_t max_units = std::numeric_limits<std::size_t>::max()) {
    const auto path = copy_path<LinuxPath>(snapshot, id, std::span{scratch}, max_units);
    if (!path) return std::unexpected(path.error());
    if (!path->copied) {
        scratch.resize(path->required);
        const auto copied = copy_path<LinuxPath>(snapshot, id, std::span{scratch}, max_units);
        if (!copied) return std::unexpected(copied.error());
    }
    return std::u16string_view(scratch.data(), path->required - 1);
}
}
#endif
