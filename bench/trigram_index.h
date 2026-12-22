#ifndef FFSSW_BENCH_TRIGRAM_INDEX_H
#define FFSSW_BENCH_TRIGRAM_INDEX_H

#include "core/match.h"
#include <memory>

namespace ffssw::experimental {
// Removable experiment: production queries do not build or use these postings.
// Holding the source alive prevents address reuse from matching a stale generation.
class TrigramIndex {
  public:
    explicit TrigramIndex(std::shared_ptr<const Snapshot> source);
    std::expected<std::vector<EntryId>, MatchError>
    scan(const std::shared_ptr<const Snapshot> &source, std::u16string_view term,
         MatchMode mode) const;
    std::size_t retained_bytes() const noexcept;

  private:
    struct List {
        std::uint64_t gram;
        std::size_t begin;
        std::size_t size;
    };
    std::shared_ptr<const Snapshot> source_;
    std::vector<List> lists_;
    std::vector<EntryId> ranks_;
};
} // namespace ffssw::experimental
#endif
