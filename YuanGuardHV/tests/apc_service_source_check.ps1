$ErrorActionPreference = 'Stop'

# apc_service_source_check.ps1 -- ARCH-04 M5 phase-2 APC typed service source gate
#
# Runs the source-level gate embedded in plans/architecture-improvement/m5/
# test_apc_service_model.py (--check-source). The gate reads the REAL C files
# (yghv_apc_service.c/.h, yghv_apc.c/.h, control_device.c, yghv_regchan.c/.h,
# control_ioctl.h) plus build.bat HV_MODULES, asserts the service/adapter
# projections, info lengths, reason mapping, pid truncation semantics, BAD_REQ
# fail-closed, absence of direct engine calls and the untouched engine hash,
# and runs negative self-tests (o/out swaps, info drift, mapping errors,
# direct engine calls, positional argument copies) that must all be caught.
# Pure source check: builds nothing, loads nothing, never writes a file.

$testsRoot = $PSScriptRoot
$repoRoot = Split-Path -Parent (Split-Path -Parent $testsRoot)
$gate = Join-Path $repoRoot 'plans\architecture-improvement\m5\test_apc_service_model.py'
if (-not (Test-Path -LiteralPath $gate)) {
    Write-Host "[FAIL] APC service source gate missing: $gate"
    exit 1
}

$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
$pythonArgs = @()
if ($null -eq $pythonCmd) {
    $pythonCmd = Get-Command py -ErrorAction SilentlyContinue
    $pythonArgs = @('-3')
}
if ($null -eq $pythonCmd) {
    Write-Host '[FAIL] APC service source gate: no python/py interpreter on PATH'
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
    $raw = @("APC service source gate could not run: $($_.Exception.Message)")
}
finally {
    $ErrorActionPreference = $prevEap
}
if ($code -ne 0) {
    $raw | ForEach-Object { Write-Host $_ }
    Write-Host "[FAIL] APC typed service source gate failed (exit $code)"
    exit 1
}
Write-Host '[PASS] APC service source gate: real C projections/info/reason/mapping/fail-closed/pid-truncation/engine-unchanged and negative self-test mutations hold'
exit 0
