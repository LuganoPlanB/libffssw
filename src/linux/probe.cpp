#include "probe.h"
#include <cerrno>
#include <fcntl.h>
#if __has_include(<linux/fs.h>)
#include <linux/fs.h>
#endif
#include <linux/magic.h>
#if __has_include(<linux/btrfs.h>)
#include <linux/btrfs.h>
#endif
#include <linux/stat.h>
#include <sys/ioctl.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>

namespace ffssw::linux_fs {
namespace {
template<class Call> int retry(Call call) {
    int value; do { value = call(); } while (value < 0 && errno == EINTR);
    return value;
}
struct NativeProbe final : DirectoryProbe {
    std::expected<long, int> filesystem(int fd) override {
        struct statfs data{};
        if (retry([&] { return ::fstatfs(fd, &data); }) < 0) return std::unexpected(errno);
        return data.f_type;
    }
    std::expected<StatxFields, int> extended(int fd) override {
        struct statx data{};
        if (retry([&] { return ::statx(fd, "", AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW,
                STATX_BASIC_STATS | STATX_MNT_ID
#ifdef STATX_SUBVOL
                | STATX_SUBVOL
#endif
                , &data); }) < 0) return std::unexpected(errno);
        StatxFields fields{data.stx_mask, data.stx_ino, data.stx_mnt_id,
            data.stx_attributes, data.stx_attributes_mask, data.stx_dev_major,
            data.stx_dev_minor, data.stx_mode};
#ifdef STATX_SUBVOL
        if (data.stx_mask & STATX_SUBVOL) fields.subvolume = data.stx_subvol;
#endif
        return fields;
    }
    std::expected<std::uint64_t, int> subvolume(int fd) override {
#ifdef BTRFS_IOC_GET_SUBVOL_INFO
        btrfs_ioctl_get_subvol_info_args data{};
        if (retry([&] { return ::ioctl(fd, BTRFS_IOC_GET_SUBVOL_INFO, &data); }) < 0)
            return std::unexpected(errno);
        return data.treeid;
#else
        (void)fd;
        return std::unexpected(EOPNOTSUPP);
#endif
    }
    std::expected<std::uint32_t, int> flags(int fd) override {
#ifdef FS_IOC_GETFLAGS
        int data{};
        if (retry([&] { return ::ioctl(fd, FS_IOC_GETFLAGS, &data); }) < 0) return std::unexpected(errno);
        return static_cast<std::uint32_t>(data);
#else
        (void)fd;
        return std::unexpected(EOPNOTSUPP);
#endif
    }
};
}
DirectoryProbe& native_directory_probe() { static NativeProbe probe; return probe; }
DirectoryInfo inspect_directory(int fd, const struct stat& baseline, DirectoryProbe& probe) {
    DirectoryInfo info;
    if (auto type = probe.filesystem(fd)) {
        info.filesystem_type = *type;
        if (*type == EXT4_SUPER_MAGIC) info.filesystem = Filesystem::ext4_family;
        else if (*type == BTRFS_SUPER_MAGIC) info.filesystem = Filesystem::btrfs;
    }
    if (auto fields = probe.extended(fd)) {
        constexpr auto identity = STATX_INO | STATX_TYPE;
        const bool verified = (fields->mask & identity) == identity
            && fields->inode == baseline.st_ino
            && (fields->mode & S_IFMT) == (baseline.st_mode & S_IFMT)
            && fields->device_major == major(baseline.st_dev)
            && fields->device_minor == minor(baseline.st_dev);
        if (verified) {
#ifdef STATX_SUBVOL
            if (info.filesystem == Filesystem::btrfs && (fields->mask & STATX_SUBVOL) && fields->subvolume) {
                info.subvolume = fields->subvolume;
                info.subvolume_source = SubvolumeIdSource::statx;
            }
#endif
            if (fields->mask & STATX_MNT_ID) info.mount_id = fields->mount_id;
            info.attributes_mask = fields->attributes_mask;
            info.attributes = fields->attributes & fields->attributes_mask;
        }
    }
    if (info.filesystem == Filesystem::btrfs && !info.subvolume)
        if (auto id = probe.subvolume(fd)) {
            info.subvolume = *id;
            info.subvolume_source = SubvolumeIdSource::ioctl;
        }
    if (info.filesystem != Filesystem::generic)
        if (auto flags = probe.flags(fd)) info.inode_flags = *flags;
#ifdef FS_CASEFOLD_FL
    if (info.filesystem == Filesystem::ext4_family && S_ISDIR(baseline.st_mode)
            && info.inode_flags)
        info.casefold = (*info.inode_flags & FS_CASEFOLD_FL)
            ? Casefold::enabled : Casefold::disabled;
#endif
    return info;
}
bool mount_transition(const struct stat& a, const DirectoryInfo& ai,
    const struct stat& b, const DirectoryInfo& bi) {
    return a.st_dev != b.st_dev || (ai.mount_id && bi.mount_id && ai.mount_id != bi.mount_id);
}
}
