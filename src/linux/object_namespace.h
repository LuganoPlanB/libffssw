#pragma once
#include "probe.h"
#include <map>
#include <tuple>

namespace ffssw::linux_fs {
// Scan-local ordinal interning preserves every bit of the namespace tuple.
class ObjectNamespaces {
    std::map<std::tuple<dev_t, std::optional<std::uint64_t>, std::uint64_t>, std::uint64_t> values_;
public:
    std::uint64_t intern(dev_t device, const DirectoryInfo& info, std::uint64_t uncertainty) {
        return values_.try_emplace(std::tuple{device, info.subvolume,
            (!info.filesystem_type || info.filesystem == Filesystem::btrfs) && !info.subvolume ? uncertainty : 0},
            values_.size() + 1).first->second;
    }
};
inline bool possible_directory_alias(const struct stat& a, const DirectoryInfo& ai,
        const struct stat& b, const DirectoryInfo& bi) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino
        && !(ai.subvolume && bi.subvolume && ai.subvolume != bi.subvolume);
}
}
