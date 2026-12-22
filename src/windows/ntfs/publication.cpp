#include "publication.h"
#include <atomic>
namespace ffssw::ntfs {
namespace {
class Writer final : public ffssw_updates {
    wchar_t drive_;
    std::shared_ptr<Io> io_;
    std::shared_ptr<DirectoryIo> directories_;
    std::mutex writer_;
    std::atomic<bool> stopped_{};
    struct Cancellation {
        Writer &writer;
        ffssw_scan_cancel callback;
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
    ffssw_status refresh(ffssw_index &index, bool rebuild,
                             ffssw_scan_cancel cancel,
                             void *context) override {
        std::lock_guard writer(writer_);
        ReplayState saved;
        {
            std::lock_guard lock(index.mutex);
            if (stopped_.load())
                return FFSSW_SHUTDOWN;
            if (!rebuild &&
                index.generation.state == FFSSW_GENERATION_REBUILD_REQUIRED)
                return FFSSW_REBUILD_REQUIRED;
            saved.view = {index.snapshot,
                          index.generation.skipped,
                          {index.generation.cursor.journal_id,
                           {},
                           {index.generation.cursor.next_usn},
                           {}},
                          index.generation.cursor.volume_serial};
            index.generation.state = FFSSW_GENERATION_STALE;
        }
        Cancellation cancellation{*this, cancel, context};
        auto stale = [&](ffssw_status status) {
            std::lock_guard lock(index.mutex);
            const bool stopped = stopped_.load();
            index.generation.state = stopped
                                         ? FFSSW_GENERATION_SHUTDOWN
                                     : status == FFSSW_REBUILD_REQUIRED
                                         ? FFSSW_GENERATION_REBUILD_REQUIRED
                                         : FFSSW_GENERATION_STALE;
            return stopped ? FFSSW_SHUTDOWN : status;
        };
        try {
            if (Cancellation::check(&cancellation))
                return stale(FFSSW_CANCELLED);
            if (rebuild) {
                auto fresh = open_volume(drive_, *io_, *directories_,
                                         Cancellation::check, &cancellation);
                if (!fresh)
                    return stale(fresh.error().code == Code::cancelled
                                     ? FFSSW_CANCELLED
                                     : FFSSW_IO_ERROR);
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
                        ? FFSSW_REBUILD_REQUIRED
                    : error.code == Code::cancelled   ? FFSSW_CANCELLED
                    : error.code == Code::no_progress ? FFSSW_STALE
                                                      : FFSSW_IO_ERROR);
            }
            if (Cancellation::check(&cancellation))
                return stale(FFSSW_CANCELLED);
            std::lock_guard lock(index.mutex);
            if (stopped_.load()) {
                index.generation.state = FFSSW_GENERATION_SHUTDOWN;
                return FFSSW_SHUTDOWN;
            }
            // Commit the snapshot and cursor together under the same lock
            // that closes publication. The last caller poll is outside it.
            index.snapshot = std::move(next->view.snapshot);
            index.generation = {{next->view.volume, next->view.journal.id,
                                 next->view.journal.next.value},
                                next->view.skipped,
                                index.generation.generation + 1,
                                FFSSW_GENERATION_FRESH};
            return next->view.skipped ? FFSSW_PARTIAL : FFSSW_OK;
        } catch (const std::bad_alloc &) {
            return stale(FFSSW_OUT_OF_MEMORY);
        } catch (...) {
            return stale(FFSSW_INTERNAL_ERROR);
        }
    }
    void shutdown(ffssw_index &index) override {
        {
            std::lock_guard lock(index.mutex);
            stopped_.store(true);
            index.generation.state = FFSSW_GENERATION_SHUTDOWN;
        }
        std::lock_guard writer(writer_);
    }
};
} // namespace
std::unique_ptr<ffssw_index>
make_live_index(wchar_t drive, VolumeSnapshot view, std::shared_ptr<Io> io,
                std::shared_ptr<DirectoryIo> directories) {
    auto index = std::make_unique<ffssw_index>();
    index->snapshot = std::move(view.snapshot);
    index->generation = {
        {view.volume, view.journal.id, view.journal.next.value},
        view.skipped,
        0,
        FFSSW_GENERATION_STALE};
    index->updates =
        std::make_shared<Writer>(drive, std::move(io), std::move(directories));
    return index;
}
} // namespace ffssw::ntfs
