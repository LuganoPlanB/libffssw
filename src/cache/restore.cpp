#include "restore.h"
#include <chrono>
namespace winsearch::cache {
std::expected<Restore, ntfs::Error>
restore(wchar_t drive, std::span<const std::byte> bytes, ntfs::Io &io,
        ntfs::DirectoryIo &dirs, winsearch_scan_cancel cancel, void *context) {
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    if (cancel && cancel(context))
        return std::unexpected(ntfs::Error{ntfs::Code::cancelled});
    auto saved = decode(bytes);
    std::wstring root = L"\\\\?\\";
    root += drive;
    root += L":\\";
    auto identity = dirs.identity(root);
    ntfs::ReplayState state;
    bool rebuilt =
        !saved || !identity || identity->volume != saved->metadata.volume;
    if (!rebuilt)
        state.view = {
            std::make_shared<const Snapshot>(std::move(saved->snapshot)),
            saved->metadata.skipped,
            {saved->metadata.journal,
             {},
             {int64_t(saved->metadata.cursor)},
             {}},
            saved->metadata.volume};
    auto validated = Clock::now();
    auto rebuild = [&]() -> std::expected<ntfs::ReplayState, ntfs::Error> {
        auto fresh = ntfs::open_volume(drive, io, dirs, cancel, context);
        if (!fresh)
            return std::unexpected(fresh.error());
        return ntfs::replay(drive, {std::move(*fresh)}, io, dirs, cancel,
                            context);
    };
    auto next = rebuilt ? rebuild()
                        : ntfs::replay(drive, state, io, dirs, cancel, context);
    if (!next && !rebuilt && next.error().code != ntfs::Code::cancelled) {
        rebuilt = true;
        next = rebuild();
    }
    if (!next)
        return std::unexpected(next.error());
    auto end = Clock::now();
    return Restore{
        std::move(next->view), rebuilt,
        std::chrono::duration<double, std::milli>(validated - start).count(),
        std::chrono::duration<double, std::milli>(end - validated).count()};
}
} // namespace winsearch::cache
