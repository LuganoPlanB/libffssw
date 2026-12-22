#include "corpus.h"
#include <array>
#include <limits>
#include <stdexcept>

namespace winsearch::bench {
namespace {
std::uint64_t mix(std::uint64_t value) {
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}
void hex(std::u16string& text, std::uint64_t value, unsigned digits) {
    constexpr std::u16string_view alphabet = u"0123456789abcdef";
    for (unsigned i = digits; i > 0; --i)
        text += alphabet[(value >> ((i - 1) * 4)) & 15];
}
struct Hash {
    std::uint64_t value = 14695981039346656037ULL;
    void integer(std::uint64_t number, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) {
            value = (value ^ (number & 255)) * 1099511628211ULL;
            number >>= 8;
        }
    }
};
}
std::u16string corpus_name(EntryId id, std::size_t count, std::uint64_t seed) {
    if (id == 0 || id > count) throw std::invalid_argument("corpus ID");
    constexpr std::array<std::u16string_view, 8> prefixes{
        u"report_", u"image_", u"source_", u"archive_",
        u"\u6587\u66f8_", u"\u043e\u0442\u0447\u0435\u0442_", u"caf\u00e9_", u"\U0001f4c1_"};
    const auto random = mix(seed + id);
    std::u16string name(prefixes[(id - 1) % prefixes.size()]);
    // Alternate short and long basenames, with common extensions and repeated grams.
    hex(name, random, id % 4 == 0 ? 16 : 4);
    name += u"_";
    hex(name, id, 8); // unique, even when random fragments collide
    if (id % 10 == 0) name += u"_zzzzz";
    if (id == count) name += u"_unique-needle";
    constexpr std::array<std::u16string_view, 4> extensions{u".txt", u".cpp", u".jpg", u".log"};
    name += extensions[id % extensions.size()];
    return name;
}
Corpus make_corpus(std::size_t count, std::uint64_t seed) {
    if (count >= std::numeric_limits<EntryId>::max())
        throw std::invalid_argument("corpus exceeds entry ID range");
    CatalogBuilder builder;
    Hash hash;
    hash.integer(1, 4);
    hash.integer(seed, 8);
    hash.integer(count, 8);
    for (std::size_t i = 1; i <= count; ++i) {
        const auto id = static_cast<EntryId>(i);
        auto name = corpus_name(id, count, seed);
        hash.integer(id, 4);
        hash.integer(name.size(), 8);
        for (auto unit : name) hash.integer(unit, 2);
        if (!builder.add(root_id, {1, id, 0}, name))
            throw std::runtime_error("corpus builder failed");
    }
    auto snapshot = std::move(builder).freeze();
    if (!snapshot) throw std::runtime_error("corpus freeze failed");
    const auto report_count = count / 8 + (count % 8 != 0);
    const auto cjk_count = count / 8 + (count % 8 >= 5);
    return {std::move(*snapshot), hash.value,
        {{"absent", u"absent-needle", MatchMode::exact, 0},
         {"rare", u"unique-needle", MatchMode::exact, count != 0},
         {"short", u".", MatchMode::exact, count},
         {"common", u"report_", MatchMode::exact, report_count},
         {"repetitive", u"zzzz", MatchMode::exact, count / 10},
         {"unicode", u"\u6587\u66f8", MatchMode::exact, cjk_count},
         {"insensitive", u"REPORT_", MatchMode::ordinal_ignore_case, report_count}},
        {u"a", u"ar", u"arc", u"ar", u"ax"}};
}
}
