#ifndef FFSSW_ABI_PLATFORM_H
#define FFSSW_ABI_PLATFORM_H

#include "core/handles.h"
#include "core/pattern.h"
#ifdef _WIN32
#include "windows/name_policy.h"
#include "windows/ntfs/token.h"
#else
#include "linux/name_policy.h"
#include "linux/codec.h"
#endif

namespace ffssw::abi_platform {
#ifdef _WIN32
using Case = WindowsOrdinalCase;
inline constexpr bool validate_pattern_input = false;
using Literal = LiteralMatcher;
using Pattern = BasicPatternMatcher<Case>;
inline auto copy(const Snapshot &s, EntryId id, std::span<uint16_t> out) {
    return copy_windows_path(s, id, out);
}
inline auto render(const Snapshot &s, EntryId id, std::u16string &scratch, size_t limit) {
    return render_windows_path(s, id, scratch, limit);
}
inline bool valid_text(std::u16string_view) { return true; }
inline bool valid_units(std::span<const uint16_t>) { return true; }
inline bool extension_unit(char16_t unit) {
    return unit != u'.' && unit != u'/' && unit != u'\\' && unit != 0;
}
inline ffssw_volume_cursor cursor(const ffssw_index &index) {
    return dynamic_cast<const ntfs::NtfsSource *>(index.source.get())
        ? ntfs::decode_token(index.token).value_or(ffssw_volume_cursor{})
        : ffssw_volume_cursor{};
}
#else
using Case = LinuxAsciiCase;
inline constexpr bool validate_pattern_input = true;
using Literal = LinuxLiteralMatcher;
using Pattern = LinuxPatternMatcher;
inline auto copy(const Snapshot &s, EntryId id, std::span<uint16_t> out) {
    return copy_linux_path(s, id, out);
}
inline auto render(const Snapshot &s, EntryId id, std::u16string &scratch, size_t limit) {
    return render_linux_path(s, id, scratch, limit);
}
inline bool valid_text(std::u16string_view text) {
    return linux_names::encode(text, linux_names::NameForm::path).has_value();
}
inline bool valid_units(std::span<const uint16_t> units) {
    std::u16string text;
    text.reserve(units.size());
    for (auto unit : units)
        text.push_back(static_cast<char16_t>(unit));
    return valid_text(text);
}
inline bool extension_unit(char16_t unit) {
    return unit != u'.' && unit != u'/' && unit != 0;
}
inline ffssw_volume_cursor cursor(const ffssw_index &) { return {}; }
#endif
}
#endif
