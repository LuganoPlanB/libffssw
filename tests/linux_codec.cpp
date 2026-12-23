#include "linux/codec.h"
#include <iostream>
#include <random>

using namespace ffssw::linux_names;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)

int main() {
    for (unsigned byte = 1; byte <= 255; ++byte) {
        const std::string raw(1, static_cast<char>(byte));
        if (byte == '/') { CHECK(!decode(raw)); continue; }
        const auto units = decode(raw);
        CHECK(units && encode(*units) == raw);
        CHECK((*units)[0] == (byte < 128 ? byte : 0xdc00 + byte));
    }
    std::mt19937 random(0x5eed);
    for (int trial = 0; trial < 10000; ++trial) {
        std::string raw;
        const auto length = random() % 128;
        for (unsigned i = 0; i < length; ++i) {
            auto byte = 1 + random() % 255;
            if (byte == '/') byte = '\\';
            raw.push_back(static_cast<char>(byte));
        }
        const auto units = decode(raw);
        CHECK(units && encode(*units) == raw);
    }
    for (const std::string raw : {"\xc2", "\xe2\x82", "\xf0\x90\x80", "\xc0\xaf",
             "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2(\xa1"}) {
        const auto units = decode(raw);
        CHECK(units && encode(*units) == raw);
    }
    CHECK(decode("\xf0\x9f\x98\x80") == u"\U0001f600");
    // A paired low surrogate in the escape range belongs to its scalar first.
    CHECK(encode(std::u16string{0xd800, 0xdc80}) == "\xf0\x90\x82\x80");
    CHECK(decode("\xc3\xa9") == u"\u00e9");
    CHECK(decode("e\xcc\x81") == u"e\u0301");
    CHECK(decode("\xc3\xa9") != decode("e\xcc\x81"));
    CHECK(!encode(std::u16string{0xdcc3, 0xdca9}));
    CHECK(!encode(std::u16string{0xdcf0, 0xdc90, 0xdc82, 0xdc80}));
    for (const char16_t unit : {0xd800, 0xdbff, 0xdc00, 0xdc7f, 0xdd00, 0xdfff})
        CHECK(!encode(std::u16string(1, unit)));
    CHECK(!decode(std::string("a\0b", 3)));
    CHECK(!encode(std::u16string{u'a', 0, u'b'}));
    CHECK(!decode("a/b") && !encode(u"a/b"));
    CHECK(decode("/a//b/", NameForm::path) == u"/a//b/");
    CHECK(encode(u"/a//b/", NameForm::path) == "/a//b/");
    CHECK(decode("a\\b") == u"a\\b" && encode(u"a\\b") == "a\\b");
    CHECK(decode("") == u"" && encode(u"") == "");
    std::cout << "255 single-byte cases, 10000 seeded sequences, malformed/canonical/path cases passed\n";
}
