# Offline fixture for DEF-02 returned-length contract (pure function in core.ps1).
# No driver, no device handle, no Add-Type needed: dot-sources core.ps1 only.
$ErrorActionPreference = 'Stop'
$core = Join-Path (Split-Path -Parent $PSScriptRoot) '..\..\YuanGuardHV\tools\core.ps1'
$core = (Resolve-Path $core).Path
. $core
$pass = 0; $fail = 0
function Assert-Case([string]$name, [string]$got, [bool]$expectError) {
    $isErr = -not [string]::IsNullOrEmpty($got)
    $ok = ($isErr -eq $expectError)
    if ($ok) { $script:pass++ } else { $script:fail++ }
    '{0} {1}: {2}' -f $(if ($ok) { '[PASS]' } else { '[FAIL]' }), $name, $(if ($isErr) { $got } else { 'accepted' })
}
# Test-YghvReplyLength returns $null when acceptable, a string when rejected.
Assert-Case 'returned=0 with OutLen>0 -> reject' (Test-YghvReplyLength -Code 0x5947087C -Returned 0 -OutLen 64) $true
Assert-Case 'returned=24 < MinReturned=64 -> reject' (Test-YghvReplyLength -Code 0x5947087C -Returned 24 -OutLen 64 -MinReturned 64) $true
Assert-Case 'returned=64 == OutLen == Min -> accept' (Test-YghvReplyLength -Code 0x5947087C -Returned 64 -OutLen 64 -MinReturned 64) $false
Assert-Case 'returned=24 == MinReturned < OutLen -> accept prefix' (Test-YghvReplyLength -Code 0x5947087C -Returned 24 -OutLen 64 -MinReturned 24) $false
Assert-Case 'returned=96 > OutLen=64 -> reject' (Test-YghvReplyLength -Code 0x5947087C -Returned 96 -OutLen 64) $true
Assert-Case 'returned=65 > OutLen=64 (boundary) -> reject' (Test-YghvReplyLength -Code 0x5947087C -Returned 65 -OutLen 64 -MinReturned 64) $true
Assert-Case 'stale buffer: returned=0 with OutLen=64 (old bytes present) -> reject' (Test-YghvReplyLength -Code 0x5947087C -Returned 0 -OutLen 64 -MinReturned 32) $true
Assert-Case 'no reply expected: OutLen=0 returned=0 -> accept' (Test-YghvReplyLength -Code 0x59470800 -Returned 0 -OutLen 0) $false
Assert-Case 'MinReturned=0, 0<returned<OutLen -> accept prefix' (Test-YghvReplyLength -Code 0x5947087C -Returned 32 -OutLen 64) $false
'FIXTURE_RESULT pass={0} fail={1}' -f $pass, $fail
if ($fail -gt 0) { exit 1 }
exit 0
