#ifndef FFSSW_ABI_QUERY_H
#define FFSSW_ABI_QUERY_H

#include "windows/name_policy.h"
#include "core/query_filter.h"
#include "core/pattern.h"
#include <atomic>
#include <variant>

using QueryPattern = ffssw::BasicPatternMatcher<ffssw::WindowsOrdinalCase>;
using QueryTerms = std::variant<std::vector<ffssw::LiteralMatcher>, std::vector<QueryPattern>>;

struct StructuredQuery {
    ffssw::EntryFilter<ffssw::WindowsOrdinalCase> entry;
    bool full_path;
    bool any_term;
    QueryTerms terms;
    std::u16string scratch;
};

struct ffssw_query {
    ffssw_query(std::shared_ptr<const ffssw::Snapshot> value, ffssw::LiteralMatcher literal)
        : snapshot(std::move(value)), matcher(std::move(literal)) {}
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    ffssw::LiteralMatcher matcher;
    std::size_t position{};
    std::atomic<bool> cancelled{false};
    std::unique_ptr<StructuredQuery> structured;
};
#endif
