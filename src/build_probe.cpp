#include "build_probe.h"

#include <array>
#include <expected>
#include <span>

namespace {
std::expected<int, int> sum(std::span<const int> values, bool fail) noexcept
{
    if (fail) {
        return std::unexpected(-1);
    }
    int total = 0;
    for (const int value : values) {
        total += value;
    }
    return total;
}
}

int winsearch::detail::build_probe(bool fail) noexcept
{
    constexpr std::array values{1, 2, 3};
    const auto result = sum(values, fail);
    return result ? *result : result.error();
}
