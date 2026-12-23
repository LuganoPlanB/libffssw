#include "abi_query.h"
#include "core/handles.h"
#include "libffssw.h"
#include "windows/ntfs/token.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

namespace {
template <class Operation>
ffssw_status boundary(Operation operation) noexcept {
    try {
        return operation();
    } catch (const std::bad_alloc &) {
        return FFSSW_OUT_OF_MEMORY;
    } catch (...) {
        return FFSSW_INTERNAL_ERROR;
    }
}
} // namespace

extern "C" ffssw_status ffssw_get_abi_version(uint32_t *out) {
    if (out == nullptr) {
        return FFSSW_INVALID_ARGUMENT;
    }
    *out = FFSSW_ABI_VERSION;
    return FFSSW_OK;
}

extern "C" ffssw_status ffssw_query_create(const ffssw_index *index,
                                                   const uint16_t *term,
                                                   size_t term_units,
                                                   uint32_t mode,
                                                   ffssw_query **out) {
    if (out)
        *out = nullptr;
    if (!out || !index || (!term && term_units) ||
        mode > FFSSW_MATCH_IGNORE_CASE)
        return FFSSW_INVALID_ARGUMENT;
    if (mode == FFSSW_MATCH_IGNORE_CASE &&
        term_units > static_cast<size_t>(std::numeric_limits<int>::max()))
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        std::shared_ptr<const ffssw::Snapshot> snapshot;
        {
            std::lock_guard lock(index->mutex);
            snapshot = index->snapshot;
        }
        if (!snapshot)
            return FFSSW_INVALID_ARGUMENT;
        std::u16string owned;
        if (term_units > owned.max_size())
            return FFSSW_INVALID_ARGUMENT;
        owned.reserve(term_units);
        for (size_t i = 0; i < term_units; ++i)
            owned.push_back(static_cast<char16_t>(term[i]));
        auto matcher = ffssw::LiteralMatcher::create(
            std::move(owned), mode == FFSSW_MATCH_EXACT
                                  ? ffssw::MatchMode::exact
                                  : ffssw::MatchMode::ordinal_ignore_case);
        if (!matcher)
            return FFSSW_INVALID_ARGUMENT;
        *out = new ffssw_query(std::move(snapshot), std::move(*matcher));
        return FFSSW_OK;
    });
}

extern "C" ffssw_status ffssw_query_next(ffssw_query *query,
                                                 ffssw_entry_id *ids,
                                                 size_t capacity,
                                                 size_t *written) {
    if (written)
        *written = 0;
    if (!query || !ids || !capacity || !written)
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        const auto order = query->snapshot->ordered_ids();
        size_t count = 0;
        while (query->position < order.size() && count < capacity) {
            if (query->cancelled.load(std::memory_order_relaxed))
                return FFSSW_CANCELLED;
            auto id = order[query->position];
            const auto match =
                query->matcher.contains(query->snapshot->name(id));
            if (!match)
                return FFSSW_INTERNAL_ERROR;
            ++query->position;
            if (*match)
                ids[count++] = id;
        }
        if (query->cancelled.load(std::memory_order_relaxed))
            return FFSSW_CANCELLED;
        *written = count;
        return FFSSW_OK;
    });
}

extern "C" void ffssw_query_cancel(ffssw_query *query) {
    if (query)
        query->cancelled.store(true, std::memory_order_relaxed);
}

extern "C" ffssw_status
ffssw_path_copy(const ffssw_query *query, ffssw_entry_id id,
                    uint16_t *buffer, size_t capacity, size_t *required) {
    if (required)
        *required = 0;
    if (!query || !required || (!buffer && capacity))
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        const auto result = ffssw::copy_windows_path(*query->snapshot, id, {buffer, capacity});
        if (!result)
            return result.error() == ffssw::CatalogError::invalid_id
                       ? FFSSW_INVALID_ARGUMENT
                       : FFSSW_INTERNAL_ERROR;
        *required = result->required;
        return result->copied ? FFSSW_OK : FFSSW_BUFFER_TOO_SMALL;
    });
}

extern "C" ffssw_status
ffssw_name_copy(const ffssw_query *query, ffssw_entry_id id,
                uint16_t *buffer, size_t capacity, size_t *required) {
    if (required)
        *required = 0;
    if (!query || !required || (!buffer && capacity) || id >= query->snapshot->entries().size())
        return FFSSW_INVALID_ARGUMENT;

    const auto name = query->snapshot->name(id);
    *required = name.size() + 1;
    if (capacity < *required)
        return FFSSW_BUFFER_TOO_SMALL;
    std::ranges::copy(name, buffer);
    buffer[name.size()] = 0;
    return FFSSW_OK;
}

extern "C" void ffssw_query_release(ffssw_query *query) {
    delete query;
}
extern "C" void ffssw_index_release(ffssw_index *index) {
    delete index;
}

static ffssw_status update(ffssw_index *index, bool rebuild,
                               ffssw_scan_cancel cancel, void *context) {
    if (!index)
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&] { return index->refresh(rebuild, cancel, context); });
}
extern "C" ffssw_status ffssw_refresh(ffssw_index *index,
                                              ffssw_scan_cancel cancel,
                                              void *context) {
    return update(index, false, cancel, context);
}
extern "C" ffssw_status ffssw_rebuild(ffssw_index *index,
                                              ffssw_scan_cancel cancel,
                                              void *context) {
    return update(index, true, cancel, context);
}
extern "C" ffssw_status
ffssw_get_generation(const ffssw_index *index,
                         ffssw_generation *out) {
    if (!index || !out)
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&]() -> ffssw_status {
        std::lock_guard lock(index->mutex);
        const auto cursor = dynamic_cast<const ffssw::ntfs::NtfsSource *>(index->source.get())
                                ? ffssw::ntfs::decode_token(index->token).value_or(ffssw_volume_cursor{})
                                : ffssw_volume_cursor{};
        *out = {cursor, index->generation.skipped, index->generation.generation,
                index->generation.state};
        return FFSSW_OK;
    });
}

extern "C" ffssw_status
ffssw_get_stats(const ffssw_index *index, ffssw_stats *out) {
    static_assert(sizeof(ffssw_stats) == FFSSW_STATS_V1_SIZE);
    if (!index || !out)
        return FFSSW_INVALID_ARGUMENT;
    uint32_t size;
    std::memcpy(&size, out, sizeof(size));
    if (size < FFSSW_STATS_V1_SIZE)
        return FFSSW_INVALID_ARGUMENT;

    return boundary([&]() -> ffssw_status {
        std::lock_guard lock(index->mutex);
        const auto &snapshot = index->snapshot;
        if (!snapshot)
            return FFSSW_INVALID_ARGUMENT;
        const ffssw_stats stats{size, index->generation.state, index->generation.generation,
                                snapshot->searchable_entries().size(), snapshot->logical_storage_bytes()};
        std::memcpy(out, &stats, sizeof(stats));
        return FFSSW_OK;
    });
}

extern "C" ffssw_status ffssw_shutdown(ffssw_index *index) {
    if (!index)
        return FFSSW_INVALID_ARGUMENT;
    return boundary([&] { return index->shutdown(); });
}
