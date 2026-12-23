#pragma once
#include "cache/codec.h"
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/types.h>

namespace ffssw::linux_fs {
enum class CacheReadError { missing, unsafe_location, too_large, invalid, io };
// Private fixture seam. No global hooks; callbacks may mutate owned fixtures.
struct CacheReadProbe {
    enum class Step { parent_opened, file_opened, before_read, after_read,
                      openat2_open, fallback_open };
    bool fallback{};
    void (*visit)(Step, int, void*){};
    void* context{};
};
bool private_cache_metadata(const struct stat&, uid_t, bool directory);
// Absolute canonical ABI 2 spelling. Ancestors never follow links. The final
// directory/file must be private to euid. Root/euid and the mount namespace are
// trusted: this is not containment against a same-user directory rename.
// Requires procfs at /proc/self/fd to reopen only a verified O_PATH inode;
// unavailable procfs is an I/O failure, never a cache miss.
std::expected<std::vector<std::byte>, CacheReadError> read_cache_file(
    std::u16string_view, size_t limit = cache::checkpoint_limit,
    CacheReadProbe = {});

enum class CacheWriteError { unsafe_location, too_large, io, durability_uncertain };
struct CacheWriteProbe {
    enum class Step { candidate, created, write, file_sync, rename, directory_sync };
    // directory and file descriptors and sibling name are borrowed. candidate
    // runs before O_EXCL; returning true injects an I/O failure at that boundary.
    bool (*visit)(Step, int directory, std::string_view sibling, int file, void*){};
    void* context{};
    // Optional syscall seam for short-write/EINTR fixtures; errno semantics.
    ssize_t (*write_call)(int, std::span<const std::byte>, void*){};
};
// Reuses cache::write(FileIo&). Pre-rename errors preserve the old target;
// durability_uncertain means rename succeeded but directory fsync failed.
std::expected<void, CacheWriteError> write_cache_file(
    std::u16string_view, std::span<const std::byte>, CacheWriteProbe = {});
}
