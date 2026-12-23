param(
    [Parameter(Mandatory)][ValidatePattern('^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-fA-F]{40}$')][string]$SourceCommit,
    [Parameter(Mandatory)][string]$SdkArchive,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$SdkSha256,
    [Parameter(Mandatory)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../../.github/scripts/signing-package.ps1"
Assert-ArchiveDigest -Zip $SdkArchive -ExpectedDigest $SdkSha256
if (Test-Path -LiteralPath $OutputDirectory) {
    throw "Output directory already exists: $OutputDirectory"
}

$work = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$sdk = Join-Path $work sdk
Expand-Archive -LiteralPath $SdkArchive -DestinationPath $sdk
foreach ($file in 'bin/ffssw.dll', 'lib/ffssw.lib', 'include/libffssw.h', 'include/libffssw.hpp',
        'share/libffssw/LICENSE', 'share/libffssw/NOTICE', 'share/libffssw/README.md') {
    if (!(Test-Path -LiteralPath (Join-Path $sdk $file) -PathType Leaf)) {
        throw "SDK payload is missing $file"
    }
}
$dll = Get-Item -LiteralPath (Join-Path $sdk bin/ffssw.dll)
if ($dll.VersionInfo.FileVersion -cne $Version) {
    throw "SDK file version $($dll.VersionInfo.FileVersion) differs from release version $Version"
}
$pe = [IO.BinaryReader]::new($dll.OpenRead())
try {
    if ($pe.ReadUInt16() -ne 0x5a4d) { throw 'SDK DLL has an invalid DOS header' }
    $pe.BaseStream.Position = 0x3c
    $pe.BaseStream.Position = $pe.ReadUInt32()
    if ($pe.ReadUInt32() -ne 0x4550 -or $pe.ReadUInt16() -ne 0x8664) {
        throw 'SDK DLL is not Windows x64'
    }
} finally {
    $pe.Dispose()
}

Copy-Item -LiteralPath "$PSScriptRoot/libffssw.nuspec", "$PSScriptRoot/libffssw.targets" -Destination $work
$licenses = (New-Item -ItemType Directory -Path (Join-Path $work licenses)).FullName
Copy-Item -LiteralPath "$sdk/share/libffssw/LICENSE" -Destination "$licenses/LICENSE.txt"
Copy-Item -LiteralPath "$sdk/share/libffssw/NOTICE" -Destination "$licenses/NOTICE.txt"
$feed = (New-Item -ItemType Directory -Path (Join-Path $work feed)).FullName
$savedCliHome = $env:DOTNET_CLI_HOME
Push-Location -LiteralPath $work
try {
    $env:DOTNET_CLI_HOME = Join-Path $work dotnet
    & dotnet pack libffssw.nuspec "--property:version=$Version" "--property:commit=$SourceCommit" --output $feed
    if ($LASTEXITCODE) { throw "NuGet pack failed with exit code $LASTEXITCODE" }
} finally {
    $env:DOTNET_CLI_HOME = $savedCliHome
    Pop-Location
}
