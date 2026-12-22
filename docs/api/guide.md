# Search a folder {#mainpage}

<div class="intro">
<div class="kicker">WINDOWS X64 &nbsp; / &nbsp; C API</div>
<div class="headline">From folder to results</div>
<div>Scan a directory once. Run as many literal searches as you like against the same snapshot. Ordinary folder searches run with your own permissions.</div>
</div>

## Start with two handles

The [public header](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h) defines two opaque handles. An @ref ffssw_index holds the searchable snapshot. An @ref ffssw_query holds your place in the results.
Once you create the query, you can release the index or keep it for another search.

1. **Scan** with @ref ffssw_open_folder. Both @ref FFSSW_OK and @ref FFSSW_PARTIAL give you an owned index. Report the skipped count if coverage is incomplete.
2. **Search** with @ref ffssw_query_create. The term matches part of a file or directory name. Use @ref FFSSW_MATCH_IGNORE_CASE for ordinal case-insensitive matching. An empty term lists all entries.
3. **Page** with @ref ffssw_query_next until success returns zero IDs. Copy a relative path with @ref ffssw_path_copy only when you need it.
4. **Release** with @ref ffssw_query_release and @ref ffssw_index_release. Finish concurrent calls first.

## Choose a reference

| Task | Reference |
| --- | --- |
| Scan an ordinary directory | @ref folder |
| Match names, read pages or cancel | @ref search |
| Manage ownership and callbacks | @ref handles |
| Interpret return codes and check compatibility | @ref status |
| Refresh an NTFS snapshot | @ref volume |
| Save or restore private state | @ref cache |

## Try the C example

Build the Release preset, then run this command from the repository root.
The example searches the public headers and prints relative paths.

~~~{.powershell}
.\out\build\release\Release\ffssw_find.exe "$PWD\include" ".h"
~~~

The following code comes from the compiled [C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c). The first path call measures
the buffer in UTF-16 units **including** the terminator. Input lengths **exclude** it.

@snippet find.c search

## When you need volume updates

Use @ref ffssw_open_volume only for a trusted local NTFS volume with an active USN
journal and suitable access. Keep the results private. Volume metadata may reveal
names that ordinary folder scans cannot see.

Call @ref ffssw_refresh after ingestion and whenever you need to catch up. If it
returns @ref FFSSW_REBUILD_REQUIRED, call @ref ffssw_rebuild. Check both the state
and skipped count with @ref ffssw_get_generation. A fresh snapshot may still have
gaps. Create a new query to see newly published results.

Save a fresh generation explicitly with @ref ffssw_checkpoint in a private location.
On restart, @ref ffssw_restore_volume can fall back to a full inventory.
Use @ref ffssw_shutdown to stop updates before releasing the index.
