$ErrorActionPreference = 'Stop'

# op_table_check.ps1 -- 9.692
#
# AN OP NUMBER IS AN INTERFACE. THREE WAYS TO GET IT WRONG, ALL SILENT.
#
#   1. Two ops in one family on the same number. Both handlers compile; the
#      switch answers whichever case comes first for both requests, and the
#      caller gets another op's reply in the shape it asked for. Nothing errors.
#
#   2. A #define nothing handles. The dispatch falls through to its default
#      branch, which returns STATUS_INVALID_PARAMETER - the client renders that
#      as "the driver refused", indistinguishable from a real refusal. And
#      because the define is in the header, every reader believes the op exists.
#
#   3. A case with no #define (stale or renamed name). It compiles only while the
#      define exists somewhere; when the define moves, the label either stops
#      compiling or resolves to a different macro and quietly changes meaning.
#
# MEASURED CONTEXT: 50 _OP_/_ACT_ defines across seven families (PROC, INJECT,
# PT, WIN, CH, INTEG, ...) and every one is referenced by a handler today. The
# audit that produced that number was done by hand; this gate exists so the next
# op (9.692 adds PT op 5) cannot land in only one of the two places.
#
# R2 counts an op as handled when its name is REFERENCED by driver source, not
# when it appears in a `case` label: 9.643 moved the INJECT write op out of the
# switch (its payload has to be staged before the reply buffer is cleared) and it
# is dispatched by an `if` instead. Requiring a case label would fail three
# correctly handled ops and teach everyone to ignore the gate.
#
# WHAT THIS DOES NOT PROVE: that a handler's body does what its name claims, or
# that the client can reach it. Only the three mechanical properties above.

$repoRoot = Split-Path -Parent $PSScriptRoot
$hvDir = Join-Path $repoRoot 'hv'

function Get-Defines([string]$text) {
    $out = @()
    foreach ($m in [regex]::Matches($text, '(?m)^\s*#define\s+(YGHV_[A-Z0-9_]+)\s+([0-9]+)\b')) {
        $name = $m.Groups[1].Value
        if ($name -notmatch '_(OP|ACT)_') { continue }
        $idx = [Math]::Max($name.LastIndexOf('_OP_'), $name.LastIndexOf('_ACT_'))
        $out += [pscustomobject]@{
            Name   = $name
            Value  = [int]$m.Groups[2].Value
            Family = $name.Substring(0, $idx)
        }
    }
    return $out
}

function Get-Cases([string]$text) {
    $out = @()
    foreach ($m in [regex]::Matches($text, 'case\s+(YGHV_[A-Z0-9_]+)')) {
        $name = $m.Groups[1].Value
        if ($name -notmatch '_(OP|ACT)_') { continue }
        $out += $name
    }
    return $out
}

function Get-Findings([object[]]$defs, [string]$driverSource) {
    $findings = @()

    # R1: one number per family, once.
    $seen = @{}
    foreach ($d in $defs) {
        $key = $d.Family + '=' + $d.Value
        if ($seen.ContainsKey($key)) {
            $findings += ('R1 duplicate op number: {0} and {1} both ask for {2} (the switch can answer only one)' -f
                          $seen[$key], $d.Name, $d.Value)
        } else {
            $seen[$key] = $d.Name
        }
    }

    # R2: every define is referenced by driver source.
    foreach ($d in $defs) {
        if ($driverSource.IndexOf($d.Name, [StringComparison]::Ordinal) -lt 0) {
            $findings += ('R2 no handler: {0} = {1} is defined but no driver source references it (the request answers STATUS_INVALID_PARAMETER)' -f
                          $d.Name, $d.Value)
        }
    }

    # R3: every case label names a define that still exists.
    $defSet = @{}
    foreach ($d in $defs) { $defSet[$d.Name] = $true }
    $cases = @(Get-Cases $driverSource | Sort-Object -Unique)
    foreach ($c in $cases) {
        if (-not $defSet.ContainsKey($c)) {
            $findings += ('R3 stale case: driver source handles {0} but no header defines it' -f $c)
        }
    }

    return $findings
}

function Get-TreeDefinitions {
    $defines = @()
    foreach ($h in (Get-ChildItem -Path $hvDir -Recurse -Include *.h)) {
        $defines += Get-Defines ([IO.File]::ReadAllText($h.FullName))
    }
    return $defines
}

function Get-TreeDriverSource {
    $sb = New-Object System.Text.StringBuilder
    foreach ($s in (Get-ChildItem -Path $hvDir -Recurse -Include *.c, *.cpp)) {
        $null = $sb.AppendLine([IO.File]::ReadAllText($s.FullName))
    }
    return $sb.ToString()
}

if ($args -contains '-SelfTest') {
    $fails = 0
    function Want([string]$label, [int]$expect, [object[]]$defs, [string]$src) {
        $got = @(Get-Findings $defs $src)
        if ($got.Count -ne $expect) {
            Write-Host ('[FAIL] selftest {0}: expected {1} finding(s), got {2}' -f $label, $expect, $got.Count)
            foreach ($g in $got) { Write-Host ('       ' + $g) }
            return 1
        }
        Write-Host ('[ok]   selftest {0} ({1} finding(s))' -f $label, $expect)
        return 0
    }

    $fDup = @'
#define YGHV_FAKE_OP_A 0
#define YGHV_FAKE_OP_B 0
'@
    $fGap = @'
#define YGHV_FAKE_OP_A 0
#define YGHV_FAKE_OP_B 3
'@
    $srcGood = @'
    case YGHV_FAKE_OP_A: { return 0; }
    if (op == YGHV_FAKE_OP_B) { return 0; }
'@
    $srcMissing = @'
    case YGHV_FAKE_OP_A: { return 0; }
'@
    $srcGhost = @'
    case YGHV_FAKE_OP_A: { return 0; }
    case YGHV_FAKE_OP_C: { return 0; }
'@
    $fOne = @'
#define YGHV_FAKE_OP_A 0
'@

    $fails += Want 'clean' 0 (Get-Defines $fGap) $srcGood
    $fails += Want 'duplicate-number' 1 (Get-Defines $fDup) $srcGood
    $fails += Want 'unhandled-define' 1 (Get-Defines $fGap) $srcMissing
    $fails += Want 'stale-case' 1 (Get-Defines $fOne) $srcGhost
    if ($fails -ne 0) { exit 1 }
    Write-Host 'op table: selftest passed (4 cases)'
    exit 0
}

$defs = Get-TreeDefinitions
$src = Get-TreeDriverSource
if ($defs.Count -lt 20) {
    throw ('op_table_check: found only {0} op defines - the parser is wrong, not the code' -f $defs.Count)
}
$caseCount = @(Get-Cases $src | Sort-Object -Unique).Count
if ($caseCount -lt 10) {
    throw ('op_table_check: found only {0} op case labels - the parser is wrong, not the code' -f $caseCount)
}

$problems = @(Get-Findings $defs $src)
if ($problems.Count -gt 0) {
    foreach ($p in $problems) { Write-Host ('[FAIL] op table: ' + $p) }
    exit 1
}

$families = @($defs | Group-Object Family | ForEach-Object { $_.Name })
Write-Host ('[PASS] op table: {0} op define(s) in {1} families, one number each and one handler each ({2} distinct case label(s))' -f
            $defs.Count, $families.Count, $caseCount)
exit 0
