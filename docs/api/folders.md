# Folder searches and command-line output {#folder_guide}

On Windows, give @ref ffssw_open_folder a readable, absolute path on a local drive.
You can use paths longer than MAX_PATH within Windows limits. The root must
contain fewer than 32,767 UTF-16 code units. Relative paths, UNC paths, device
paths and mapped network drives are invalid.

The Windows scan runs under your account. It rejects a reparse point at the
root and lists reparse points below it without following them. A rename,
deletion or replacement during the scan can change what you see. Don't rely
on a live traversal to enforce a security boundary.

## What counts as a match?

The library looks for a literal substring in the last component of each path.
It searches file and folder names, including extensions. It doesn't search
file contents or normalize Unicode. The extended query API also supports
wildcards and an optional bounded regex subset described in @ref mainpage.
Results follow unsigned UTF-16 name order. The entry ID breaks ties.

IDs belong to a single snapshot. Use the query that returned an ID to copy
its path. A folder index stays unchanged until you scan again.

## Use the command-line example

This example and its exit codes apply to Windows. Linux commands appear in
@ref mainpage.

~~~{.powershell}
.\out\build\debug\Debug\ffssw_find.exe "C:\Users\me\Documents" ".txt"
.\out\build\debug\Debug\ffssw_find.exe "C:\My Files" "" > paths.txt
~~~

The first command matches `.txt` anywhere in a name, including `draft.txt.bak`.
The second lists every entry below the root. The example uses case-sensitive
matching and writes one relative path per line to standard output. It writes
UTF-16 to a console and UTF-8 without a byte order mark when redirected.
Diagnostics go to standard error.

| Exit code | Meaning |
| --- | --- |
| 0 | Search complete, even if nothing matched. |
| 1 | Invalid root or a failure while scanning, querying, allocating memory or writing output. This includes paths that cannot be encoded as UTF-8. |
| 2 | Wrong number of arguments. |
| 3 | The scan missed part of the tree. You can use the results it returned. |

The skipped count includes omitted entries, skipped subtrees and interrupted
directory listings. A single skipped directory may hide many files. Access
failures, reparse points and concurrent deletions can all contribute.

## Linux folder paths and names

Linux accepts absolute or relative paths, resolving relative paths from the
caller's current directory without changing it. Every root component must be
free of symlinks. Descendant symlinks, FIFOs and devices are indexed as leaves
without being followed or opened. Visible child mounts are traversed subject
to identity and ancestor-cycle checks. Unsafe boundaries may be skipped.
Paths may exceed the Windows limit subject to allocation and filesystem limits.

Decode valid UTF-8 to UTF-16. Represent each undecodable byte 80–FF by an
isolated DC80–DCFF unit. For example, bytes `62 61 64 ff` become
`0062 0061 0064 dcff`. Valid surrogate pairs take precedence during encoding.
Other unpaired units, NUL and noncanonical escaped aliases are invalid.
Apply the same reversible encoding to roots, terms, extensions and copied
names. Never replace invalid bytes or normalize names.

Linux paths use `/`. Backslash is ordinary data. Exact matching compares
UTF-16 units and ignore-case folds ASCII only. Composed and decomposed names
remain distinct. Results follow unsigned UTF-16 basename order with entry ID
tie breaks, including for path queries. The synthetic root is excluded.
Copy buffer sizes include the final NUL and input lengths exclude it.

A folder is a static snapshot. Refresh, rebuild and shutdown return
@ref FFSSW_UNSUPPORTED. Linux checkpoint also returns that status for a
static index. Open a live descriptor root for updates and recovery.
@ref FFSSW_PARTIAL transfers an owned usable index and a skipped count.
That count measures omitted entries, subtrees or listings, not missing files.
Concurrent edits can change the observed tree. The snapshot is immutable once
published, but acquisition is not an atomic filesystem view.
