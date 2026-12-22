#pragma once
#include "core/catalog.h"
#include <cstddef>
namespace winsearch::cache {
enum class Error { invalid, too_large, io, unsafe_location };
struct Metadata {
    uint64_t volume{}, journal{}, cursor{}, skipped{};
    bool operator==(const Metadata &) const = default;
};
struct Checkpoint {
    Snapshot snapshot;
    Metadata metadata;
};
std::vector<std::byte> encode(const Snapshot &, Metadata,
                              size_t limit = 512 * 1024 * 1024);
std::expected<Checkpoint, Error> decode(std::span<const std::byte>,
                                        size_t limit = 512 * 1024 * 1024);
} // namespace winsearch::cache
