param(
    [Parameter(Mandatory)]
    [ValidateSet('debug', 'release')]
    [string] $Preset
)

$ErrorActionPreference = 'Stop'
$config = @{ debug = 'Debug'; release = 'Release' }[$Preset]
$binary = Join-Path "out/build/$Preset/$config" 'ntfs_inventory.exe'
& $binary --preflight
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$tests = @('ntfs_inventory_live', 'journal_replay_live', 'journal_live_ntfs', 'cache_restore_live')
$selector = '^(' + ($tests -join '|') + ')$'
$results = Join-Path (Resolve-Path (Split-Path -Parent $binary)) 'ntfs-live.xml'
ctest --preset $Preset --output-on-failure --no-tests=error -R $selector --output-junit $results
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

[xml] $report = Get-Content -LiteralPath $results -Raw
$cases = @($report.testsuite.testcase)
foreach ($test in $tests) {
    $result = @($cases | Where-Object { $_.name -ceq $test })
    if ($result.Count -ne 1 -or $result[0].status -cne 'run' -or
        $result[0].SelectSingleNode('skipped|failure|error')) {
        throw "BLOCKED: $test did not run and pass"
    }
}
