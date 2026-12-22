#include "core/trigram.h"
#include "corpus.h"
#include "support/reference.h"
#include <iostream>

using namespace winsearch;
int main() {
    CatalogBuilder builder;
    std::vector<reference::Name> names;
    for (auto text : {u"aaaaa", u"abcXbcd", u"bcdXabc", u"abcd", u"abcabc", u"zabcd",
                      u"\u00e9\u4e2d\u6587x", u"x\U0001f600yz", u"abc", u"abc"}) {
        auto id = builder.add(root_id, {}, text);
        if (!id)
            return 1;
        names.push_back({*id, std::wstring(text, text + std::char_traits<char16_t>::length(text))});
    }
    auto frozen = std::move(builder).freeze();
    if (!frozen)
        return 2;
    auto snapshot = std::make_shared<const Snapshot>(std::move(*frozen));
    experimental::TrigramIndex index(snapshot);
    std::size_t comparisons{};
    auto check = [&](const auto &source, std::span<const reference::Name> oracle,
                     std::u16string term, MatchMode mode) {
        auto actual = index.scan(source, term, mode);
        auto expected = reference::scan(oracle, std::wstring(term.begin(), term.end()), mode);
        ++comparisons;
        return actual && expected && *actual == *expected;
    };
    for (auto term : {u"", u"a", u"aa", u"aaa", u"aaaa", u"aaaaaa", u"abcd", u"abcabc", u"absent",
                      u"\u00e9\u4e2d\u6587", u"\U0001f600y", u"x\U0001f600", u"ABC"}) {
        for (auto mode : {MatchMode::exact, MatchMode::ordinal_ignore_case}) {
            if (!check(snapshot, names, term, mode))
                return 3;
        }
    }
    auto corpus = bench::make_corpus(4097, 42);
    std::vector<reference::Name> replacement_names;
    for (EntryId id = 1; id < corpus.snapshot.entries().size(); ++id) {
        auto name = corpus.snapshot.name(id);
        replacement_names.push_back({id, std::wstring(name.begin(), name.end())});
    }
    auto replacement = std::make_shared<const Snapshot>(std::move(corpus.snapshot));
    // Same ranks in a new generation must never consume the old postings.
    for (const auto &query : corpus.queries) {
        if (!check(replacement, replacement_names, query.term, MatchMode::exact))
            return 4;
    }
    experimental::TrigramIndex fresh(replacement);
    for (const auto &name : replacement_names) {
        std::u16string term(name.text.begin(), name.text.end());
        if (term.size() > 5)
            term = term.substr(1, 4);
        auto actual = fresh.scan(replacement, term, MatchMode::exact);
        auto expected = reference::scan(replacement_names, std::wstring(term.begin(), term.end()),
                                        MatchMode::exact);
        if (!actual || !expected || *actual != *expected)
            return 5;
        ++comparisons;
    }
    CatalogBuilder empty_builder;
    auto empty = std::make_shared<const Snapshot>(*std::move(empty_builder).freeze());
    experimental::TrigramIndex empty_index(empty);
    if (!empty_index.scan(empty, u"abc", MatchMode::exact)->empty())
        return 6;
    std::cout << "trigram_diff: " << comparisons << " ordered oracle comparisons passed\n";
}
