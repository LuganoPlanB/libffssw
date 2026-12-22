# libwinsearch

Copyright (C) 2026-2027 Denis Roio, Plan-B foundation

Licensed under GPL-3.0-or-later. Distribution packaging and the full license
manifest are planned separately.

A Windows x64 C++23 DLL with a C interface for literal filename searches.
Requires Visual Studio 2022 with the C++ toolchain and CMake 3.25 or newer.
From a developer PowerShell in this directory:

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure --no-tests=error
.\out\build\debug\Debug\winsearch_find.exe "C:\Users\me\Documents" ".txt"
.\out\build\debug\Debug\winsearch_find.exe "C:\My Files" "" > paths.txt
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

See `include/libwinsearch.h` for ownership, explicit UTF-16 lengths, cancellation
and concurrency rules. Snapshots and IDs belong to one generation; queries pin
their snapshot even after the index handle is released. The current directory
provider does not watch for subsequent filesystem changes.
