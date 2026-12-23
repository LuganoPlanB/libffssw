param(
    [Parameter(Mandatory)][ValidatePattern('^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')][string]$Version,
    [Parameter(Mandatory)][string]$SourceArchive,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-fA-F]{128}$')][string]$SourceSha512,
    [Parameter(Mandatory)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$SourceArchive = (Get-Item -LiteralPath $SourceArchive).FullName
$SourceSha512 = $SourceSha512.ToLowerInvariant()
if ((Get-FileHash -LiteralPath $SourceArchive -Algorithm SHA512).Hash -ine $SourceSha512) {
    throw 'libffssw source SHA-512 mismatch'
}
if (Test-Path -LiteralPath $OutputDirectory) {
    throw "Output directory already exists: $OutputDirectory"
}

$port = New-Item -ItemType Directory -Path (Join-Path $OutputDirectory libffssw)
Copy-Item -LiteralPath $SourceArchive -Destination (Join-Path $port.FullName 'source.tar.gz')
foreach ($file in 'portfile.cmake', 'vcpkg.json') {
    $template = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot "$file.in")
    $template.Replace('@VERSION@', $Version).Replace('@SOURCE_SHA512@', $SourceSha512) |
        Set-Content -Encoding ascii -LiteralPath (Join-Path $port.FullName $file)
}
