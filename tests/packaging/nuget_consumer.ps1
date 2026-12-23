param(
    [Parameter(Mandatory)][string]$MSBuild,
    [Parameter(Mandatory)][string]$Feed,
    [Parameter(Mandatory)][string]$SdkArchive,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$SourceCommit,
    [Parameter(Mandatory)][string]$WorkDirectory,
    [string]$VCToolsVersion
)

$ErrorActionPreference = 'Stop'
$MSBuild = (Get-Item -LiteralPath $MSBuild).FullName
$Feed = (Get-Item -LiteralPath $Feed).FullName
if (Test-Path -LiteralPath $WorkDirectory) {
    throw "Test directory already exists: $WorkDirectory"
}
$work = (New-Item -ItemType Directory -Path $WorkDirectory).FullName
$package = Join-Path $Feed "libffssw.$Version.nupkg"
Expand-Archive -LiteralPath $SdkArchive -DestinationPath "$work/sdk"
[IO.Compression.ZipFile]::ExtractToDirectory($package, "$work/payload")
$spec = [xml](Get-Content -Raw -LiteralPath "$work/payload/libffssw.nuspec")
if ($spec.package.metadata.version -cne $Version -or
    $spec.package.metadata.repository.commit -cne $SourceCommit -or
    $spec.package.metadata.license.InnerText -cne 'licenses/LICENSE.txt') {
    throw 'Package metadata does not match the release inputs'
}

$payload = @{
    'include/libffssw.h' = 'build/native/include/libffssw.h'
    'include/libffssw.hpp' = 'build/native/include/libffssw.hpp'
    'lib/ffssw.lib' = 'build/native/lib/x64/ffssw.lib'
    'bin/ffssw.dll' = 'runtimes/win-x64/native/ffssw.dll'
    'share/libffssw/LICENSE' = 'licenses/LICENSE.txt'
    'share/libffssw/NOTICE' = 'licenses/NOTICE.txt'
    'share/libffssw/README.md' = 'README.md'
}
foreach ($file in $payload.Keys) {
    $expected = (Get-FileHash -LiteralPath "$work/sdk/$file").Hash
    $actual = (Get-FileHash -LiteralPath "$work/payload/$($payload[$file])").Hash
    if ($expected -ne $actual) { throw "SDK digest differs for $file" }
    Write-Output "nuget_consumer digest PASS $file $actual"
}

$restoreArgs = @('-t:Restore', '-p:RestorePackagesConfig=true', '-p:RestoreNoCache=true',
    '-p:NuGetAudit=false', '-v:normal', '-nr:false')
$buildArgs = @('-t:Build', '-p:Configuration=Release', "-p:LibffsswVersion=$Version", '-nr:false')
if ($VCToolsVersion) { $buildArgs += "-p:VCToolsVersion=$VCToolsVersion" }
$emptyFeed = (New-Item -ItemType Directory -Path "$work/empty-feed").FullName
foreach ($test in 'empty-feed', 'local-feed') {
    $client = (New-Item -ItemType Directory -Path "$work/$test-client").FullName
    $project = Join-Path $client nuget_consumer.vcxproj
    Copy-Item -LiteralPath "$PSScriptRoot/nuget_consumer.vcxproj", "$PSScriptRoot/../../examples/package/version.c" -Destination $client
    "<?xml version=`"1.0`"?><packages><package id=`"libffssw`" version=`"$Version`" targetFramework=`"native`" /></packages>" |
        Set-Content -Encoding ascii -LiteralPath "$client/packages.config"
    $source = if ($test -eq 'empty-feed') { $emptyFeed } else { $Feed }
    $encodedSource = [Security.SecurityElement]::Escape($source)
    @"
<configuration>
  <packageSources><clear /><add key="local" value="$encodedSource" /></packageSources>
  <fallbackPackageFolders><clear /></fallbackPackageFolders>
  <config><add key="repositoryPath" value="packages" /></config>
</configuration>
"@ | Set-Content -Encoding utf8 -LiteralPath "$client/NuGet.Config"
    $cachePaths = @{
        NUGET_PACKAGES = "$client/global-packages"
        NUGET_HTTP_CACHE_PATH = "$client/http-cache"
        NUGET_PLUGINS_CACHE_PATH = "$client/plugins-cache"
        NUGET_SCRATCH = "$client/scratch"
    }
    $saved = @{}
    try {
        foreach ($name in $cachePaths.Keys) {
            $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
            [Environment]::SetEnvironmentVariable($name, $cachePaths[$name], 'Process')
        }
        $restore = & $MSBuild $project @restoreArgs "-p:RestoreConfigFile=$client/NuGet.Config" "-p:RestoreSources=$source" 2>&1
        $restoreCode = $LASTEXITCODE
        $restore | Write-Output
    } finally {
        foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
    }
    if ($test -eq 'empty-feed') {
        if (!$restoreCode -or ($restore -join "`n") -notmatch "Unable to find version .* of package 'libffssw'") {
            throw 'The empty feed control did not fail because the package was absent'
        }
        Write-Output 'nuget_consumer empty feed rejected'
    } elseif ($restoreCode) {
        throw "Offline restore failed with exit code $restoreCode"
    }
}

$restored = Join-Path $client "packages/libffssw.$Version/libffssw.$Version.nupkg"
if ((Get-FileHash -LiteralPath $restored).Hash -ne (Get-FileHash -LiteralPath $package).Hash) {
    throw 'The restored package did not match the local feed'
}
& $MSBuild $project @buildArgs '-p:Platform=x64'
if ($LASTEXITCODE) { throw 'x64 consumer build failed' }
$runtime = $payload['bin/ffssw.dll']
$appRuntime = Join-Path $client bin/x64/ffssw.dll
$expectedRuntimeHash = (Get-FileHash -LiteralPath "$work/sdk/bin/ffssw.dll").Hash
if ((Get-FileHash -LiteralPath $appRuntime).Hash -ne $expectedRuntimeHash) {
    throw 'The consumer output DLL did not match the staged SDK'
}
$restoredRuntime = Get-Item -LiteralPath "$client/packages/libffssw.$Version/$runtime"
$bytes = [IO.File]::ReadAllBytes($appRuntime)
$bytes[-1] = $bytes[-1] -bxor 1
[IO.File]::WriteAllBytes($appRuntime, $bytes)
[IO.File]::SetLastWriteTimeUtc($appRuntime, $restoredRuntime.LastWriteTimeUtc)
& $MSBuild $project @buildArgs '-p:Platform=x64'
if ($LASTEXITCODE) { throw 'Incremental x64 consumer build failed' }
if ((Get-FileHash -LiteralPath $appRuntime).Hash -ne $expectedRuntimeHash) {
    throw 'The incremental build left a stale DLL with the same size and timestamp'
}
Write-Output 'nuget_consumer stale DLL replaced'

$exe = Join-Path $client bin/x64/nuget_consumer.exe
$output = & $exe
if ($LASTEXITCODE -or $output -notmatch "^libffssw $([regex]::Escape($Version)) \(ABI \d+\)$") {
    throw "x64 consumer returned an unexpected version: $output"
}
Write-Output "nuget_consumer x64 PASS ($output)"

$wrongArch = & $MSBuild $project @buildArgs '-p:Platform=Win32' 2>&1
$wrongArchStatus = $LASTEXITCODE
$wrongArch | Write-Output
if (!$wrongArchStatus -or ($wrongArch -join "`n") -notmatch 'error FFSSW001') {
    throw 'Wrong architecture was not rejected by the package'
}
Write-Output 'nuget_consumer Win32 rejected (FFSSW001)'

Move-Item -LiteralPath $restoredRuntime.FullName -Destination "$work/removed-ffssw.dll"
$missingRuntime = & $MSBuild $project @buildArgs '-p:Platform=x64' 2>&1
$missingRuntimeStatus = $LASTEXITCODE
$missingRuntime | Write-Output
if (!$missingRuntimeStatus -or ($missingRuntime -join "`n") -notmatch 'error FFSSW002') {
    throw 'Missing runtime was not rejected by the package'
}
Write-Output 'nuget_consumer missing runtime rejected (FFSSW002)'
