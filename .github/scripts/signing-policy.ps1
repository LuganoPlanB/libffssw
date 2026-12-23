function Assert-SigningRequest {
    param(
        [string] $EventName, [string] $Ref, [string] $Mode,
        [string] $Dll, [string] $ExpectedDigest, [string] $ExpectedSubject,
        [string] $Endpoint, [string] $Account, [string] $Profile,
        [string] $ClientId, [string] $TenantId, [string] $SubscriptionId
    )

    if ($Ref -cne 'refs/heads/main' -or $EventName -cnotin @('push', 'workflow_dispatch')) {
        throw 'Signing requires a main release event.'
    }
    if ($Mode -cne 'required') {
        throw 'Release signing must be required.'
    }
    if ([string]::IsNullOrWhiteSpace($ExpectedSubject) -or
        $Endpoint -cnotmatch '^https://[a-z0-9-]+\.codesigning\.azure\.net/?$' -or
        $Account -notmatch '^[a-z0-9-]+$' -or $Profile -notmatch '^[a-z0-9-]+$') {
        throw 'Missing or invalid signing identity configuration.'
    }
    foreach ($id in @($ClientId, $TenantId, $SubscriptionId)) {
        $guid = [guid]::Empty
        if (-not [guid]::TryParseExact($id, 'D', [ref] $guid) -or $guid -eq [guid]::Empty) {
            throw 'Missing or invalid signing identity configuration.'
        }
    }
    if ($ExpectedDigest -notmatch '^[0-9a-f]{64}$' -or
        (Get-FileHash -LiteralPath $Dll -Algorithm SHA256 -ErrorAction Stop).Hash -ne $ExpectedDigest) {
        throw 'Unsigned DLL digest mismatch.'
    }
}
