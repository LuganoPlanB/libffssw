# Search a folder {#mainpage}

<div class="intro">
<div class="kicker">LINUX + WINDOWS &nbsp; / &nbsp; C ABI 2</div>
<div class="headline">Find files by name</div>
<div>Scan a folder once, then search the names in memory. You can run several queries at the same time with your usual permissions.</div>
</div>

## Linux quick start

Use a 64-bit Linux host, CMake 3.25 or newer, Ninja, Python 3.8 or newer and a C++23
compiler with `std::expected` and `std::span` support. GCC 14.2 is exercised
by the native matrix. Run from the repository root. Choose a new writable
absolute TMPDIR under a secure parent outside the tree you want to search.
Cache tests require private ancestors without group/other write access, with
an exception for root-owned sticky directories. Install binutils (`nm` and
`readelf`) and `ldd` for package checks.

```sh
work="$(mktemp -d "${TMPDIR:-/tmp}/ffssw-quick-XXXXXX")"
launcher="$(command -v ccache || true)"
cmake -S . -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DBUILD_TESTING=ON -DCMAKE_C_COMPILER_LAUNCHER="$launcher" \
  -DCMAKE_CXX_COMPILER_LAUNCHER="$launcher"
cmake --build "$work/build"
ctest --test-dir "$work/build" --no-tests=error --output-on-failure
cmake --install "$work/build" --prefix "$work/sdk-original"
mv "$work/sdk-original" "$work/sdk"
cmake -S "$work/sdk/share/libffssw/examples/linux" -B "$work/client" -G Ninja \
  -DCMAKE_PREFIX_PATH="$work/sdk"
cmake --build "$work/client"
mkdir -p "$work/tree"
touch "$work/tree/needle.txt"
python3 -c 'import os,sys; open(os.fsencode(sys.argv[1])+b"/bad\xff", "wb").close()' "$work/tree"
"$work/client/ffssw_linux_search" "$work/tree" needle
"$work/client/ffssw_linux_search" "$work/tree"
```

The first query prints `PATH 006e006500650064006c0065002e007400780074`.
The second also prints `PATH 006200610064dcff`. Each four-digit group is a
UTF-16 code unit. This output retains escaped bytes without lossy conversion.
Opening status and skipped count go to stderr. Treat `FFSSW_PARTIAL` as a
usable owned index with incomplete coverage. Release it even if your application
rejects partial results. The example accepts an optional ASCII substring.
Its source in the installed SDK shows paging, copy-buffer growth and cleanup.

See [Linux SDK installation](https://github.com/LuganoPlanB/libffssw/blob/main/docs/linux-sdk.md) for Release and custom layouts,
@ref folder_guide for reversible names and @ref volume_guide for live roots.
The Windows CLI and language binding commands below use the Windows SDK.

## Try it from PowerShell

[Build the example](https://github.com/LuganoPlanB/libffssw/blob/main/docs/release.md)
and run it from the repository root. This command finds names containing `.h`
in the public include directory. You should see `libffssw.h`. On ARM64, use `release-arm64` in the path below.

~~~{.powershell}
.\out\build\release\Release\ffssw_find.exe "$PWD\include" ".h"
~~~

The example searches the name alone. It prints each matching path relative
to the folder you gave it. See @ref folder_guide for path rules and exit codes.

## Run the standalone search CLI

Build `ffssw_search` with C++23 and the Windows x64 SDK. Extract the entire
SDK ZIP, then use the [CLI sources from GitHub](https://github.com/LuganoPlanB/libffssw/tree/main/examples/cli).
You can copy just `CMakeLists.txt` and `search.cpp` into a separate directory.
The example below assumes those files are in `cli` and the extracted SDK is in
`sdk`.

~~~{.powershell}
cmake -S .\cli -B .\search-build -A x64 "-DCMAKE_PREFIX_PATH=$PWD\sdk"
cmake --build .\search-build --config Release
Copy-Item .\sdk\bin\ffssw.dll .\search-build\Release\
.\search-build\Release\ffssw_search.exe --folder . --files --extension txt --limit 20 notes
~~~

Put the SDK DLL beside the executable as shown, or add the SDK's `bin`
directory to your process's `PATH`. The library's source build also offers
the `ffssw_search` target with `-DFFSSW_BUILD_CLI=ON`.

The CLI searches the current folder by default. Give it a literal, case-sensitive
substring, or pass `--ignore-case` for ordinal case-insensitive matching. Use an
empty substring to list all entries. With `--path`, the substring applies to
relative paths instead of basenames. Choose `--files` or `--dirs` to filter by
kind, `--extension EXT` for the final extension without the dot, and `--limit N`
to stop after a positive number of results. Place `--` before a substring that
starts with a hyphen.

Use `--ntfs D:` in place of `--folder` to search a local NTFS volume. This
requires permission to read the volume. The CLI runs with the permissions
of the invoking process. A warning on standard error indicates partial
coverage.

Each result is a root-relative path on its own line. The CLI writes UTF-16 to a
Windows console and emits UTF-8 without a BOM, using LF line endings, when
standard output is redirected. A shell or downstream program can transcode
those bytes. Press Ctrl+C to cancel. A cancelled search may already have
streamed part of its output.

| Exit code | Meaning |
|-----------|---------|
| 0 | Search emitted at least one result, or help was displayed. |
| 1 | No match. |
| 2 | Invalid command line. |
| 3 | Source, search or output failure. |
| 130 | Cancelled. |

## Search from C

The [public header](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h)
defines two handles. An @ref ffssw_index holds a snapshot of the names.
An @ref ffssw_query keeps your place in the results.

1. Call @ref ffssw_open_folder. If it returns @ref FFSSW_PARTIAL, you can still search the index. Tell the user that some names may be missing.
2. Pass the index and a literal substring to @ref ffssw_query_create. Use @ref FFSSW_MATCH_IGNORE_CASE to ignore case. An empty string matches every entry. Use @ref ffssw_query_create_ex to combine terms with explicit AND or OR, add a kind or final extension filter, or match the root-relative path.
3. Call @ref ffssw_query_next until it returns @ref FFSSW_OK with zero IDs. Use @ref ffssw_name_copy for basenames or @ref ffssw_path_copy for relative paths.
4. Finish any calls in progress, then free the handles with @ref ffssw_query_release and @ref ffssw_index_release.

You can reuse the index for another search or release it as soon as you create
the query. The query keeps its snapshot alive either way.

Extended queries accept up to 32 terms, each at most 32,767 UTF-16 units.
Wildcard and regex patterns have a tighter 256-unit limit and a 32,767-unit
target limit. These limits apply on both platforms. A nonempty term list
needs a valid term array. Unknown flags, contradictory kind filters and
invalid reversible Linux inputs return INVALID_ARGUMENT. Buffer-too-small
copy calls report the required size without changing the destination.

## Use scoped handles from C++23

Include `<libffssw.hpp>` and link to the same `libffssw::ffssw` target used by
C clients. The wrapper's move-only index and query release their handles when
they go out of scope. Finish all calls on a handle before moving or destroying
its owner. A query keeps its own snapshot alive after the index goes away.

Fallible calls return `std::expected` with the original `ffssw_status` on
error. An incomplete scan still returns an index. Check `opening().status`
and `opening().skipped` for coverage. A successful refresh or rebuild reports
`ffssw::coverage::complete` or `ffssw::coverage::partial`.

To cancel a scan or update, create an `ffssw::update`, pass its token to the
synchronous call and request a stop from the controlling thread. Allocating the
stop state can return @ref FFSSW_OUT_OF_MEMORY. A query has its own permanent
cancellation through `cancel()`. For a live index, `shutdown()` stops updates
and waits for the current writer. Let all calls finish before releasing the
index.

Read into a nonempty ID array with `query::next_page()`. Check the expected
result before inspecting the page. A successful empty page means the query
is exhausted. The ID view borrows your array. Consume it before the next
read into that array, and discard the array contents if a read fails.

`query::path()` and `query::name()` use a caller-owned vector of UTF-16 code
units that grows on demand. They return a view without the terminator.
Consume the view before reusing or changing the vector, or copy it to keep
the text. A failure to grow the vector returns @ref FFSSW_OUT_OF_MEMORY.

The installed Windows `share/libffssw/examples` project includes a standalone
`search_cpp23` example. Configure it with the installed SDK directory as
`CMAKE_PREFIX_PATH`, build it with C++23, and put the SDK's `bin` directory
on the runtime path. Run `search_cpp23.exe <absolute folder> <substring>`
to write matching relative paths as UTF-8.

## Search from Python with ctypes

Use the [Python source](https://github.com/LuganoPlanB/libffssw/blob/main/examples/python/search.py)
with x64 Python 3.8 or later and the extracted Windows x64 SDK. The first
argument names the SDK directory that contains `bin/ffssw.dll`.

~~~{.powershell}
python .\search.py C:\sdk C:\data needle
~~~

The script loads the DLL by absolute path. Its DLL search includes the SDK's
`bin` directory and the Windows system directory. It passes lengths in UTF-16
code units and writes matching basenames as UTF-8. An empty result exits
successfully. A native error prints the operation, status name and code to
standard error. The script releases the query and index before exiting, even
when a native call fails.

## Search from Rust

Use Developer PowerShell for Visual Studio and a Windows x64 MSVC Rust
toolchain (Rust 1.79 or later) to compile the
[Rust source](https://github.com/LuganoPlanB/libffssw/blob/main/examples/rust/search.rs).
Point the linker to the extracted SDK's `lib` directory and add its `bin`
directory to the DLL search path for the current PowerShell session.

~~~{.powershell}
rustc --edition 2021 --target x86_64-pc-windows-msvc -L "native=C:\sdk\lib" -o search.exe search.rs
$env:PATH = "C:\sdk\bin;$env:PATH"
.\search.exe C:\data needle
~~~

The program writes UTF-8 basenames and prints native failures to standard
error. Rust drops each handle when its owner goes out of scope. The query
keeps its snapshot after the index is dropped.

## Search from C# with P/Invoke

Use the x64 .NET 10 SDK to run the
[C# project](https://github.com/LuganoPlanB/libffssw/tree/main/examples/dotnet).
Pass the extracted x64 libffssw SDK directory as the first argument.

~~~{.powershell}
dotnet run --project .\Search.csproj -- C:\sdk C:\data needle
~~~

The program loads `bin/ffssw.dll` by absolute path, writes UTF-8 basenames,
and reports native failures on standard error. P/Invoke passes the UTF-16
strings and pointer-sized lengths to the C ABI. `SafeHandle` releases the
query and index when their scopes end.

## Search with wildcards

Set `FFSSW_QUERY_WILDCARD` in the options passed to @ref ffssw_query_create_ex.
Each term matches the entire basename or root-relative path. `*` matches
zero or more UTF-16 code units and `?` matches one. Neither crosses a path
separator. Windows path mode accepts either slash direction. Linux recognizes
only `/` and keeps backslash as data. Use a
backtick before `*`, `?` or a backtick to match it literally.

An empty pattern matches only empty text. An empty term list permits any text.
Case-sensitive matching compares UTF-16 code units. Ignore-case mode uses
Windows ordinal comparison on each code unit or ASCII-only folding on Linux.
A supplementary character needs two `?` tokens. Matching does not normalize Unicode.

The query compiles each pattern once. A pattern may contain up to 256 UTF-16
code units. Embedded NUL, an invalid escape or a longer pattern returns
@ref FFSSW_INVALID_ARGUMENT at creation. Matching takes at most the pattern
length times the target length in steps, with no backtracking. A target longer
than 32,767 UTF-16 code units returns @ref FFSSW_INVALID_ARGUMENT from
@ref ffssw_query_next with zero results. Cancellation is checked during matching.

## Search with regular expressions

Regular expressions are enabled at build time with the CMake option
`FFSSW_ENABLE_REGEX`. The default build returns @ref FFSSW_UNSUPPORTED for
`FFSSW_QUERY_REGEX`. To build and test an enabled Windows x64 Release SDK in
a separate directory, run these commands from the repository root.

~~~{.powershell}
cmake --preset release -B out/build/release-regex -DFFSSW_ENABLE_REGEX=ON
cmake --build out/build/release-regex --config Release
ctest --test-dir out/build/release-regex -C Release --output-on-failure --no-tests=error
~~~

Set `FFSSW_QUERY_REGEX` in the options passed to @ref ffssw_query_create_ex.
Each term matches a substring. `^` at the start and `$` at the end anchor that
edge of the match. `.` matches any one UTF-16 code unit, including a path
separator. `?`, `*` and `+` repeat the preceding atom zero or one, zero or more,
and one or more times, respectively. A backslash escapes any of
`\ . ^ $ ? * + ( ) [ ] { } |`. In a full-path regex, use `\\` to match a
Windows path separator. On Linux, use `/` for the separator. An empty regex
matches at any position.

The subset accepts sequences of atoms. Grouping, alternation, character
classes, counted repetitions, stacked quantifiers, shorthand classes,
lookaround and backreferences return @ref FFSSW_INVALID_ARGUMENT. Wildcard
and regex flags are mutually exclusive. Regex uses the same case rules as
wildcards and the same limits of 256 UTF-16 units per pattern and 32,767 per
target. Compilation takes a single pass through the pattern. Evaluation uses
one state per atom, checks cancellation for every target code unit, and
never backtracks. The engine is part of the library, with no external dependency.

## API reference

| What do you want to do? | Reference |
| --- | --- |
| Scan a folder | @ref folder |
| Read results or cancel a search | @ref search |
| Manage handles and callbacks | @ref handles |
| Check return codes and ABI compatibility | @ref status |
| Keep a volume index up to date | @ref volume |
| Save an index or restore it at startup | @ref cache |

For live updates and their reconciliation costs, read @ref volume_guide
before opening a volume.
See @ref source_contract for adapter capabilities and snapshot ownership.

## How the example reads paths

The [C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c)
reads two IDs at a time. For each ID, the first call to @ref ffssw_path_copy
measures the path and the second copies it. The buffer size includes the final
NUL. Leave that NUL out when you pass a string length to the library.

@snippet find.c search

## Read index statistics and copy a basename from C

Read statistics while the index is live. Each call reports the generation
published at the time of the call. A query keeps the generation it pinned
when you created it.

~~~{.c}
ffssw_stats stats = {0};
stats.size = sizeof(stats);
ffssw_status status = ffssw_get_stats(index, &stats);
if (status == FFSSW_OK) {
    printf("Generation %llu has %llu searchable entries\n",
           (unsigned long long)stats.generation, (unsigned long long)stats.entries);
}
~~~

For an ID returned by a live query, measure the basename and allocate room
for the UTF-16 units including the final NUL.

~~~{.c}
size_t required = 0;
if (ffssw_name_copy(query, id, NULL, 0, &required) == FFSSW_BUFFER_TOO_SMALL &&
    required <= SIZE_MAX / sizeof(uint16_t)) {
    uint16_t *name = malloc(required * sizeof(*name));
    if (name != NULL) {
        if (ffssw_name_copy(query, id, name, required, &required) == FFSSW_OK) {
            /* Use the NUL-terminated basename. */
        }
        free(name);
    }
}
~~~
