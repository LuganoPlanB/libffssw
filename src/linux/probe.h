#pragma once
#include <cstdint>
#include <cerrno>
#include <expected>
#include <optional>
#include <sys/stat.h>

namespace ffssw::linux_fs {
struct StatxFields {
    std::uint32_t mask{};
    std::uint64_t inode{}, mount_id{}, attributes{}, attributes_mask{};
    std::uint32_t device_major{}, device_minor{};
    std::uint16_t mode{};
    std::optional<std::uint64_t> subvolume;
};
// Errors are captured errno values. Missing optional capabilities never fail
// the generic scan. Implementations borrow descriptors only for each call.
struct DirectoryProbe {
    virtual ~DirectoryProbe() = default;
    virtual std::expected<long, int> filesystem(int fd) = 0;
    virtual std::expected<StatxFields, int> extended(int fd) = 0;
    virtual std::expected<std::uint32_t, int> flags(int fd) = 0;
    virtual std::expected<std::uint64_t, int> subvolume(int) { return std::unexpected(EOPNOTSUPP); }
};
enum class Filesystem { generic, ext4_family, btrfs };
enum class Casefold { unknown, disabled, enabled };
enum class SubvolumeIdSource { unknown, statx, ioctl };
struct DirectoryInfo {
    Filesystem filesystem{Filesystem::generic};
    std::optional<long> filesystem_type;
    std::optional<std::uint64_t> mount_id;
    std::optional<std::uint32_t> inode_flags;
    std::optional<std::uint64_t> subvolume;
    SubvolumeIdSource subvolume_source{SubvolumeIdSource::unknown};
    // A directory-local hint only; never changes stored names or query policy.
    Casefold casefold{Casefold::unknown};
    std::uint64_t attributes{}, attributes_mask{};
};
DirectoryProbe& native_directory_probe();
DirectoryInfo inspect_directory(int fd, const struct stat&, DirectoryProbe&);
// A device change always establishes a boundary. Equal devices may still be
// distinct bind mounts; absent mount IDs leave that distinction unknown.
bool mount_transition(const struct stat&, const DirectoryInfo&,
    const struct stat&, const DirectoryInfo&);
}
