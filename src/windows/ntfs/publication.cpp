#include "publication.h"
#include "token.h"

namespace ffssw::ntfs {
namespace {
SourceSnapshot to_source(VolumeSnapshot view) {
    return {std::move(view.snapshot), view.skipped,
            encode_token({view.volume, view.journal.id, view.journal.next.value})};
}

ffssw_status replay_error(Error error) {
    if (error.native == ERROR_JOURNAL_ENTRY_DELETED ||
        error.native == ERROR_JOURNAL_DELETE_IN_PROGRESS ||
        error.native == ERROR_JOURNAL_NOT_ACTIVE)
        return FFSSW_REBUILD_REQUIRED;
    if (error.code == Code::cancelled)
        return FFSSW_CANCELLED;
    if (error.code == Code::no_progress)
        return FFSSW_STALE;
    return FFSSW_IO_ERROR;
}

class VolumeSource final : public NtfsSource {
  public:
    VolumeSource(wchar_t drive, std::shared_ptr<Io> io,
                 std::shared_ptr<DirectoryIo> directories)
        : drive_(drive), io_(std::move(io)), directories_(std::move(directories)) {}

    SourceCapabilities capabilities() const noexcept override { return {true, true, true}; }

    std::expected<SourceSnapshot, ffssw_status>
    scan(ScanCancellation cancel) override {
        auto fresh = open_volume(drive_, *io_, *directories_, cancel.probe, cancel.context);
        if (!fresh)
            return std::unexpected(fresh.error().code == Code::cancelled ? FFSSW_CANCELLED
                                                                        : FFSSW_IO_ERROR);
        auto next = replay(drive_, {std::move(*fresh)}, *io_, *directories_, cancel.probe, cancel.context);
        if (!next)
            return std::unexpected(replay_error(next.error()));
        return to_source(std::move(next->view));
    }

    std::expected<SourceChanges, ffssw_status>
    changes(const SourceSnapshot &before, ScanCancellation cancel) override {
        const auto cursor = decode_token(before.token);
        if (!cursor)
            return std::unexpected(FFSSW_REBUILD_REQUIRED);
        const ReplayState saved{{before.snapshot, before.skipped,
                                 {cursor->journal_id, {}, {cursor->next_usn}, {}},
                                 cursor->volume_serial}};
        auto next = replay(drive_, saved, *io_, *directories_, cancel.probe, cancel.context);
        if (!next)
            return std::unexpected(replay_error(next.error()));
        return SourceChanges{before.token, to_source(std::move(next->view)),
                             std::move(next->content)};
    }

  private:
    wchar_t drive_;
    std::shared_ptr<Io> io_;
    std::shared_ptr<DirectoryIo> directories_;
};
} // namespace

std::unique_ptr<ffssw_index>
make_live_index(wchar_t drive, VolumeSnapshot view, std::shared_ptr<Io> io,
                std::shared_ptr<DirectoryIo> directories) {
    auto initial = to_source(std::move(view));
    auto index = std::make_unique<ffssw_index>(std::move(initial.snapshot));
    index->token = std::move(initial.token);
    index->generation = {initial.skipped, 0, FFSSW_GENERATION_STALE};
    index->source = std::make_unique<VolumeSource>(drive, std::move(io), std::move(directories));
    return index;
}
} // namespace ffssw::ntfs
