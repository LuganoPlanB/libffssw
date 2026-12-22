#include "windows/name_policy.h"
#include "support/reference.h"
#include <iostream>
#include <random>
#include <stdexcept>
#include <utility>

using namespace ffssw;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "line " << __LINE__ << ": " #condition "\n"; return 1; } } while (false)

int main() {
    CatalogBuilder builder;
    std::vector<reference::Name> names;
    auto add = [&](std::u16string text) {
        auto id = builder.add(root_id, {}, text);
        if (!id) throw std::runtime_error("fixture add failed");
        names.push_back({*id, {text.begin(), text.end()}});
    };
    add(u"a.txt"); add(u"A.txt"); add(u"a.txt");
    auto initial = std::move(builder).freeze();
    CHECK(initial);
    auto exact = LiteralMatcher::create(u"A", MatchMode::exact);
    auto insensitive = LiteralMatcher::create(u"A", MatchMode::ordinal_ignore_case);
    CHECK(exact && insensitive);
    CHECK(scalar_scan(*initial, *exact) == std::vector<EntryId>{2});
    CHECK((scalar_scan(*initial, *insensitive) == std::vector<EntryId>{2, 1, 3}));
    builder = CatalogBuilder{};
    names.clear();
    const std::vector<std::u16string> special{
        u"", u"a.txt", u"A.txt", u"a.txt", u"caf\u00e9", u"cafe\u0301",
        u"\u03b1\u0391", u"\u0416\u0436", u"\u4e2d\u6587", u"\U0001f600end",
        std::u16string{0xd800, u'a', 0xdc00}, std::u16string{u'a', 0, u'b'},
        std::u16string{0xffff, 0x8000, 0x7fff}, u"final-position-hit"};
    for (const auto& text : special) add(text);
    std::mt19937 random(42);
    for (int i = 0; i < 1000; ++i) {
        std::u16string text;
        const auto length = random() % 40;
        for (unsigned j = 0; j < length; ++j)
            text.push_back(static_cast<char16_t>(random() % 65536));
        add(std::move(text));
    }
    auto snapshot = std::move(builder).freeze();
    CHECK(snapshot);
    std::vector<std::u16string> terms = special;
    terms.push_back(u"hit"); terms.push_back(u"absent");
    terms.push_back(std::u16string{0xd83d});
    terms.push_back(std::u16string{0xde00});
    terms.push_back(u"\u00c9");
    terms.push_back(u"e\u0301");
    for (int i = 0; i < 150; ++i) {
        const auto& text = names[random() % names.size()].text;
        auto start = text.empty() ? 0 : random() % text.size();
        terms.emplace_back(text.begin() + start, text.end());
    }
    for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
        for (const auto& term : terms) {
            auto matcher = LiteralMatcher::create(term, mode);
            CHECK(matcher);
            auto actual = scalar_scan(*snapshot, *matcher);
            auto expected = reference::scan(names, std::wstring{term.begin(), term.end()}, mode);
            CHECK(actual && expected && *actual == *expected);
        }
    }
    CHECK(!LiteralMatcher::create(u"x", static_cast<MatchMode>(99)));
    auto empty = LiteralMatcher::create({}, MatchMode::exact);
    CHECK(empty && scalar_scan(*snapshot, *empty)->size() == names.size());
    CHECK(snapshot->ordered_ids().size() == names.size());
    std::cout << "scalar: " << terms.size() * 2 << " ordered oracle comparisons passed\n";
}
