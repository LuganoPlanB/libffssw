#ifndef WINSEARCH_CORE_HANDLES_H
#define WINSEARCH_CORE_HANDLES_H
#include "match.h"
#include <atomic>
#include <memory>
#include <utility>

// Private handle definitions shared by providers and ABI implementation.
struct winsearch_index {
    std::shared_ptr<const winsearch::Snapshot> snapshot;
};
struct winsearch_query {
    winsearch_query(std::shared_ptr<const winsearch::Snapshot> value,
                    winsearch::LiteralMatcher literal)
        : snapshot(std::move(value)), matcher(std::move(literal)) {}
    std::shared_ptr<const winsearch::Snapshot> snapshot;
    winsearch::LiteralMatcher matcher;
    std::size_t position{};
    std::atomic<bool> cancelled{false};
};
#endif
