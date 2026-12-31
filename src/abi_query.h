#ifndef FFSSW_ABI_QUERY_H
#define FFSSW_ABI_QUERY_H

#include "abi_platform.h"
#include "core/query_filter.h"
#include "core/pattern.h"
#include <atomic>
#include <variant>

using QueryPattern = ffssw::abi_platform::Pattern;
using QueryLiteral = ffssw::abi_platform::Literal;
using QueryTerms = std::variant<std::vector<QueryLiteral>, std::vector<QueryPattern>>;

struct StructuredQuery {
    ffssw::EntryFilter<ffssw::abi_platform::Case> entry;
    bool full_path;
    bool any_term;
    QueryTerms terms;
    std::u16string scratch;
};

struct ffssw_query {
    ffssw_query(std::shared_ptr<const ffssw::Snapshot> value, QueryLiteral literal)
        : snapshot(std::move(value)), matcher(std::move(literal)) {}
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    QueryLiteral matcher;
    std::size_t position{};
    std::atomic<bool> cancelled{false};
    std::unique_ptr<StructuredQuery> structured;
    std::shared_ptr<const ffssw::InventoryOwner> inventory_owner;
    ffssw_inventory_info inventory_info{};
};
#endif
