#include "core/handles.h"
#include "libwinsearch.h"
#include <algorithm>
#include <limits>
#include <new>

namespace {
template <class Operation>
winsearch_status boundary(Operation operation) noexcept {
    try {
        return operation();
    } catch (const std::bad_alloc &) {
        return WINSEARCH_OUT_OF_MEMORY;
    } catch (...) {
        return WINSEARCH_INTERNAL_ERROR;
    }
}
} // namespace

extern "C" winsearch_status winsearch_get_abi_version(uint32_t *out) {
    if (out == nullptr) {
        return WINSEARCH_INVALID_ARGUMENT;
    }
    *out = WINSEARCH_ABI_VERSION;
    return WINSEARCH_OK;
}

extern "C" winsearch_status winsearch_query_create(const winsearch_index *index,
                                                   const uint16_t *term,
                                                   size_t term_units,
                                                   uint32_t mode,
                                                   winsearch_query **out) {
    if (out)
        *out = nullptr;
    if (!out || !index || (!term && term_units) ||
        mode > WINSEARCH_MATCH_IGNORE_CASE)
        return WINSEARCH_INVALID_ARGUMENT;
    if (mode == WINSEARCH_MATCH_IGNORE_CASE &&
        term_units > static_cast<size_t>(std::numeric_limits<int>::max()))
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        std::shared_ptr<const winsearch::Snapshot> snapshot;
        {
            std::lock_guard lock(index->mutex);
            snapshot = index->snapshot;
        }
        if (!snapshot)
            return WINSEARCH_INVALID_ARGUMENT;
        std::u16string owned;
        if (term_units > owned.max_size())
            return WINSEARCH_INVALID_ARGUMENT;
        owned.reserve(term_units);
        for (size_t i = 0; i < term_units; ++i)
            owned.push_back(static_cast<char16_t>(term[i]));
        auto matcher = winsearch::LiteralMatcher::create(
            std::move(owned), mode == WINSEARCH_MATCH_EXACT
                                  ? winsearch::MatchMode::exact
                                  : winsearch::MatchMode::ordinal_ignore_case);
        if (!matcher)
            return WINSEARCH_INVALID_ARGUMENT;
        *out = new winsearch_query(std::move(snapshot), std::move(*matcher));
        return WINSEARCH_OK;
    });
}

extern "C" winsearch_status winsearch_query_next(winsearch_query *query,
                                                 winsearch_entry_id *ids,
                                                 size_t capacity,
                                                 size_t *written) {
    if (written)
        *written = 0;
    if (!query || !ids || !capacity || !written)
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        const auto order = query->snapshot->ordered_ids();
        size_t count = 0;
        while (query->position < order.size() && count < capacity) {
            if (query->cancelled.load(std::memory_order_relaxed))
                return WINSEARCH_CANCELLED;
            auto id = order[query->position];
            const auto match =
                query->matcher.contains(query->snapshot->name(id));
            if (!match)
                return WINSEARCH_INTERNAL_ERROR;
            ++query->position;
            if (*match)
                ids[count++] = id;
        }
        if (query->cancelled.load(std::memory_order_relaxed))
            return WINSEARCH_CANCELLED;
        *written = count;
        return WINSEARCH_OK;
    });
}

extern "C" void winsearch_query_cancel(winsearch_query *query) {
    if (query)
        query->cancelled.store(true, std::memory_order_relaxed);
}

extern "C" winsearch_status
winsearch_path_copy(const winsearch_query *query, winsearch_entry_id id,
                    uint16_t *buffer, size_t capacity, size_t *required) {
    if (required)
        *required = 0;
    if (!query || !required || (!buffer && capacity))
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        const auto result = query->snapshot->copy_path(id, {buffer, capacity});
        if (!result)
            return result.error() == winsearch::CatalogError::invalid_id
                       ? WINSEARCH_INVALID_ARGUMENT
                       : WINSEARCH_INTERNAL_ERROR;
        *required = result->required;
        return result->copied ? WINSEARCH_OK : WINSEARCH_BUFFER_TOO_SMALL;
    });
}

extern "C" void winsearch_query_release(winsearch_query *query) {
    delete query;
}
extern "C" void winsearch_index_release(winsearch_index *index) {
    delete index;
}

static winsearch_status update(winsearch_index *index, bool rebuild,
                               winsearch_scan_cancel cancel, void *context) {
    if (!index)
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        std::shared_ptr<winsearch_updates> updates;
        {
            std::lock_guard lock(index->mutex);
            updates = index->updates;
        }
        return updates ? updates->refresh(*index, rebuild, cancel, context)
                       : WINSEARCH_UNSUPPORTED;
    });
}
extern "C" winsearch_status winsearch_refresh(winsearch_index *index,
                                              winsearch_scan_cancel cancel,
                                              void *context) {
    return update(index, false, cancel, context);
}
extern "C" winsearch_status winsearch_rebuild(winsearch_index *index,
                                              winsearch_scan_cancel cancel,
                                              void *context) {
    return update(index, true, cancel, context);
}
extern "C" winsearch_status
winsearch_get_generation(const winsearch_index *index,
                         winsearch_generation *out) {
    if (!index || !out)
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        std::lock_guard lock(index->mutex);
        *out = index->generation;
        return WINSEARCH_OK;
    });
}
extern "C" winsearch_status winsearch_shutdown(winsearch_index *index) {
    if (!index)
        return WINSEARCH_INVALID_ARGUMENT;
    return boundary([&]() -> winsearch_status {
        std::shared_ptr<winsearch_updates> updates;
        {
            std::lock_guard lock(index->mutex);
            updates = index->updates;
        }
        if (!updates)
            return WINSEARCH_UNSUPPORTED;
        updates->shutdown(*index);
        return WINSEARCH_OK;
    });
}
