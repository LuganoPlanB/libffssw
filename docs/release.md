# Build and use libffssw

## Linux build and installed SDK

Follow the [Linux quick start](api/guide.md#linux-quick-start) to configure,
build, test, install, relocate and query a native SDK. The
[installation guide](linux-sdk.md) covers custom directories and the installed
manifest. Linux uses SONAME `libffssw.so.2` and exports the C ABI 2 symbols
listed in [the ABI manifest](abi-exports.txt).
Source builds and relocated consumers are covered by native tests. Distribution
release packaging and signing remain separate from this Linux source workflow.
The SDK and source commands after the handoff record describe Windows.

### Linux port review and Windows handoff

The Linux port was compared with baseline
`c8271502e2893b8bde842d04c6fdc31834892ef8`. It adds byte-preserving names,
descriptor-relative tree scanning, ext4 and Btrfs probes, live refresh with
gap recovery, private checkpoint storage, restart validation and a relocatable
SDK. These adapters share the existing catalogue, publication and query engine.
Folder scans remain static on both platforms. At the Linux port handoff,
the ABI had 20 operations, including explicit refresh, rebuild and recovery.
The inventory and change APIs were added to ABI 2 after that handoff.

ABI 2 changes `ffssw_open_volume` and `ffssw_restore_volume` together to take
`ffssw_root` by value. Recompile callers and foreign-function declarations.
Use `ffssw_root_directory_fd(fd)` on Linux with the full nonnegative descriptor
and `ffssw_root_drive_letter('D')` on Windows. The export names and unrelated
layouts and status values remain fixed. ABI 1 selector calls have no shim.
The older SDK fixtures check preserved layouts and exports but cannot prove
compatibility of the replaced selector signatures.
Unchanged export names can hide an incompatible by-value selector call.
The previous-client negative test is version-aware and avoids calling those
replaced signatures after observing an ABI mismatch.

| Area reviewed across the branch | Deferred Windows verification |
| --- | --- |
| `include/libffssw.h`, `include/libffssw.hpp`, `src/root.h` | Native C and C++ tagged-root passing, invalid platform/value rejection and migrated language clients on x64 and ARM64. |
| `src/abi_platform.h`, `src/abi_query.h`, `src/core/pattern.h` | Windows ordinal UTF-16 matching, backslash rendering, both wildcard separator spellings, regex limits, extension filters and unchanged short-buffer behavior. The default separator policy remains Windows-compatible. |
| `src/abi.cpp`, `src/windows/ntfs/inventory.cpp`, `src/cache/api.cpp` | NTFS cursor projection now passes through the platform seam. Verify volume serial, journal ID and next USN, root selection, journal gap handling and cancellation without changing token or checkpoint bytes. |
| `src/cache/boundary.h`, shared `src/cache/write.cpp` extracted from `src/cache/file.cpp` | Exception mapping and Windows write/flush/replace cleanup, checkpoint round trips, interrupted saves, private DACLs and NTFS replay. Shared codec and Windows token formats are preserved by design. |
| `CMakeLists.txt`, `CMakePresets.json`, `cmake/linux-sdk.cmake` | RC, MSVC options, Release IPO, Psapi, Advapi32, Windows providers, benchmarks, signing and SDK packaging stay in the Windows graph. Build Debug and Release with native MSVC x64 and ARM64, checking transitive cache links after the shared-library split. Existing Windows preset values remain unchanged. |
| `docs/abi-exports.txt`, `tests/abi/*`, `tests/abi_previous.cmake` and migrated callers | Confirm ABI 2 and the manifest's exact exports in PE binaries, unchanged unrelated layout checks, intentional ABI 1 to 2 test handling and package/runtime version agreement. |

Run the later Windows pass independently on both architectures. Include folder
and pattern regressions, live NTFS permissions and USN/rebuild/checkpoint cases,
installed SDK consumers, CLI and language examples, package manifests, installer
or vcpkg integration, machine types and the existing signing policy checks.
Linux execution supplies no Windows build or runtime evidence. Windows testing,
Wine, cross-compilation, workflow dispatch, unrelated Windows repairs and
changes to signing were excluded from this port. No Linux benchmark or
distribution release is claimed.

The native Linux matrix uses GCC 14.2 and Ninja with Debug/regex OFF,
Release/regex ON and Debug/regex ON with AddressSanitizer and
UndefinedBehaviorSanitizer. Before documentation changes, each local variant
registered 45 tests with 44 passed, zero failures and one skipped live Btrfs
test. The documented Debug quick start reproduced those counts and exercised
the moved SDK. It printed the expected normal and escaped-byte paths. The
documented lifecycle client observed cold, offline-edited and unchanged
recovery with `rebuilt=1`, `1` and `0`, respectively. Each query found the raw
FF-byte filename. Run the native gates again on the final candidate.

```sh
# B is a new absolute build path under a private writable task directory.
launcher="$(command -v ccache || true)"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON \
  -DCMAKE_C_COMPILER_LAUNCHER="$launcher" -DCMAKE_CXX_COMPILER_LAUNCHER="$launcher"
cmake --build "$B"
ctest --test-dir "$B" -N
ctest --test-dir "$B" --no-tests=error --output-on-failure
git diff --check
git diff --name-only c8271502e2893b8bde842d04c6fdc31834892ef8
```

`.github/workflows/linux.yml` records the same three configurations, relocated
SDK coverage and compares exports with the ABI manifest and across variants.
Local replay does not establish a hosted CI result. Native ext4 coverage does not establish
casefold-enabled coverage. Live Btrfs subvolume/snapshot checks require the
optional fixtures in the [source guide](api/sources.md#native-feature-coverage).
Deterministic probe-disabled, overflow, polling, differential and restart tests
remain required when live features are missing. Recovery validates the whole
accessible namespace and makes no constant-time or durable replay promise.
Inotify observations and polling traversals are not atomic filesystem views.
Process-interruption tests do not simulate power loss. Doxygen was unavailable
for the local documentation pass, so rendered-site validation remains open.
Independent whole-branch review and final clean native gates are required
after milestone acceptance and after any review correction.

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
Keep Debug and Release runtimes separate. Source builds from this branch use
C ABI 2. Check the ABI reported by a downloaded SDK separately. A published
download may predate this migration.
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

### Activate x64 Authenticode signing

Releases use the existing unsigned package flow until a repository
administrator sets `FFSSW_AUTHENTICODE` to `required`. This setting
requires signing for x64. ARM64 follows the existing unsigned package flow.

Before enabling it, create the `release-signing` GitHub environment.
Allow deployments from the `main` branch only, require independent
review and disable bypass of protection rules. Configure a dedicated
Azure Artifact Signing certificate profile and give the federated
application signing access to that profile. Bind the Azure OIDC credential
to the repository and the `release-signing` environment so pull requests
and other jobs cannot exchange their tokens for signing credentials.

Set the following variables in the protected environment.

| Variables | Values |
| --- | --- |
| `FFSSW_AZURE_CLIENT_ID`, `FFSSW_AZURE_TENANT_ID`, `FFSSW_AZURE_SUBSCRIPTION_ID` | Azure application, tenant and subscription IDs |
| `FFSSW_SIGNING_ENDPOINT`, `FFSSW_SIGNING_ACCOUNT`, `FFSSW_SIGNING_PROFILE` | Artifact Signing endpoint, account and certificate profile |
| `FFSSW_SIGNER_SUBJECT` | Exact signing certificate subject as returned by PowerShell, including all distinguished-name fields |

The protected job checks the unsigned DLL's SHA-256 digest before requesting
signing authority. It uses SHA-256 for the signature and the RFC 3161
timestamp. Windows Authenticode and SignTool check the signer, trusted
chain and timestamp both before making the SDK ZIP and after extracting
it. The publish job independently compares the downloaded x64 ZIP with
the digest from the sign job before creating `SHA256SUMS.txt`. A missing
identity, signature, timestamp or matching package blocks a required
release.

Run `ctest --preset release -R '^signing_(policy|package)$'` after building
to check the release policy and package failure cases locally. To exercise
the package test with a real temporary signature, provide the paths to
local OpenSSL and osslsigncode executables.

```powershell
pwsh -NoProfile -File tests/signing_package.ps1 -Dll out/build/release/Release/ffssw.dll -OpenSsl (Get-Command openssl).Source -OsslSignCode (Get-Command osslsigncode).Source
```

The offline test uses a temporary certificate, an isolated trust file and
a mocked timestamp.

### Stage a local vcpkg overlay

Use the release version, its corresponding source tarball and the SHA-512
digest recorded for that tarball. For a local rehearsal, create the tarball
from the approved full Git commit with
`git archive --format=tar.gz --prefix=libffssw/ --output=source.tar.gz COMMIT`
and record its SHA-512 with `Get-FileHash -Algorithm SHA512 source.tar.gz`.
The [overlay staging script](https://github.com/LuganoPlanB/libffssw/blob/main/packaging/vcpkg/Stage-Overlay.ps1)
compares that digest before copying the archive. The port verifies it again
before extraction. Keep the staged archive with the overlay when moving it.

```powershell
./packaging/vcpkg/Stage-Overlay.ps1 -Version $version -SourceArchive $archive -SourceSha512 $sha512 -OutputDirectory $overlay
```

In the consumer's manifest, add `libffssw` as a dependency. Run
`vcpkg install --triplet=x64-windows --overlay-ports="$overlay"` from that
manifest directory and configure the CMake project with the vcpkg toolchain. Link to
`libffssw::ffssw` after `find_package(libffssw CONFIG REQUIRED)`. The port
installs both Debug and Release DLLs and import libraries. It supports
the dynamic `x64-windows` triplet only and has no port dependencies.
You need MSVC with C++23 support, CMake 3.25 or newer and Ninja.
Release clients need the Microsoft Visual C++ x64 runtime. Debug clients
need the debug runtime supplied by the Visual Studio C++ tools.

To replay the CMake smoke test, use a fresh manifest directory with a
`vcpkg.json` containing `{"dependencies":["libffssw"]}` and a
`vcpkg-configuration.json` containing `{"default-registry":null}`.
Install with `--binarysource=clear`, then run this command from the source
root. Pass the absolute path to the vcpkg installation and the manifest's
`vcpkg_installed` directory. Choose a new work directory for the smoke test.

```powershell
pwsh -NoProfile -File tests/packaging/vcpkg_consumer.ps1 -VcpkgRoot $vcpkgRoot -InstalledDirectory $installed -Version $version -WorkDirectory $vcpkgTest
```

### Stage a local NuGet feed

Use the verified x64 Release SDK ZIP, its recorded SHA-256, the Git commit
used to build it and the same release version supplied to CMake and the
vcpkg overlay. When x64 signing is required, use the ZIP and digest from
the signing job. The staging script checks the ZIP digest and the DLL's
architecture and version before packing. It requires PowerShell 7 and
the .NET 10 SDK or newer.

```powershell
pwsh -NoProfile -File packaging/nuget/Stage-Package.ps1 -Version $version -SourceCommit $commit -SdkArchive $sdkZip -SdkSha256 $sdkSha256 -OutputDirectory $nugetStage
$feed = Join-Path $nugetStage feed
```

Add that directory as a local NuGet source and install `libffssw` at the
staged version into a native Visual C++ `packages.config` project. In a
hand-authored project, import
`packages\libffssw.VERSION\build\native\libffssw.targets` after
`Microsoft.Cpp.targets` using the project's restore path and package
version. The package supplies the headers and import library, copies the
Release DLL next to the executable and reports an error for platforms
other than x64. Running the program requires the Microsoft Visual C++ x64
runtime.

Run the smoke test from the source root with the 64-bit MSBuild executable
from Visual Studio 2022 and the v143 x64 C++ tools installed. If you have
several v143 versions, pass `-VCToolsVersion` to select a complete installation.
Use a fresh work directory. The test restores from the local feed with
isolated caches and verifies the SDK payload, x64 executable and rejection
of Win32 and a missing DLL.

```powershell
pwsh -NoProfile -File tests/packaging/nuget_consumer.ps1 -MSBuild $msbuild -Feed $feed -SdkArchive $sdkZip -Version $version -SourceCommit $commit -WorkDirectory $nugetTest
```

## Rehearse a Windows x64 release

Run the Debug and Release preset suites with
`-DFFSSW_REQUIRE_LANGUAGE_EXAMPLES=ON` at configure time. The
`abi_previous` checks that earlier ABI 1 clients reject the ABI 2 DLL before
incompatible calls. `abi_upgrade` preserves unrelated layouts and exports.
The `package_consumer` and `package_manifest` tests check the installed
SDK, `cli_installed` runs the standalone CLI, and `example_python`,
`example_rust` and `example_dotnet` compare the language clients with a C
client of the extracted SDK. Run `python docs/api/build.py` to check the
documented exports and local links. Run the
[disposable-volume suite](https://github.com/LuganoPlanB/libffssw/blob/main/docs/ntfs-tests.md)
separately on an authorized fixture with a working reader. A skipped live
test leaves its coverage outstanding until that run.

Stage a Release build in a new empty directory. This example uses `0.1.0`
as a rehearsal version. Pass the approved version when staging a release.

```powershell
$version = '0.1.0'
cmake --preset release "-DFFSSW_VERSION=$version" -DFFSSW_REQUIRE_LANGUAGE_EXAMPLES=ON
if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)" }
cmake --build --preset release
if ($LASTEXITCODE) { throw "Release build failed ($LASTEXITCODE)" }
ctest --preset release --output-on-failure --no-tests=error
if ($LASTEXITCODE) { throw "Release tests failed ($LASTEXITCODE)" }
$work = Join-Path (Resolve-Path out) ('release-rehearsal-' + [guid]::NewGuid())
New-Item -ItemType Directory $work | Out-Null
$stage = Join-Path $work stage
cmake --install out/build/release --config Release --prefix "$stage"
if ($LASTEXITCODE) { throw "SDK install failed ($LASTEXITCODE)" }
$dll = Get-Item -LiteralPath (Join-Path $stage bin/ffssw.dll)
if ($dll.VersionInfo.ProductVersion -ne $version) { throw 'DLL version mismatch' }
$zip = "libffssw-$version-windows-x64.zip"
Compress-Archive -Path "$stage/*" -DestinationPath (Join-Path $work $zip)
$hash = (Get-FileHash -LiteralPath (Join-Path $work $zip) -Algorithm SHA256).Hash
"$hash  $zip`n" | Set-Content -Encoding ascii -NoNewline (Join-Path $work SHA256SUMS.txt)
```

Compare the ZIP file entries with
[`tests/package-files.txt`](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package-files.txt)
after substituting `release` for `@config@`. Compare the extracted DLL's
exports against
[`docs/abi-exports.txt`](https://github.com/LuganoPlanB/libffssw/blob/main/docs/abi-exports.txt)
and its SHA-256 against the staged DLL. From `$work`, run
`sha256sum --check SHA256SUMS.txt` with GNU coreutils. Repeat in an empty
directory with a copy of the manifest and verify that the command fails on
the missing ZIP. Retain the source revision, exact commands, artifact
hashes and results with the rehearsal record. Production combines the x64
and ARM64 checksum rows before the same check.

Hosted native x64 CI for the exact release candidate is a separate acceptance
gate. Production needs an approved main revision and version, repository
release authority and both architecture assets. If signing is required, use
the settings in [Activate x64 Authenticode signing](#activate-x64-authenticode-signing). Rehearsals use local staging directories
and local package sources. Signing with the production identity, tagging,
publication and official package submissions require their own authorization.

### Move from an earlier ABI 1 SDK

ABI 2 breaks the live-root signatures. Check `ffssw_get_abi_version()` before
calling any other operation, then rebuild clients with matching headers.
Pass `ffssw_root_drive_letter('D')` on Windows or
`ffssw_root_directory_fd(fd)` on Linux to both `ffssw_open_volume()` and
`ffssw_restore_volume()`. The C++ wrapper takes `ffssw::drive_letter('D')`
or `ffssw::directory_fd(fd)`. There are no ABI 1 compatibility overloads.
NTFS checkpoint serialization retains its separate format version.

Earlier ABI 1 evolution added `ffssw_get_stats`,
`ffssw_get_version`, `ffssw_name_copy`, `ffssw_query_create_ex` and
`ffssw_status_string`. Existing clients can keep calling their current
entry points with the matching ABI 1 library. Compile against the current headers and deploy the matching
DLL before using the additions. Zero-initialize the statistics and query
options structures, then set their `size` fields to the size of the
structure before calling the functions. The legacy query still uses literal
matching. Enable wildcards per query. Regular expressions also need a DLL
built with `FFSSW_ENABLE_REGEX=ON`, and the engine supports a subset of regex
syntax. A checkpoint in an older format is rebuilt on restore. Check
`rebuilt` and the scan's coverage.

The API guide has
[usage instructions](https://plan-b.foundation/libffssw/) for the
[C example](https://github.com/LuganoPlanB/libffssw/blob/main/examples/find.c),
[C++23 SDK consumer](https://github.com/LuganoPlanB/libffssw/blob/main/examples/package/search_cpp23.cpp),
[CLI](https://github.com/LuganoPlanB/libffssw/tree/main/examples/cli),
[Python](https://github.com/LuganoPlanB/libffssw/tree/main/examples/python),
[Rust](https://github.com/LuganoPlanB/libffssw/tree/main/examples/rust)
and [C#](https://github.com/LuganoPlanB/libffssw/tree/main/examples/dotnet).

### Measured performance

On the synthetic Windows x64 NTFS fixture with 20,000 starting files, warm
visibility p95 for a one-file edit fell from 28.15 ms with a full rebuild
to 6.89 ms with journal refresh. At 10,000 edits, it went from 44.11 ms to
22.53 ms. The example's reusable result buffers reduced allocations from
390 to four in its 130-result control. A separate 1,600-file run measured
an 11.0% improvement in full-output median latency. Its full-output p95
change was within repeat noise.

The compact layout and alternate ingestion path traded memory for slower
query cases and were rejected. The renderer scratch trials also stayed
within timing noise. Parallel scans, typing reuse, the AVX2 filter and
trigram indexing remain experiments. The
[performance guide](https://github.com/LuganoPlanB/libffssw/blob/main/docs/performance.md)
gives the workloads, measured limits, raw results and replay commands.
These timings describe particular workloads on one machine.
