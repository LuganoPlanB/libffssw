#include "codec.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace ffssw::cache {
namespace {
void put(std::vector<std::byte> &b, uint64_t v, unsigned n = 8) {
    for (unsigned i = 0; i < n; ++i)
        b.push_back(std::byte((v >> (8 * i)) & 255));
}
uint64_t get(std::span<const std::byte> b, size_t p, unsigned n = 8) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i)
        v |= uint64_t(std::to_integer<unsigned>(b[p + i])) << (8 * i);
    return v;
}
// Corruption detection only; private filesystem permissions provide
// confidentiality.
uint64_t checksum(std::span<const std::byte> b) {
    uint64_t v = 14695981039346656037ull;
    for (size_t i = 0; i < b.size(); ++i) {
        v ^= (i >= 72 && i < 80 ? 0 : std::to_integer<unsigned>(b[i]));
        v *= 1099511628211ull;
    }
    return v;
}
constexpr uint64_t magic = 0x3150414e5353574cull;
// Earlier formats lacked provider, token-schema and name-policy bindings.
constexpr uint32_t version = 3;
constexpr size_t header = 80, record = 41;
constexpr size_t token_limit = 4096;
} // namespace
std::vector<std::byte> encode(const Snapshot &s, Binding binding, uint64_t skipped,
                              std::span<const std::byte> token, size_t limit) {
    limit = std::min(limit, checkpoint_limit);
    if (token.empty() || token.size() > token_limit)
        throw std::length_error("checkpoint token size");
    uint64_t units = 0;
    for (const auto &e : s.entries())
        units += e.name_length;
    const auto count = s.entries().size();
    const size_t overhead = header + token.size();
    if (count > (SIZE_MAX - overhead) / record ||
        units > (SIZE_MAX - overhead - count * record) / 2)
        throw std::length_error("checkpoint size");
    const size_t total = overhead + count * record + size_t(units) * 2;
    if (total > limit || token.size() > limit - total ||
        count > (limit - total - token.size()) / 128 ||
        units > (limit - total - token.size() - count * 128) / 2)
        throw std::length_error("checkpoint exceeds restore memory limit");
    std::vector<std::byte> b;
    b.reserve(total);
    put(b, magic);
    put(b, version, 4);
    put(b, header, 4);
    put(b, total);
    put(b, binding.source);
    put(b, binding.provider, 4);
    put(b, binding.token_schema, 4);
    put(b, binding.name_policy, 4);
    put(b, token.size(), 4);
    put(b, skipped);
    put(b, count);
    put(b, units);
    put(b, 0);
    uint64_t offset = 0;
    for (const auto &e : s.entries()) {
        put(b, e.identity.scope);
        put(b, e.identity.low);
        put(b, e.identity.high);
        put(b, offset);
        put(b, e.name_length, 4);
        put(b, e.parent, 4);
        put(b, static_cast<uint64_t>(e.kind), 1);
        offset += e.name_length;
    }
    for (EntryId id = 0; id < count; ++id)
        for (auto c : s.name(id))
            put(b, c, 2);
    b.insert(b.end(), token.begin(), token.end());
    auto sum = checksum(b);
    for (unsigned i = 0; i < 8; ++i)
        b[72 + i] = std::byte((sum >> (8 * i)) & 255);
    return b;
}
std::expected<Checkpoint, Error> decode(std::span<const std::byte> b,
                                        size_t limit, std::optional<Binding> expected) {
    limit = std::min(limit, checkpoint_limit);
    if (b.size() > limit)
        return std::unexpected(Error::too_large);
    if (b.size() < header || get(b, 0) != magic || get(b, 8, 4) != version ||
        get(b, 12, 4) != header || get(b, 16) != b.size())
        return std::unexpected(Error::invalid);
    const Binding binding{get(b, 24), uint32_t(get(b, 32, 4)),
                          uint32_t(get(b, 36, 4)), uint32_t(get(b, 40, 4))};
    if (expected && binding != *expected)
        return std::unexpected(Error::invalid);
    const size_t token_size = size_t(get(b, 44, 4));
    if (!token_size || token_size > token_limit || token_size > b.size() - header)
        return std::unexpected(Error::invalid);
    const size_t payload_end = b.size() - token_size;
    auto count = get(b, 56), units = get(b, 64);
    if (!count || count > std::numeric_limits<EntryId>::max() ||
        count > (payload_end - header) / record)
        return std::unexpected(Error::invalid);
    size_t names = header + size_t(count) * record;
    if (units > (payload_end - names) / 2 || units * 2 != payload_end - names ||
        checksum(b) != get(b, 72))
        return std::unexpected(Error::invalid);
    // Bound input plus conservative allocation/validation working storage.
    if (token_size > limit - b.size() || count > (limit - b.size() - token_size) / 128 ||
        units > (limit - b.size() - token_size - size_t(count) * 128) / 2)
        return std::unexpected(Error::too_large);
    std::vector<Entry> entries;
    entries.reserve(size_t(count));
    for (size_t p = header; p < names; p += record) {
        const auto offset = get(b, p + 24);
        const auto kind = get(b, p + 40, 1);
        if (offset > units || kind > static_cast<uint64_t>(EntryKind::directory))
            return std::unexpected(Error::invalid);
        entries.emplace_back(ObjectKey{get(b, p), get(b, p + 8), get(b, p + 16)},
                             offset, uint32_t(get(b, p + 32, 4)),
                             uint32_t(get(b, p + 36, 4)), static_cast<EntryKind>(kind));
    }
    std::u16string arena;
    arena.reserve(size_t(units));
    for (size_t p = names; p < payload_end; p += 2)
        arena.push_back(char16_t(get(b, p, 2)));
    uint64_t canonical = 0;
    for (size_t id = 0; id < entries.size(); ++id) {
        const auto &e = entries[id];
        if (e.name_offset != canonical || e.name_length > units - canonical)
            return std::unexpected(Error::invalid);
        canonical += e.name_length;
    }
    if (canonical != units)
        return std::unexpected(Error::invalid);
    auto snapshot = Snapshot::create(std::move(entries), std::move(arena));
    if (!snapshot)
        return std::unexpected(Error::invalid);
    auto token = b.last(token_size);
    return Checkpoint{std::move(*snapshot), binding, get(b, 48), {token.begin(), token.end()}};
}
} // namespace ffssw::cache
