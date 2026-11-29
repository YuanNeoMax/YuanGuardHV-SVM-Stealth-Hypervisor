$ErrorActionPreference = 'Stop'

# intercept_clear_check.ps1 -- 9.642
#
# WHY THIS EXISTS
#
# SVM intercept bits are not all the same kind of thing. Some are PERFORMANCE
# controls: clearing RDTSC interception only makes the guest faster. Others are
# MECHANISM: while the CR3-write exit is off, HostStackLayout.Padding1 stops being
# maintained and the per-CR3 view picks a frozen CR3; while #BP is off, mem_bp's
# INT3 breakpoints leave a 0xCC byte in the guest image with nobody intercepting
# it; while VMMCALL is off, the guest stub can never come back.
#
# Both shapes clear the bit with the same one-line expression, so nothing in the
# source tells them apart -- which is how 9.637 killed the machine twice in a
# second (its exit-storm watchdog cleared CPUID/MSR/VMMCALL/IRET) and how 9.640
# found the same watchdog clearing #BP.
#
# THE RULE ENFORCED HERE
#   every 'Intercept* &= ~' must be one of:
#     a. a performance mask (SVM_INTERCEPT_MISC1_RDTSC / MISC2_RDTSCP), or
#     b. carrying the marker YGHV-POLICY-CLEAR (a deliberate policy site), or
#     c. inside HvStormDisarmCore, whose body must ALSO still carry all five
#        essential guards: the essential list, the CR3-write case, the CR4-write
#        case (9.660 -- the PCIDE dance), #DB and #BP.
#
# A new clearing site therefore has to be justified in one word. That is the
# cheapest thing that would have caught 9.637 before it reached the machine.

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'

$clearPattern = 'Intercept(?:Misc1|Misc2|Exception|CrWrite)\s*&=\s*~'
$perfMasks = @('SVM_INTERCEPT_MISC1_RDTSC', 'SVM_INTERCEPT_MISC2_RDTSCP')
$marker = 'YGHV-POLICY-CLEAR'
$stormFn = 'HvStormDisarmCore'
$stormGuards = @(
    @('essential',        'the essential list (mechanism bits are never cleared)'),
    @('SVM_EXIT_CR3_WRITE','the CR3-write case (Padding1 and the alt view depend on it)'),
    @('SVM_EXIT_CR4_WRITE','the CR4-write case (9.660: the PCIDE dance must stay in emulation)'),
    @('bit == 1',         'the #DB guard (the single-step policy owns it)'),
    @('bit == 3',         'the #BP guard (the INT3 policy owns it)')
)

# Returns the list of findings for a set of named sources. Taking the text as an
# argument (not reading files inside) is what makes the self-test possible.
function Get-Findings([object[]]$sources) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $clears = 0
    foreach ($src in $sources) {
        $name = $src.Name
        $text = $src.Text
        $lines = $text -split "`n"
        # locate the storm disarm function body once per file
        $stormStart = -1
        $stormEnd = -1
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match ('static\s+int\s+' + $stormFn)) { $stormStart = $i; continue }
            if ($stormStart -ge 0 -and $stormEnd -lt 0 -and $lines[$i] -eq '}') { $stormEnd = $i }
        }
        if ($stormStart -ge 0 -and $stormEnd -gt $stormStart) {
            # the guard check is separate (Get-StormGuardFindings): it is a property
            # of the file that DEFINES the function, not of every source.
            $stormBody = ($lines[$stormStart..$stormEnd] -join "`n")
        }
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if (-not [regex]::IsMatch($lines[$i], $clearPattern)) { continue }
            $clears++
            $line = $lines[$i]
            $perf = $false
            foreach ($pm in $perfMasks) { if ($line.Contains($pm)) { $perf = $true } }
            if ($perf) { continue }
            $lo = [Math]::Max(0, $i - 3)
            $window = ($lines[$lo..$i] -join "`n")
            if ($window.Contains($marker)) { continue }
            if ($stormStart -ge 0 -and $i -ge $stormStart -and $i -le $stormEnd) { continue }
            $found.Add(('{0}:{1} clears an intercept bit with neither a performance mask nor a YGHV-POLICY-CLEAR marker: {2}' -f $name, ($i + 1), $line.Trim()))
        }
    }
    return @{ Findings = $found; Clears = $clears }
}

# The storm watchdog's guards: a property of the file that defines it.
function Get-StormGuardFindings([object[]]$sources, [ref]$defined) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $defined.Value = $false
    foreach ($src in $sources) {
        $lines = $src.Text -split "`n"
        $start = -1
        $end = -1
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match ('static\s+int\s+' + $stormFn)) { $start = $i; continue }
            if ($start -ge 0 -and $end -lt 0 -and $lines[$i] -eq '}') { $end = $i }
        }
        if ($start -lt 0 -or $end -le $start) { continue }
        $defined.Value = $true
        $body = ($lines[$start..$end] -join "`n")
        foreach ($g in $stormGuards) {
            if ($body -notmatch [regex]::Escape($g[0])) {
                $found.Add(('{0}: {1} no longer guards {2}' -f $src.Name, $stormFn, $g[1]))
            }
        }
    }
    return $found
}

# ---------------------------------------------------------------- self-test
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
$stormBody = @(
    'static int HvStormDisarmCore(PVIRTUAL_PROCESSOR_DATA VpData, UINT64 code)',
    '{',
    '    if (code >= SVM_EXIT_EXCEPTION_BASE && code <= 0x5F) {',
    '        UINT32 bit = (UINT32)(code - SVM_EXIT_EXCEPTION_BASE);',
    '        if (bit == 1) return 0;',
    '        if (bit == 3) return 2;',
    '        VpData->GuestVmcb.ControlArea.InterceptException &= ~(1u << bit);',
    '        return 1;',
    '    }',
    '    if (code == SVM_EXIT_CR3_WRITE) return 2;',
    '    if (code == SVM_EXIT_CR4_WRITE) return 2;',
    '    if (g_yghv_hvStormBits[i].essential) return 2;',
    '}')
$stormNoBp = @($stormBody)
for ($i = 0; $i -lt $stormNoBp.Count; $i++) {
    if ($stormNoBp[$i] -match 'bit == 3') { $stormNoBp[$i] = '        /* the #BP guard was deleted */' }
}
# 9.660: the same fixture with the CR4 exemption removed -- this is the state the
# tree was actually in before 9.660, so the case has to be caught.
$stormNoCr4 = @($stormBody)
for ($i = 0; $i -lt $stormNoCr4.Count; $i++) {
    if ($stormNoCr4[$i] -match 'SVM_EXIT_CR4_WRITE') { $stormNoCr4[$i] = '        /* the CR4 guard was deleted */' }
}

$cases = @(
    @{ Name = 'bare-clear.c';  Text = ('void f(void) {' + [char]10 + '    vp->GuestVmcb.ControlArea.InterceptMisc1 &= ~(1u << 28);' + [char]10 + '}');            Expect = 'caught' },
    @{ Name = 'perf-clear.c'; Text = ('void f(void) {' + [char]10 + '    vp->GuestVmcb.ControlArea.InterceptMisc1 &= ~((UINT32)SVM_INTERCEPT_MISC1_RDTSC);' + [char]10 + '}'); Expect = 'silent' },
    @{ Name = 'marked.c';     Text = ('void f(void) {' + [char]10 + '    /* YGHV-POLICY-CLEAR: the INT3 policy was switched off */' + [char]10 + '    vp->GuestVmcb.ControlArea.InterceptException &= ~(1u << 3);' + [char]10 + '}'); Expect = 'silent' },
    @{ Name = 'storm.c';      Text = ($stormBody -join [char]10); Expect = 'silent' },
    @{ Name = 'storm-nobp.c'; Text = ($stormNoBp -join [char]10); Expect = 'caught' },
    @{ Name = 'storm-nocr4.c'; Text = ($stormNoCr4 -join [char]10); Expect = 'caught' }
)

foreach ($c in $cases) {
    $src = @([pscustomobject]@{ Name = $c.Name; Text = $c.Text })
    $findings = New-Object 'System.Collections.Generic.List[string]'
    foreach ($x in (Get-Findings $src).Findings) { $findings.Add($x) }
    $defined = $false
    foreach ($x in (Get-StormGuardFindings $src ([ref]$defined))) { $findings.Add($x) }
    if ($c.Expect -eq 'caught' -and -not $defined -and $c.Name -like 'storm*') {
        $findings.Add(($c.Name + ': the storm function was not recognised at all'))
    }
    $r = @{ Findings = $findings }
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
    throw 'intercept_clear_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$sources = @()
foreach ($f in @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.c' -File) + @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.cpp' -File)) {
    $sources += [pscustomobject]@{ Name = $f.Name; Text = ([IO.File]::ReadAllText($f.FullName)) }
}

$res = Get-Findings $sources
$defined = $false
$guardFindings = Get-StormGuardFindings $sources ([ref]$defined)
$all = New-Object 'System.Collections.Generic.List[string]'
foreach ($x in $res.Findings) { $all.Add($x) }
foreach ($x in $guardFindings) { $all.Add($x) }
if (-not $defined) { $all.Add(($stormFn + ' was not found anywhere in hv/ -- the guarded path this check verifies is gone')) }
if ($all.Count -gt 0) {
    foreach ($p in $all) { Write-Host "[FAIL] $p" }
    throw ('intercept_clear: {0} problem(s) -- a mechanism bit cleared as if it were a performance bit is how 9.637 froze the machine' -f $all.Count)
}

Write-Host ('[PASS] intercept clears: {0} clear site(s), every one performance-only, policy-marked, or inside the guarded storm path' -f $res.Clears)