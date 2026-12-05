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

function Get-Findings([object[]]$defs, [string]$driverSource, [string]$headerText = '') {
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

    # R5: a range gate must move with its table.
    #
    # 9.733 -- the defect this exists for. yghv_proc.c carried
    #     if (r.op > YGHV_PROC_OP_NOTIFY) return STATUS_INVALID_PARAMETER;
    # and adding op 16 made EVERY call answer 0x57 before the switch was even
    # reached: the define was there, the case was there, the client sent 16, and
    # the request could not arrive. R1-R3 all passed, because an op has a THIRD
    # home that none of them looked at.
    #
    # ALIASES COUNT AS CORRECT. A gate written against YGHV_PROC_OP_MAX is the
    # right shape even though that name carries no number: the first version of
    # this rule flagged it and would have made the correct fix look like a
    # defect. So a symbolic value is RESOLVED first (define X Y, one level, which
    # is all this tree uses) and then compared.
    #
    # The rule stays narrow: it looks only at gates that already exist and asks
    # only whether the name resolves to the family's highest value. A criterion
    # that fires on working code is worse than none -- measured immediately
    # before this one, when a reachability rule flagged PT_OP_BITS, an op that
    # answers correctly on the machine.
    $aliasOf = @{}
    foreach ($m in [regex]::Matches($headerText, '(?m)^\s*#define\s+(YGHV_[A-Z0-9_]+)\s+(YGHV_[A-Z0-9_]+)\s*$')) {
        $aliasOf[$m.Groups[1].Value] = $m.Groups[2].Value
    }
    $familyMax = @{}
    foreach ($d in $defs) {
        if (-not $familyMax.ContainsKey($d.Family) -or $d.Value -gt $familyMax[$d.Family].Value) {
            $familyMax[$d.Family] = $d
        }
    }
    foreach ($m in [regex]::Matches($driverSource, 'r\.op\s*>\s*(YGHV_[A-Z0-9_]+)')) {
        $gateName = $m.Groups[1].Value
        # resolve one alias level
        $resolved = $gateName
        if ($aliasOf.ContainsKey($resolved)) { $resolved = $aliasOf[$resolved] }
        if ($resolved -notmatch '^(YGHV_[A-Z0-9_]+?)_(OP|ACT)_') { continue }
        $fam = $Matches[1]
        if (-not $familyMax.ContainsKey($fam)) { continue }
        if ($resolved -eq $familyMax[$fam].Name) { continue }
        $findings += ('R5 stale range gate: a dispatch compares op > {0} (which resolves to {1}), but {2} = {3} is the highest in {4} -- requests for the ops above the gate answer STATUS_INVALID_PARAMETER before the switch' -f
                      $gateName, $resolved, $familyMax[$fam].Name, $familyMax[$fam].Value, $fam)
    }
    return $findings
}

function Get-TreeHeaderText {
    # 9.733: R5 needs the #define lines INCLUDING the symbolic ones, because a
    # gate written against an alias is the correct shape and must resolve.
    # Get-Defines deliberately keeps only numeric values, so the aliases have to
    # be read from the raw text.
    $sb = New-Object System.Text.StringBuilder
    foreach ($h in (Get-ChildItem -Path $hvDir -Recurse -Include *.h)) {
        $null = $sb.AppendLine([IO.File]::ReadAllText($h.FullName))
    }
    return $sb.ToString()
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
    function Want([string]$label, [int]$expect, [object[]]$defs, [string]$src, [string]$hdr = '') {
        $got = @(Get-Findings $defs $src $hdr)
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

    # 9.733: R5's own self-test. The fixtures must carry the symbolic alias,
    # because a rule that silently resolves nothing looks identical to a rule
    # that finds nothing wrong -- which is the failure mode it exists to catch,
    # one level up.
    $hdrStale = @'
#define YGHV_FAKE_OP_MAX YGHV_FAKE_OP_OLD
'@
    $hdrFresh = @'
#define YGHV_FAKE_OP_MAX YGHV_FAKE_OP_NEW
'@
    $fTwo = @'
#define YGHV_FAKE_OP_OLD 0
#define YGHV_FAKE_OP_NEW 1
'@
    $srcGateStale = @'
    case YGHV_FAKE_OP_OLD: { return 0; }
    case YGHV_FAKE_OP_NEW: { return 0; }
    if (r.op > YGHV_FAKE_OP_MAX) return 1;
'@
    $fails += Want 'clean' 0 (Get-Defines $fGap) $srcGood
    $fails += Want 'stale-range-gate' 1 (Get-Defines $fTwo) $srcGateStale $hdrStale
    $fails += Want 'fresh-range-gate' 0 (Get-Defines $fTwo) $srcGateStale $hdrFresh
    $fails += Want 'duplicate-number' 1 (Get-Defines $fDup) $srcGood
    $fails += Want 'unhandled-define' 1 (Get-Defines $fGap) $srcMissing
    $fails += Want 'stale-case' 1 (Get-Defines $fOne) $srcGhost
    if ($fails -ne 0) { exit 1 }
    Write-Host 'op table: selftest passed (6 cases)'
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

$hdr = Get-TreeHeaderText
$problems = @(Get-Findings $defs $src $hdr)
if ($problems.Count -gt 0) {
    foreach ($p in $problems) { Write-Host ('[FAIL] op table: ' + $p) }
    exit 1
}

$families = @($defs | Group-Object Family | ForEach-Object { $_.Name })
Write-Host ('[PASS] op table: {0} op define(s) in {1} families, one number each and one handler each ({2} distinct case label(s))' -f
            $defs.Count, $families.Count, $caseCount)
exit 0