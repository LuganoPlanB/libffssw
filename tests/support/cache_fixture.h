#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace test {
// Recompute the corruption check so mutations can reach structural validation.
inline void seal_checkpoint(std::vector<std::byte> &bytes) {
    std::fill(bytes.begin() + 72, bytes.begin() + 80, std::byte{});
    uint64_t hash = 14695981039346656037ull;
    for (auto byte : bytes) {
        hash ^= std::to_integer<unsigned>(byte);
        hash *= 1099511628211ull;
    }
    std::memcpy(bytes.data() + 72, &hash, sizeof(hash));
}
}
