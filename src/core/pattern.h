#ifndef FFSSW_CORE_PATTERN_H
#define FFSSW_CORE_PATTERN_H

#include "match.h"
#include <array>
#include <optional>

namespace ffssw {
// Default preserves the existing backslash path and wildcard semantics.
struct BackslashSeparators {
    static constexpr bool is_separator(char16_t unit) { return unit == u'\\'; }
    static constexpr char16_t normalize(char16_t unit, bool path) {
        return path && unit == u'/' ? u'\\' : unit;
    }
};

template <typename CasePolicy, typename Separators = BackslashSeparators>
class BasicPatternMatcher {
public:
    static constexpr std::size_t max_pattern_units = 256;
    static constexpr std::size_t max_target_units = 32767;

    static std::optional<BasicPatternMatcher> wildcard(std::span<const uint16_t> text,
                                                        MatchMode mode, bool path) {
        if (text.size() > max_pattern_units)
            return std::nullopt;
        BasicPatternMatcher pattern(mode);
        pattern.atoms_.reserve(text.size());
        for (std::size_t i = 0; i < text.size(); ++i) {
            auto unit = static_cast<char16_t>(text[i]);
            if (unit == u'\0')
                return std::nullopt;
            if (unit == u'*') {
                pattern.atoms_.push_back({AtomKind::non_separator, Repetition::zero_or_more});
                continue;
            }
            if (unit == u'?') {
                pattern.atoms_.push_back({AtomKind::non_separator});
                continue;
            }
            if (unit == u'`') {
                if (++i == text.size())
                    return std::nullopt;
                unit = static_cast<char16_t>(text[i]);
                if (unit != u'*' && unit != u'?' && unit != u'`')
                    return std::nullopt;
            }
            unit = Separators::normalize(unit, path);
            pattern.atoms_.push_back({AtomKind::literal, Repetition::once, unit});
        }
        return pattern;
    }

    static std::optional<BasicPatternMatcher> regex(std::span<const uint16_t> text, MatchMode mode) {
        if (text.size() > max_pattern_units)
            return std::nullopt;
        constexpr std::u16string_view punctuation = u"\\.^$?*+()[]{}|";
        BasicPatternMatcher pattern(mode);
        pattern.anchor_begin_ = false;
        pattern.anchor_end_ = false;
        pattern.atoms_.reserve(text.size());
        for (std::size_t i = 0; i < text.size(); ++i) {
            auto unit = static_cast<char16_t>(text[i]);
            if (unit == u'\0')
                return std::nullopt;
            if (unit == u'^' && i == 0) {
                pattern.anchor_begin_ = true;
                continue;
            }
            if (unit == u'$' && i + 1 == text.size()) {
                pattern.anchor_end_ = true;
                continue;
            }
            if (unit == u'.') {
                pattern.atoms_.push_back({AtomKind::any});
                continue;
            }
            if (unit == u'?' || unit == u'*' || unit == u'+') {
                if (pattern.atoms_.empty() || pattern.atoms_.back().repetition != Repetition::once)
                    return std::nullopt;
                auto &repetition = pattern.atoms_.back().repetition;
                if (unit == u'?')
                    repetition = Repetition::optional;
                else if (unit == u'*')
                    repetition = Repetition::zero_or_more;
                else
                    repetition = Repetition::one_or_more;
                continue;
            }
            if (unit == u'\\') {
                if (++i == text.size())
                    return std::nullopt;
                unit = static_cast<char16_t>(text[i]);
                if (!punctuation.contains(unit))
                    return std::nullopt;
            } else if (punctuation.contains(unit)) {
                return std::nullopt;
            }
            pattern.atoms_.push_back({AtomKind::literal, Repetition::once, unit});
        }
        return pattern;
    }

    template <typename Stop>
    std::expected<bool, MatchError> matches(std::u16string_view text, Stop stop) const {
        if (text.size() > max_target_units)
            return std::unexpected(MatchError::target_too_long);

        // State j means the first j atoms matched the text processed so far.
        // Update in place, keeping the previous row's left neighbor separately.
        std::array<bool, max_pattern_units + 1> active{};
        active[0] = true;
        for (std::size_t j = 0; j < atoms_.size(); ++j)
            active[j + 1] = atoms_[j].allows_empty() && active[j];
        if (!anchor_end_ && active[atoms_.size()])
            return true;

        for (const auto unit : text) {
            if (stop())
                return std::unexpected(MatchError::cancelled);
            bool previous_left = active[0];
            active[0] = !anchor_begin_;
            bool reachable = active[0];
            for (std::size_t j = 0; j < atoms_.size(); ++j) {
                const auto &atom = atoms_[j];
                const bool previous = active[j + 1];
                bool current = atom.allows_empty() && active[j];
                if (!current && (previous_left || (atom.repeats() && previous))) {
                    const auto accepted = accepts(atom, unit);
                    if (!accepted)
                        return std::unexpected(accepted.error());
                    current = *accepted;
                }
                active[j + 1] = current;
                reachable |= current;
                previous_left = previous;
            }
            if (!reachable)
                return false;
            if (!anchor_end_ && active[atoms_.size()])
                return true;
        }
        return active[atoms_.size()];
    }

private:
    enum class AtomKind { literal, non_separator, any };
    enum class Repetition { once, optional, zero_or_more, one_or_more };
    struct Atom {
        AtomKind kind;
        Repetition repetition{Repetition::once};
        char16_t unit{};

        bool allows_empty() const {
            return repetition == Repetition::optional || repetition == Repetition::zero_or_more;
        }
        bool repeats() const {
            return repetition == Repetition::zero_or_more || repetition == Repetition::one_or_more;
        }
    };

    explicit BasicPatternMatcher(MatchMode mode) : mode_(mode) {}

    std::expected<bool, MatchError> accepts(const Atom &atom, char16_t unit) const {
        if (atom.kind == AtomKind::any)
            return true;
        if (atom.kind == AtomKind::non_separator)
            return !Separators::is_separator(unit);
        if (unit == atom.unit || mode_ == MatchMode::exact)
            return unit == atom.unit;
        return CasePolicy::equal({&unit, 1}, {&atom.unit, 1});
    }

    MatchMode mode_;
    bool anchor_begin_{true};
    bool anchor_end_{true};
    std::vector<Atom> atoms_;
};
}
#endif
