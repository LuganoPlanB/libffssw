param([Parameter(Mandatory)][string] $Dll)

$ErrorActionPreference = 'Stop'
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Utility"
$policy = Join-Path $PSScriptRoot '../.github/scripts/signing-policy.ps1'
. $policy

function Assert-Rejected([scriptblock] $Operation, [string] $Message) {
    try {
        & $Operation
    } catch {
        if ($_.Exception.Message -like "*$Message*") { return }
        throw
    }
    throw "Policy accepted an invalid request ($Message)."
}

$digest = (Get-FileHash -LiteralPath $Dll -Algorithm SHA256).Hash
$request = @{
    EventName = 'push'
    Ref = 'refs/heads/main'
    Mode = 'required'
    ExpectedDigest = $digest
    Dll = $Dll
    ExpectedSubject = 'CN=Test Publisher'
    Endpoint = 'https://eus.codesigning.azure.net/'
    Account = 'test'
    Profile = 'test'
    ClientId = [guid]::NewGuid().ToString()
    TenantId = [guid]::NewGuid().ToString()
    SubscriptionId = [guid]::NewGuid().ToString()
}

$request.EventName = 'pull_request'
Assert-Rejected { Assert-SigningRequest @request } 'main release event'
$request.EventName = 'workflow_dispatch'
$request.Ref = 'refs/heads/feature'
Assert-Rejected { Assert-SigningRequest @request } 'main release event'
$request.Ref = 'refs/heads/main'
$request.Mode = ''
Assert-Rejected { Assert-SigningRequest @request } 'signing must be required'
$request.Mode = 'required'
$request.Profile = ''
Assert-Rejected { Assert-SigningRequest @request } 'identity'
$request.Profile = 'test'
$request.ExpectedDigest = '0' * 64
Assert-Rejected { Assert-SigningRequest @request } 'digest mismatch'
$request.ExpectedDigest = $digest
Assert-SigningRequest @request

$release = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '../.github/workflows/release.yml')).Replace("`r", '')
$windows = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '../.github/workflows/windows.yml')).Replace("`r", '')
$sign = [regex]::Match($release, '(?ms)^  sign:\n.*?(?=^  publish:)').Value
$publish = [regex]::Match($release, '(?ms)^  publish:\n.*\z').Value

function Assert-WorkflowText([string] $Body, [string[]] $Expected) {
    foreach ($line in $Expected) {
        if (-not $Body.Contains($line)) { throw "Missing workflow guard ($line)." }
    }
}

if ($release -match '(?m)^\s+(pull_request(?:_target)?|workflow_call):' -or
    $windows -match 'id-token:\s*write|environment:\s*release-signing|secrets:\s*inherit' -or
    ([regex]::Matches($release, 'id-token:\s*write')).Count -ne 1 -or
    $release -match 'secrets:\s*inherit') {
    throw 'Workflow exposes signing authority outside the signing job.'
}
Assert-WorkflowText $sign @(
    'needs: [version, build]',
    "github.ref == 'refs/heads/main' &&",
    "(github.event_name == 'push' || github.event_name == 'workflow_dispatch') &&",
    "needs.version.outputs.signing_mode == 'required'",
    'environment: release-signing',
    'id-token: write',
    'name: unsigned-sdk-x64',
    'Assert-SigningRequest -EventName $env:GITHUB_EVENT_NAME -Ref $env:GITHUB_REF',
    'uses: azure/login@',
    'Get-AuthenticodeSignature -LiteralPath $Dll',
    'Assert-AuthenticodeResult -Signature $signature -ExpectedSubject $env:SIGNER_SUBJECT',
    '& $signtool verify /pa /all /tw /v $Dll',
    "if (`$LASTEXITCODE) { throw 'SignTool rejected the signer chain or timestamp.' }",
    'New-VerifiedSdkArchive -Stage out/unsigned/stage',
    'name: windows-x64'
)
if ($sign.IndexOf('Assert-SigningRequest') -gt $sign.IndexOf('uses: azure/login@') -or
    $sign.IndexOf('verify /pa /all /tw') -gt $sign.IndexOf('New-VerifiedSdkArchive') -or
    $sign.IndexOf('SignTool rejected the signer chain or timestamp') -gt $sign.IndexOf('New-VerifiedSdkArchive') -or
    $sign.IndexOf('New-VerifiedSdkArchive') -gt $sign.IndexOf('name: windows-x64')) {
    throw 'Release signing or upload can precede verification.'
}
Assert-WorkflowText $windows @(
    "matrix.config == 'release' && inputs.version != '' && (matrix.arch != 'x64' || inputs.signing_mode != 'required')"
)
Assert-WorkflowText $publish @(
    'needs: [version, build, sign]',
    "needs.version.outputs.signing_mode == 'unsigned' && needs.sign.result == 'skipped'",
    "needs.version.outputs.signing_mode == 'required' && needs.sign.result == 'success'",
    'SIGNED_SHA256: ${{ needs.sign.outputs.sha256 }}',
    'sha256sum --check -',
    'gh release create'
)
if ($publish.IndexOf('sha256sum --check -') -gt $publish.IndexOf('gh release create')) {
    throw 'Publication can precede archive digest verification.'
}
