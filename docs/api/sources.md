# Source contracts {#source_contract}

This guide describes the Windows x64 sources exercised by the current
development and release checks. The repository also has existing Windows
ARM64 build presets. The memory sources below are internal test fixtures.

| Source | Scan | Update | Checkpoint recovery |
| --- | --- | --- | --- |
| Windows folder | Walk one directory tree under the caller's permissions. | Open the folder again to scan a new index. | The folder API creates a static index. |
| Windows NTFS | Inventory one local volume and reconcile its directory entries. | Replay the USN journal using a volume serial number, journal ID and next USN. An explicit rebuild scans again. | Restore a compatible checkpoint and replay, or scan the volume again. |
| In-memory fixtures | Build the same catalogue from scripted entries. | Exercise both scan-only and scripted incremental sources. | The generic script has no resume capability. A separate fake NTFS I/O fixture exercises the NTFS checkpoint path. |

## Scan and publish a snapshot

The Windows adapters acquire native entries and provide names, kinds, parents
and identities. The core builds the catalogue, orders IDs and owns the
immutable snapshot and query lifetime. The C facade validates arguments
and handles Windows output. A query pins the snapshot that supplied its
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

## Follow changes, detect gaps and restore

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

- For ext4, how should names round-trip when bytes cannot be decoded as
  Unicode? Which mount options change lookup case rules, and when can an
  inode identity be reused?
- For Btrfs, how should subvolume and snapshot identity qualify object keys?
  How can an adapter tell when a change stream has gaps across those boundaries?
- For macOS, which volume rules determine case and normalization behavior?
  Can a change feed establish continuity across coalesced events, or should
  the adapter request a rescan?

These are design questions for future ports. The supported source APIs here
are Windows folder and NTFS search.
