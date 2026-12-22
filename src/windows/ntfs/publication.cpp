#include "publication.h"
namespace winsearch::ntfs {
namespace {
class Writer final : public winsearch_updates {
    wchar_t drive_;
    std::shared_ptr<Io> io_;
    std::shared_ptr<DirectoryIo> directories_;
    std::mutex writer_;
    std::atomic<bool> stopped_{};
    struct Cancellation {
        Writer &writer;
        winsearch_scan_cancel callback;
        void *context;
        static int check(void *opaque) {
            auto &self = *static_cast<Cancellation *>(opaque);
            return self.writer.stopped_.load() ||
                   (self.callback && self.callback(self.context));
        }
    };

  public:
    Writer(wchar_t drive, std::shared_ptr<Io> io,
           std::shared_ptr<DirectoryIo> directories)
        : drive_(drive), io_(std::move(io)),
          directories_(std::move(directories)) {}
    winsearch_status refresh(winsearch_index &index, bool rebuild,
                             winsearch_scan_cancel cancel,
                             void *context) override {
        std::lock_guard writer(writer_);
        if (stopped_.load())
            return WINSEARCH_SHUTDOWN;
        ReplayState saved;
        {
            std::lock_guard lock(index.mutex);
            if (!rebuild &&
                index.generation.state == WINSEARCH_GENERATION_REBUILD_REQUIRED)
                return WINSEARCH_REBUILD_REQUIRED;
            saved.view = {index.snapshot,
                          index.generation.skipped,
                          {index.generation.cursor.journal_id,
                           {},
                           {index.generation.cursor.next_usn},
                           {}},
                          index.generation.cursor.volume_serial};
            index.generation.state = WINSEARCH_GENERATION_STALE;
        }
        Cancellation cancellation{*this, cancel, context};
        auto stale = [&](winsearch_status status) {
            std::lock_guard lock(index.mutex);
            index.generation.state = stopped_.load()
                                         ? WINSEARCH_GENERATION_SHUTDOWN
                                     : status == WINSEARCH_REBUILD_REQUIRED
                                         ? WINSEARCH_GENERATION_REBUILD_REQUIRED
                                         : WINSEARCH_GENERATION_STALE;
            return stopped_.load() ? WINSEARCH_SHUTDOWN : status;
        };
        try {
            if (Cancellation::check(&cancellation))
                return stale(WINSEARCH_CANCELLED);
            if (rebuild) {
                auto fresh = open_volume(drive_, *io_, *directories_,
                                         Cancellation::check, &cancellation);
                if (!fresh)
                    return stale(fresh.error().code == Code::cancelled
                                     ? WINSEARCH_CANCELLED
                                     : WINSEARCH_IO_ERROR);
                saved.view = std::move(*fresh);
            }
            auto next = replay(drive_, saved, *io_, *directories_,
                               Cancellation::check, &cancellation);
            if (!next) {
                auto error = next.error();
                return stale(
                    error.native == ERROR_JOURNAL_ENTRY_DELETED ||
                            error.native == ERROR_JOURNAL_DELETE_IN_PROGRESS ||
                            error.native == ERROR_JOURNAL_NOT_ACTIVE
                        ? WINSEARCH_REBUILD_REQUIRED
                    : error.code == Code::cancelled   ? WINSEARCH_CANCELLED
                    : error.code == Code::no_progress ? WINSEARCH_STALE
                                                      : WINSEARCH_IO_ERROR);
            }
            if (Cancellation::check(&cancellation))
                return stale(WINSEARCH_CANCELLED);
            std::lock_guard lock(index.mutex);
            if (stopped_.load()) {
                index.generation.state = WINSEARCH_GENERATION_SHUTDOWN;
                return WINSEARCH_SHUTDOWN;
            }
            index.snapshot = std::move(next->view.snapshot);
            index.generation = {{next->view.volume, next->view.journal.id,
                                 next->view.journal.next.value},
                                next->view.skipped,
                                index.generation.generation + 1,
                                WINSEARCH_GENERATION_FRESH};
            return next->view.skipped ? WINSEARCH_PARTIAL : WINSEARCH_OK;
        } catch (const std::bad_alloc &) {
            return stale(WINSEARCH_OUT_OF_MEMORY);
        } catch (...) {
            return stale(WINSEARCH_INTERNAL_ERROR);
        }
    }
    void shutdown(winsearch_index &index) override {
        stopped_.store(true);
        {
            std::lock_guard lock(index.mutex);
            index.generation.state = WINSEARCH_GENERATION_SHUTDOWN;
        }
        std::lock_guard writer(writer_);
        std::lock_guard lock(index.mutex);
        index.generation.state = WINSEARCH_GENERATION_SHUTDOWN;
    }
};
} // namespace
std::unique_ptr<winsearch_index>
make_live_index(wchar_t drive, VolumeSnapshot view, std::shared_ptr<Io> io,
                std::shared_ptr<DirectoryIo> directories) {
    auto index = std::make_unique<winsearch_index>();
    index->snapshot = std::move(view.snapshot);
    index->generation = {
        {view.volume, view.journal.id, view.journal.next.value},
        view.skipped,
        0,
        WINSEARCH_GENERATION_STALE};
    index->updates =
        std::make_shared<Writer>(drive, std::move(io), std::move(directories));
    return index;
}
} // namespace winsearch::ntfs
