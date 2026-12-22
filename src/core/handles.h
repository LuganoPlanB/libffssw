#ifndef FFSSW_CORE_HANDLES_H
#define FFSSW_CORE_HANDLES_H
#include "libffssw.h"
#include "catalog.h"
#include <memory>
#include <mutex>
#include <utility>

struct ffssw_index;
struct ffssw_updates {
    virtual ~ffssw_updates() = default;
    virtual ffssw_status refresh(ffssw_index &, bool,
                                     ffssw_scan_cancel, void *) = 0;
    virtual void shutdown(ffssw_index &) = 0;
};

// Private handle definitions shared by providers and ABI implementation.
struct ffssw_index {
    ffssw_index() = default;
    explicit ffssw_index(std::shared_ptr<const ffssw::Snapshot> value)
        : snapshot(std::move(value)) {}
    mutable std::mutex mutex;
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    ffssw_generation generation{};
    std::shared_ptr<ffssw_updates> updates;
};
#endif
