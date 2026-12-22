#include "corpus.h"
#include <array>
#include <limits>
#include <stdexcept>

namespace ffssw::bench {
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

Corpus make_fixture(std::size_t count, std::uint64_t seed, std::size_t edited_groups) {
    constexpr EntryId group_size = 256;
    constexpr EntryId directories = 16;
    constexpr EntryId first_link = directories + 1;
    constexpr EntryId second_link = first_link + 1;
    constexpr EntryId duplicate = second_link + 1;
    constexpr EntryId marker = duplicate + 1;
    if (count < marker || count >= std::numeric_limits<EntryId>::max() ||
        edited_groups > 1 + (count - first_link) / group_size)
        throw std::invalid_argument("fixture entry or edit count");

    CatalogBuilder builder;
    Hash hash;
    // Fixture v1: little-endian seed, count, then ID, parent, object ID,
    // UTF-16 length and code units. Volume and high object ID are fixed.
    hash.integer(1, 4);
    hash.integer(seed, 8);
    hash.integer(count, 8);
    std::size_t items{}, duplicates{}, unicode{};
    for (EntryId id = 1; id <= count; ++id) {
        const auto group_base = (id - 1) / group_size * group_size;
        const auto ordinal = id - group_base;
        const auto random = mix(seed + id);
        auto object = id;
        EntryId parent;
        std::u16string name;
        if (ordinal <= directories) {
            parent = ordinal == 1 ? root_id : id - 1;
            name = ordinal == 1 ? u"\u6587\u66f8_" : u"nested-directory-segment_";
            hex(name, random, 4);
            if (ordinal == 1) {
                hex(name, id, 8);
                ++unicode;
            }
        } else if (ordinal <= duplicate) {
            const bool edited = ordinal == first_link && group_base / group_size < edited_groups;
            parent = group_base + (edited ? 4 : ordinal == duplicate ? directories : ordinal - directories);
            if (ordinal == second_link) --object;
            name = edited ? u"edited_\u00e9.log" : u"repeat_\u00e9.log";
            duplicates += !edited;
        } else if (ordinal == marker) {
            parent = group_base + directories;
            name = id == marker ? u"unique-needle.txt" : u"marker.txt";
        } else {
            parent = group_base + (random % 4 == 0 ? directories : 1);
            name = u"item_";
            hex(name, random, 4);
            hex(name, ordinal - 1, 2);
            name += u".txt";
            ++items;
        }
        hash.integer(id, 4);
        hash.integer(parent, 4);
        hash.integer(object, 4);
        hash.integer(name.size(), 8);
        for (auto unit : name) hash.integer(unit, 2);
        const auto kind = ordinal <= directories ? EntryKind::directory : EntryKind::file;
        if (!builder.add(parent, {1, object, 0}, name, kind))
            throw std::runtime_error("fixture builder failed");
    }
    auto snapshot = std::move(builder).freeze();
    if (!snapshot) throw std::runtime_error("fixture freeze failed");
    return {std::move(*snapshot), hash.value,
        {{"absent", u"absent-needle", MatchMode::exact, 0},
         {"rare", u"unique-needle", MatchMode::exact, 1},
         {"common", u"item_", MatchMode::exact, items},
         {"duplicate", u"repeat_", MatchMode::exact, duplicates},
         {"unicode", u"\u6587\u66f8", MatchMode::exact, unicode},
         {"insensitive", u"ITEM_", MatchMode::ordinal_ignore_case, items},
         {"edited", u"edited_", MatchMode::exact, edited_groups}},
        {u"i", u"it", u"ite", u"it", u"ix"}};
}
}
