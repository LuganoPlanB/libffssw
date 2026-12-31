#include "abi_query.h"
#include "core/changes.h"
#include "core/handles.h"
#include "libffssw.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

struct ffssw_change_cursor {
    std::vector<ffssw_change> hints;
    std::size_t position{};
    std::atomic<bool> cancelled{false};
};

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

struct PinnedInventory {
    std::unique_ptr<ffssw_query> query;
    ffssw::SourceChanges::ContentHints content;
    bool rebuilt{};
    bool stable_identities{};
};

std::expected<PinnedInventory, ffssw_status> pin_inventory(const ffssw_index &index,
                                                           bool with_changes) {
    PinnedInventory result;
    std::shared_ptr<const ffssw::Snapshot> snapshot;
    std::shared_ptr<const ffssw::InventoryOwner> owner;
    ffssw_inventory_info captured{};
    {
        std::lock_guard lock(index.mutex);
        snapshot = index.snapshot;
        if (!snapshot)
            return std::unexpected(FFSSW_INVALID_ARGUMENT);
        if (!index.inventory_owner)
            index.inventory_owner = std::make_shared<const ffssw::InventoryOwner>();
        owner = index.inventory_owner;
        captured = {FFSSW_INVENTORY_INFO_V1_SIZE, index.generation.state,
                    index.generation.generation, index.generation.skipped,
                    snapshot->searchable_entries().size(), ffssw::abi_platform::cursor(index)};
        if (with_changes) {
            result.content = index.content_hints;
            result.rebuilt = index.rebuilt_publication;
            result.stable_identities = index.source && index.source->capabilities().stable_identities;
        }
    }
    auto matcher = QueryLiteral::create({}, ffssw::MatchMode::exact);
    if (!matcher)
        return std::unexpected(FFSSW_INTERNAL_ERROR);
    result.query = std::make_unique<ffssw_query>(std::move(snapshot), std::move(*matcher));
    result.query->inventory_owner = std::move(owner);
    result.query->inventory_info = captured;
    return result;
}

uint32_t reconciliation_flags(const ffssw_query *before, const PinnedInventory &after) {
    const auto &next = after.query->inventory_info;
    const bool comparable = before && before->inventory_owner == after.query->inventory_owner;
    uint32_t flags = 0;
    if (next.state == FFSSW_GENERATION_STATIC)
        flags |= FFSSW_CHANGES_STATIC;
    if (next.skipped || (comparable && before->inventory_info.skipped))
        flags |= FFSSW_CHANGES_PARTIAL;
    if (!comparable || next.state == FFSSW_GENERATION_REBUILD_REQUIRED)
        flags |= FFSSW_CHANGES_GAP;
    if (next.state == FFSSW_GENERATION_STALE || next.state == FFSSW_GENERATION_SHUTDOWN ||
        (comparable && before->inventory_info.state != FFSSW_GENERATION_FRESH &&
         before->inventory_info.state != FFSSW_GENERATION_STATIC))
        flags |= FFSSW_CHANGES_UNCONFIRMED;
    if (comparable && before->inventory_info.generation != next.generation &&
        (after.rebuilt || !next.generation ||
         before->inventory_info.generation != next.generation - 1))
        flags |= FFSSW_CHANGES_GAP;
    return flags ? flags | FFSSW_CHANGES_RECONCILE | FFSSW_CHANGES_VERIFY_CONTENT : 0;
}

template <typename Matcher>
ffssw_status next_filtered(ffssw_query &query, std::span<const Matcher> terms,
                           std::span<ffssw_entry_id> ids,
                           size_t &written) {
    auto &options = *query.structured;
    const auto &snapshot = *query.snapshot;
    const auto order = snapshot.ordered_ids();
    size_t count = 0;
    size_t position = query.position;
    const auto stopped = [&] { return query.cancelled.load(std::memory_order_relaxed); };
    while (position < order.size() && count < ids.size()) {
        if (stopped())
            return FFSSW_CANCELLED;
        const auto id = order[position++];
        auto text = snapshot.name(id);
        auto match = options.entry.matches(snapshot.entries()[id].kind, text);
        if (!match)
            return FFSSW_INTERNAL_ERROR;
        if (*match) {
            if (options.full_path && !terms.empty()) {
                constexpr bool pattern = std::is_same_v<Matcher, QueryPattern>;
                constexpr auto max_path_units = pattern ? QueryPattern::max_target_units + 1
                    : std::numeric_limits<std::size_t>::max();
                const auto path = ffssw::abi_platform::render(snapshot, id, options.scratch, max_path_units);
                if (!path) {
                    if (pattern && path.error() == ffssw::CatalogError::too_large)
                        return FFSSW_INVALID_ARGUMENT;
                    return FFSSW_INTERNAL_ERROR;
                }
                text = *path;
            }
            match = ffssw::match_terms(terms, options.any_term, [&](const Matcher &term) {
                if constexpr (std::is_same_v<Matcher, QueryPattern>)
                    return term.matches(text, stopped);
                else
                    return term.contains(text);
            });
            if (!match) {
                if (match.error() == ffssw::MatchError::cancelled)
                    return FFSSW_CANCELLED;
                if (match.error() == ffssw::MatchError::target_too_long)
                    return FFSSW_INVALID_ARGUMENT;
                return FFSSW_INTERNAL_ERROR;
            }
            if (*match)
                ids[count++] = id;
        }
    }
    if (stopped())
        return FFSSW_CANCELLED;
    query.position = position;
    written = count;
    return FFSSW_OK;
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
        term_units > ffssw::abi_platform::Case::max_units)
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
        if (!ffssw::abi_platform::valid_text(owned))
            return FFSSW_INVALID_ARGUMENT;
        auto matcher = QueryLiteral::create(
            std::move(owned), mode == FFSSW_MATCH_EXACT
                                  ? ffssw::MatchMode::exact
                                  : ffssw::MatchMode::ordinal_ignore_case);
        if (!matcher)
            return FFSSW_INVALID_ARGUMENT;
        *out = new ffssw_query(std::move(snapshot), std::move(*matcher));
        return FFSSW_OK;
    });
}

extern "C" ffssw_status ffssw_query_create_ex(const ffssw_index *index,
                                              const ffssw_query_options *options,
                                              ffssw_query **out) {
    static_assert(sizeof(ffssw_query_options) == FFSSW_QUERY_OPTIONS_V1_SIZE);
    static_assert(QueryPattern::max_pattern_units == FFSSW_QUERY_MAX_PATTERN_UNITS);
    static_assert(QueryPattern::max_target_units == FFSSW_QUERY_MAX_TERM_UNITS);
    if (out)
        *out = nullptr;
    if (!index || !options || !out)
        return FFSSW_INVALID_ARGUMENT;
    uint32_t size;
    std::memcpy(&size, options, sizeof(size));
    if (size < FFSSW_QUERY_OPTIONS_V1_SIZE)
        return FFSSW_INVALID_ARGUMENT;
    ffssw_query_options input;
    std::memcpy(&input, options, sizeof(input));
    constexpr auto kinds = FFSSW_QUERY_FILES_ONLY | FFSSW_QUERY_DIRECTORIES_ONLY;
    constexpr auto pattern_flags = FFSSW_QUERY_WILDCARD | FFSSW_QUERY_REGEX;
    constexpr auto flags = kinds | FFSSW_QUERY_FULL_PATH | pattern_flags;
    if (input.reserved || (input.flags & ~flags) || (input.flags & kinds) == kinds ||
        (input.flags & pattern_flags) == pattern_flags ||
        input.mode > FFSSW_MATCH_IGNORE_CASE || input.combination > FFSSW_QUERY_OR ||
        input.term_count > FFSSW_QUERY_MAX_TERMS || (!input.terms && input.term_count) ||
        (!input.extension && input.extension_units) ||
        input.extension_units > ffssw::abi_platform::Case::max_units ||
        input.extension_units > std::u16string{}.max_size())
        return FFSSW_INVALID_ARGUMENT;

    const std::span terms(input.terms, input.term_count);
    for (const auto &term : terms) {
        if ((!term.text && term.units) || term.units > FFSSW_QUERY_MAX_TERM_UNITS)
            return FFSSW_INVALID_ARGUMENT;
    }
#ifndef FFSSW_ENABLE_REGEX
    if (!ffssw::abi_platform::validate_pattern_input && (input.flags & FFSSW_QUERY_REGEX))
        return FFSSW_UNSUPPORTED;
#endif
    if (!input.flags && !input.extension_units && terms.size() <= 1) {
        const auto term = terms.empty() ? ffssw_query_term{} : terms.front();
        return ffssw_query_create(index, term.text, term.units, input.mode, out);
    }

    return boundary([&]() -> ffssw_status {
        std::u16string extension;
        extension.reserve(input.extension_units);
        for (size_t i = 0; i < input.extension_units; ++i) {
            const auto unit = static_cast<char16_t>(input.extension[i]);
            if (!ffssw::abi_platform::extension_unit(unit))
                return FFSSW_INVALID_ARGUMENT;
            extension.push_back(unit);
        }
        if (!ffssw::abi_platform::valid_text(extension))
            return FFSSW_INVALID_ARGUMENT;
        if (ffssw::abi_platform::validate_pattern_input && (input.flags & pattern_flags))
            for (const auto &term : terms)
                if (!ffssw::abi_platform::valid_units({term.text, term.units}))
                    return FFSSW_INVALID_ARGUMENT;
#ifndef FFSSW_ENABLE_REGEX
        if (input.flags & FFSSW_QUERY_REGEX)
            return FFSSW_UNSUPPORTED;
#endif
        std::optional<ffssw::EntryKind> kind;
        if (input.flags & FFSSW_QUERY_FILES_ONLY)
            kind = ffssw::EntryKind::file;
        if (input.flags & FFSSW_QUERY_DIRECTORIES_ONLY)
            kind = ffssw::EntryKind::directory;
        const auto mode = input.mode == FFSSW_MATCH_EXACT ? ffssw::MatchMode::exact
            : ffssw::MatchMode::ordinal_ignore_case;
        const bool full_path = (input.flags & FFSSW_QUERY_FULL_PATH) != 0;
        QueryTerms matchers;
        if (input.flags & pattern_flags) {
            auto &patterns = matchers.emplace<std::vector<QueryPattern>>();
            patterns.reserve(terms.size());
            for (const auto &term : terms) {
                const std::span text(term.text, term.units);
#ifdef FFSSW_ENABLE_REGEX
                auto pattern = input.flags & FFSSW_QUERY_REGEX ? QueryPattern::regex(text, mode)
                    : QueryPattern::wildcard(text, mode, full_path);
#else
                auto pattern = QueryPattern::wildcard(text, mode, full_path);
#endif
                if (!pattern)
                    return FFSSW_INVALID_ARGUMENT;
                patterns.push_back(std::move(*pattern));
            }
        } else {
            auto &literals = std::get<std::vector<QueryLiteral>>(matchers);
            literals.reserve(terms.size());
            for (const auto &term : terms) {
                std::u16string text;
                text.reserve(term.units);
                for (size_t i = 0; i < term.units; ++i)
                    text.push_back(static_cast<char16_t>(term.text[i]));
                if (!ffssw::abi_platform::valid_text(text))
                    return FFSSW_INVALID_ARGUMENT;
                auto matcher = QueryLiteral::create(std::move(text), mode);
                if (!matcher)
                    return FFSSW_INVALID_ARGUMENT;
                literals.push_back(std::move(*matcher));
            }
        }
        auto structured = std::make_unique<StructuredQuery>(StructuredQuery{
            {kind, std::move(extension), mode}, full_path,
            input.combination == FFSSW_QUERY_OR, std::move(matchers), {}});
        const auto status = ffssw_query_create(index, nullptr, 0, input.mode, out);
        if (status == FFSSW_OK)
            (*out)->structured = std::move(structured);
        return status;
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
    if (query->structured) {
        return boundary([&] {
            return std::visit([&](const auto &terms) {
                return next_filtered(*query, std::span{terms}, {ids, capacity}, *written);
            }, query->structured->terms);
        });
    }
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
        const auto result = ffssw::abi_platform::copy(*query->snapshot, id, {buffer, capacity});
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

extern "C" ffssw_status ffssw_inventory_open(const ffssw_index *index,
    ffssw_inventory_info *info, ffssw_query **out) {
    static_assert(sizeof(ffssw_inventory_info) == FFSSW_INVENTORY_INFO_V1_SIZE);
    if (out)
        *out = nullptr;
    if (!index || !info || !out)
        return FFSSW_INVALID_ARGUMENT;
    uint32_t size;
    std::memcpy(&size, info, sizeof(size));
    if (size < FFSSW_INVENTORY_INFO_V1_SIZE)
        return FFSSW_INVALID_ARGUMENT;

    return boundary([&]() -> ffssw_status {
        auto pinned = pin_inventory(*index, false);
        if (!pinned)
            return pinned.error();
        auto captured = pinned->query->inventory_info;
        captured.size = size;
        std::memcpy(info, &captured, sizeof(captured));
        *out = pinned->query.release();
        return FFSSW_OK;
    });
}

extern "C" ffssw_status ffssw_inventory_get_entry(const ffssw_query *query,
    ffssw_entry_id id, ffssw_inventory_entry *out) {
    static_assert(sizeof(ffssw_inventory_entry) == FFSSW_INVENTORY_ENTRY_V1_SIZE);
    if (!query || !out || id == ffssw::root_id || id >= query->snapshot->entries().size())
        return FFSSW_INVALID_ARGUMENT;
    uint32_t size;
    std::memcpy(&size, out, sizeof(size));
    if (size < FFSSW_INVENTORY_ENTRY_V1_SIZE)
        return FFSSW_INVALID_ARGUMENT;

    const auto &entry = query->snapshot->entries()[id];
    const auto metadata = query->snapshot->metadata(id);
    ffssw_inventory_entry value{};
    value.size = size;
    value.parent = entry.parent;
    value.name_units = entry.name_length;
    if (entry.kind == ffssw::EntryKind::directory)
        value.kind = FFSSW_INVENTORY_KIND_DIRECTORY;
    else if (entry.kind == ffssw::EntryKind::file)
        value.kind = FFSSW_INVENTORY_KIND_FILE;
    else
        value.kind = FFSSW_INVENTORY_KIND_UNKNOWN;
    if (entry.identity != ffssw::ObjectKey{}) {
        value.flags |= FFSSW_INVENTORY_HAS_IDENTITY;
        value.identity = {entry.identity.scope, entry.identity.low, entry.identity.high};
    }
    if (metadata.has_attributes) {
        value.flags |= FFSSW_INVENTORY_HAS_NATIVE_ATTRIBUTES;
        if (metadata.regular_file)
            value.flags |= FFSSW_INVENTORY_REGULAR_FILE;
        value.native_attributes = metadata.native_attributes;
    }
    if (metadata.has_size) {
        value.flags |= FFSSW_INVENTORY_HAS_FILE_SIZE;
        value.file_size = metadata.file_size;
    }
    if (metadata.has_modified) {
        value.flags |= FFSSW_INVENTORY_HAS_MODIFIED_TIME;
        value.modified_seconds = metadata.modified_seconds;
        value.modified_nanoseconds = metadata.modified_nanoseconds;
    }
    std::memcpy(out, &value, sizeof(value));
    return FFSSW_OK;
}

extern "C" ffssw_status ffssw_changes_open(const ffssw_index *index,
    const ffssw_query *previous, ffssw_scan_cancel cancel, void *context,
    ffssw_change_info *info, ffssw_query **current, ffssw_change_cursor **out) {
    static_assert(sizeof(ffssw_change_info) == FFSSW_CHANGE_INFO_V1_SIZE);
    static_assert(sizeof(ffssw_change) == 16);
    if (current)
        *current = nullptr;
    if (out)
        *out = nullptr;
    if (!index || !info || !current || !out)
        return FFSSW_INVALID_ARGUMENT;
    uint32_t size;
    std::memcpy(&size, info, sizeof(size));
    if (size < FFSSW_CHANGE_INFO_V1_SIZE)
        return FFSSW_INVALID_ARGUMENT;

    return boundary([&]() -> ffssw_status {
        const ffssw::ScanCancellation stop{cancel, context};
        if (stop.requested())
            return FFSSW_CANCELLED;
        auto next = pin_inventory(*index, true);
        if (!next)
            return next.error();
        const auto &destination = next->query->inventory_info;
        const auto from = previous ? previous->inventory_info.generation : 0;
        auto flags = reconciliation_flags(previous, *next);
        auto changes = std::make_unique<ffssw_change_cursor>();
        if (!flags && from != destination.generation) {
            if (next->content.verify_all)
                flags |= FFSSW_CHANGES_VERIFY_CONTENT;
            if (previous->snapshot != next->query->snapshot || !next->content.touched.empty()) {
                auto compared = ffssw::compare_inventories(*previous->snapshot, *next->query->snapshot,
                    next->stable_identities, next->content, stop);
                if (!compared && compared.error() != FFSSW_REBUILD_REQUIRED)
                    return compared.error();
                if (!compared || compared->limited) {
                    flags |= FFSSW_CHANGES_RECONCILE | FFSSW_CHANGES_VERIFY_CONTENT;
                    flags |= compared ? FFSSW_CHANGES_LIMIT : FFSSW_CHANGES_GAP;
                } else {
                    changes->hints = std::move(compared->hints);
                }
            }
        }
        if (stop.requested())
            return FFSSW_CANCELLED;
        const ffssw_change_info captured{size, flags, from, changes->hints.size(), destination};
        std::memcpy(info, &captured, sizeof(captured));
        *current = next->query.release();
        *out = changes.release();
        return FFSSW_OK;
    });
}

extern "C" ffssw_status ffssw_changes_next(ffssw_change_cursor *cursor,
    ffssw_change *records, size_t capacity, size_t *written) {
    if (written)
        *written = 0;
    if (!cursor || !records || !capacity || !written)
        return FFSSW_INVALID_ARGUMENT;
    const auto count = std::min(capacity, cursor->hints.size() - cursor->position);
    for (std::size_t i = 0; i < count; ++i) {
        if (cursor->cancelled.load(std::memory_order_relaxed))
            return FFSSW_CANCELLED;
        records[i] = cursor->hints[cursor->position + i];
    }
    if (cursor->cancelled.load(std::memory_order_relaxed))
        return FFSSW_CANCELLED;
    cursor->position += count;
    *written = count;
    return FFSSW_OK;
}

extern "C" void ffssw_changes_cancel(ffssw_change_cursor *cursor) {
    if (cursor)
        cursor->cancelled.store(true, std::memory_order_relaxed);
}

extern "C" void ffssw_changes_release(ffssw_change_cursor *cursor) {
    delete cursor;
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
        const auto cursor = ffssw::abi_platform::cursor(*index);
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
