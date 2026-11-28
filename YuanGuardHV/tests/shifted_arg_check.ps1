# 9.659 -- shifted arguments: a dispatcher may not call its own parameters
# the same letters the caller used.
#
# THE STORY, three times now. control_device.c hands its own a/b/c to a helper:
#
#     ok = yghv_integrity_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);
#     ok = yghv_vprobe_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);
#
# Inside the helper the names shift by one: the helper's 'action' is the
# caller's action, its 'a' is the caller's b, its 'b' is the caller's c. A
# helper that keeps the letters a/b therefore reads the WRONG argument -- and
# reads 0 in practice, because the client only fills the first one for these
# actions. Three rooms were shipped broken this way:
#
#   9.654/9.656  integrity SELFTEXT/BASELINE/SYSCALL read b  -> 'baseline sys'
#                captured OUR OWN .text; 'syscall capture' only reported.
#   9.657        fixed integrity to read a (ARGUMENT MAPPING note).
#   9.659        vprobe SOURCE/ABTEST/FORCE read b           -> 'force alt'
#                acted as release, 'abtest force' ran unforced.
#
# The rule this file enforces is deliberately narrow and mechanical: every
# helper that control_device.c calls in that shifted shape must carry the
# marker ARGUMENT MAPPING in its body, written where the mapping is decided.
# The marker is not ceremony -- writing it forces the author to state which
# letter means what, which is exactly the sentence that was wrong in 9.659
# ("the slot index rides in b, because a already carries the action").

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$hv   = Join-Path $repo 'hv'
$nl   = [char]10

function Get-ShiftedFindings([string]$controlText, [hashtable]$bodies) {
    $findings = @()
    $names = @()
    foreach ($m in [regex]::Matches($controlText, '([A-Za-z_][A-Za-z0-9_]*_op)\s*\(\s*\(uint32_t\)\s*a\b')) {
        $names += $m.Groups[1].Value
    }
    $names = @($names | Sort-Object -Unique)
    foreach ($n in $names) {
        if (-not $bodies.ContainsKey($n)) {
            $findings += "dispatcher $n is called from control_device.c with the shifted (action,a,b) shape but no definition was found in hv/"
            continue
        }
        $body = $bodies[$n]
        if ($body -notmatch 'ARGUMENT MAPPING') {
            $findings += "dispatcher $n takes over the caller's letters a/b but its body carries no ARGUMENT MAPPING note - state which letter is which, or rename the parameters"
        }
    }
    return ,@($findings, $names)
}

function Get-DispatcherBodies([string[]]$texts) {
    $bodies = @{}
    foreach ($t in $texts) {
        foreach ($m in [regex]::Matches($t, '(?m)^int\s+([A-Za-z_][A-Za-z0-9_]*_op)\s*\(\s*uint32_t\s+action\s*,\s*uint64_t\s+a\s*,\s*uint64_t\s+b\b')) {
            $name  = $m.Groups[1].Value
            $start = $m.Index
            $depth = 0
            $i     = $start
            $opened = $false
            while ($i -lt $t.Length) {
                $c = $t[$i]
                if ($c -eq [char]'{') { $depth++; $opened = $true }
                elseif ($c -eq [char]'}') {
                    $depth--
                    if ($opened -and $depth -eq 0) { break }
                }
                $i++
            }
            $len = [Math]::Min($i - $start + 1, $t.Length - $start)
            $bodies[$name] = $t.Substring($start, $len)
        }
    }
    return $bodies
}

# ---------------------------------------------------------------- self test
$selftest = 0
function Check([string]$label, [bool]$ok) {
    if ($ok) { Write-Host "[SELFTEST-PASS] $label" }
    else     { Write-Host "[SELFTEST-FAIL] $label"; $script:selftest++ }
}

$ctrl = 'ok = yghv_demo_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);'
$bad  = [string]::Join($nl, @(
    'int yghv_demo_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out) {',
    '    return vp_force(a, out);',
    '}',
    ''))
$good = [string]::Join($nl, @(
    'int yghv_demo_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out) {',
    '    /* ARGUMENT MAPPING: a is the caller first argument. */',
    '    return vp_force(a, out);',
    '}',
    ''))

$r = Get-ShiftedFindings $ctrl (Get-DispatcherBodies @($bad))
Check 'a dispatcher with no note is caught' ($r[0].Count -eq 1)
$r = Get-ShiftedFindings $ctrl (Get-DispatcherBodies @($good))
Check 'the same dispatcher with the note is silent' ($r[0].Count -eq 0)
$r = Get-ShiftedFindings $ctrl @{}
Check 'a dispatcher with no definition is caught' ($r[0].Count -eq 1)
$r = Get-ShiftedFindings 'ok = plain_call(b, c);' (Get-DispatcherBodies @($bad))
Check 'an ordinary call is not a shifted dispatcher' ($r[0].Count -eq 0)
$decoy = [string]::Join($nl, @('/* ARGUMENT MAPPING mentioned up here only */', '')) + $bad
$r = Get-ShiftedFindings $ctrl (Get-DispatcherBodies @($decoy))
Check 'a note outside the body does not clear it' ($r[0].Count -eq 1)

if ($selftest -ne 0) {
    Write-Host "[FAIL] shifted args: $selftest self-test(s) failed"
    exit 1
}

# ------------------------------------------------------------- tree scan
$texts = @()
foreach ($f in (Get-ChildItem -Path $hv -Recurse -Filter '*.c' -File)) {
    $texts += [System.IO.File]::ReadAllText($f.FullName)
}
# 9.705: control_device.c moved out of hv/ -- look it up instead of assuming a depth.
$controldevicecPath = @(Get-ChildItem -Path $hv -Recurse -Filter "control_device.c" -File | Select-Object -First 1)
if ($controldevicecPath.Count -eq 0) { throw "control_device.c not found under hv/" }
$ctrlPath = $controldevicecPath.FullName
if (-not (Test-Path $ctrlPath)) {
    Write-Host "[FAIL] shifted args: control_device.c not found"
    exit 1
}
$ctrlText = [System.IO.File]::ReadAllText($ctrlPath)
$res = Get-ShiftedFindings $ctrlText (Get-DispatcherBodies $texts)
$problems = $res[0]
$names    = $res[1]

if ($problems.Count -gt 0) {
    foreach ($p in $problems) { Write-Host "[FAIL] shifted args: $p" }
    exit 1
}
Write-Host ("[PASS] shifted args: {0} shifted dispatcher(s) ({1}) all carry the mapping note" -f $names.Count, ($names -join ', '))
exit 0