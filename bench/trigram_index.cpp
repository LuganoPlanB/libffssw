#include "trigram_index.h"
#include "windows/name_policy.h"
#include <algorithm>
#include <iterator>

namespace ffssw::experimental {
namespace {
std::uint64_t gram_at(std::u16string_view text, std::size_t offset) {
    return (std::uint64_t{text[offset]} << 32) | (std::uint64_t{text[offset + 1]} << 16) |
           text[offset + 2];
}
} // namespace

TrigramIndex::TrigramIndex(std::shared_ptr<const Snapshot> source) : source_(std::move(source)) {
    struct Posting {
        std::uint64_t gram;
        EntryId rank;
    };
    std::vector<Posting> postings;
    const auto ids = source_->ordered_ids();
    std::size_t count{};
    for (auto id : ids) {
        const auto size = source_->name(id).size();
        if (size >= 3)
            count += size - 2;
    }
    postings.reserve(count);
    for (std::size_t rank = 0; rank < ids.size(); ++rank) {
        auto name = source_->name(ids[rank]);
        for (std::size_t i = 0; i + 2 < name.size(); ++i)
            postings.push_back({gram_at(name, i), static_cast<EntryId>(rank)});
    }
    std::ranges::sort(postings, [](const auto &a, const auto &b) {
        return a.gram < b.gram || (a.gram == b.gram && a.rank < b.rank);
    });
    postings.erase(std::unique(postings.begin(), postings.end(),
                               [](const auto &a, const auto &b) {
                                   return a.gram == b.gram && a.rank == b.rank;
                               }),
                   postings.end());
    ranks_.reserve(postings.size());
    std::size_t list_count{};
    for (std::size_t i = 0; i < postings.size(); ++i)
        if (i == 0 || postings[i].gram != postings[i - 1].gram)
            ++list_count;
    lists_.reserve(list_count);
    // Global sort deduplicates repeated grams per entry without per-name maps.
    for (const auto &posting : postings) {
        if (lists_.empty() || lists_.back().gram != posting.gram)
            lists_.push_back({posting.gram, ranks_.size(), 0});
        auto &list = lists_.back();
        if (list.size == 0 || ranks_.back() != posting.rank) {
            ranks_.push_back(posting.rank);
            ++list.size;
        }
    }
}

std::size_t TrigramIndex::retained_bytes() const noexcept {
    return lists_.capacity() * sizeof(List) + ranks_.capacity() * sizeof(EntryId);
}

std::expected<std::vector<EntryId>, MatchError>
TrigramIndex::scan(const std::shared_ptr<const Snapshot> &source, std::u16string_view term,
                   MatchMode mode) const {
    auto matcher = LiteralMatcher::create(std::u16string(term), mode);
    if (!matcher)
        return std::unexpected(matcher.error());
    if (source != source_ || mode != MatchMode::exact || term.size() < 3)
        return scalar_scan(*source, *matcher);
    std::vector<std::uint64_t> grams;
    for (std::size_t i = 0; i + 2 < term.size(); ++i)
        grams.push_back(gram_at(term, i));
    std::ranges::sort(grams);
    grams.erase(std::unique(grams.begin(), grams.end()), grams.end());
    std::vector<std::span<const EntryId>> lists;
    for (auto gram : grams) {
        auto found = std::ranges::lower_bound(lists_, gram, {}, &List::gram);
        if (found == lists_.end() || found->gram != gram)
            return std::vector<EntryId>{};
        lists.push_back(std::span{ranks_}.subspan(found->begin, found->size));
    }
    std::ranges::sort(lists, {}, [](auto list) { return list.size(); });
    std::vector<EntryId> candidates(lists.front().begin(), lists.front().end());
    std::vector<EntryId> scratch;
    scratch.reserve(candidates.size());
    for (std::size_t i = 1; i < lists.size() && !candidates.empty(); ++i) {
        scratch.clear();
        std::ranges::set_intersection(candidates, lists[i], std::back_inserter(scratch));
        candidates.swap(scratch);
    }
    std::vector<EntryId> result;
    const auto ids = source->ordered_ids();
    for (auto rank : candidates) {
        const auto id = ids[rank];
        auto matches = matcher->contains(source->name(id));
        if (!matches)
            return std::unexpected(matches.error());
        if (*matches)
            result.push_back(id);
    }
    return result;
}
} // namespace ffssw::experimental
