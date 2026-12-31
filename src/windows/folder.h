#pragma once
#include "core/catalog.h"
#include "libffssw.h"
#include <memory>
#include <string>
#include <vector>
namespace ffssw::folder {
struct Item {
    std::u16string name;
    ObjectKey identity;
    EntryKind kind{EntryKind::unknown};
    bool reparse{};
    EntryMetadata metadata{};
};
struct Listing { std::vector<Item> items; bool failed{}; uint64_t skipped{}; bool cancelled{}; };
// Narrow injection boundary; a listing failure may retain previously read items.
struct Source {
    virtual ~Source() = default;
    virtual Listing list(const std::wstring&, ffssw_scan_cancel, void*) = 0;
};
ffssw_status walk(const std::wstring&, Source&, ffssw_scan_cancel, void*,
    std::shared_ptr<const Snapshot>&, uint64_t&);
}
