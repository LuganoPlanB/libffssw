#include "linux/name_policy.h"
#include "core/query_filter.h"
#include <iostream>

using namespace ffssw;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)

namespace {
std::vector<std::uint16_t> units(std::u16string_view text) {
    return {text.begin(), text.end()};
}
auto wildcard(std::u16string_view text, bool path = false,
              MatchMode mode = MatchMode::exact) {
    return LinuxPatternMatcher::wildcard(units(text), mode, path);
}
auto matches(const auto& pattern, std::u16string_view target) {
    return pattern->matches(target, [] { return false; });
}
}

int main() {
    CHECK(matches(wildcard(u"*"), u"a\\b") == true);
    CHECK(matches(wildcard(u"*"), u"a/b") == false);
    CHECK(matches(wildcard(u"dir/*", true), u"dir/a\\b") == true);
    CHECK(matches(wildcard(u"dir/*", true), u"dir/sub/file") == false);
    CHECK(matches(wildcard(u"dir\\*", true), u"dir\\file") == true);
    CHECK(matches(wildcard(u"dir\\*", true), u"dir/file") == false);
    CHECK(matches(wildcard(u"?"), u"\\") == true);
    CHECK(matches(wildcard(u"?"), u"/") == false);
    CHECK(matches(wildcard(u"?"), u"\U0001f600") == false);
    CHECK(matches(wildcard(u"??"), u"\U0001f600") == true);
    CHECK(matches(wildcard(u"`*`?``"), u"*?`") == true);
    CHECK(!wildcard(u"`") && !wildcard(u"`a"));
    CHECK(matches(wildcard(u""), u"") == true);
    CHECK(matches(wildcard(u""), u"x") == false);
    CHECK(matches(wildcard(u"*.TXT", false, MatchMode::ordinal_ignore_case), u"file.txt") == true);
    CHECK(matches(wildcard(u"\u00c9", false, MatchMode::ordinal_ignore_case), u"\u00e9") == false);
    CHECK(matches(wildcard(u"?"), std::u16string{0xdcff}) == true);
    CHECK(wildcard(std::u16string(256, u'?')));
    CHECK(!wildcard(std::u16string(257, u'?')));
    CHECK(matches(wildcard(u"*"), std::u16string(32767, u'a')) == true);
    const auto long_target = matches(wildcard(u"*"), std::u16string(32768, u'a'));
    CHECK(!long_target && long_target.error() == MatchError::target_too_long);
    CHECK(!wildcard(std::u16string{u'a', 0}));
    const auto cancelled = wildcard(u"*")->matches(u"text", [] { return true; });
    CHECK(!cancelled && cancelled.error() == MatchError::cancelled);

    const auto literal = LinuxLiteralMatcher::create(u"a\\B", MatchMode::ordinal_ignore_case);
    CHECK(literal && literal->contains(u"xxA\\byy") == true);
    CHECK(LinuxLiteralMatcher::create(u"", MatchMode::exact)->contains(u"anything") == true);
    CHECK(LinuxLiteralMatcher::create(u"A", MatchMode::exact)->contains(u"a") == false);
    CHECK(LinuxAsciiCase::equal(u"\u00c9", u"\u00e9") == false);
    CHECK(LinuxAsciiCase::equal(u"\u00e9", u"e\u0301") == false);
    CHECK(LinuxAsciiCase::equal(u"ab", u"a") == false);
    EntryFilter<LinuxAsciiCase> extension{EntryKind::file, u"t\\xt", MatchMode::ordinal_ignore_case};
    CHECK(extension.matches(EntryKind::file, u"file.T\\XT") == true);
    CHECK(extension.matches(EntryKind::directory, u"dir.t\\xt") == false);
    CHECK(extension.matches(EntryKind::file, u".t\\xt") == false);
    CHECK(extension.matches(EntryKind::file, u"without") == false);
    extension.extension.clear();
    CHECK(extension.matches(EntryKind::file, u"anything") == true);

    CatalogBuilder builder;
    CHECK(builder.add(root_id, {1, 1, 0}, u"dir", EntryKind::directory));
    CHECK(builder.add(1, {1, 2, 0}, u"a\\b", EntryKind::file));
    const auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    std::array<std::uint16_t, 4> short_buffer{7, 7, 7, 7};
    const auto short_copy = copy_linux_path(*snapshot, 2, short_buffer);
    CHECK(short_copy && short_copy->required == 8 && !short_copy->copied);
    CHECK((short_buffer == std::array<std::uint16_t, 4>{7, 7, 7, 7}));
    std::array<std::uint16_t, 8> buffer{};
    CHECK(copy_linux_path(*snapshot, 2, buffer)->copied);
    CHECK((buffer == std::array<std::uint16_t, 8>{u'd', u'i', u'r', u'/', u'a', u'\\', u'b', 0}));
    std::u16string scratch;
    CHECK(render_linux_path(*snapshot, 2, scratch) == u"dir/a\\b");
    CHECK(render_linux_path(*snapshot, 1, scratch) == u"dir");
    CHECK(render_linux_path(*snapshot, 0, scratch) == u"");
    CHECK(!render_linux_path(*snapshot, 2, scratch, 7));
    CHECK(!copy_linux_path(*snapshot, 99, buffer));

    // The existing one-argument template retains its original defaults.
    using DefaultPattern = BasicPatternMatcher<LinuxAsciiCase>;
    const auto old_path = DefaultPattern::wildcard(units(u"dir/*"), MatchMode::exact, true);
    CHECK(matches(old_path, u"dir\\file") == true);
    CHECK(matches(old_path, u"dir/file") == false);
    CHECK(matches(DefaultPattern::wildcard(units(u"*"), MatchMode::exact, false), u"a\\b") == false);
#ifdef FFSSW_ENABLE_REGEX
    const auto regex = [](std::u16string_view text) {
        return LinuxPatternMatcher::regex(units(text), MatchMode::exact);
    };
    CHECK(matches(regex(u"^dir/.*$"), u"dir/a\\b") == true);
    CHECK(matches(regex(u"^a\\\\b$"), u"a\\b") == true);
    CHECK(matches(regex(u"^\\*\\?\\.$"), u"*?.") == true);
    CHECK(!regex(u"\\a") && !regex(u"[") && !regex(u"a**"));
    CHECK(matches(regex(u"^..$"), u"\U0001f600") == true);
    CHECK(matches(regex(u""), u"anything") == true);
    std::cout << "linux_policy regex=on\n";
#else
    std::cout << "linux_policy regex=off\n";
#endif
}
