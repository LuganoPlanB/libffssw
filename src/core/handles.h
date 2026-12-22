#ifndef WINSEARCH_CORE_HANDLES_H
#define WINSEARCH_CORE_HANDLES_H
#include "libwinsearch.h"
#include "match.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

struct winsearch_index;
struct winsearch_updates {
    virtual ~winsearch_updates() = default;
    virtual winsearch_status refresh(winsearch_index &, bool,
                                     winsearch_scan_cancel, void *) = 0;
    virtual void shutdown(winsearch_index &) = 0;
};

// Private handle definitions shared by providers and ABI implementation.
struct winsearch_index {
    winsearch_index() = default;
    explicit winsearch_index(std::shared_ptr<const winsearch::Snapshot> value)
        : snapshot(std::move(value)) {}
    mutable std::mutex mutex;
    std::shared_ptr<const winsearch::Snapshot> snapshot;
    winsearch_generation generation{};
    std::shared_ptr<winsearch_updates> updates;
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
