$ErrorActionPreference = 'Stop'

# etw_service_source_check.ps1 -- ARCH-04 M5 phase-2 ETW typed service source gate
#
# Runs the source-level gate embedded in plans/architecture-improvement/m5/
# test_etw_service_model.py (--check-source). The gate reads the REAL C files
# (yghv_etw_service.c/.h, control_device.c, yghv_regchan.c), asserts the
# service/adapter projections, info lengths, reason mapping, mode pass-through,
# BAD_REQ fail-closed and absence of direct engine calls, and runs negative
# self-tests (qword swaps, info/reason mutations) that must be caught. Pure
# source check: builds nothing, loads nothing, never writes a file.

$testsRoot = $PSScriptRoot
$repoRoot = Split-Path -Parent (Split-Path -Parent $testsRoot)
$gate = Join-Path $repoRoot 'plans\architecture-improvement\m5\test_etw_service_model.py'
if (-not (Test-Path -LiteralPath $gate)) {
    Write-Host "[FAIL] ETW service source gate missing: $gate"
    exit 1
}

$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
$pythonArgs = @()
if ($null -eq $pythonCmd) {
    $pythonCmd = Get-Command py -ErrorAction SilentlyContinue
    $pythonArgs = @('-3')
}
if ($null -eq $pythonCmd) {
    Write-Host '[FAIL] ETW service source gate: no python/py interpreter on PATH'
    exit 1
}

$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$raw = @()
$code = 0
try {
    $raw = & $pythonCmd.Source @pythonArgs '-B' '-X' 'utf8' $gate '--check-source' 2>&1
    $code = $LASTEXITCODE
    if ($null -eq $code) { $code = 0 }
}
catch {
    $code = 1
    $raw = @("ETW service source gate could not run: $($_.Exception.Message)")
}
finally {
    $ErrorActionPreference = $prevEap
}
if ($code -ne 0) {
    $raw | ForEach-Object { Write-Host $_ }
    Write-Host "[FAIL] ETW typed service source gate failed (exit $code)"
    exit 1
}
Write-Host '[PASS] ETW service source gate: real C projections/info/reason/mode/fail-closed and 21 negative self-test mutations hold'
exit 0
