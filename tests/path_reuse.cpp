#include "core/path.h"

#include <iostream>
#include <optional>
#include <stdexcept>

using namespace ffssw;

#define CHECK(condition) do { if (!(condition)) \
    throw std::runtime_error("path_reuse line " + std::to_string(__LINE__)); } while (false)

namespace {
struct Fixture {
    struct Component { EntryId parent; std::size_t name_length; };

    std::vector<Component> components{{root_id, 0}};
    std::vector<std::u16string> names{u""};

    auto entries() const { return std::span{components}; }
    auto name(EntryId id) const { return std::u16string_view{names[id]}; }
};

struct Path {
    static constexpr char16_t terminator = 0;
    static std::optional<char16_t> prefix(EntryId parent) {
        return parent ? std::optional{u'\\'} : std::nullopt;
    }
};
}

int main() try {
    Fixture fixture;
    std::u16string reference;
    std::vector<char16_t> output(2048, u'!');
    for (EntryId id = 1; id <= 256; ++id) {
        auto name = id % 2 == 0 ? u"\u03a9\U0001f600" : u"longer";
        if (id > 1) reference += u'\\';
        reference += name;
        fixture.names.emplace_back(name);
        fixture.components.push_back({id - 1, fixture.names.back().size()});
        const auto capacity = reference.size() + 1;

        const auto measured = copy_path<Path>(fixture, id, std::span<char16_t>{});
        CHECK(measured && !measured->copied && measured->required == capacity);
        std::ranges::fill(output, u'!');
        const auto short_copy = copy_path<Path>(fixture, id, std::span{output}.first(capacity - 1));
        CHECK(short_copy && !short_copy->copied && short_copy->required == capacity);
        CHECK(std::ranges::all_of(output, [](auto unit) { return unit == u'!'; }));

        const auto result = copy_path<Path>(fixture, id, std::span{output}.first(capacity));
        CHECK(result && result->copied && result->required == capacity);
        CHECK(std::u16string_view(output.data(), capacity - 1) == reference);
        CHECK(output[capacity - 1] == 0 && output[capacity] == u'!');
    }
    const auto reused = copy_path<Path>(fixture, 2, std::span{output});
    CHECK(reused && reused->copied && reused->required == 11);
    CHECK(std::u16string_view(output.data()) == u"longer\\\u03a9\U0001f600");
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
