param(
    [Parameter(Mandatory)][string]$VcpkgRoot,
    [Parameter(Mandatory)][string]$InstalledDirectory,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$WorkDirectory
)

$ErrorActionPreference = 'Stop'
$InstalledDirectory = (Get-Item -LiteralPath $InstalledDirectory).FullName
$toolchain = Join-Path (Get-Item -LiteralPath $VcpkgRoot).FullName scripts/buildsystems/vcpkg.cmake
if (Test-Path -LiteralPath $WorkDirectory) {
    throw "Test directory already exists: $WorkDirectory"
}
$work = (New-Item -ItemType Directory -Path $WorkDirectory).FullName
$triplet = Join-Path $InstalledDirectory x64-windows
Copy-Item -Recurse -LiteralPath (Join-Path $triplet share/libffssw/examples) -Destination (Join-Path $work src)
$fixture = (New-Item -ItemType Directory -Path (Join-Path $work fixture)).FullName
Set-Content -LiteralPath (Join-Path $fixture needle.txt) -Value 'fixture'

foreach ($config in 'Debug', 'Release') {
    $build = Join-Path $work $config
    & cmake -S "$work/src" -B $build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$toolchain" `
        -DVCPKG_MANIFEST_MODE=OFF "-DVCPKG_INSTALLED_DIR=$InstalledDirectory" -DVCPKG_TARGET_TRIPLET=x64-windows
    if ($LASTEXITCODE) { throw "$config consumer configure failed" }
    & cmake --build $build --config $config
    if ($LASTEXITCODE) { throw "$config consumer build failed" }

    $bin = Join-Path $build $config
    $stagedRuntime = if ($config -eq 'Debug') { 'debug/bin/ffssw.dll' } else { 'bin/ffssw.dll' }
    $expectedHash = (Get-FileHash -LiteralPath (Join-Path $triplet $stagedRuntime)).Hash
    if ((Get-FileHash -LiteralPath (Join-Path $bin ffssw.dll)).Hash -ne $expectedHash) {
        throw "$config consumer received the wrong DLL"
    }
    $versionOutput = & "$bin/consumer_c.exe"
    if ($LASTEXITCODE -or $versionOutput -notmatch "^libffssw $([regex]::Escape($Version)) \(ABI \d+\)$") {
        throw "$config C consumer returned an unexpected version: $versionOutput"
    }
    & "$bin/consumer_cpp.exe" $fixture
    if ($LASTEXITCODE) { throw "$config C++ consumer failed" }
    $matchesOutput = & "$bin/search_cpp23.exe" $fixture needle
    if ($LASTEXITCODE -or $matchesOutput -cne 'needle.txt') {
        throw "$config C++23 consumer returned unexpected search output: $matchesOutput"
    }
    Write-Output "vcpkg_consumer $config PASS ($versionOutput)"
}
