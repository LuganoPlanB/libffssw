#ifndef FFSSW_CORE_HANDLES_H
#define FFSSW_CORE_HANDLES_H
#include "source.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

// Private handle definitions shared by providers and ABI implementation.
struct ffssw_index {
    ffssw_index() = default;
    explicit ffssw_index(std::shared_ptr<const ffssw::Snapshot> value)
        : snapshot(std::move(value)) {}
    ffssw_status refresh(bool rebuild, ffssw_scan_cancel, void *);
    ffssw_status shutdown();

    mutable std::mutex mutex;
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    ffssw::SourceToken token;
    struct {
        uint64_t skipped{};
        uint64_t generation{};
        uint32_t state{FFSSW_GENERATION_STATIC};
    } generation;
    std::unique_ptr<ffssw::Source> source;
    // The cookie is allocated only when a consumer opens an inventory.
    mutable std::shared_ptr<const ffssw::InventoryOwner> inventory_owner;
    ffssw::SourceChanges::ContentHints content_hints;
    bool rebuilt_publication{};

  private:
    std::mutex writer_;
    std::atomic<bool> stopped_{};
    ffssw::SourceToken previous_token_;
};
#endif
