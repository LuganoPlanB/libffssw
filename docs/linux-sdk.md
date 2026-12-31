# Linux SDK installation

Configure a native Linux build, build `ffssw`, then install into a private prefix:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build --target ffssw
cmake --install build --prefix /path/to/sdk
```

The prefix can be moved. Consumers use `find_package(libffssw CONFIG REQUIRED)`
and link `libffssw::ffssw`, setting `CMAKE_PREFIX_PATH` to the moved prefix.
Only the shared target is exported. Its implementation libraries remain private.
The ELF SONAME is `libffssw.so.2`, independent of the package version.
Relative `CMAKE_INSTALL_LIBDIR`, `CMAKE_INSTALL_INCLUDEDIR` and
`CMAKE_INSTALL_DATADIR` customize the layout. The installed
`share/libffssw/linux-installed-files.txt` (under the selected data directory)
records that layout, separately from the Windows distribution.
For a custom library directory, set `libffssw_DIR` to
`<moved-prefix>/<libdir>/cmake/libffssw` if CMake cannot discover the config
through `CMAKE_PREFIX_PATH`.

Installed libraries omit DWARF debug information to avoid distributing absolute
producer paths. Build-tree libraries retain their debugging information.
Normal Debug and Release SDKs contain no source or build-tree paths. Instrumented
sanitizer libraries can retain source locations for runtime diagnostics. Their
package config and ELF must still contain no build-tree references. A client of
an instrumented library must link the corresponding sanitizer runtimes as well.
Use instrumented libraries for development.

The native `linux_package` test installs and moves the SDK, verifies its file
manifest, SONAME, documented public ABI exports, dependencies and absence of producer
paths, then builds and runs a separate CMake consumer. It repeats with custom
relative directories, a different package version and producer tests disabled.

## Native search example

The installed data directory contains `libffssw/examples/linux`, a standalone
C11 project. Build it against the moved SDK:

```sh
cmake -S /path/to/sdk/share/libffssw/examples/linux -B client -G Ninja \
  -DCMAKE_PREFIX_PATH=/path/to/sdk
cmake --build client
client/ffssw_linux_search /path/to/tree optional-ascii-substring
```

Omit the substring to list every indexed entry. Each `PATH` line contains four
hex digits per UTF-16 code unit. This representation preserves isolated DC80–DCFF
escape units for undecodable filename bytes. The example reports opening status
and skipped coverage on stderr. A partial scan still owns a usable index and
returns the accessible paths. It releases both index and query handles.

`linux_consumer` builds the installed C example and a separate C++23 fixture
using installed headers. It compares paths against a nested tree containing an
invalid UTF-8 byte and checks partial ownership, borrowed descriptors, live
refresh, checkpoint and restore. The test verifies the loaded library path,
then repeats against a Release producer with `BUILD_TESTING=OFF` and a custom
installation layout. That producer is hidden while the downstream clients build
and run.
