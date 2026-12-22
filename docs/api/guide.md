# Search a folder {#mainpage}

<div class="intro">
<div class="kicker">WINDOWS X64 + ARM64 &nbsp; / &nbsp; C API</div>
<div class="headline">Find files by name</div>
<div>Scan a folder once, then search the names in memory. You can run several queries at the same time with your usual Windows permissions.</div>
</div>

## Try it from PowerShell

[Build the example](https://github.com/LuganoPlanB/libffssw/blob/main/docs/release.md)
and run it from the repository root. This command finds names containing `.h`
in the public include directory. You should see `libffssw.h`. On ARM64, use `release-arm64` in the path below.

~~~{.powershell}
.\out\build\release\Release\ffssw_find.exe "$PWD\include" ".h"
~~~

The example searches the name alone. It prints each matching path relative
to the folder you gave it. See @ref folder_guide for path rules and exit codes.

## Search from C

The [public header](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h)
defines two handles. An @ref ffssw_index holds a snapshot of the names.
An @ref ffssw_query keeps your place in the results.

1. Call @ref ffssw_open_folder. If it returns @ref FFSSW_PARTIAL, you can still search the index. Tell the user that some names may be missing.
2. Pass the index and a literal substring to @ref ffssw_query_create. Use @ref FFSSW_MATCH_IGNORE_CASE to ignore case. An empty string matches every entry.
3. Call @ref ffssw_query_next until it returns @ref FFSSW_OK with zero IDs. Use @ref ffssw_path_copy for the paths you need.
4. Finish any calls in progress, then free the handles with @ref ffssw_query_release and @ref ffssw_index_release.

You can reuse the index for another search or release it as soon as you create
the query. The query keeps its snapshot alive either way.

## API reference

| What do you want to do? | Reference |
| --- | --- |
| Scan a folder | @ref folder |
| Read results or cancel a search | @ref search |
| Manage handles and callbacks | @ref handles |
| Check return codes and ABI compatibility | @ref status |
| Keep a volume index up to date | @ref volume |
| Save an index or restore it at startup | @ref cache |

If you need to pick up changes without scanning the whole tree again,
read @ref volume_guide before opening a volume.

## How the example reads paths

The [C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c)
reads two IDs at a time. For each ID, the first call to @ref ffssw_path_copy
measures the path and the second copies it. The buffer size includes the final
NUL. Leave that NUL out when you pass a string length to the library.

@snippet find.c search
