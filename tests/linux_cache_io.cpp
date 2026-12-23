#include "cache/file.h"
#include "cache/boundary.h"
#include <algorithm>
#include <array>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
namespace cache = ffssw::cache;

enum class Step { none, begin, write, flush, replace };
struct Script final : cache::FileIo {
    Step fail = Step::none, throwing = Step::none;
    size_t chunk = 3;
    unsigned cleaned{}, begins{}, writes{}, flushes{}, replaces{};
    std::vector<std::byte> received;
    std::expected<void, cache::Error> step(Step at) {
        if (throwing == at) throw std::runtime_error("injected");
        if (fail == at) return std::unexpected(cache::Error::io);
        return {};
    }
    std::expected<void, cache::Error> begin() override { ++begins; return step(Step::begin); }
    std::expected<size_t, cache::Error> write(std::span<const std::byte> b) override {
        ++writes;
        if (auto result = step(Step::write); !result) return std::unexpected(result.error());
        if (chunk > b.size() && chunk != 3) return chunk; // impossible adapter progress
        auto n = std::min(chunk, b.size());
        received.insert(received.end(), b.begin(), b.begin() + n);
        return n;
    }
    std::expected<void, cache::Error> flush() override { ++flushes; return step(Step::flush); }
    std::expected<void, cache::Error> replace() override { ++replaces; return step(Step::replace); }
    void cleanup() noexcept override { ++cleaned; }
};

int main() {
    const std::array bytes{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}};
    Script short_write;
    CHECK(cache::write(bytes, short_write));
    CHECK(short_write.writes == 2 && short_write.flushes == 1 && short_write.replaces == 1);
    CHECK(short_write.received == std::vector<std::byte>(bytes.begin(), bytes.end()));
    CHECK(short_write.cleaned == 1);
    Script empty;
    CHECK(cache::write({}, empty));
    CHECK(empty.begins == 1 && empty.writes == 0 && empty.flushes == 1 && empty.replaces == 1 && empty.cleaned == 1);
    for (size_t chunk : {size_t{0}, size_t{99}}) {
        Script bad;
        bad.chunk = chunk;
        auto result = cache::write(bytes, bad);
        CHECK(!result && result.error() == cache::Error::io);
        CHECK(bad.cleaned == 1 && bad.flushes == 0 && bad.replaces == 0);
    }
    for (auto at : {Step::begin, Step::write, Step::flush, Step::replace}) {
        Script failure;
        failure.fail = at;
        auto result = cache::write(bytes, failure);
        CHECK(!result && result.error() == cache::Error::io && failure.cleaned == 1);
        CHECK(failure.replaces == (at == Step::replace ? 1u : 0u));
        Script exception;
        exception.throwing = at;
        CHECK(cache::boundary([&]() -> ffssw_status { (void)cache::write(bytes, exception); return FFSSW_OK; }) == FFSSW_INTERNAL_ERROR);
        CHECK(exception.cleaned == 1);
    }
    CHECK(cache::boundary([]() -> ffssw_status { throw std::bad_alloc{}; }) == FFSSW_OUT_OF_MEMORY);
    CHECK(cache::boundary([]() -> ffssw_status { throw std::length_error("size"); }) == FFSSW_INVALID_ARGUMENT);
    CHECK(cache::boundary([]() -> ffssw_status { return FFSSW_PARTIAL; }) == FFSSW_PARTIAL);
}
