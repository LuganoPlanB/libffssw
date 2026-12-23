param(
    [Parameter(Mandatory)][string] $Dll,
    [string] $OpenSsl,
    [string] $OsslSignCode
)

$ErrorActionPreference = 'Stop'
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Utility"
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Archive"
. (Join-Path $PSScriptRoot '../.github/scripts/signing-package.ps1')

function Assert-Rejected([scriptblock] $Operation, [string] $Message) {
    try {
        & $Operation
    } catch {
        if ($_.Exception.Message -like "*$Message*") { return }
        throw
    }
    throw "Accepted an invalid package ($Message)."
}

$subject = 'CN=Temporary FFSSW signer'
$mockTimestamp = [pscustomobject] @{ Subject = 'CN=Test timestamp policy' }
$signature = [pscustomobject] @{
    SignatureType = 'Authenticode'
    Status = 'Valid'
    SignerCertificate = [pscustomobject] @{ Subject = $subject }
    TimeStamperCertificate = $mockTimestamp
}
Assert-AuthenticodeResult -Signature $signature -ExpectedSubject $subject
Assert-Rejected { Assert-AuthenticodeResult -Signature $signature -ExpectedSubject 'CN=Other' } 'unexpected signer'
$signature.TimeStamperCertificate = $null
Assert-Rejected { Assert-AuthenticodeResult -Signature $signature -ExpectedSubject $subject } 'timestamp'
$signature.TimeStamperCertificate = $mockTimestamp
$signature.Status = 'NotSigned'
Assert-Rejected { Assert-AuthenticodeResult -Signature $signature -ExpectedSubject $subject } 'valid Authenticode signature'
$signature.Status = 'Valid'

$root = Join-Path ([System.IO.Path]::GetTempPath()) "ffssw-signing-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path "$root/stage/bin" | Out-Null
try {
    $stagedDll = Join-Path $root 'stage/bin/ffssw.dll'
    Copy-Item -LiteralPath $Dll -Destination $stagedDll

    $leaf = $null
    if ($OpenSsl -or $OsslSignCode) {
        if (-not $OpenSsl -or -not $OsslSignCode) { throw 'Both offline signing tools are required.' }
        Set-Content -LiteralPath "$root/openssl.cnf" -Encoding ascii -Value @('[req]', 'distinguished_name=dn', '[dn]')
        $request = @('req', '-config', "$root/openssl.cnf", '-x509', '-newkey', 'rsa:2048', '-nodes',
            '-days', '1', '-subj', '/CN=Temporary FFSSW signer', '-addext', 'extendedKeyUsage=codeSigning',
            '-keyout', "$root/key.pem", '-out', "$root/cert.pem")
        & $OpenSsl @request
        if ($LASTEXITCODE) { throw 'Could not create an isolated signing identity.' }
        & $OpenSsl x509 -in "$root/cert.pem" -outform DER -out "$root/cert.der"
        if ($LASTEXITCODE) { throw 'Could not encode the fixture certificate.' }
        $leaf = (Get-FileHash -LiteralPath "$root/cert.der" -Algorithm SHA256).Hash
        $signed = Join-Path $root 'signed.dll'
        & $OsslSignCode sign -certs "$root/cert.pem" -key "$root/key.pem" -h sha256 -in $stagedDll -out $signed
        if ($LASTEXITCODE) { throw 'Could not sign the DLL fixture.' }
        Move-Item -LiteralPath $signed -Destination $stagedDll -Force
    }

    $expectedDllDigest = (Get-FileHash -LiteralPath $stagedDll -Algorithm SHA256).Hash
    $verifiedPaths = [Collections.Generic.List[string]]::new()
    $verify = {
        param($Path)
        $verifiedPaths.Add($Path)
        if ($leaf) {
            # The temporary trust anchor is scoped to this process invocation.
            & $OsslSignCode verify -CAfile "$root/cert.pem" -ignore-cdp -require-leaf-hash "sha256:$leaf" -in $Path | Out-Host
            if ($LASTEXITCODE) { throw 'Offline signature verification failed.' }
        } elseif ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $expectedDllDigest) {
            throw 'Test DLL digest mismatch.'
        }
        Assert-AuthenticodeResult -Signature $signature -ExpectedSubject $subject
    }

    $zip = Join-Path $root 'windows-x64.zip'
    $hash = New-VerifiedSdkArchive -Stage "$root/stage" -Zip $zip -VerifySignature $verify
    if ($verifiedPaths.Count -ne 2 -or $verifiedPaths[0] -eq $verifiedPaths[1]) {
        throw 'Expected verification of the staged and extracted DLLs.'
    }
    Assert-ArchiveDigest -Zip $zip -ExpectedDigest $hash
    Assert-Rejected { Assert-ArchiveDigest -Zip $zip -ExpectedDigest ('0' * 64) } 'archive digest mismatch'

    Set-Content -LiteralPath "$root/malformed.zip" -Value 'Not a ZIP archive.'
    $malformedHash = (Get-FileHash -LiteralPath "$root/malformed.zip" -Algorithm SHA256).Hash
    Assert-Rejected {
        Assert-ArchiveDigest -Zip "$root/malformed.zip" -ExpectedDigest $malformedHash
        Assert-ExtractedSdk -Zip "$root/malformed.zip" -ExpectedDllDigest $expectedDllDigest -VerifySignature $verify
    } 'SDK ZIP extraction failed'

    if ($leaf) {
        Assert-Rejected { & $verify $Dll } 'Offline signature verification failed'
        $approvedLeaf = $leaf
        $leaf = '0' * 64
        Assert-Rejected { & $verify $stagedDll } 'Offline signature verification failed'
        $leaf = $approvedLeaf
    }

    # Change a byte in the first PE section, which Authenticode covers.
    $content = [IO.File]::ReadAllBytes($stagedDll)
    $pe = [BitConverter]::ToInt32($content, 0x3c)
    $firstSection = $pe + 24 + [BitConverter]::ToUInt16($content, $pe + 20)
    $firstSectionOffset = [BitConverter]::ToInt32($content, $firstSection + 20)
    $content[$firstSectionOffset] = $content[$firstSectionOffset] -bxor 1
    [IO.File]::WriteAllBytes($stagedDll, $content)
    Compress-Archive -Path "$root/stage/*" -DestinationPath "$root/altered.zip"
    Assert-Rejected {
        Assert-ExtractedSdk -Zip "$root/altered.zip" -ExpectedDllDigest $expectedDllDigest -VerifySignature $verify
    } 'extracted DLL digest mismatch'
    $signatureError = if ($leaf) { 'Offline signature verification failed' } else { 'Test DLL digest mismatch' }
    Assert-Rejected { New-VerifiedSdkArchive -Stage "$root/stage" -Zip "$root/rejected.zip" -VerifySignature $verify } $signatureError
    if (Test-Path -LiteralPath "$root/rejected.zip") { throw 'Rejected DLL reached packaging.' }
} finally {
    $ownedPath = (Resolve-Path -LiteralPath $root).Path
    if ($ownedPath -eq [IO.Path]::GetFullPath($root)) {
        Remove-Item -LiteralPath $ownedPath -Recurse -Force
    }
}
