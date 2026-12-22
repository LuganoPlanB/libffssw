#pragma once
#include "core/catalog.h"
#include "libwinsearch.h"
#include <memory>
#include <string>
#include <vector>
namespace winsearch::folder {
struct Item { std::u16string name; FileIdentity identity; bool directory{}, reparse{}; };
struct Listing { std::vector<Item> items; bool failed{}; uint64_t skipped{}; bool cancelled{}; };
// Narrow injection boundary; a listing failure may retain previously read items.
struct Source {
    virtual ~Source() = default;
    virtual Listing list(const std::wstring&, winsearch_scan_cancel, void*) = 0;
};
winsearch_status walk(const std::wstring&, Source&, winsearch_scan_cancel, void*,
    std::shared_ptr<const Snapshot>&, uint64_t&);
}
