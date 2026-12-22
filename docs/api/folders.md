# Folder searches and command-line output {#folder_guide}

Give @ref ffssw_open_folder a readable, absolute path on a local drive.
You can use paths longer than MAX_PATH within Windows limits. The root must
contain fewer than 32,767 UTF-16 code units. Relative paths, UNC paths, device
paths and mapped network drives are invalid.

The scan runs under your Windows account. It rejects a reparse point at the
root and lists reparse points below it without following them. A rename,
deletion or replacement during the scan can change what you see. Don't rely
on a live traversal to enforce a security boundary.

## What counts as a match?

The library looks for a literal substring in the last component of each path.
It searches file and folder names, including extensions. It doesn't search
file contents, interpret regular expressions or normalize Unicode.
Results follow unsigned UTF-16 name order. The entry ID breaks ties.

IDs belong to a single snapshot. Use the query that returned an ID to copy
its path. A folder index stays unchanged until you scan again.

## Use the command-line example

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
