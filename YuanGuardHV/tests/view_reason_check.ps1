$ErrorActionPreference = 'Stop'

# view_reason_check.ps1 -- 9.683
#
# WHY THIS EXISTS
#
# A probe that refuses without saying why is the most expensive kind of green:
# it turns one question into a hunt across several sessions. Measured on a fresh
# boot of 9.680:
#
#     mem-view          -> ready=0 main=0xC7B16000 alt=0xC7DED000  failures=0
#     mem-view allow 1  -> ok=1
#     mem-view split    -> ok=0            (and the client printed NOTHING at all,
#                                           because it had no branch for op 2)
#
# The one probe that did print, tools/yghv_hide_check.ps1, printed "split
# refused" -- and then four sessions of work went into guessing which of seven
# conditions it was. The answer was the first one: nothing had ever sent VIEW op 0,
# so g_view_up was 0 and the function returned before touching a counter.
#
# THE RULE ENFORCED HERE
#
#   The reason codes are now a contract with three sides, and all three have to
#   agree or the client prints a number nobody can read:
#
#     1. hv/common/mem_view.h     defines YGHV_VIEW_ADD_<NAME> <n>, contiguous, from 0
#     2. hv/mem_view.c            yghv_view_add_ex() can actually produce each one
#                                 (the macro appears inside that function's body)
#     3. tools/yghv_ctl.ps1       switch ($why) has a case <n> with a non-empty string
#
#   A new code therefore cannot be added on one side only. The failure this
#   prevents is not hypothetical: the client is a separate file with its own
#   numbering, and 9.657 already paid for one parameter mismatch (act 7 read the
#   index from b while the client put it in a).

$root = Split-Path -Parent $PSScriptRoot
$headerPath = Join-Path (Join-Path $root 'hv') (Join-Path 'common' 'mem_view.h')
# 9.704: mem_view.c moved into hv/mem/, so look it up instead of assuming a depth.
$driverPath = @(Get-ChildItem -Path (Join-Path $root 'hv') -Recurse -Filter 'mem_view.c' -File |
    Select-Object -First 1)
if ($driverPath.Count -eq 0) { throw 'view_reason_check: mem_view.c not found under hv/' }
$driverPath = $driverPath[0].FullName
$clientPath = Join-Path (Join-Path $root 'tools') 'yghv_ctl.ps1'

$definePattern = '#define\s+YGHV_VIEW_ADD_([A-Z_]+)\s+(\d+)\b'
$fnName = 'yghv_view_add_ex'

# Every reason the header declares, in numeric order: code -> macro name.
function Get-ReasonDefines([string]$headerText) {
    $map = New-Object 'System.Collections.Generic.SortedDictionary[int,string]'
    foreach ($m in [regex]::Matches($headerText, $definePattern)) {
        $code = [int]$m.Groups[2].Value
        $name = $m.Groups[1].Value
        if (-not $map.ContainsKey($code)) { $map[$code] = $name }
    }
    return $map
}

# The client's switch ($why) cases: code -> the text it would print.
function Get-ClientCases([string]$clientText) {
    $map = New-Object 'System.Collections.Generic.Dictionary[int,string]'
    $start = $clientText.IndexOf('switch ($why)')
    if ($start -lt 0) { return $map }
    $end = $clientText.IndexOf('Write-Host', $start)
    if ($end -lt 0) { $end = $clientText.Length }
    $body = $clientText.Substring($start, $end - $start)
    foreach ($m in [regex]::Matches($body, '(?m)^\s*(\d+)\s*\{\s*(.*?)\s*\}\s*$')) {
        $code = [int]$m.Groups[1].Value
        $text = $m.Groups[2].Value
        if (-not $map.ContainsKey($code)) { $map[$code] = $text }
    }
    return $map
}

# The body of yghv_view_add_ex, so "the driver can produce this code" is a fact
# about the function that returns it, not about the file.
function Get-AddBody([string]$driverText) {
    $start = $driverText.IndexOf('int ' + $fnName + '(')
    if ($start -lt 0) { return '' }
    $depth = 0
    $opened = $false
    $i = $start
    while ($i -lt $driverText.Length) {
        $ch = $driverText[$i]
        if ($ch -eq '{') { $depth++; $opened = $true }
        elseif ($ch -eq '}') { $depth--; if ($opened -and $depth -eq 0) { break } }
        $i++
    }
    return $driverText.Substring($start, $i - $start)
}

function Get-Findings([string]$headerText, [string]$driverText, [string]$clientText) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $defs = Get-ReasonDefines $headerText
    $body = Get-AddBody $driverText
    $cases = Get-ClientCases $clientText
    $checked = 0

    if ($defs.Count -eq 0) {
        $found.Add('no YGHV_VIEW_ADD_<NAME> defines were found -- this check would pass on an empty header')
        return @{ Findings = $found; Codes = 0 }
    }
    if ($body.Length -eq 0) {
        $found.Add(('{0}() was not found in hv/mem_view.c -- the reason codes have no producer to verify' -f $fnName))
        return @{ Findings = $found; Codes = 0 }
    }
    if ($cases.Count -eq 0) {
        $found.Add('the client has no switch ($why) block -- a reason code would print as a bare number')
    }

    # contiguity from 0: a gap means a code the client will never see
    $expect = 0
    foreach ($k in $defs.Keys) {
        if ($k -ne $expect) {
            $found.Add(('reason codes skip {0}: the header jumps from {1} to {2}' -f $expect, ($expect - 1), $k))
        }
        $expect = $k + 1
    }

    foreach ($k in $defs.Keys) {
        $name = 'YGHV_VIEW_ADD_' + $defs[$k]
        $checked++
        if ($k -ne 0) {
            if (-not $body.Contains($name)) {
                $found.Add(('{0}() never assigns {1} ({2}) -- the code is declared and can never be produced' -f $fnName, $name, $k))
            }
        }
        if (-not $cases.ContainsKey($k)) {
            $found.Add(('tools/yghv_ctl.ps1 has no switch ($why) case {0} ({1}) -- that refusal prints as a number' -f $k, $name))
        }
    }
    foreach ($k in $cases.Keys) {
        if (-not $defs.ContainsKey($k)) {
            $found.Add(('tools/yghv_ctl.ps1 describes reason {0}, which the header does not define' -f $k))
        }
    }
    return @{ Findings = $found; Codes = $checked }
}

# ---------------------------------------------------------------- self-test
$nl = [string][char]10
$headerOk = (@(
    '#define YGHV_VIEW_ADD_OK          0',
    '#define YGHV_VIEW_ADD_NOT_READY   1',
    '#define YGHV_VIEW_ADD_BAD_ARG     2'
) -join $nl)
$bodyOk = (@(
    'int yghv_view_add_ex(uint64_t gpa, uint64_t real_spa, uint64_t decoy_spa, uint64_t *why) {',
    '    int reason = YGHV_VIEW_ADD_OK;',
    '    if (!gpa) { reason = YGHV_VIEW_ADD_BAD_ARG; goto refuse; }',
    '    if (!ready) { reason = YGHV_VIEW_ADD_NOT_READY; goto refuse; }',
    '    return 1;',
    'refuse:',
    '    return 0;',
    '}'
) -join $nl)
$clientOk = (@(
    'if ($op -eq 2) {',
    '    $whyText = switch ($why) {',
    '        0       { ''installed'' }',
    '        1       { ''not ready'' }',
    '        2       { ''bad argument'' }',
    '        default { "reason $why" }',
    '    }',
    '    Write-Host $whyText',
    '}'
) -join $nl)

$clientMissing = $clientOk -replace '(?m)^\s*2\s*\{[^\n]*\n', ''
$bodyMissing = $bodyOk -replace 'YGHV_VIEW_ADD_BAD_ARG', 'YGHV_VIEW_ADD_OK'
$headerGap = $headerOk -replace 'YGHV_VIEW_ADD_BAD_ARG     2', 'YGHV_VIEW_ADD_BAD_ARG     3'
$headerEmpty = '# nothing declared here'

$cases = @(
    @{ Name = 'full';            Header = $headerOk;    Body = $bodyOk;      Client = $clientOk;      Expect = 'silent' },
    @{ Name = 'client-missing';  Header = $headerOk;    Body = $bodyOk;      Client = $clientMissing; Expect = 'caught' },
    @{ Name = 'driver-silent';   Header = $headerOk;    Body = $bodyMissing; Client = $clientOk;      Expect = 'caught' },
    @{ Name = 'header-gap';      Header = $headerGap;   Body = $bodyOk;      Client = $clientOk;      Expect = 'caught' },
    @{ Name = 'header-empty';    Header = $headerEmpty; Body = $bodyOk;      Client = $clientOk;      Expect = 'caught' }
)

$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $cases) {
    $r = Get-Findings $c.Header $c.Body $c.Client
    $hit = ($r.Findings.Count -gt 0)
    if ($c.Expect -eq 'caught') {
        if (-not $hit) { $selfFailures.Add(('self-test: the planted defect in {0} was NOT caught' -f $c.Name)) }
        else { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'view_reason_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$headerText = [IO.File]::ReadAllText($headerPath)
$driverText = [IO.File]::ReadAllText($driverPath)
$clientText = [IO.File]::ReadAllText($clientPath)

$tree = Get-Findings $headerText $driverText $clientText
if ($tree.Findings.Count -gt 0) {
    foreach ($f in $tree.Findings) { Write-Host "[FAIL] view reason: $f" }
    Write-Host ('[FAIL] view reason: {0} problem(s)' -f $tree.Findings.Count)
    exit 1
}
Write-Host ('[PASS] view reason: {0} reason code(s) declared, producible by {1}(), and described by the client' -f $tree.Codes, $fnName)
exit 0
