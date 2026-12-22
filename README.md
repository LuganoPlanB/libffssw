# libffssw

**The Fastest File System Search in the West**

Copyright (C) 2026-2027 Denis Roio, Plan-B foundation

Licensed under GPL-3.0-or-later; see [LICENSE](https://github.com/LuganoPlanB/libffssw/blob/main/LICENSE) and [NOTICE](https://github.com/LuganoPlanB/libffssw/blob/main/NOTICE). Local installation and
release checks are described in [docs/release.md](https://github.com/LuganoPlanB/libffssw/blob/main/docs/release.md).

[Download ffssw.dll for Windows x64](https://github.com/LuganoPlanB/libffssw/releases/latest/download/ffssw.dll)
or get the [SDK and SHA-256 checksums](https://github.com/LuganoPlanB/libffssw/releases/latest).
The DLL requires the Microsoft Visual C++ v14 x64 runtime.

## API documentation

[Read the API guide and reference](https://plan-b.foundation/libffssw/).
Start with `ffssw_open_folder`, create a query, then read pages of IDs and
copy the paths you need. See [the complete C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c).

See the [benchmark guide](https://github.com/LuganoPlanB/libffssw/blob/main/docs/performance.md) for measurements and reproduction commands.

For an offline copy of the API site, use the [documentation builder](https://github.com/LuganoPlanB/libffssw/blob/main/docs/api/build.py).
To do so, run `python docs/api/build.py` from the source checkout
with Python 3 and Doxygen 1.17.0 on PATH. Open `out/docs/html/index.html`.
The site uses the [Lugano Plan B branding kit](https://plan-b.foundation/branding/)
and its [original white logo](https://plan-b.foundation/branding/assets/logos/lugano_planb_2026_logo_wide_white.svg).

## Build and run

A Windows x64 C++23 DLL with a C interface for literal filename searches.
Requires Visual Studio 2022 with the C++ toolchain and CMake 3.25 or newer.
From a developer PowerShell in this directory:

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure --no-tests=error
.\out\build\debug\Debug\ffssw_find.exe "C:\Users\me\Documents" ".txt"
.\out\build\debug\Debug\ffssw_find.exe "C:\My Files" "" > paths.txt
```

Use the corresponding `release` presets for an optimized build. Keep the DLL
beside the executable. No elevation is required. The root must be an absolute,
readable local drive directory, such as `C:\My Files`; relative paths, UNC paths,
device paths and mapped network drives are rejected. Normal drive paths longer
than MAX_PATH are supported, subject to Windows path limits.

The example searches basenames using exact UTF-16 substring matching, with no
normalization; an empty literal matches every entry. It prints relative paths,
one per line, in raw basename order with entry ID breaking ties. Output goes to
stdout as UTF-16 on a console and UTF-8 without a BOM when redirected. A path
that cannot be encoded as valid UTF-8 is a hard output error. Diagnostics go to
stderr; output errors also produce a failure exit code. The example uses pages
of two IDs and measures each path before allocating its caller-owned buffer.

Exit codes: `0` completed search, including zero hits; `1` scan, query, allocation
or output failure; `2` invalid argument count; `3` incomplete scan with usable
results. Root validation errors return `1`. Incomplete diagnostics include the
skipped count, which counts omitted subtrees/entries or interrupted listings,
not the number of undiscovered files. Reparse roots are rejected. Reparse
descendants are listed but never traversed, and skipped directory subtrees
contribute to this count. Access failures and concurrent deletions can also
make a scan incomplete. A live traversal is not a security sandbox: concurrent
renames or replacements can alter the tree during scanning.

See [include/libffssw.h](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h) for ownership, explicit UTF-16 lengths, cancellation
and concurrency rules. Snapshots and IDs belong to one generation; queries pin
their snapshot even after the index handle is released. The current directory
provider does not watch for subsequent filesystem changes.

The separate `ffssw_open_volume` operation opts into trusted local NTFS
metadata access. It requires direct volume read access and an existing USN
journal. It never requests elevation or configures the journal. Supported bulk
records are V2; other versions return `FFSSW_UNSUPPORTED`. Access denial
returns `FFSSW_ACCESS_DENIED`. Keep resulting indexes within the trusted
caller: raw volume metadata may expose names beyond directory permissions.

Ingestion resolves full file references, including sequence numbers, against
the parent table, then reconciles primary names and additional hard links with
directory evidence. Inaccessible metadata, unresolved parents, conflicting
names and skipped reparse subtrees remain explicitly incomplete. `PARTIAL`
returns a usable index and a coverage issue count, not the number of missing
files. The returned volume/journal identity and starting USN precede the scan;
the initial generation is stale until explicitly refreshed. Directory
evidence is collected under caller credentials and has the same concurrent
replacement limits as the folder provider.

`ffssw_refresh` catches up to a captured journal end and publishes an
immutable generation. Queries created before publication retain their old
snapshot; later queries pin the new one. `ffssw_get_generation` returns the
cursor, generation number, freshness state and independent coverage issue count.
Freshness describes the captured end, with no background polling. Refresh
serializes writers and performs I/O outside the publication lock. Cancellation
or errors retain the old snapshot/cursor and mark it stale. Journal replacement
or lost history returns `FFSSW_REBUILD_REQUIRED`; call `ffssw_rebuild`
to inventory and catch up again. Partial metadata remains partial even when its
journal cursor is fresh. `ffssw_shutdown` prevents further publications and
waits for the writer; pinned queries remain usable. Join concurrent callers
before releasing the index, and do not reenter updates from cancel callbacks.

Disposable-volume tests and the manually launched test broker are described in
[`docs/ntfs-tests.md`](https://github.com/LuganoPlanB/libffssw/blob/main/docs/ntfs-tests.md). The broker is separate from the DLL.

Explicit NTFS checkpoints use `ffssw_checkpoint` on a fresh generation and
`ffssw_restore_volume` at startup. Saving is opt-in. Supply an absolute local
path inside an existing directory owned by the process user, with a protected
DACL granting only that user access (for example `D:P(A;OICI;FA;;;<user SID>)`).
The library rejects reparse ancestors, remote/mapped network drives and files
with wider ACLs or multiple hard links. It never changes caller permissions.
Do not share checkpoints: volume names can exceed ordinary directory visibility.

The schema is fixed-width little-endian, with version, lengths, canonical name
offsets, volume/journal IDs, cursor and a corruption checksum. Restore checks
structure, component names, duplicate paths and a combined 512 MiB budget for
input and conservative working storage before replay. The checksum is not authentication.
Temporary siblings receive private permissions; a flushed, closed file replaces
the old checkpoint atomically. Failed writes leave the previous checkpoint intact. Oversized saves return
`INVALID_ARGUMENT` before replacement.

Restore catches up to a captured journal fence before returning a fresh index.
Corruption, incompatible schema, identity mismatch or unavailable journal history
cause a fresh inventory, reported through `rebuilt`. Unsafe permissions return
`ACCESS_DENIED`. Coverage remains independent: `PARTIAL` and generation `skipped`
still report unavailable metadata. Existing queries keep their pinned generation.
A same-user process concurrently mutating cache paths is outside this trust model.

Reproduce cache validation with `ctest --preset debug --output-on-failure -R cache`.
The designated D: live fixture additionally requires the read-only test daemon.
`out/build/release/Release/cache_restore.exe --bench` compares read/validation
with construction of the frozen L4 1M seed-42 corpus; its elapsed values describe
this process and do not establish cold disk-cache state or a speedup claim.
