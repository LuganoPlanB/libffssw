#pragma once
#include "cache/codec.h"
#include "journal.h"

namespace ffssw::ntfs {
struct Checkpoint {
    Snapshot snapshot;
    ffssw_volume_cursor cursor;
    uint64_t skipped;
};

std::vector<std::byte> encode_checkpoint(const Snapshot &, ffssw_volume_cursor, uint64_t skipped,
                                         size_t limit = cache::checkpoint_limit);
std::expected<Checkpoint, cache::Error>
decode_checkpoint(std::span<const std::byte>, size_t limit = cache::checkpoint_limit,
                  std::optional<uint64_t> volume = std::nullopt);

struct Restore {
    VolumeSnapshot view;
    bool rebuilt{};
    double validation_ms{}, replay_ms{};
};
std::expected<Restore, Error> restore(wchar_t, std::span<const std::byte>, Io &, DirectoryIo &,
                                            ffssw_scan_cancel = nullptr,
                                            void * = nullptr);
} // namespace ffssw::ntfs
