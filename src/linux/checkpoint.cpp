#include "checkpoint.h"
#include "codec.h"
#include "watch_source.h"
#include "core/handles.h"
#include "cache/boundary.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <limits.h>
#include <sys/sysmacros.h>
#include <fcntl.h>
#include <unistd.h>

namespace ffssw::linux_fs {
ffssw_status save_checkpoint(const ffssw_index& index, std::u16string_view target,
    size_t limit, CacheWriteProbe probe) {
    return cache::boundary([&]() -> ffssw_status {
        std::shared_ptr<const Snapshot> snapshot;
        std::optional<CheckpointRoot> binding;
        uint64_t skipped{};
        std::vector<std::byte> namespaces;
        {
            std::lock_guard lock(index.mutex);
            if (!index.source) return FFSSW_UNSUPPORTED;
            if (index.generation.state != FFSSW_GENERATION_FRESH) return FFSSW_STALE;
            if (!index.source->capabilities().resume) return FFSSW_UNSUPPORTED;
            binding = checkpoint_binding(*index.source, index.token);
            if (!binding || !index.snapshot) return FFSSW_STALE;
            snapshot = index.snapshot;
            skipped = index.generation.skipped;
            if (index.token.size() > 24) namespaces.assign(index.token.begin()+24,index.token.end());
        }
        auto bytes = encode_checkpoint(*snapshot, *binding, skipped, limit, namespaces);
        auto saved = write_cache_file(target, bytes, probe);
        if (saved) return FFSSW_OK;
        return saved.error() == CacheWriteError::unsafe_location ? FFSSW_ACCESS_DENIED :
            saved.error() == CacheWriteError::too_large ? FFSSW_INVALID_ARGUMENT : FFSSW_IO_ERROR;
    });
}
CheckpointNamespace checkpoint_namespace(const struct stat& st, const DirectoryInfo& info) {
    CheckpointNamespace value{static_cast<std::uint64_t>(st.st_dev),
        static_cast<std::uint64_t>(info.filesystem_type.value_or(0)),info.subvolume.value_or(0),
        (info.subvolume ? 1u : 0u) | (info.mount_id ? 2u : 0u),info.mount_id.value_or(0),0};
    if (!info.filesystem_type || !info.mount_id ||
        (info.filesystem == Filesystem::btrfs && !info.subvolume)) value.flags |= 4;
    return value;
}
std::vector<std::byte> encode_namespaces(std::span<const CheckpointNamespace> table) {
    if (table.size() > checkpoint_namespace_limit) throw std::length_error("namespace table");
    std::vector<std::byte> bytes;
    bytes.reserve(8+table.size()*48);
    auto put = [&](std::uint64_t n) { for (unsigned i=0;i<8;++i) bytes.push_back(std::byte(n>>(8*i))); };
    put(table.size());
    for (const auto& v : table) { put(v.device); put(v.filesystem); put(v.subvolume); put(v.flags); put(v.mount); put(v.reserved); }
    return bytes;
}
std::optional<std::vector<CheckpointNamespace>> decode_namespaces(std::span<const std::byte> bytes) {
    if (bytes.size()<8 || bytes.size()>8+checkpoint_namespace_limit*48) return {};
    size_t at=0;
    auto get = [&] { std::uint64_t n=0; for(unsigned i=0;i<8;++i) n|=std::uint64_t(std::to_integer<unsigned>(bytes[at++]))<<(8*i); return n; };
    auto count=get();
    if (count != (bytes.size()-8)/48 || (bytes.size()-8)%48) return {};
    std::vector<CheckpointNamespace> table;
    table.reserve(count);
    while(count--) {
        CheckpointNamespace v{get(),get(),get(),get(),get(),get()};
        if (v.flags&~std::uint64_t{7} || v.reserved || (!(v.flags&1) && v.subvolume) || (!(v.flags&2) && v.mount)) return {};
        if (!(v.flags&4)) for(const auto& previous:table)
            if (!(previous.flags&4) && previous.device==v.device &&
                (previous.flags&1)==(v.flags&1) && previous.subvolume==v.subvolume) return {};
        table.push_back(v);
    }
    return table;
}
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
    // O_PATH roots support fstat, but not filesystem/subvolume ioctls. Open
    // dot on the pinned directory, preserving both identity and caller offset.
    int readable;
    do { readable = ::openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC); }
    while (readable < 0 && errno == EINTR);
    if (readable < 0) return {};
    struct Close { int fd; ~Close() { ::close(fd); } } close{readable};
    fd = readable;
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
    const CheckpointRoot& root, std::uint64_t skipped, size_t limit, std::span<const std::byte> namespaces) {
    if (!verifiable(root) || !valid_catalogue(snapshot))
        throw std::length_error("unverifiable Linux checkpoint");
    auto header = token(root, skipped);
    std::vector<std::byte> persistent(header.begin(),header.end());
    if (!namespaces.empty()) {
        if (!decode_namespaces(namespaces)) throw std::length_error("invalid namespaces");
        persistent[8] = std::byte{2}; // private Linux token schema, shared codec unchanged
        persistent.insert(persistent.end(),namespaces.begin(),namespaces.end());
    }
    return cache::encode(snapshot, binding(root), skipped, persistent, limit);
}
std::expected<cache::Checkpoint, cache::Error> decode_checkpoint(
    std::span<const std::byte> bytes, const CheckpointRoot& root, size_t limit,
    CheckpointProbe probe) {
    if (!verifiable(root)) return std::unexpected(cache::Error::invalid);
    if (probe.visit) probe.visit(CheckpointProbe::Step::decode, probe.context);
    auto saved = cache::decode(bytes, limit, binding(root));
    if (!saved) return std::unexpected(saved.error());
    auto expected = token(root, saved->skipped);
    bool extended = saved->token.size()>token_bytes && saved->token[8]==std::byte{2};
    if (extended) expected[8]=std::byte{2};
    if ((!extended && saved->token.size() != expected.size()) ||
        (extended && !decode_namespaces(std::span(saved->token).subspan(token_bytes))) ||
        !std::equal(expected.begin(), expected.end(), saved->token.begin()) ||
        !valid_catalogue(saved->snapshot, probe)) return std::unexpected(cache::Error::invalid);
    return saved;
}
}
