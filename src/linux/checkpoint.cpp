#include "checkpoint.h"
#include "codec.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <limits.h>
#include <sys/sysmacros.h>

namespace ffssw::linux_fs {
namespace {
constexpr std::uint64_t btrfs_type = 0x9123683e;
constexpr std::uint64_t token_magic = 0x315450434c535346;
constexpr size_t token_bytes = 72;
bool verifiable(const CheckpointRoot& root) {
    return root.inode && root.filesystem && root.traversal == 1 &&
        (root.filesystem != btrfs_type || root.subvolume.has_value()) &&
        (root.filesystem == btrfs_type || !root.subvolume);
}
cache::Binding binding(const CheckpointRoot& root) {
    // This compact field is only a fast rejection key; full identity is checked
    // independently in the token, even when two roots share an inode number.
    return {root.inode, 2, 2, 2};
}
std::array<std::byte, token_bytes> token(const CheckpointRoot& root, std::uint64_t skipped) {
    std::array<std::byte, token_bytes> bytes{};
    size_t offset{};
    auto put = [&](std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) bytes[offset++] = std::byte(value >> (i * 8));
    };
    put(token_magic, 8); put(1, 4); put(token_bytes, 4);
    put(root.device_major, 4); put(root.device_minor, 4);
    put(root.inode, 8); put(root.filesystem, 8);
    put(root.subvolume.value_or(0), 8); put(root.subvolume.has_value(), 4);
    put(root.traversal, 4); put(skipped, 8);
    put(skipped ? 1 : 0, 4); put(0, 4); // coverage and reserved
    return bytes;
}
bool valid_catalogue(const Snapshot& snapshot, CheckpointProbe probe = {}) {
    const auto entries = snapshot.entries();
    if (entries.front().identity != ObjectKey{}) return false;
    if (probe.visit) probe.visit(CheckpointProbe::Step::validation, probe.context);
    std::vector<EntryId> last(entries.size());
    std::optional<std::uint64_t> scope;
    for (auto id : snapshot.ordered_ids()) {
        const auto& entry = entries[id];
        const auto name = snapshot.name(id);
        if (!entry.identity.scope || !entry.identity.high ||
            (scope && *scope != entry.identity.scope) ||
            (entry.kind != EntryKind::file && entry.kind != EntryKind::directory) ||
            (entry.parent && entries[entry.parent].kind != EntryKind::directory) ||
            name.empty() || name.size() >= PATH_MAX || name == u"." || name == u"..") return false;
        // Bound temporary encoding work before allocating; then account for
        // the actual UTF-8 bytes and syscall terminator. Filesystem-specific
        // component limits are verified later by namespace revalidation.
        const auto encoded = linux_names::encode(name);
        if (!encoded || encoded->size() >= PATH_MAX) return false;
        scope = entry.identity.scope;
        auto& previous = last[entry.parent];
        if (previous && snapshot.name(previous) == name) return false;
        previous = id;
    }
    return true;
}
}
std::optional<CheckpointRoot> checkpoint_root(int fd, DirectoryProbe& probe) {
    struct stat metadata{};
    if (::fstat(fd, &metadata) || !S_ISDIR(metadata.st_mode)) return {};
    const auto info = inspect_directory(fd, metadata, probe);
    if (!info.filesystem_type) return {};
    CheckpointRoot root{major(metadata.st_dev), minor(metadata.st_dev),
        static_cast<std::uint64_t>(metadata.st_ino),
        static_cast<std::uint64_t>(*info.filesystem_type), info.subvolume};
    if (!verifiable(root)) return {};
    return root;
}
std::vector<std::byte> encode_checkpoint(const Snapshot& snapshot,
    const CheckpointRoot& root, std::uint64_t skipped, size_t limit) {
    if (!verifiable(root) || !valid_catalogue(snapshot))
        throw std::length_error("unverifiable Linux checkpoint");
    return cache::encode(snapshot, binding(root), skipped, token(root, skipped), limit);
}
std::expected<cache::Checkpoint, cache::Error> decode_checkpoint(
    std::span<const std::byte> bytes, const CheckpointRoot& root, size_t limit,
    CheckpointProbe probe) {
    if (!verifiable(root)) return std::unexpected(cache::Error::invalid);
    if (probe.visit) probe.visit(CheckpointProbe::Step::decode, probe.context);
    auto saved = cache::decode(bytes, limit, binding(root));
    if (!saved) return std::unexpected(saved.error());
    const auto expected = token(root, saved->skipped);
    if (saved->token.size() != expected.size() ||
        !std::equal(expected.begin(), expected.end(), saved->token.begin()) ||
        !valid_catalogue(saved->snapshot, probe)) return std::unexpected(cache::Error::invalid);
    return saved;
}
}
