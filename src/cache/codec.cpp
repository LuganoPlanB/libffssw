#include "codec.h"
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
constexpr uint32_t version = 2;
constexpr size_t header = 80, record = 41;
} // namespace
std::vector<std::byte> encode(const Snapshot &s, Metadata m, size_t limit) {
    uint64_t units = 0;
    for (const auto &e : s.entries())
        units += e.name_length;
    const auto count = s.entries().size();
    if (count > (SIZE_MAX - header) / record ||
        units > (SIZE_MAX - header - count * record) / 2)
        throw std::length_error("checkpoint size");
    size_t total = header + count * record + size_t(units) * 2;
    if (total > limit || count > (limit - total) / 128 ||
        units > (limit - total - count * 128) / 2)
        throw std::length_error("checkpoint exceeds restore memory limit");
    std::vector<std::byte> b;
    b.reserve(header + count * record + size_t(units) * 2);
    put(b, magic);
    put(b, version, 4);
    put(b, header, 4);
    put(b, header + count * record + units * 2);
    put(b, m.volume);
    put(b, m.journal);
    put(b, m.cursor);
    put(b, m.skipped);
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
    auto sum = checksum(b);
    for (unsigned i = 0; i < 8; ++i)
        b[72 + i] = std::byte((sum >> (8 * i)) & 255);
    return b;
}
std::expected<Checkpoint, Error> decode(std::span<const std::byte> b,
                                        size_t limit) {
    if (b.size() > limit)
        return std::unexpected(Error::too_large);
    if (b.size() < header || get(b, 0) != magic || get(b, 8, 4) != version ||
        get(b, 12, 4) != header || get(b, 16) != b.size())
        return std::unexpected(Error::invalid);
    if (checksum(b) != get(b, 72))
        return std::unexpected(Error::invalid);
    auto count = get(b, 56), units = get(b, 64);
    if (!count || count > std::numeric_limits<EntryId>::max() ||
        count > (b.size() - header) / record)
        return std::unexpected(Error::invalid);
    size_t names = header + size_t(count) * record;
    if (units > (b.size() - names) / 2 || units * 2 != b.size() - names)
        return std::unexpected(Error::invalid);
    // Bound input plus conservative allocation/validation working storage.
    if (count > (limit - b.size()) / 128 ||
        units > (limit - b.size() - size_t(count) * 128) / 2)
        return std::unexpected(Error::too_large);
    if (get(b, 40) > uint64_t(INT64_MAX))
        return std::unexpected(Error::invalid);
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
    for (size_t p = names; p < b.size(); p += 2)
        arena.push_back(char16_t(get(b, p, 2)));
    uint64_t canonical = 0;
    for (size_t id = 0; id < entries.size(); ++id) {
        const auto &e = entries[id];
        if (e.name_offset != canonical || e.name_length > units - canonical)
            return std::unexpected(Error::invalid);
        if ((!id && e.identity != ObjectKey{}) || (id && e.identity.high))
            return std::unexpected(Error::invalid);
        canonical += e.name_length;
        auto name = std::u16string_view(arena).substr(size_t(e.name_offset),
                                                      e.name_length);
        if (id &&
            (e.identity.scope != get(b, 24) || name.empty() || name == u"." ||
             name == u".." || name.find_first_of(u"\\/:") != name.npos ||
             name.find(char16_t{}) != name.npos))
            return std::unexpected(Error::invalid);
    }
    if (canonical != units)
        return std::unexpected(Error::invalid);
    auto snapshot = Snapshot::create(std::move(entries), std::move(arena));
    if (!snapshot)
        return std::unexpected(Error::invalid);
    // Snapshot order groups equal basenames, including interleaved parents.
    std::vector<EntryId> last_by_parent(snapshot->entries().size());
    for (auto id : snapshot->ordered_ids()) {
        auto parent = snapshot->entries()[id].parent;
        auto previous = last_by_parent[parent];
        if (previous && snapshot->name(previous) == snapshot->name(id))
            return std::unexpected(Error::invalid);
        last_by_parent[parent] = id;
    }
    return Checkpoint{std::move(*snapshot),
                      {get(b, 24), get(b, 32), get(b, 40), get(b, 48)}};
}
} // namespace ffssw::cache
