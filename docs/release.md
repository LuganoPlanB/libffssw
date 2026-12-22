# Windows x64 releases

C ABI version 1. Windows x64, MSVC 2022 and CMake 3.25+.
Copyright (C) 2026-2027 Denis Roio, Plan-B foundation.
Licensed GPL-3.0-or-later; see [LICENSE](https://github.com/LuganoPlanB/libffssw/blob/main/LICENSE) and [NOTICE](https://github.com/LuganoPlanB/libffssw/blob/main/NOTICE). Preserve matching complete source, build scripts and these
notices when preparing redistribution under the GPL.

## GitHub releases

The [release workflow](https://github.com/LuganoPlanB/libffssw/blob/main/.github/workflows/release.yml)
starts with v0.1.0. On later pushes to main,
[ietf-tools/semver-action](https://github.com/ietf-tools/semver-action)
calculates the next version from conventional commits since the last version tag.
Breaking changes bump the major version, features bump the minor version and
fixes bump the patch version. Documentation alone creates no new release.
The package version and C ABI version are independent.

Each [release](https://github.com/LuganoPlanB/libffssw/releases/latest)
includes ffssw.dll, the Windows x64 SDK ZIP and SHA256SUMS.txt. GitHub provides
the matching source archive at the tag. Run the tests on a designated NTFS
fixture separately. Hosted builds skip the four tests that require one.

## Build locally

From the repository root in a Developer PowerShell, use the commands below.
To reproduce a tagged package version, append `-DFFSSW_VERSION=0.1.0` to the
configure command, substituting the numeric version of that tag.

```powershell
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure --no-tests=error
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

The C client verifies ABI version/error handling. The C++ client demonstrates
opaque-handle ownership and query pinning and expects a folder with exactly one
entry. Consumers use `find_package(libffssw CONFIG REQUIRED)` and link
`libffssw::ffssw`; only [libffssw.h](https://github.com/LuganoPlanB/libffssw/blob/main/include/libffssw.h) is public. The package can move
as a whole; no source/build include paths or private static libraries are needed.
The DLL's dependencies are Windows system libraries, UCRT and the separately
installed Microsoft Visual C++ v14 x64 runtime. Put bin/ffssw.dll beside a
client or on its DLL search path. Do not mix Debug and Release runtimes.

See the installed [README](https://github.com/LuganoPlanB/libffssw/blob/main/README.md) and header for exact ABI ownership, UTF-16 lengths,
threading and cancellation rules. Buffers belong to callers; library handles
must use matching release calls. Queries retain immutable snapshots after index
release. Only cancel can race a query reader; join readers before releasing.
ABI exports are listed in [abi-exports.txt](https://github.com/LuganoPlanB/libffssw/blob/main/docs/abi-exports.txt); implementation symbols are private.

Folder scans run under caller credentials, list but never follow descendant
reparse points, and explicitly report incomplete coverage. They do not monitor
changes. NTFS mode is a separate trusted local operation requiring volume read
access and an existing journal; it never elevates or changes journal settings.
Names can exceed ordinary directory visibility. Do not share indexes or caches
across users. V2 USN records are supported; unsupported versions are explicit.
Refresh catches up to a captured fence, not continuous monitoring. Journal gaps
require rebuild. Checkpoints require a caller-private directory with restricted
ACLs, reject reparse ancestors, and validate structure and journal identity.
A corruption checksum does not authenticate hostile content.

Measured scope and reproducible benchmark commands are in [docs/performance.md](https://github.com/LuganoPlanB/libffssw/blob/main/docs/performance.md)
and [docs/measurements/](https://github.com/LuganoPlanB/libffssw/tree/main/docs/measurements/). The frozen seed-42 100K/1M corpora compare ordered IDs
before timings. Serial scalar queries remain production policy: parallelism,
typing reuse and AVX2 failed their end-to-end gates; trigrams remain an offline
opt-in benchmark experiment. Measurements are machine-specific warm/uncontrolled
cache observations, not cold-cache or universal latency guarantees. Cache restore has a combined 512 MiB budget for input and conservative
working storage. Literal basename
substring search excludes normalization, regex and content search. See [README](https://github.com/LuganoPlanB/libffssw/blob/main/README.md)
for ordering, partial results and path limits.

Validation runs [package_consumer](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package_consumer.cmake) after relocating a fresh staged prefix and
[package_manifest](https://github.com/LuganoPlanB/libffssw/blob/main/tests/package_manifest.cmake) against an exact installed-file allowlist. Tests use fresh
owned children under FFSSW_PACKAGE_TEST_ROOT (CMake cache path) or TEMP,
remove only those children on success, and retain failures for diagnosis.
Real-volume validation requires an explicitly designated disposable NTFS drive
and the manually launched read-only broker; see [docs/ntfs-tests.md](https://github.com/LuganoPlanB/libffssw/blob/main/docs/ntfs-tests.md). A skipped
live test does not establish support. Final machine details, file hashes and
current live evidence accompany the local RC audit outside the package.
