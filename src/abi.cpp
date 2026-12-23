#include "abi_query.h"
#include "core/handles.h"
#include "libffssw.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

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
