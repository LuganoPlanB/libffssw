# Build and use libffssw on Windows

## Use the SDK

Download the [SDK for Windows x64 or ARM64](https://github.com/LuganoPlanB/libffssw/releases/latest)
and compare its SHA-256 hash with the entry in `SHA256SUMS.txt`. Extract
the whole archive so CMake can find the header, import library and DLL.
Install the Microsoft Visual C++ v14 runtime for your target architecture. Windows supplies the system
libraries and Universal CRT.

Set `CMAKE_PREFIX_PATH` to the extracted directory. In your CMake project,
replace `my_app` with the target that calls the library.

```cmake
find_package(libffssw CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE libffssw::ffssw)
```

Include [libffssw.h](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h)
and put `bin/ffssw.dll` beside your executable or on its DLL search path.
Keep Debug and Release runtimes separate. The package uses C ABI 1.
The [export list](https://github.com/LuganoPlanB/libffssw/blob/main/docs/abi-exports.txt)
shows the functions you can call.

## Build from source

Install Visual Studio with the C++ tools for your architecture and a Windows SDK.
Microsoft added [support for the required C++23 library features](https://learn.microsoft.com/en-us/cpp/overview/visual-cpp-language-conformance)
in Visual Studio 2022 17.3. Use CMake 3.25 or later for VS 2022 and 4.2 or
later for VS 2026. CMake selects the installed Visual Studio generator and
[checks the compiler](https://github.com/LuganoPlanB/libffssw/blob/main/src/build_probe.cpp)
without imposing an upper version limit.

Open Developer PowerShell in the repository root. To match a tagged
release, check out that tag and append its numeric version to the configure
command, for example `-DFFSSW_VERSION=0.1.0`. Development builds default to
`0.1.0`. The value appears in the DLL resource, CMake package metadata and
`ffssw_get_version()`.

The test presets require Python 3.8 or later and two reference SDKs. Acquire
the pinned ABI 1 SDK and the latest stable SDK before running the tests.
The first command uses `curl` from your PATH. Both downloads come from GitHub.
The tests use the downloaded archives offline.

```powershell
cmake "-DFLOOR_DIR=out/github/v0.2.1" "-DPLATFORM=x64" -P tests/abi/floor_sdk.cmake
python tests/abi/acquire_stable.py --arch x64
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure --no-tests=error
.\out\build\release\Release\ffssw_find.exe "$PWD\include" ".h"
```

The example above builds for x64. Choose the same preset for all three commands.

| Target | Debug | Release |
| --- | --- | --- |
| Windows x64 | `debug` | `release` |
| Windows ARM64 | `debug-arm64` | `release-arm64` |

For ARM64, install the ARM64 C++ tools, use `arm64` in both SDK acquisition
commands and run the tests on an ARM64 machine.
The build directory follows the preset name. To choose a particular IDE,
add `-G "Visual Studio 17 2022"` or `-G "Visual Studio 18 2026"` when you
configure a fresh build directory. Use `-T v143` to select the VS 2022
toolset if you have it installed in a newer IDE.

See the
[folder guide](https://plan-b.foundation/libffssw/folder_guide.html)
for search options, path limits, exit codes and partial results.

## Test an installed copy

The [C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/package/version.c)
checks the ABI version, compares the DLL version with the package metadata and
uses the status name to report a failed call. The
[C++ example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/package/search.cpp)
checks the index statistics and releases the index before it reads the basename.
It expects a folder containing only `needle.txt`. For ARM64, install from `out/build/release-arm64`
and configure the consumer with `-A ARM64`. Use a separate staging directory
and consumer build directory for each architecture.

```powershell
cmake --install out/build/release --config Release --prefix out/stage
cmake -S out/stage/share/libffssw/examples -B out/consumer -A x64 -DCMAKE_PREFIX_PATH="$PWD/out/stage"
cmake --build out/consumer --config Release
$env:PATH="$PWD/out/stage/bin;$env:PATH"
.\out\consumer\Release\consumer_c.exe
$fixture=Join-Path $env:TEMP ("ffssw-example-"+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture -ErrorAction Stop | Out-Null
try {
    Set-Content -LiteralPath (Join-Path $fixture 'needle.txt') -Value 'example'
    .\out\consumer\Release\consumer_cpp.exe $fixture
} finally {
    Remove-Item -LiteralPath (Join-Path $fixture 'needle.txt')
    Remove-Item -LiteralPath $fixture
}
```

The [consumer test](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package_consumer.cmake)
moves the SDK before building the examples. The
[manifest test](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package_manifest.cmake)
checks the installed files against the
[package list](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package-files.txt).
Both create a temporary directory under `TEMP` or the CMake setting
`FFSSW_PACKAGE_TEST_ROOT`. They remove it on success and keep it for inspection
if a test fails.

Four [live NTFS tests](https://github.com/LuganoPlanB/libffssw/blob/main/docs/ntfs-tests.md)
need a disposable volume. Hosted builds skip them.

## Build the API site offline

Install Python 3 and Doxygen 1.17.0. With both on your PATH, run
`python docs/api/build.py` from the repository root and open
`out/docs/html/index.html`. The [builder](https://github.com/LuganoPlanB/libffssw/blob/main/docs/api/build.py)
checks the public functions, navigation, footer and local links.
The design uses the [Lugano Plan B palette](https://plan-b.foundation/branding/)
and [white logo](https://plan-b.foundation/branding/assets/logos/lugano_planb_2026_logo_wide_white.svg).

## How releases work

The [release workflow](https://github.com/LuganoPlanB/libffssw/blob/main/.github/workflows/release.yml)
started at v0.1.0. On subsequent pushes to `main`,
[ietf-tools/semver-action](https://github.com/ietf-tools/semver-action)
reads conventional commits since the latest version tag. Breaking changes
raise the major version, features the minor version and fixes the patch
version. Documentation changes alone don't trigger a release. The C ABI
has its own version number.

[Windows CI](https://github.com/LuganoPlanB/libffssw/blob/main/.github/workflows/windows.yml)
runs Debug and Release tests on native x64 and ARM64 runners for every pull
request and release build. Both use the current default MSVC toolset on
`windows-latest` and `windows-11-arm`. Only Release binaries ship.
The compiler optimizes for speed with `/O2` and across translation units with
`/GL` and `/LTCG`. The linker removes unused code and folds identical functions.

Each release includes two SDK ZIPs and a SHA-256 checksum file. Extract
`bin/ffssw.dll` from the ZIP for your architecture. GitHub provides
the matching source archive at the tag. See the
[benchmark guide](https://github.com/LuganoPlanB/libffssw/blob/main/docs/performance.md)
for the machine, compiler settings and limits of the published measurements.
