#pragma once
#include "core/catalog.h"
#include "resources.h"

namespace ffssw::windows {
inline EntryMetadata entry_metadata(const BY_HANDLE_FILE_INFORMATION &info) {
    const auto attributes = info.dwFileAttributes;
    const bool regular = !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    const auto ticks = (std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32)
        | info.ftLastWriteTime.dwLowDateTime;
    constexpr std::uint64_t ticks_per_second = 10'000'000;
    constexpr std::int64_t unix_epoch_seconds = 11'644'473'600;
    return {regular ? (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow : 0,
            static_cast<std::int64_t>(ticks / ticks_per_second) - unix_epoch_seconds,
            static_cast<std::uint32_t>((ticks % ticks_per_second) * 100),
            static_cast<std::uint32_t>(attributes), true, regular, true, regular};
}
}
