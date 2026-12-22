#ifndef FFSSW_ABI_QUERY_H
#define FFSSW_ABI_QUERY_H

#include "windows/name_policy.h"
#include <atomic>

struct ffssw_query {
    ffssw_query(std::shared_ptr<const ffssw::Snapshot> value, ffssw::LiteralMatcher literal)
        : snapshot(std::move(value)), matcher(std::move(literal)) {}
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    ffssw::LiteralMatcher matcher;
    std::size_t position{};
    std::atomic<bool> cancelled{false};
};
#endif
