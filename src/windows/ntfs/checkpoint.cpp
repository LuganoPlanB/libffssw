#include "checkpoint.h"
#include "token.h"
#include <chrono>
namespace ffssw::ntfs {
namespace {
constexpr uint32_t provider_id = 1; // NTFS journal provider
constexpr uint32_t token_schema = 1;
constexpr uint32_t name_policy = 1; // Windows UTF-16 names and parent identity

cache::Binding binding(uint64_t volume) {
    return {volume, provider_id, token_schema, name_policy};
}

bool valid_catalogue(const Snapshot &snapshot, uint64_t volume) {
    if (snapshot.entries().front().identity != ObjectKey{})
        return false;
    // Ordering groups equal basenames, including interleaved parents.
    std::vector<EntryId> last_by_parent(snapshot.entries().size());
    for (auto id : snapshot.ordered_ids()) {
        const auto &entry = snapshot.entries()[id];
        const auto name = snapshot.name(id);
        const auto previous = last_by_parent[entry.parent];
        if (entry.identity.scope != volume || entry.identity.high || name.empty() ||
            name == u"." || name == u".." || name.find_first_of(u"\\/:") != name.npos ||
            name.find(char16_t{}) != name.npos || (previous && snapshot.name(previous) == name))
            return false;
        last_by_parent[entry.parent] = id;
    }
    return true;
}
} // namespace

std::vector<std::byte> encode_checkpoint(const Snapshot &snapshot, ffssw_volume_cursor cursor,
                                         uint64_t skipped, size_t limit) {
    return cache::encode(snapshot, binding(cursor.volume_serial), skipped, encode_token(cursor), limit);
}

std::expected<Checkpoint, cache::Error>
decode_checkpoint(std::span<const std::byte> bytes, size_t limit, std::optional<uint64_t> volume) {
    auto saved = cache::decode(bytes, limit, volume ? std::optional(binding(*volume)) : std::nullopt);
    if (!saved)
        return std::unexpected(saved.error());
    const auto cursor = decode_token(saved->token);
    if (!cursor || saved->binding != binding(cursor->volume_serial) ||
        !valid_catalogue(saved->snapshot, cursor->volume_serial))
        return std::unexpected(cache::Error::invalid);
    return Checkpoint{std::move(saved->snapshot), *cursor, saved->skipped};
}

std::expected<Restore, Error>
restore(wchar_t drive, std::span<const std::byte> bytes, Io &io,
        DirectoryIo &dirs, ffssw_scan_cancel cancel, void *context) {
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    if (cancel && cancel(context))
        return std::unexpected(Error{Code::cancelled});
    std::wstring root = L"\\\\?\\";
    root += drive;
    root += L":\\";
    auto identity = dirs.identity(root);
    const auto valid_identity = identity && !identity->high;
    auto saved = valid_identity ? decode_checkpoint(bytes, cache::checkpoint_limit, identity->scope)
                                : std::unexpected(cache::Error::invalid);
    if (cancel && cancel(context))
        return std::unexpected(Error{Code::cancelled});
    auto validated = Clock::now();
    auto rebuild = [&]() -> std::expected<ReplayState, Error> {
        auto fresh = open_volume(drive, io, dirs, cancel, context);
        if (!fresh)
            return std::unexpected(fresh.error());
        return replay(drive, {std::move(*fresh)}, io, dirs, cancel, context);
    };
    auto resume = [&]() -> std::expected<ReplayState, Error> {
        return replay(drive,
                      {{std::make_shared<const Snapshot>(std::move(saved->snapshot)),
                        saved->skipped, {saved->cursor.journal_id, {}, {saved->cursor.next_usn}, {}},
                        saved->cursor.volume_serial}},
                      io, dirs, cancel, context);
    };
    bool rebuilt = !saved;
    auto next = rebuilt ? rebuild() : resume();
    if (!next && !rebuilt && next.error().code != Code::cancelled) {
        rebuilt = true;
        next = rebuild();
    }
    if (!next)
        return std::unexpected(next.error());
    auto end = Clock::now();
    return Restore{
        std::move(next->view), rebuilt,
        std::chrono::duration<double, std::milli>(validated - start).count(),
        std::chrono::duration<double, std::milli>(end - validated).count()};
}
} // namespace ffssw::ntfs
