# libffssw

**The Fastest File System Search in the West**

Search file and folder names on Linux and Windows from C or C++. Scan a folder once,
then search the names in memory.
For a changing NTFS volume, you can refresh the index from the USN journal.
Linux live roots use directory descriptors and explicit refresh with inotify
hints or full tree reconciliation. Both platforms use C ABI 2.

[Build and query the Linux SDK](docs/api/guide.md#linux-quick-start).
See the [source capability table](docs/api/sources.md#source-capabilities)
and [Linux installation details](docs/linux-sdk.md).

[Download the Windows x64 or ARM64 SDK and checksums](https://github.com/LuganoPlanB/libffssw/releases/latest).
Each ZIP contains `bin/ffssw.dll`. Install the Microsoft Visual C++ v14 runtime
for your architecture.

- [Run your first search](https://plan-b.foundation/libffssw/) or [read the C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c).
- [Build from source, link the SDK or rehearse a release](https://github.com/LuganoPlanB/libffssw/blob/main/docs/release.md).
- [Run the NTFS tests](https://github.com/LuganoPlanB/libffssw/blob/main/docs/ntfs-tests.md).
- [See the benchmarks](https://github.com/LuganoPlanB/libffssw/blob/main/docs/performance.md).

## License

Copyright (C) 2026-2027 Denis Roio, Plan-B foundation

[GPL-3.0-or-later](https://github.com/LuganoPlanB/libffssw/blob/main/LICENSE) · [Notices](https://github.com/LuganoPlanB/libffssw/blob/main/NOTICE)
