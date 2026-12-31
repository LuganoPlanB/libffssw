#include "journal.h"
#include "windows/name_policy.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
namespace ffssw::ntfs {
namespace {
template <class T> auto bytes(T &v) {
    return std::as_writable_bytes(std::span{&v, 1});
}
std::expected<JournalState, Error> query(Io &io, HANDLE handle) {
    USN_JOURNAL_DATA_V0 data{};
    auto got = io.control(handle, FSCTL_QUERY_USN_JOURNAL, {}, bytes(data));
    if (!got)
        return std::unexpected(got.error());
    if (*got != sizeof(data) || data.FirstUsn < 0 || data.LowestValidUsn < 0 ||
        data.NextUsn < data.FirstUsn)
        return std::unexpected(Error{Code::malformed});
    return JournalState{data.UsnJournalID,
                        {data.FirstUsn},
                        {data.NextUsn},
                        {data.LowestValidUsn}};
}
bool readable(const JournalState &state, const JournalState &saved) {
    return state.id == saved.id && saved.next.value >= state.first.value &&
           saved.next.value >= state.lowest.value &&
           saved.next.value <= state.next.value;
}
// Reconcile only the immediate children of parents named by journal hints.
// Directory events use the conservative full rebuild path instead.
std::expected<std::shared_ptr<const Snapshot>, Error>
parents(std::shared_ptr<const Snapshot> owner,
        const std::set<uint64_t> &affected, const std::wstring &root,
        DirectoryIo &directories, uint64_t volume, CancellationProbe cancel, void *context) {
    const auto cancelled = [cancel, context] { return cancel && cancel(context); };
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    const auto &old = *owner;
    auto root_identity = directories.identity(root);
    if (!root_identity || root_identity->scope != volume ||
        root_identity->high)
        return std::unexpected(Error{Code::malformed});
    if (affected.empty())
        return owner;
    std::vector<std::vector<EntryId>> children(old.entries().size());
    std::map<uint64_t, std::vector<EntryId>> identities;
    for (EntryId id = 1; id < old.entries().size(); ++id) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        children[old.entries()[id].parent].push_back(id);
        if (affected.contains(old.entries()[id].identity.low))
            identities[old.entries()[id].identity.low].push_back(id);
    }
    std::map<EntryId, DirectoryPage> replacements;
    bool incomplete = false;
    for (auto file : affected) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        EntryId parent = root_id;
        if (file != root_identity->low) {
            auto found = identities.find(file);
            if (found == identities.end() || found->second.size() != 1)
                return std::unexpected(Error{Code::unsupported});
            parent = found->second.front();
        }
        auto path = root;
        if (parent) {
            auto size = copy_windows_path(old, parent, {});
            if (!size)
                return std::unexpected(Error{Code::malformed});
            std::vector<uint16_t> units(size->required);
            if (!copy_windows_path(old, parent, units))
                return std::unexpected(Error{Code::malformed});
            for (size_t i = 0; i + 1 < units.size(); ++i)
                path += static_cast<wchar_t>(units[i]);
        }
        auto identity = directories.identity(path);
        if (!identity || *identity != ObjectKey{volume, file, 0})
            return std::unexpected(Error{Code::unsupported});
        auto page = directories.list(path, cancel, context);
        if (!page)
            return std::unexpected(page.error());
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (page->failed)
            return std::unexpected(Error{Code::io, ERROR_ACCESS_DENIED});
        if (page->skipped) {
            // An omitted entry could be an existing child. Let full inventory
            // reconcile the names and publish the resulting partial coverage.
            incomplete = true;
            continue;
        }
        std::map<std::u16string_view, ObjectKey> known_children;
        for (auto id : children[parent]) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            known_children.emplace(old.name(id), old.entries()[id].identity);
        }
        // A newly discovered directory could contain an unseen subtree.
        for (const auto &item : page->entries) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            if (item.identity.scope != volume || item.identity.high ||
                item.name.empty() || item.name == u"." || item.name == u".." ||
                item.name.find_first_of(u"\\/:") != item.name.npos ||
                item.name.find(u'\0') != item.name.npos)
                return std::unexpected(Error{Code::malformed});
            if (item.kind == EntryKind::directory) {
                auto known = known_children.find(item.name);
                if (known == known_children.end() ||
                    known->second != item.identity)
                    return std::unexpected(Error{Code::unsupported});
            }
        }
        replacements.emplace(parent, std::move(*page));
    }
    if (incomplete)
        return std::unexpected(Error{Code::unsupported});
    CatalogBuilder builder;
    std::vector<EntryId> mapped(old.entries().size());
    std::vector<EntryId> pending{root_id};
    while (!pending.empty()) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        const auto parent = pending.back();
        pending.pop_back();
        auto replacement = replacements.find(parent);
        std::set<std::u16string> names;
        if (replacement != replacements.end()) {
            std::map<std::u16string_view, EntryId> old_names;
            for (auto id : children[parent]) {
                if (cancelled())
                    return std::unexpected(Error{Code::cancelled});
                old_names.emplace(old.name(id), id);
            }
            for (const auto &item : replacement->second.entries) {
                if (cancelled())
                    return std::unexpected(Error{Code::cancelled});
                if (!names.insert(item.name).second)
                    return std::unexpected(Error{Code::malformed});
                auto added =
                    builder.add(mapped.at(parent), item.identity, item.name, item.kind,
                                item.metadata);
                if (!added)
                    return std::unexpected(Error{Code::malformed});
                auto found = old_names.find(item.name);
                if (found != old_names.end()) {
                    auto id = found->second;
                    if (old.entries()[id].identity == item.identity) {
                        mapped[id] = *added;
                        pending.push_back(id);
                    }
                }
            }
        } else {
            for (EntryId id : children[parent]) {
                if (cancelled())
                    return std::unexpected(Error{Code::cancelled});
                auto added =
                    builder.add(mapped.at(parent), old.entries()[id].identity,
                                old.name(id), old.entries()[id].kind, old.metadata(id));
                if (!added)
                    return std::unexpected(Error{Code::malformed});
                mapped[id] = *added;
                pending.push_back(id);
            }
        }
    }
    auto frozen = std::move(builder).freeze({cancel, context});
    if (!frozen)
        return std::unexpected(Error{frozen.error() == CatalogError::cancelled
                                         ? Code::cancelled : Code::malformed});
    return std::make_shared<const Snapshot>(std::move(*frozen));
}
} // namespace
std::expected<ReplayState, Error>
replay(wchar_t drive, const ReplayState &saved, Io &io,
       DirectoryIo &directories, ffssw_scan_cancel cancel, void *context) {
    if (drive >= L'a' && drive <= L'z')
        drive -= L'a' - L'A';
    if (drive < L'A' || drive > L'Z' || !saved.view.snapshot)
        return std::unexpected(Error{Code::invalid_argument});
    const auto cancelled = [cancel, context] { return cancel && cancel(context); };
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    auto opened = io.open(drive);
    if (!opened)
        return std::unexpected(opened.error());
    VolumeHandle handle{windows::nullable_handle(*opened), CloseVolume{&io}};
    auto volume = volume_serial(io, handle.get());
    if (cancelled())
        return std::unexpected(Error{Code::cancelled});
    if (!volume)
        return std::unexpected(volume.error());
    if (*volume != saved.view.volume)
        return std::unexpected(Error{Code::io, ERROR_JOURNAL_ENTRY_DELETED});
    ReplayState candidate{saved.view};
    constexpr std::size_t touch_limit = 4096;
    constexpr DWORD content_reasons =
        USN_REASON_DATA_OVERWRITE | USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION |
        USN_REASON_NAMED_DATA_OVERWRITE | USN_REASON_NAMED_DATA_EXTEND |
        USN_REASON_NAMED_DATA_TRUNCATION | USN_REASON_STREAM_CHANGE |
        USN_REASON_BASIC_INFO_CHANGE;
    constexpr DWORD known_reasons = content_reasons | USN_REASON_FILE_CREATE |
        USN_REASON_FILE_DELETE | USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME |
        USN_REASON_CLOSE;
    std::set<uint64_t> touched;
    bool verify_content = false;
    std::wstring root = L"\\\\?\\";
    root += drive;
    root += L":\\";
    std::array<std::byte, record_page_limit> buffer;
    for (unsigned pass = 0; pass < 32; ++pass) {
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        auto fence = query(io, handle.get());
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (!fence)
            return std::unexpected(fence.error());
        if (!readable(*fence, candidate.view.journal))
            return std::unexpected(
                Error{Code::io, ERROR_JOURNAL_ENTRY_DELETED});
        auto cursor = candidate.view.journal.next.value;
        bool rebuild = false;
        std::set<uint64_t> affected;
        while (cursor < fence->next.value) {
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            READ_USN_JOURNAL_DATA_V0 request{};
            request.StartUsn = cursor;
            request.ReasonMask = MAXDWORD;
            request.UsnJournalID = fence->id;
            auto got = io.control(handle.get(), FSCTL_READ_USN_JOURNAL,
                                  bytes(request), buffer);
            if (cancelled())
                return std::unexpected(Error{Code::cancelled});
            if (!got)
                return std::unexpected(got.error());
            if (*got > buffer.size() || *got < sizeof(USN))
                return std::unexpected(Error{Code::malformed});
            auto page = parse_enumeration(std::span{buffer}.first(*got), cancel, context);
            if (!page)
                return std::unexpected(page.error());
            int64_t next{};
            std::memcpy(&next, buffer.data(), sizeof(next));
            if (next <= cursor)
                return std::unexpected(Error{Code::no_progress});
            for (auto &record : page->records) {
                if (cancelled())
                    return std::unexpected(Error{Code::cancelled});
                const auto reason = record.reason;
                if (record.usn.value < cursor || record.usn.value >= next)
                    return std::unexpected(Error{Code::malformed});
                if (!reason || (reason & ~known_reasons))
                    verify_content = true;
                if (reason & content_reasons) {
                    if (touched.size() < touch_limit)
                        touched.insert(record.file);
                    else if (!touched.contains(record.file))
                        verify_content = true;
                }
                constexpr DWORD simple =
                    USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE |
                    USN_REASON_CLOSE | USN_REASON_DATA_OVERWRITE |
                    USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION |
                    USN_REASON_BASIC_INFO_CHANGE;
                if ((reason & ~simple) ||
                    (record.attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    rebuild = true;
                    continue;
                }
                affected.insert(record.parent);
            }
            // The returned continuation is authoritative, including empty
            // pages.
            cursor = next;
        }
        if (!rebuild) {
            auto updated = parents(candidate.view.snapshot, affected, root,
                                   directories, candidate.view.volume, cancel, context);
            if (updated)
                candidate.view.snapshot = std::move(*updated);
            else if (updated.error().code == Code::unsupported)
                rebuild = true;
            else
                return std::unexpected(updated.error());
        }
        if (rebuild) {
            auto fresh = enumerate(drive, io, cancel, context);
            if (!fresh)
                return std::unexpected(fresh.error());
            if (fresh->volume != saved.view.volume ||
                fresh->journal.id != fence->id)
                return std::unexpected(
                    Error{Code::io, ERROR_JOURNAL_ENTRY_DELETED});
            // Enumeration captures its own journal fence. When it differs
            // from the replay position, the inventory can still account for
            // names while content writes in the interval need verification.
            if (fresh->journal.next.value != cursor)
                verify_content = true;
            auto view = reconcile(root, std::move(*fresh), directories, cancel,
                                  context);
            if (!view)
                return std::unexpected(view.error());
            candidate.view = std::move(*view);
        } else {
            candidate.view.journal = *fence;
            candidate.view.journal.next.value = cursor;
        }
        auto after = query(io, handle.get());
        if (cancelled())
            return std::unexpected(Error{Code::cancelled});
        if (!after)
            return std::unexpected(after.error());
        if (!readable(*after, candidate.view.journal))
            return std::unexpected(
                Error{Code::io, ERROR_JOURNAL_ENTRY_DELETED});
        if (after->next.value == candidate.view.journal.next.value) {
            candidate.content = {{touched.begin(), touched.end()}, verify_content};
            return candidate;
        }
    }
    return std::unexpected(Error{Code::no_progress});
}
} // namespace ffssw::ntfs
