# Live roots, updates and checkpoints {#volume_guide}

## Linux live roots

Use `ffssw_root_directory_fd(fd)` for both open and restore. Every nonnegative
Linux `int` descriptor is representable, including zero and values above 65535.
Pass the full value without narrowing. Keep the borrowed directory descriptor
valid until the synchronous call returns. The library then owns a private
close-on-exec reference with independent enumeration offsets. The caller still
owns and may close its descriptor. No call changes the working directory.
On Windows, select a drive explicitly with `ffssw_root_drive_letter('D')`.
ABI 2 rejects wrong-platform tags and invalid values before I/O. Recompile
clients for ABI 2. There are no ABI 1 selector compatibility shims.

Live Linux roots support refresh, rebuild, shutdown, stats, generation,
checkpoint and restore. The public NTFS cursor is always zero. Eligible covered
inotify roots reconcile affected listings and reuse unaffected subtrees.
Unavailable watches use complete visible-tree reconciliation. Every candidate
still copies the catalogue and rebuilds its name arena and sort order.
Rebuild always scans the complete tree. Neither startup nor restore is
constant-time. Mount topology changes, overflow or lost coverage can return
@ref FFSSW_REBUILD_REQUIRED. Keep using old queries if appropriate and call
@ref ffssw_rebuild to establish a new observation epoch.

Freshness describes an observation point, with no background freshness
guarantee. Covered scans drain a bounded watch queue after enumeration and may
retry if edits arrived. Polling fallback is a best-effort traversal. Neither
is an atomic view of a changing tree or durable USN-style replay. A successful
refresh may advance generation even when names did not change. Check coverage
separately and create a new query to see a newly published generation.

Place checkpoints outside the indexed tree to avoid indexing cache writes.
Use an absolute reversible UTF-16 path and a private user-owned parent with
mode 0700. Ancestors must be root- or user-owned and not group/other writable,
except root-owned sticky directories. Symlinks and multiply linked leaves
are rejected. Supported local cache filesystems include ext-family, Btrfs,
tmpfs, overlayfs and XFS. Remote or unknown storage fails closed. Verified
procfs at `/proc/self/fd` is required for cache reads. Trust the same user and
mount administration. Checksums detect corruption without authenticating it.
Keep cache and working storage together within the 512 MiB codec budget.
Oversized saves return INVALID_ARGUMENT. Unsafe storage returns ACCESS_DENIED.
Save only a fresh generation. Static Linux indexes return UNSUPPORTED and
nonfresh live indexes return STALE. File replacement is atomic, but an I/O
error after rename can mean new bytes are visible with uncertain durability.

After offline edits, reopen the selected root and call restore with that root
and the same cache path. Linux establishes a new watch stream and validates
the complete accessible namespace before reuse. `rebuilt=0` still costs full
traversal, codec decoding and sorting. Changed, missing, corrupt, partial or
unverifiable caches take a fresh scan with `rebuilt=1`. The first refresh after
reuse also reconciles completely. Check PARTIAL and skipped coverage on either
path. See @ref source_contract for trust, namespace and recovery details.

### Runnable Linux lifecycle example

Create `$work/live-source` and save `live.c` and the CMakeLists.txt below
together in that directory. Run it twice, editing the tree between runs
to exercise recovery after offline changes. Arguments must be absolute ASCII
paths for this compact example, so choose an ASCII TMPDIR for the quick start.
The query shows only the first page. Production clients must loop until an
empty page and apply the reversible
encoding in @ref folder_guide for arbitrary bytes.

```c
#define _POSIX_C_SOURCE 200809L
#include <libffssw.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int usable(ffssw_status s) {
    return s == FFSSW_OK || s == FFSSW_PARTIAL;
}
int main(int argc, char **argv) {
    ffssw_index *index = NULL;
    ffssw_query *query = NULL;
    uint32_t rebuilt = 0;
    uint16_t *cache = NULL;
    int result = 1;
    if (argc != 3 || argv[1][0] != '/' || argv[2][0] != '/') return 2;
    size_t n = strlen(argv[2]);
    if (n > SIZE_MAX / sizeof(*cache) - 1) return 2;
    cache = malloc((n + 1) * sizeof(*cache));
    if (!cache) return 1;
    for (size_t i = 0; i <= n; ++i) {
        unsigned char c = (unsigned char)argv[2][i];
        if (c > 127) { free(cache); return 2; }
        cache[i] = c;
    }
    int fd = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) { free(cache); return 1; }
    ffssw_status s = ffssw_restore_volume(ffssw_root_directory_fd(fd),
        cache, n, NULL, NULL, &index, &rebuilt);
    close(fd);
    if (!usable(s)) goto done;
    printf("restore=%s rebuilt=%u\n", ffssw_status_string(s), rebuilt);
    if (s == FFSSW_PARTIAL) fputs("incomplete namespace coverage\n", stderr);
    s = ffssw_refresh(index, NULL, NULL);
    if (s == FFSSW_REBUILD_REQUIRED) s = ffssw_rebuild(index, NULL, NULL);
    if (!usable(s)) goto done;
    ffssw_generation g = {0};
    s = ffssw_get_generation(index, &g);
    if (s != FFSSW_OK) goto done;
    printf("skipped=%llu\n", (unsigned long long)g.skipped);
    /* Query the raw filename bytes 62 61 64 FF through canonical UTF-16. */
    const uint16_t escaped[] = {'b', 'a', 'd', 0xdcff};
    s = ffssw_query_create(index, escaped, 4, FFSSW_MATCH_EXACT, &query);
    if (s != FFSSW_OK) goto done;
    ffssw_entry_id ids[8];
    size_t count = 0;
    s = ffssw_query_next(query, ids, 8, &count);
    if (s != FFSSW_OK) goto done;
    printf("escaped matches=%zu\n", count);
    s = ffssw_checkpoint(index, cache, n);
    if (s == FFSSW_OK) result = 0;
done:
    if (result) fprintf(stderr, "status=%s\n", ffssw_status_string(s));
    ffssw_query_release(query);
    if (index) ffssw_shutdown(index);
    ffssw_index_release(index);
    free(cache);
    return result;
}
```

Link through an installed CMake package, using the relocated SDK from the
quick start. Save this CMakeLists.txt beside `live.c`.

```cmake
cmake_minimum_required(VERSION 3.25)
project(live_example LANGUAGES C)
find_package(libffssw CONFIG REQUIRED)
add_executable(live live.c)
target_compile_features(live PRIVATE c_std_11)
target_link_libraries(live PRIVATE libffssw::ffssw)
```

```sh
mkdir -m 700 "$work/cache"
cmake -S "$work/live-source" -B "$work/live-build" -G Ninja \
  -DCMAKE_PREFIX_PATH="$work/sdk"
cmake --build "$work/live-build"
"$work/live-build/live" "$work/tree" "$work/cache/index.ffssw"
touch "$work/tree/offline.txt"
"$work/live-build/live" "$work/tree" "$work/cache/index.ffssw"
```

Use `$work/live-source` for the separate source directory above. Missing cache
and offline namespace edits cause `rebuilt=1`. An unchanged verified tree may
reuse with `rebuilt=0`. Both runs should report one escaped match on the quick
start tree. A partial result requires reporting the omitted coverage.

## Windows NTFS roots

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
