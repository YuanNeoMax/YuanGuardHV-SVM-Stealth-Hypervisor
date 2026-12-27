$ErrorActionPreference = 'Stop'

# arch04_metadata_check.ps1 -- ARCH-04 M5 single-source command metadata gate
#
# Reads (never writes) the machine-readable command metadata and the real C
# sources through plans/architecture-improvement/m5/command_metadata_model.py.
# It verifies header constants, the real IOCTL switch, handler definitions and
# selector-specific branches in both directions: missing/duplicate/extra ops,
# value drift, handler loss, and auth/context classification conflicts fail.
# Comments and string/char literal contents are masked before any C token check,
# so a commented-out or string-embedded case/handler cannot satisfy the gate.
# The Python model also runs in-memory mutation self-tests; it builds nothing,
# loads no driver, and does not rewrite any file.
#
# This is a pure source check (no build artifacts are read or written).

$testsRoot = $PSScriptRoot
$repoRoot = Split-Path -Parent $testsRoot
$workspaceRoot = Split-Path -Parent $repoRoot
$model = Join-Path $workspaceRoot 'plans\architecture-improvement\m5\command_metadata_model.py'
$metadata = Join-Path $workspaceRoot 'plans\architecture-improvement\m5\command_metadata.json'

if (-not (Test-Path -LiteralPath $model)) {
    Write-Host "[FAIL] arch04 metadata gate: model missing: $model"
    exit 1
}
if (-not (Test-Path -LiteralPath $metadata)) {
    Write-Host "[FAIL] arch04 metadata gate: metadata missing: $metadata"
    exit 1
}

$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
$pythonArgs = @()
if ($null -eq $pythonCmd) {
    $pythonCmd = Get-Command py -ErrorAction SilentlyContinue
    $pythonArgs = @('-3')
}
if ($null -eq $pythonCmd) {
    Write-Host '[FAIL] arch04 metadata gate: no python/python3 interpreter on PATH'
    exit 1
}

$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$raw = @()
$code = 0
try {
    $raw = & $pythonCmd.Source @pythonArgs '-X' 'utf8' $model '--check' '--self-test' '--root' $workspaceRoot '--metadata' $metadata 2>&1
    $code = $LASTEXITCODE
    if ($null -eq $code) { $code = 0 }
}
catch {
    $code = 1
    $raw = @("arch04 model could not be run: $($_.Exception.Message)")
}
finally {
    $ErrorActionPreference = $prevEap
}
$raw | ForEach-Object { Write-Host $_ }
if ($code -ne 0) {
    Write-Host "[FAIL] ARCH-04 M5 command metadata gate failed (model exit $code)"
    exit 1
}
Write-Host '[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)'
exit 0
