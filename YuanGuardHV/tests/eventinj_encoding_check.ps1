$ErrorActionPreference = 'Stop'

# eventinj_encoding_check.ps1 -- 9.680
#
# WHY THIS EXISTS
#
# A #VMEXIT handler that reflects a guest exception has to encode it in the
# VMCB EventInj field by hand, and every field is a shift away from being
# wrong in a way that still compiles and still looks right in review:
#
#   bits 7:0   vector            bits 10:8  type (3 = exception)
#   bit 11     error code valid   bits 31:0 error code (when bit 11 is set)
#
# The 2026-11-22 crashes (0x139 subcode 4, MISSING_GSFRAME_STACKPTR, three
# times) all ended in the reflected-#BP path: the value there was
# (1<<31)|(3<<8)|(1<<11)|0x03 -- correct vector, correct type, and bit 11 set
# with a code 3 that #BP does not have. The CPU then pushed an error code the
# guest's stack frame does not contain, the guest unmatched its own frame and
# the machine died in KiFastFailDispatch.
#
# THE RULE ENFORCED HERE
#   a statement that writes EventInj may only set bit 11 when the vector it
#   injects is one that architecturally pushes an error code:
#     #DF 8  #TS 10  #NP 11  #SS 12  #GP 13  #PF 14  #AC 17  #CP 21  #VC 29 #SX 30
#   (0x08 0x0A 0x0B 0x0C 0x0D 0x0E 0x11 0x15 0x1D 0x1E).
#   #DB, #BP, #UD, #OF and every interrupt vector must leave bit 11 clear.
#
# This is a shape check, not a proof: it cannot tell which vector a computed
# expression ends up being, so it only accepts a statement that names one of
# the vectors above. That is deliberate -- an injection written any other way
# is one nobody can read at the call site either.

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'

# upper-case because the statement is upper-cased before the test (a
# lower-case '0x0E' would never match '0X0EULL')
$errCodeVectors = @('0X08','0X0A','0X0B','0X0C','0X0D','0X0E','0X11','0X15','0X1D','0X1E')
$errCodeValid = '\b1(?:ULL|ull|Ull)?\s*<<\s*11\b'

function Strip-Comments([string]$text) {
    $out = New-Object System.Text.StringBuilder
    $i = 0
    $n = $text.Length
    while ($i -lt $n) {
        if ($i + 1 -lt $n -and $text[$i] -eq '/' -and $text[$i+1] -eq '*') {
            $e = $text.IndexOf('*/', $i + 2)
            if ($e -lt 0) { break }
            # keep the newlines so line numbers stay usable
            for ($k = $i; $k -lt $e; $k++) { if ($text[$k] -eq "`n") { [void]$out.Append("`n") } }
            $i = $e + 2
            continue
        }
        if ($i + 1 -lt $n -and $text[$i] -eq '/' -and $text[$i+1] -eq '/') {
            $e = $text.IndexOf("`n", $i)
            if ($e -lt 0) { $e = $n }
            $i = $e
            continue
        }
        [void]$out.Append($text[$i])
        $i++
    }
    return $out.ToString()
}

function Get-Findings([object[]]$sources) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $sites = 0
    foreach ($src in $sources) {
        $text = Strip-Comments $src.Text
        $lines = $text -split "`n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -notmatch 'EventInj\s*=') { continue }
            $stmt = $lines[$i]
            $j = $i
            while ($stmt -notmatch ';' -and $j + 1 -lt $lines.Count) { $j++; $stmt = $stmt + ' ' + $lines[$j] }
            $sites++
            if (-not [regex]::IsMatch($stmt, $errCodeValid)) { continue }
            $upper = $stmt.ToUpperInvariant()
            $ok = $false
            foreach ($v in $errCodeVectors) { if ($upper.Contains($v)) { $ok = $true } }
            if ($ok) { continue }
            $found.Add(('{0}:{1} injects an event with the error-code bit set but no vector that pushes a code: {2}' -f $src.Name, ($i + 1), $stmt.Trim()))
        }
    }
    return @{ Findings = $found; Sites = $sites }
}

# ---------------------------------------------------------------- self-test
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
$lk = [char]10
$cases = @(
    @{ Name = 'bp-old.c'; Text = ('void f(void) {' + $lk + '    Vp->GuestVmcb.ControlArea.EventInj =' + $lk + '        (1ULL << 31) | (3ULL << 8) | (1ULL << 11) | 0x03ULL;' + $lk + '}'); Expect = 'caught' },
    @{ Name = 'pf.c'; Text = ('void f(void) {' + $lk + '    Vp->GuestVmcb.ControlArea.EventInj =' + $lk + '        (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |' + $lk + '        0x0EULL | (ec << 32);' + $lk + '}'); Expect = 'silent' },
    @{ Name = 'db.c'; Text = ('void f(void) {' + $lk + '    Vp->GuestVmcb.ControlArea.EventInj =' + $lk + '        (1ULL << 31) | (3ULL << 8) | 0x01ULL;' + $lk + '}'); Expect = 'silent' },
    @{ Name = 'nmi.c'; Text = ('void f(void) {' + $lk + '    vp->GuestVmcb.ControlArea.EventInj = 0x402ULL;' + $lk + '}'); Expect = 'silent' },
    @{ Name = 'commented.c'; Text = ('void f(void) {' + $lk + '    /* old: EventInj = (1ULL << 31) | (3ULL << 8) | (1ULL << 11) | 0x03ULL; */' + $lk + '    Vp->GuestVmcb.ControlArea.EventInj = (1ULL << 31) | (3ULL << 8) | 0x03ULL;' + $lk + '}'); Expect = 'silent' }
)

foreach ($c in $cases) {
    $src = @([pscustomobject]@{ Name = $c.Name; Text = $c.Text })
    $r = Get-Findings $src
    $hit = ($r.Findings.Count -gt 0)
    if ($c.Expect -eq 'caught') {
        if (-not $hit) { $selfFailures.Add(('self-test: the planted defect in {0} was NOT caught' -f $c.Name)) }
        else { Write-Host ('[PASS] self-test: {0} was caught' -f $c.Name) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}

if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'eventinj_encoding_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$sources = @()
foreach ($f in @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.c' -File) + @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.cpp' -File)) {
    $sources += [pscustomobject]@{ Name = $f.Name; Text = ([IO.File]::ReadAllText($f.FullName)) }
}
if ($sources.Count -lt 10) { throw ('eventinj_encoding_check: only {0} source files found under {1}' -f $sources.Count, $hv) }

$res = Get-Findings $sources
if ($res.Findings.Count -gt 0) {
    foreach ($f in $res.Findings) { Write-Host "[FAIL] eventinj: $f" }
    throw ('eventinj_encoding_check: {0} problem(s)' -f $res.Findings.Count)
}

Write-Host ('[PASS] eventinj encoding: {0} EventInj write(s) inspected, every error-code-carrying one names a vector that pushes a code' -f $res.Sites)