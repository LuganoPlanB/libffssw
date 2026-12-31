#include "handles.h"
#include <limits>

ffssw_status ffssw_index::refresh(bool rebuild, ffssw_scan_cancel cancel, void *context) {
    if (!source)
        return FFSSW_UNSUPPORTED;

    std::lock_guard writer(writer_);
    const auto capabilities = source->capabilities();
    ffssw::SourceSnapshot before;
    uint32_t previous_state;
    {
        std::lock_guard lock(mutex);
        if (stopped_.load())
            return FFSSW_SHUTDOWN;
        if (!rebuild && !capabilities.incremental)
            return FFSSW_UNSUPPORTED;
        previous_state = generation.state;
        if (!rebuild && previous_state == FFSSW_GENERATION_REBUILD_REQUIRED)
            return FFSSW_REBUILD_REQUIRED;
        if (generation.generation == std::numeric_limits<uint64_t>::max())
            return FFSSW_INTERNAL_ERROR;
        if (!rebuild)
            before = {snapshot, generation.skipped, token};
        if (previous_state != FFSSW_GENERATION_REBUILD_REQUIRED)
            generation.state = FFSSW_GENERATION_STALE;
    }
    struct Cancellation {
        const std::atomic<bool> &stopped;
        ffssw_scan_cancel callback;
        void *context;

        static int check(void *opaque) {
            const auto &self = *static_cast<Cancellation *>(opaque);
            return self.stopped.load() || (self.callback && self.callback(self.context));
        }
    } cancellation{stopped_, cancel, context};

    auto failure = [&](ffssw_status status) {
        std::lock_guard lock(mutex);
        if (stopped_.load())
            return FFSSW_SHUTDOWN;
        if (status == FFSSW_REBUILD_REQUIRED || previous_state == FFSSW_GENERATION_REBUILD_REQUIRED)
            generation.state = FFSSW_GENERATION_REBUILD_REQUIRED;
        return status;
    };

    try {
        if (Cancellation::check(&cancellation))
            return failure(FFSSW_CANCELLED);

        ffssw::SourceSnapshot next;
        ffssw::SourceChanges::ContentHints content;
        bool duplicate = false;
        if (rebuild) {
            auto scanned = source->scan({Cancellation::check, &cancellation});
            if (!scanned)
                return failure(scanned.error());
            next = std::move(*scanned);
        } else {
            if (before.token.empty())
                return failure(FFSSW_REBUILD_REQUIRED);
            auto batch = source->changes(before, {Cancellation::check, &cancellation});
            if (!batch)
                return failure(batch.error());
            if (batch->from != before.token) {
                if (previous_token_.empty() || batch->from != previous_token_ ||
                    batch->next.token != before.token)
                    return failure(FFSSW_REBUILD_REQUIRED);
                duplicate = true;
            }
            next = std::move(batch->next);
            content = std::move(batch->content);
        }
        if (!next.snapshot || ((capabilities.incremental || capabilities.resume) && next.token.empty()))
            return failure(FFSSW_REBUILD_REQUIRED);

        if (Cancellation::check(&cancellation))
            return failure(FFSSW_CANCELLED);
        std::lock_guard lock(mutex);
        if (stopped_.load())
            return FFSSW_SHUTDOWN;
        if (duplicate) {
            // A repeated batch does not confirm freshness or change its contents.
            generation.state = previous_state;
            if (previous_state != FFSSW_GENERATION_FRESH)
                return FFSSW_STALE;
        } else {
            if (rebuild)
                previous_token_.clear();
            else if (next.token != before.token)
                previous_token_ = std::move(before.token);
            snapshot = std::move(next.snapshot);
            token = std::move(next.token);
            content_hints = std::move(content);
            rebuilt_publication = rebuild;
            generation = {next.skipped, generation.generation + 1,
                          capabilities.incremental ? FFSSW_GENERATION_FRESH : FFSSW_GENERATION_STATIC};
        }
        return generation.skipped ? FFSSW_PARTIAL : FFSSW_OK;
    } catch (const std::bad_alloc &) {
        return failure(FFSSW_OUT_OF_MEMORY);
    } catch (...) {
        return failure(FFSSW_INTERNAL_ERROR);
    }
}

ffssw_status ffssw_index::shutdown() {
    if (!source)
        return FFSSW_UNSUPPORTED;
    {
        std::lock_guard lock(mutex);
        stopped_.store(true);
        generation.state = FFSSW_GENERATION_SHUTDOWN;
    }
    std::lock_guard writer(writer_);
    return FFSSW_OK;
}
