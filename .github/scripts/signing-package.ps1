function Assert-AuthenticodeResult($Signature, [string] $ExpectedSubject) {
    if ($Signature.SignatureType -ne 'Authenticode' -or $Signature.Status -ne 'Valid') {
        throw 'A valid Authenticode signature with a trusted chain is required.'
    }
    if ([string]::IsNullOrWhiteSpace($ExpectedSubject) -or
        $Signature.SignerCertificate.Subject -cne $ExpectedSubject) {
        throw 'DLL has an unexpected signer.'
    }
    if ($null -eq $Signature.TimeStamperCertificate) {
        throw 'DLL lacks an Authenticode timestamp.'
    }
}

function Assert-ArchiveDigest([string] $Zip, [string] $ExpectedDigest) {
    if ($ExpectedDigest -notmatch '^[0-9a-f]{64}$' -or
        (Get-FileHash -LiteralPath $Zip -Algorithm SHA256 -ErrorAction Stop).Hash -ne $ExpectedDigest) {
        throw 'SDK archive digest mismatch.'
    }
}

function Assert-ExtractedSdk([string] $Zip, [string] $ExpectedDllDigest, [scriptblock] $VerifySignature) {
    $scratch = Join-Path ([IO.Path]::GetTempPath()) "ffssw-sdk-$([guid]::NewGuid().ToString('N'))"
    New-Item -ItemType Directory -Path $scratch -ErrorAction Stop | Out-Null
    try {
        try {
            Expand-Archive -LiteralPath $Zip -DestinationPath $scratch -ErrorAction Stop
        } catch {
            throw "SDK ZIP extraction failed. $($_.Exception.Message)"
        }
        $dll = Join-Path $scratch 'bin/ffssw.dll'
        if ((Get-FileHash -LiteralPath $dll -Algorithm SHA256 -ErrorAction Stop).Hash -ne $ExpectedDllDigest) {
            throw 'SDK extracted DLL digest mismatch.'
        }
        & $VerifySignature $dll
    } finally {
        $ownedPath = (Resolve-Path -LiteralPath $scratch -ErrorAction Stop).Path
        if ($ownedPath -eq [IO.Path]::GetFullPath($scratch)) {
            Remove-Item -LiteralPath $ownedPath -Recurse -Force -ErrorAction Stop
        }
    }
}

function New-VerifiedSdkArchive([string] $Stage, [string] $Zip, [scriptblock] $VerifySignature) {
    if (Test-Path -LiteralPath $Zip) { throw 'SDK ZIP already exists.' }

    $dll = Join-Path $Stage 'bin/ffssw.dll'
    & $VerifySignature $dll
    $dllDigest = (Get-FileHash -LiteralPath $dll -Algorithm SHA256 -ErrorAction Stop).Hash
    try {
        Compress-Archive -Path (Join-Path $Stage '*') -DestinationPath $Zip -ErrorAction Stop
        $zipDigest = (Get-FileHash -LiteralPath $Zip -Algorithm SHA256 -ErrorAction Stop).Hash
        Assert-ExtractedSdk -Zip $Zip -ExpectedDllDigest $dllDigest -VerifySignature $VerifySignature
        Assert-ArchiveDigest -Zip $Zip -ExpectedDigest $zipDigest
        return $zipDigest
    } catch {
        if (Test-Path -LiteralPath $Zip) { Remove-Item -LiteralPath $Zip -ErrorAction Stop }
        throw
    }
}
