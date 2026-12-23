#include "linux/checkpoint.h"
#include "linux/codec.h"
#include "cache/boundary.h"
#include <iostream>
#include <limits>
#include <new>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; return 1; } } while (false)
using namespace ffssw;
namespace lf = ffssw::linux_fs;
struct MissingIdentity final : lf::DirectoryProbe {
    bool btrfs{};
    std::expected<long, int> filesystem(int) override {
        if (btrfs) return 0x9123683e;
        return std::unexpected(EOPNOTSUPP);
    }
    std::expected<lf::StatxFields, int> extended(int) override { return std::unexpected(ENOSYS); }
    std::expected<std::uint32_t, int> flags(int) override { return std::unexpected(EOPNOTSUPP); }
};

static Snapshot snapshot(std::u16string_view name = u"leaf", EntryKind parent_kind = EntryKind::directory,
                         ObjectKey key = {9, 12, 1}, bool duplicate = false) {
    CatalogBuilder builder;
    auto parent = builder.add(root_id, {9, 11, 1}, u"dir", parent_kind);
    (void)builder.add(*parent, key, name, EntryKind::file);
    if (duplicate) (void)builder.add(*parent, key, name, EntryKind::file);
    return std::move(*std::move(builder).freeze());
}
static void put(std::vector<std::byte>& bytes, size_t at, std::uint64_t value, unsigned width = 8) {
    for (unsigned i = 0; i < width; ++i) bytes[at + i] = std::byte(value >> (i * 8));
}
static void seal(std::vector<std::byte>& bytes) {
    put(bytes, 72, 0);
    std::uint64_t sum = 14695981039346656037ull;
    for (auto b : bytes) { sum ^= std::to_integer<unsigned>(b); sum *= 1099511628211ull; }
    put(bytes, 72, sum);
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    static_assert(cache::checkpoint_limit == 512 * 1024 * 1024);
    const int fd = ::open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(fd >= 0);
    auto native = lf::checkpoint_root(fd);
    CHECK(!native || (native->inode && native->filesystem));
    MissingIdentity missing;
    CHECK(!lf::checkpoint_root(fd, missing));
    missing.btrfs = true;
    CHECK(!lf::checkpoint_root(fd, missing));
    ::close(fd);
    const lf::CheckpointRoot root{8, 1, 123, 0xef53, {}};
    const auto original = snapshot();
    auto bytes = lf::encode_checkpoint(original, root, 3);
    auto saved = lf::decode_checkpoint(bytes, root);
    CHECK(saved && saved->skipped == 3 && saved->snapshot.name(2) == u"leaf");
    CHECK(lf::encode_checkpoint(saved->snapshot, root, saved->skipped) == bytes);
    CHECK(saved->token.size() == 72 && saved->binding == (cache::Binding{123, 2, 2, 2}));
    CHECK(lf::encode_checkpoint(original, root, 3, std::numeric_limits<size_t>::max()) == bytes);
    auto raw = [&](const Snapshot& s) { return cache::encode(s, saved->binding, 3, saved->token); };
    for (unsigned i = 1; i < 256; ++i) {
        if (i == '/' || i == '.') continue;
        auto name = linux_names::decode(std::string(1, char(i)));
        CHECK(name);
        auto s = snapshot(*name);
        CHECK(lf::decode_checkpoint(lf::encode_checkpoint(s, root, 0), root));
    }
    std::uint32_t random = 17;
    for (unsigned sample = 0; sample < 100; ++sample) {
        std::string raw_name = "x";
        for (unsigned i = 0; i < 50; ++i) {
            random = random * 1664525u + 1013904223u;
            auto c = static_cast<unsigned char>(random >> 24);
            if (c && c != '/') raw_name.push_back(char(c));
        }
        const auto text = linux_names::decode(raw_name);
        CHECK(text);
        auto roundtrip = lf::decode_checkpoint(lf::encode_checkpoint(snapshot(*text), root, 0), root);
        CHECK(roundtrip && roundtrip->snapshot.name(2) == *text);
    }
    for (const auto& name : {std::u16string{}, std::u16string(u"."), std::u16string(u".."),
            std::u16string(u"a/b"), std::u16string(1, 0), std::u16string(1, 0xd800),
            std::u16string{0xdcc3, 0xdca9}})
        CHECK(!lf::decode_checkpoint(raw(snapshot(name)), root));
    for (const auto& name : {std::u16string(PATH_MAX, u'a'), std::u16string(2048, u'\u4e00'),
                            std::u16string(100000, u'a')})
        CHECK(!lf::decode_checkpoint(raw(snapshot(name)), root));
    // This ceiling is the syscall limit, not a filesystem-specific NAME_MAX.
    CHECK(lf::decode_checkpoint(raw(snapshot(std::u16string(PATH_MAX - 1, u'a'))), root));
    CHECK(lf::decode_checkpoint(raw(snapshot(std::u16string((PATH_MAX - 1) / 3, u'\u4e00'))), root));
    CHECK(!lf::decode_checkpoint(raw(snapshot(u"leaf", EntryKind::unknown)), root));
    CHECK(!lf::decode_checkpoint(raw(snapshot(u"leaf", EntryKind::directory, {9, 12, 0})), root));
    CHECK(!lf::decode_checkpoint(raw(snapshot(u"leaf", EntryKind::directory, {9, 12, 1}, true)), root));
    for (auto field : {0, 1, 2, 3, 4}) {
        auto other = root;
        if (field == 0) ++other.device_major;
        if (field == 1) ++other.device_minor;
        if (field == 2) ++other.inode;
        if (field == 3) ++other.filesystem;
        if (field == 4) ++other.traversal;
        CHECK(!lf::decode_checkpoint(bytes, other));
    }
    auto btrfs = root;
    btrfs.filesystem = 0x9123683e; btrfs.subvolume = 7;
    auto bbytes = lf::encode_checkpoint(original, btrfs, 0);
    CHECK(lf::decode_checkpoint(bbytes, btrfs));
    ++*btrfs.subvolume;
    CHECK(!lf::decode_checkpoint(bbytes, btrfs));
    btrfs.subvolume.reset();
    CHECK(!lf::decode_checkpoint(bbytes, btrfs));
    auto unknown = root; unknown.filesystem = 0;
    CHECK(!lf::decode_checkpoint(bytes, unknown));
    CHECK(!lf::checkpoint_root(-1));
    // Resealed changes reach structural/binding validation, not just checksum.
    for (size_t offset : {size_t{8}, size_t{32}, size_t{36}, size_t{40}, size_t{48},
            size_t{80}, size_t{120}, size_t{80 + 41 + 36},
            bytes.size() - 72, bytes.size() - 64, bytes.size() - 60,
            bytes.size() - 24, bytes.size() - 20, bytes.size() - 8, bytes.size() - 4}) {
        auto bad = bytes; bad[offset] ^= std::byte{0x7f}; seal(bad);
        CHECK(!lf::decode_checkpoint(bad, root));
    }
    for (size_t n = 0; n < bytes.size(); ++n)
        CHECK(!lf::decode_checkpoint(std::span(bytes).first(n), root));
    auto corrupt = bytes; corrupt.back() ^= std::byte{1};
    CHECK(!lf::decode_checkpoint(corrupt, root));
    auto extra = bytes; extra.push_back(std::byte{}); seal(extra);
    CHECK(!lf::decode_checkpoint(extra, root));
    CHECK(!lf::decode_checkpoint(bytes, root, bytes.size() - 1));
    // Exactly the codec's conservative working-memory budget, then one short.
    const auto minimum = bytes.size() + saved->token.size() + original.entries().size() * 128 + 14;
    CHECK(lf::encode_checkpoint(original, root, 3, minimum) == bytes);
    CHECK(lf::decode_checkpoint(bytes, root, minimum));
    CHECK(!lf::decode_checkpoint(bytes, root, minimum - 1));
    CHECK(cache::boundary([&]() -> ffssw_status { (void)lf::encode_checkpoint(original, root, 0, 1); return FFSSW_OK; }) == FFSSW_INVALID_ARGUMENT);
    // Existing generic format limits, with Linux imposing its fixed schema.
    std::vector<std::byte> max_token(4096, std::byte{1});
    auto generic = cache::encode(original, saved->binding, 0, max_token);
    CHECK(cache::decode(generic));
    CHECK(!lf::decode_checkpoint(generic, root));
    max_token.push_back(std::byte{1});
    CHECK(cache::boundary([&]() -> ffssw_status { (void)cache::encode(original, saved->binding, 0, max_token); return FFSSW_OK; }) == FFSSW_INVALID_ARGUMENT);
    unsigned failed_allocations{};
    for (auto point : {lf::CheckpointProbe::Step::decode, lf::CheckpointProbe::Step::validation}) {
        lf::CheckpointProbe probe{[](auto at, void* context) {
            if (at == *static_cast<lf::CheckpointProbe::Step*>(context)) throw std::bad_alloc{};
        }, &point};
        auto status = cache::boundary([&]() -> ffssw_status {
            auto result = lf::decode_checkpoint(bytes, root, cache::checkpoint_limit, probe);
            return result ? FFSSW_OK : FFSSW_INTERNAL_ERROR;
        });
        CHECK(status == FFSSW_OUT_OF_MEMORY);
        ++failed_allocations;
    }
    CHECK(failed_allocations == 2);
    CHECK(lf::decode_checkpoint(bytes, root));
    std::cout << "linux_codec_cache: bytes, bindings, schema, catalogue, corruption, bounds and "
              << failed_allocations << " injected allocation failures PASS; native identity="
              << (native ? "verified" : "miss (optional identity unavailable)") << "\n";
}
