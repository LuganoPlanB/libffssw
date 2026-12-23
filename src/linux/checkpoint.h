#pragma once
#include "cache/codec.h"
#include "probe.h"

namespace ffssw::linux_fs {
// Persistent identity only. Never serialize inotify epochs, descriptors or
// WatchSource publication receipts. Traversal 1 crosses visible mounts without
// following descendant links. Changing that policy requires a new identifier.
struct CheckpointRoot {
    std::uint32_t device_major{}, device_minor{};
    std::uint64_t inode{}, filesystem{};
    std::optional<std::uint64_t> subvolume;
    std::uint32_t traversal{1};
    bool operator==(const CheckpointRoot&) const = default;
};
// Borrow the caller-selected root; unavailable identity means a cache miss.
std::optional<CheckpointRoot> checkpoint_root(int fd,
    DirectoryProbe& = native_directory_probe());
std::vector<std::byte> encode_checkpoint(const Snapshot&, const CheckpointRoot&,
    std::uint64_t skipped, size_t limit = cache::checkpoint_limit);
// Per-call fault seam; never installs process-wide allocation hooks.
struct CheckpointProbe {
    enum class Step { decode, validation };
    void (*visit)(Step, void*){};
    void* context{};
};
// Success means structurally compatible, NOT fresh. The caller must validate
// the complete current namespace/permissions under newly established watches
// before publishing or reusing this snapshot. No saved data selects the root.
std::expected<cache::Checkpoint, cache::Error> decode_checkpoint(
    std::span<const std::byte>, const CheckpointRoot&,
    size_t limit = cache::checkpoint_limit, CheckpointProbe = {});
}
