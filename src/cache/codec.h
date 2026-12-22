#pragma once
#include "core/catalog.h"
#include <cstddef>
#include <optional>
namespace ffssw::cache {
enum class Error { invalid, too_large, io, unsafe_location };
inline constexpr size_t checkpoint_limit = 512 * 1024 * 1024;
struct Binding {
    uint64_t source;
    uint32_t provider;
    uint32_t token_schema;
    uint32_t name_policy;
    bool operator==(const Binding &) const = default;
};
struct Checkpoint {
    Snapshot snapshot;
    Binding binding;
    uint64_t skipped;
    std::vector<std::byte> token;
};
std::vector<std::byte> encode(const Snapshot &, Binding, uint64_t skipped,
                              std::span<const std::byte> token, size_t limit = checkpoint_limit);
std::expected<Checkpoint, Error> decode(std::span<const std::byte>,
                                        size_t limit = checkpoint_limit,
                                        std::optional<Binding> expected = std::nullopt);
} // namespace ffssw::cache
