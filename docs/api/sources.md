# Source contracts {#source_contract}

## Source capabilities

| Source | Scan and search | Refresh and rebuild | Checkpoint recovery |
| --- | --- | --- | --- |
| Generic Linux directory | Visible tree, lossless byte names, static folder or live fd root. | Live roots reconcile the complete tree when continuous watch coverage is unavailable. Rebuild scans all directories. | Private local cache, full namespace validation or cold scan. |
| Linux ext4 | Same tree contract. Optional casefold hints never change query policy. | Eligible covered inotify roots reuse unaffected listings. Full reconciliation on fallback. | Same validation cost and trust rules as generic Linux. |
| Linux Btrfs | Same tree contract, verified subvolume identities where available. | Covered inotify or full reconciliation. Unknown identities use conservative traversal. | Reuse requires verified namespace evidence, otherwise cold scan. |
| Windows folder | Static tree, native UTF-16 and backslash paths. | Reopen to scan again. | Static source has no recovery. |
| Windows NTFS | Volume inventory and hard-link reconciliation. | USN replay or explicit volume rebuild. | Compatible checkpoint plus USN replay, otherwise inventory. |

Linux static folders support search, stats and generation but no live updates.
Regex is optional on both platforms and returns UNSUPPORTED when disabled.
No source polls for freshness in the background. Published snapshots are immutable and queries pin their original snapshot. Acquisition can observe concurrent edits at different
times. A skipped count is coverage metadata, not a missing-file count.

## Native feature coverage

Run the cumulative native suite with the commands in @ref mainpage. Deterministic
probe, watch-gap, policy and storage fixtures must pass even when live features
are absent. A skipped live fixture is not exercised coverage. Place the private build directory on ext4 to exercise `linux_ext4_live`
there. That fixture uses the build directory as its scratch parent.
Configure `FFSSW_TEST_BTRFS_SCRATCH` to a writable Btrfs parent for
`linux_btrfs_live`. Both create private ordinary trees only. Optional
`FFSSW_TEST_BTRFS_FIXTURE` supplies a prearranged read-only-scanned tree with
nested subvolumes and snapshots. No fixture creates subvolumes, mounts a
filesystem, changes directory flags or requires root. Report absent casefold,
nested subvolume and read-only snapshot coverage separately. Probe-disabled
fixtures verify generic fallback without those features.

## Linux tree sources

Linux live checkpoints explicitly save a fresh published snapshot, its root
binding and skipped coverage together. Capture holds the publication mutex;
encoding and all file I/O run after release. Static sources return UNSUPPORTED;
stale, rebuild-required and shutdown generations return STALE. Unverifiable
root identity disables recovery capability. Oversize returns INVALID_ARGUMENT,
unsafe storage returns ACCESS_DENIED, and other save failures (including
post-rename uncertain durability) return IO_ERROR. Queries retain their pinned
generation throughout a save and concurrent publication.

Restore pins the caller-selected root before invoking cancellation callbacks.
It establishes a new watch stream and reads every accessible directory listing,
matching cached parent/name occurrences, kinds, inode numbers and exact device,
filesystem, subvolume and mount identity evidence. Timestamps and old event
counters cannot establish freshness. Quiet-watch startup retries edits observed
during validation; lost coverage requires another complete validation. Without
watches, one complete traversal supplies the same best-effort namespace check.
This does not make the traversal atomic with concurrent filesystem changes.

Verified reuse returns `rebuilt=0` and retains the decoded catalogue without
building another arena or query ordering. Shared codec decoding itself
constructs the snapshot and sorts its query order. Validation then sorts
occurrence IDs for parent/name lookup and costs a complete directory traversal. The first refresh
also reconciles completely to seed the incremental listing cache. Missing,
corrupt, oversized, foreign, changed, partial or unverifiable checkpoints take
a fresh scan and return `rebuilt=1` on success; unsafe storage always fails with
ACCESS_DENIED. Cancellation leaves no output index. Successful partial scans
return PARTIAL with owned output and their skipped coverage.

The Linux-private token schema 2 supplements its 72-byte root prefix with at
most 83 exact namespace rows within the shared 4096-byte token bound. Unknown,
conflicting or excessive namespace evidence emits a bounded cold-only marker,
preserving explicit saving and subsequent cold recovery. Schema 1 root-only
files are structurally readable but cannot provide warm reuse. Shared codec
version 3 and Windows checkpoint bytes are unchanged. Namespace ordinals alone
never prove durable identity, and transient source/watch receipts are not saved.

`linux_restart` executes a C ABI client in fresh processes with newly opened
root descriptors. It checks unchanged and offline-mutated trees, post-restore
refresh/rebuild against clean static scans, renamed roots, foreign and missing
checkpoints, forced no-watch recovery, and a writer killed at regular-file
fsync before replacement. The last case confirms complete old bytes survive
process interruption; it does not simulate power loss. All 20 public operations
are exercised, and `linux_exports` compares the library with the frozen manifest.

Restart diagnostics live only in dedicated test binaries. Interposed directory
enumeration/watch calls report actual listing work and verify the forced
fallback was reached. A self-checked replacement of C++ allocation operators
records peak requested live bytes allocated during the API call against the 512 MiB codec
budget. It covers scalar, array, aligned and nothrow new/delete; C allocations,
allocator bookkeeping, kernel memory and process RSS are excluded. Results are
fixture measurements, not a proof of a universal process-memory ceiling.

A checkpoint stored inside the selected tree is an ordinary namespace edit.
Its temporary sibling and final replacement can queue watch hints; a subsequent
refresh includes the file. The saved generation need not contain that newly
created file, so recovery must validate the namespace and cannot infer freshness
from successful saving. No implicit cache path or background writer exists.

The private Linux checkpoint reader accepts absolute reversible UTF-16 paths.
It rejects empty/dot components and follows no caller-supplied symlinks. Each
ancestor is pinned with a descriptor and must be owned by root or the effective
user, without group/other write access (root-owned sticky directories are
allowed). The parent must be effective-user-owned with no group/other access.
Local ext-family, Btrfs, tmpfs, overlayfs and XFS parents are accepted; unknown
and remote filesystems fail closed. Ancestor mount transitions are allowed;
leaf mount transitions are rejected where mount IDs are available. Mount
administration and the same user are trusted. A same-user rename can move a
pinned directory; this reader does not promise pathname containment against it.

The leaf is pinned using O_PATH, checked for private ownership and regular
file type, then reopened through verified procfs at `/proc/self/fd`. This avoids
opening devices or blocking on FIFOs even during replacement. Missing procfs
is an I/O failure, not a cache miss. Multiple hard links are rejected; an old
pinned inode unlinked by atomic replacement remains readable. Reads are bounded
by the checkpoint size limit and reject observed truncation/growth or mutation.
This detects ordinary concurrent changes, not malicious same-user writes or
an atomic filesystem view. The openat2 path and component fallback have native
fixtures, including a build with openat2 definitions disabled. The reader is
internal; public checkpoint and restore use this same storage policy.

The private writer uses the shared `FileIo` write loop with Linux operations.
It creates an O_EXCL sibling with 128 bits from `getrandom`, close-on-exec and
exact mode 0600. It verifies that the created inode does not alias the target
before writing, including on casefold filesystems. It retries interrupted and
partial writes, fsyncs the completed file, replaces the target using renameat
on the pinned parent, then fsyncs that directory. A pre-rename failure leaves
the previous target intact. A directory-sync failure after successful rename
returns `durability_uncertain`: complete new bytes are visible, but crash
durability is unconfirmed. Successful save assumes the filesystem and storage
honor fsync; no power-loss claim is inferred from process-interruption tests.

The private parent and its temporary namespace are trusted to the effective
user. Concurrent library saves use separate siblings and readers see complete
old or new files. Cleanup removes only the owned temporary inode at its
original sibling name, preserving collisions and substituted names. Killing
a writer before rename can leave a private orphan sibling; subsequent saves
neither adopt it nor sweep unrelated files. There is no guarantee against a
malicious same-user substitution between validation and rename.

The native Linux fixtures exercise a scan-only `TreeSource` feeding the same
catalogue and immutable snapshots as the other adapters. The ABI 2 live-root
adapter retains a private close-on-exec reference to the caller's directory
and uses `WatchSource` with the same descriptor walker and catalogue builder. Each scan opens dot independently, preserving
the borrowed descriptor's offset and the selected directory across renames.
Linux names use reversible surrogate escaping for
undecodable bytes, retain backslash as data and render relative paths with `/`.
Each scan assigns a fresh scope and interns exact device and verified Btrfs
subvolume namespaces. Hard links share object keys when their namespace is
known, retaining separate entry IDs. These are scan-local
identities, not durable inode references.

The root is resolved component by component with no symlink following and
search permission on ancestors, then opened for reading. Descendant links and
special files are indexed as leaves. Traversal crosses visible child mounts;
each opened directory must match its observed device/inode identity. An alias
to an ancestor device/inode is conservatively skipped unless both directories
have verified, distinct subvolume IDs. This includes bind aliases even when
mount IDs differ. Changed, vanished and inaccessible descendants
increment skipped coverage. Resource exhaustion and fatal I/O errors fail the
candidate. A default budget of 128 simultaneously open directories bounds the
iterative traversal; reaching it fails explicitly rather than truncating paths.
No device or FIFO is opened. Namespace mutation can produce a partial view;
this traversal does not promise an atomic snapshot or containment against
directories concurrently moved after they have been opened.

The injectable Linux directory probe reads filesystem type from an open fd,
checks statx identity and returned masks before accepting optional mount IDs or
attributes, and treats unsupported flags ioctls as unknown. Device changes and
verified mount IDs identify transitions, including same-device bind mounts.
Absent fields, permission failures and unsupported probes retain generic
fstat-based traversal. Unknown filesystem types use that same path. Btrfs
subvolume IDs come from verified statx fields or GET_SUBVOL_INFO on opened
directories. Ordinary entries inherit the containing directory namespace;
child directories are resolved before assigning keys. Uncertain namespaces
are directory-local (and inaccessible or replaced directories are isolated),
preserving occurrences at the cost of recognizing fewer cross-directory hard
links. Disabled probes use this conservative path without probing. Ext4-family
classification selects no traversal optimization. With probes disabled, equal
device/inode ancestors can conservatively stop descent across a real subvolume
boundary; the occurrence remains visible and skipped coverage increases.
Probing and descriptors stay outside the shared core. Each scan enumerates
the safely traversable selected tree; it makes
no constant-time startup or durable change-replay claim.

Live refresh uses inotify hints on eligible, continuously covered roots to
reconcile affected directory listings and reuse untouched subtrees. When watch
coverage is unavailable it performs complete visible-tree reconciliation.
Rebuild always scans the complete tree. Opaque process-local
tokens contain a source identity, a lifetime epoch and a unique candidate
revision; they are installed only by successful core publication. Foreign
source/epoch tokens require rebuild. These tokens provide no recovery
continuity after restart; checkpoint capability instead requires a verifiable
persistent root binding and subsequent namespace validation. Each successful refresh can advance the
generation even if names have not changed. Failed or cancelled candidates leave
the installed snapshot, token and skipped count intact, and mark freshness
according to the shared publication rules. A successful partial scan installs
its own skipped count; a subsequent complete scan clears it. Shutdown cancels
and waits for an active writer while existing queries retain their snapshots.
The folder entry point continues to create a static snapshot without a retained
source. `linux_publication` exercises these rules against independent listings,
including repeated delivery, gaps, cancellation and shutdown during a blocked scan.

The internal Linux `WatchSession` startup adapter installs nonblocking,
close-on-exec inotify watches on verified directory descriptors before listing.
It discards a candidate when events arrived during enumeration and repeats a
complete scan, including new or moved-in subtrees. An empty bounded drain defines
the covered candidate's queue observation point; later edits remain queued.
This is not an atomic namespace snapshot. Four unsuccessful quiet attempts, or
an exhausted drain budget, fail explicitly. Aliases share the kernel watch with
an identical mask. Unavailable inotify or root registration selects one full scan without
continuous coverage. Registration failure after listings have begun, or skipped
entries while coverage was active, discards the first candidate and returns
a second full reconciliation without continuous coverage. Such a result must continue using full reconciliation.
Cancellation and failed startup release the stream. Public live roots use
this startup boundary before enabling incremental listing reuse.

Internal event observations carry a stream epoch. Bounded record parsing rejects
short records, invalid lengths, unknown descriptors, descriptor reuse and queue
overflow. Each rename end dirties its own parent immediately, so unmatched
cookies also require listing reconciliation. Coalesced hints identify directory
objects; every aliased occurrence of that identity must be reconciled. A normal
directory self-move or deletion requests full reconciliation; a matching
delete-self/ignored sequence retires the watch. Unexpected ignored watches,
unmount, read loss or an unverifiable descriptor invalidate continuity.
Observations then return rebuild-required until a successful scan establishes
a new epoch. Watch allocation failure during startup instead returns an
explicitly uncovered full scan. Remote and unrecognized filesystem providers
also use that fallback. Overflow always takes precedence over rescan hints.

Every covered observation independently compares bounded `/proc/self/mountinfo`
snapshots, including when no event was queued. Changed or unavailable topology
invalidates the active epoch; unavailable startup topology requires fallback.
This conservative global check may rebuild for unrelated mount changes. It
does not promise detection of a mount change and reversal between observations.
The event collector consumes hints; the live publication adapter below
retains their effect through confirmed publication or forces reconciliation.

The internal `DeltaTree` reconciler consumes coalesced directory-object hints
and uses the existing descriptor walker and catalogue builder. It lists root
and affected ancestor paths, scans new or replaced subtrees, and copies cached
unaffected descendants with remapped parent IDs. Each candidate gets a fresh
scan scope and freshly interned exact namespace tuples for copied and new entries.
A parent with classified directory-entry changes (or unclassified hints)
forces its immediate directory children to be listed, avoiding
replacement ambiguity when inode numbers and timestamps recycle. Classified
file-only edits preserve unrelated child listings. Other
verified unchanged sibling directories are opened and registered but their
listings are not read. New directories are registered through the same
before-listing hook. Ambiguous hints, explicit reconciliation, partial coverage
and unknown namespaces disable reuse. The owner must use the watch epoch and
topology checks and retain hints through publication. The public live source
uses this cache through `WatchSource`. It still copies all entries and
rebuilds the name arena and sort order for each candidate, so avoiding unrelated
directory reads does not remove snapshot construction and sorting costs.
`linux_delta` compares each settled candidate with a clean scan, including
simulated snapshot namespaces and inaccessible-directory recovery.

The Linux `WatchSource` publication adapter stages one candidate tree and
opaque receipt. Only the installed receipt presented by the core confirms its
cache. Cancellation or allocation failure after consuming hints forces full
reconciliation on retry; it drains a still-covered stream before resetting it,
so pending overflow takes precedence. Superseding a stream invalidates old
staged cache confirmations even if the new scan or token allocation fails.
A known gap remains latched until the core presents a successful rebuild's
receipt; cancelled rebuild candidates cannot clear it. Source identities and
monotonic candidate revisions reject foreign and never-issued receipts, and
no-op refreshes receive distinct receipts and advance generation normally.

Retained cache memory is proportional to the installed and single staged tree;
there is no history of candidates or accumulated event batches. Startup has
four quiet attempts, native drains have bounded reads, and watch identities
are capped by the decoder. Rollback uses conservative full reconciliation
instead of retaining unbounded hints, including their classification. Snapshot
copying and sorting remain proportional to the complete catalogue. This
adapter is tested by `linux_delta_commit`. `linux_live_refresh` exercises real
public ABI operations using native inotify and forced polling, compares settled
queries against fresh static scans, retains old queries during publication and
shutdown, and verifies descriptor/watch cleanup. Directory-read and native
watch counts identify the path actually executed. Known-unavailable coverage uses a single full reconciliation for startup,
refresh and rebuild. A failure discovered after listings have begun discards
the first candidate and requires a second full pass.

For ext-family directories, a successful flags probe reports casefold as
enabled or disabled; unavailable definitions, unsupported ioctls and probe
denials leave it unknown. This observation is local to each opened directory
and is available to internal scan diagnostics. It never changes returned
spelling, the reversible filename codec, or the explicit ASCII ignore-case
query policy. Probe failures do not count as skipped directory entries.
The native `linux_ext4_live` fixture identifies ext4 from mount information
and descriptor probes, compares public searches with independent directory
listings before and after mutations, and reports casefold-specific coverage
separately. It never enables casefold or changes directory flags. A directory
without casefold still exercises names, links and reopening; deterministic
`ext4_flags` checks cover all hint states and probe failures.

The native `btrfs_probe` and `btrfs_probe_no_features` fixtures always exercise
simulated subvolume identities, unavailable headers, denied probes and nested
hard links. `linux_btrfs_fallback` compares native and probe-disabled scans,
public searches and a second scan with an independent traversal in a private
tree on every host. `linux_btrfs_live` skips explicitly unless a writable
`FFSSW_TEST_BTRFS_SCRATCH` CMake path is supplied and verified as Btrfs. It
creates only ordinary private directories and files. An optional
`FFSSW_TEST_BTRFS_FIXTURE` path selects prearranged nested subvolumes and
snapshots; that tree is scanned read-only and never cleaned up by the fixture.
No test creates or deletes subvolumes or changes snapshot flags. Live reports
separate statx/ioctl/unknown IDs, observed namespaces, mount boundaries and
read-only snapshot coverage; absent nested or read-only fixtures remain
explicit coverage gaps. Generic scans use an independent conservative ancestor
check and report skipped boundaries separately from full visible traversal.

The following Windows contracts retain their existing x64 and ARM64 build
presets. Linux validation does not establish Windows runtime coverage.
The memory sources below are internal test fixtures.

| Source | Scan | Update | Checkpoint recovery |
| --- | --- | --- | --- |
| Windows folder | Walk one directory tree under the caller's permissions. | Open the folder again to scan a new index. | The folder API creates a static index. |
| Windows NTFS | Inventory one local volume and reconcile its directory entries. | Replay the USN journal using a volume serial number, journal ID and next USN. An explicit rebuild scans again. | Restore a compatible checkpoint and replay, or scan the volume again. |
| In-memory fixtures | Build the same catalogue from scripted entries. | Exercise both scan-only and scripted incremental sources. | The generic script has no resume capability. A separate fake NTFS I/O fixture exercises the NTFS checkpoint path. |

## Scan and publish a snapshot

The platform adapters acquire native entries and provide names, kinds, parents
and identities. The core builds the catalogue, orders IDs and owns the
immutable snapshot and query lifetime. The C facade validates arguments
and handles platform output. A query pins the snapshot that supplied its
IDs and can keep reading it after a refresh, rebuild or index release.

Observe cancellation while enumerating, appending and finalizing a scan.
Names passed to a batch need to stay valid until the builder consumes them.
A cancelled or invalid append rolls back that batch. A failed scan leaves
the candidate unpublished. A partial scan can publish a snapshot with a
nonzero skipped count. In
[source_batches](https://github.com/LuganoPlanB/libffssw/blob/main/tests/source_batches.cpp),
the folder walker, NTFS reconciler and memory fixture produce the same
ordered entries. The test also cancels a scan and checks batch rollback.
The scan-only fixture in
[source_refresh](https://github.com/LuganoPlanB/libffssw/blob/main/tests/source_refresh.cpp)
publishes a partial rebuild while an older query keeps its original view.

## Keep names and links intact

The Windows path keeps native UTF-16 code units. Exact comparison preserves
case and Windows ordinal ignore-case matching does no Unicode normalization.
The Windows renderer joins the stored components with backslashes, with
space for a trailing NUL in the public copy API.
[names_windows](https://github.com/LuganoPlanB/libffssw/blob/main/tests/names_windows.cpp)
checks case, canonical equivalents, supplementary characters, drive and UNC
components, and a short output buffer.

An object key identifies a filesystem object. A catalogue ID identifies one
occurrence of a name with its parent in one snapshot. Hard links can therefore
share an object key and still have separate paths. The folder walker opens
the entry itself to read its identity and avoids descending into reparse
points. NTFS reconciliation uses full file references, including sequence
numbers, and directory listings to recover additional links. See
[folder_walk](https://github.com/LuganoPlanB/libffssw/blob/main/tests/folder_walk.cpp)
and [source_entries](https://github.com/LuganoPlanB/libffssw/blob/main/tests/source_entries.cpp).

## Enumerate a pinned inventory

Set `ffssw_inventory_info.size` to `FFSSW_INVENTORY_INFO_V1_SIZE` and call
`ffssw_inventory_open`. The library captures the generation, state, skipped
count, NTFS journal position (if available) and number of entries together.
Use `ffssw_query_next` with a caller-sized array until a successful page is
empty. Each page follows unsigned UTF-16 basename order with occurrence ID
as the tie breaker. Use `ffssw_query_cancel` to stop paging and
`ffssw_query_release` to free the cursor. In C++23, `index::inventory()`
returns the same state and a move-only query.

Each ID can be resolved through `ffssw_name_copy`, `ffssw_path_copy` and
`ffssw_inventory_get_entry`. Initialize the latter's size field to
`FFSSW_INVENTORY_ENTRY_V1_SIZE`. The entry includes its parent ID, kind, and
flags indicating the available identity, native attributes, file size and
modification time. The same objects are available via the C++ query's
`name()`, `path()` and `entry()` methods. Use `FFSSW_INVENTORY_REGULAR_FILE`
when native attributes are present to distinguish content candidates from
symlinks, reparse points and special files. Observed metadata stays pinned
with the cursor and can predate publication when a provider retained a
listing. A cache restore may lack optional metadata until another listing
supplies it.

Compare object identities within the selected source and pinned generation.
They identify hard-linked objects where the provider can resolve them,
while occurrence IDs identify separate names. Linux scope values can change
across publications. Consumers should start reconciliation from a suitably
fresh enumeration and treat omissions in a partial inventory as unknown.

## Follow changes, detect gaps and restore

After applying one inventory, retain its cursor as a generation token and
call `ffssw_refresh` to observe later changes. Pass that token to
`ffssw_changes_open` or to `index::changes()` in C++23. Each transition
returns the next pinned inventory and a bounded cursor over remove, rename,
create and write hints. Resolve old IDs on the token and new IDs on the
returned inventory. Apply the hints in order and advance the token only
after downstream updates complete. A retry from the same token is safe
while the compared publication is current.

These are net changes between published inventories. A rename chain can
therefore yield a single move or a remove and a create. Stable NTFS
references allow unambiguous file rename hints. Scoped Linux object
identities can change on each publication, so Linux uses remove and create
for renamed paths. NTFS journal write evidence invalidates all occurrences
of a written reference even when a listing retained unchanged metadata.
When `FFSSW_CHANGES_VERIFY_CONTENT` is set, validate current eligible
content independently even for paths absent from the hint page. Linux
sets this flag for new publications because directory events, polling and
recorded attributes cannot confirm complete content coverage. NTFS can
set it for unclassified journal activity, when its write tracking exceeds
its bounds, or when re-enumeration changes the journal position.

`FFSSW_CHANGES_RECONCILE` means the cursor contains no hints. Start from the
returned inventory and its captured state. A partial inventory permits
confirming observed paths while keeping omissions unknown. Rebuild a live
index after a provider gap and use a complete fresh inventory for removals.
Reopen a static index to inspect a later state. A restart, foreign cursor
or missed publication requires reconciliation, since the token is scoped
to one open index. To bound work the comparison refuses snapshots with
more than 1,000,000 catalogue rows (including the synthetic root) or
transitions with more than 65,536 candidate hints before rename pairing.

A source advertises incremental updates and resume separately. The adapter
owns the token format. The core checks continuity between the installed
token and the start token returned with a batch. It serializes writers and
checks cancellation again before publishing the replacement snapshot. A
repeated batch does not advance the generation. A gap or incompatible token
can require a rebuild. The previous snapshot remains searchable while a
rebuild is required, and a cancelled rebuild leaves that requirement in place.
The scripted and fake NTFS cases in
[source_refresh](https://github.com/LuganoPlanB/libffssw/blob/main/tests/source_refresh.cpp)
check update, duplicate delivery, cancellation, gap and recovery in order.

The NTFS checkpoint code owns persistence and validates the checkpoint
format, name policy, volume identity and journal cursor. If the checkpoint
is missing, unusable or out of continuity, restore tries a fresh scan.
[source_restore](https://github.com/LuganoPlanB/libffssw/blob/main/tests/source_restore.cpp)
checks that compatible recovery reads the journal without enumerating the
volume. It also checks that invalid and foreign checkpoints rebuild, and
that failed recovery leaves the prior published generation usable. Read
@ref volume_guide for the public entry points and access requirements.

## Questions for future adapters

- For macOS, which volume rules determine case and normalization behavior?
  Can a change feed establish continuity across coalesced events, or should
  the adapter request a rescan?

These are design questions for future ports. Linux tree and Windows folder
and NTFS contracts are described above.
