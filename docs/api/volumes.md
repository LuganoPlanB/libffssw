# NTFS updates and checkpoints {#volume_guide}

Use @ref ffssw_open_volume when you need to follow changes across a local
NTFS volume. You need direct read access and an active USN change journal.
The library never requests elevation or changes the journal settings.

@warning Volume metadata can reveal names hidden by directory permissions.
Keep indexes and checkpoints private to the account that created them.

The scanner accepts V2 bulk records. Other versions return @ref FFSSW_UNSUPPORTED.
If Windows denies volume access, the call returns @ref FFSSW_ACCESS_DENIED.
The scanner matches full file references, including sequence numbers, to
their parents. It then reads directory listings under your credentials to
check primary names and find additional hard links.

## Check freshness and coverage separately

The first scan records the volume identity, journal ID and starting USN
**before** it reads the names. The index starts out stale. Call @ref ffssw_refresh
to replay changes through the journal end captured for that call.
The library doesn't poll in the background.

Call @ref ffssw_get_generation to read the generation number, journal cursor,
state and skipped count together. A fresh generation can still have gaps.
For example, the scanner may lack access to a directory, encounter conflicting
names, skip a reparse subtree or fail to resolve a parent. The skipped count
records these problems. It can't tell you how many files are missing.

Only one writer updates an index at a time. The writer does its I/O outside
the lock that publishes a new snapshot. Existing queries keep their original
results. Create a new query to see the changes.

Cancellation is cooperative. A synchronous Windows request already in flight
must return before the writer can stop, and shutdown waits for that writer.
The writer polls the caller once more before taking the publication lock.
The commit point is the snapshot and cursor replacement under that lock.
A cancellation request made after the last poll can miss that publication.
Shutdown closes publication under the same lock.

- If you cancel a refresh or it fails, the previous snapshot and cursor remain available. Check the generation state before relying on them.
- If the journal changed or lost history, @ref FFSSW_REBUILD_REQUIRED tells you to call @ref ffssw_rebuild. It scans the volume again and catches up on changes.
- Call @ref ffssw_shutdown to stop publication and wait for the writer. Existing queries still work. Wait for callers to finish before releasing the index. Never start another update or shut down from a cancellation callback.

## Save a private checkpoint

Call @ref ffssw_checkpoint on a fresh generation. The library only saves
when you ask it to. Choose an absolute file path in an existing local directory
owned by the process user. Give only that user access through a protected DACL,
for example `D:P(A;OICI;FA;;;<user SID>)`.

The library rejects reparse points along the path, network drives, files with
multiple hard links and permissions that give other accounts access. It never
changes your permissions. Prevent other processes running as the same user
from changing the path while the library uses it.

The writer creates a private temporary file beside the checkpoint, flushes it
and closes it before replacing the old file atomically. A failed write leaves
the previous file intact. Oversized saves return @ref FFSSW_INVALID_ARGUMENT.

## Restore at startup

Call @ref ffssw_restore_volume with `ffssw_root_drive_letter('D')` and the
checkpoint path. ABI 2 requires the same explicit root selector for open and
restore. Linux uses `ffssw_root_directory_fd(fd)` with a borrowed directory
descriptor; Windows accepts only ASCII drive letters. Invalid tags, values
and platform mismatches fail before I/O. Descriptors retain their full integer
range, including zero and values above 65535. The caller retains ownership;
the Linux provider acquires its own close-on-exec reference with independent
enumeration offsets. Neither operation changes the working directory.
The file uses fixed-width little-endian fields for the format version, lengths,
name offsets, volume and journal identities, cursor and checksum. The checksum
can detect corruption but cannot authenticate a file.

Restore checks the structure, component names, canonical offsets and duplicate
paths. It budgets 512 MiB for input and working storage together. It checks
the current volume and journal, then replays changes before returning a fresh
index.

A missing, corrupt, incompatible or outdated checkpoint triggers a new inventory.
Check `rebuilt` to see whether that happened. Unsafe permissions return
@ref FFSSW_ACCESS_DENIED. As with a first scan, check for @ref FFSSW_PARTIAL.
