#pragma once
#include "cache/codec.h"
#include "probe.h"
#include "cache_file.h"
#include "libffssw.h"

namespace ffssw::linux_fs {
// Internal per-call limits/fault seam; the ABI uses the default limit/probe.
ffssw_status save_checkpoint(const ffssw_index&, std::u16string_view,
    size_t limit = cache::checkpoint_limit, CacheWriteProbe = {});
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
    std::uint64_t skipped, size_t limit = cache::checkpoint_limit,
    std::span<const std::byte> namespaces = {});
// Linux-private schema 2 namespace table: count:u64, then six u64 fields per
// ordinal: device, filesystem, subvolume, flags, mount ID, reserved. Ordinals
// are implicit (1-based); flags 1=subvolume, 2=mount ID, 4=unverifiable.
struct CheckpointNamespace {
    std::uint64_t device{}, filesystem{}, subvolume{}, flags{}, mount{}, reserved{};
    bool operator==(const CheckpointNamespace&) const = default;
};
inline constexpr size_t checkpoint_namespace_limit = (4096-72-8)/48;
std::vector<std::byte> encode_namespaces(std::span<const CheckpointNamespace>);
std::optional<std::vector<CheckpointNamespace>> decode_namespaces(std::span<const std::byte>);
CheckpointNamespace checkpoint_namespace(const struct stat&, const DirectoryInfo&);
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
