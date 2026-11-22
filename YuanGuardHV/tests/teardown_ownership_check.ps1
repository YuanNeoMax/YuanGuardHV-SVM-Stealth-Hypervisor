$ErrorActionPreference = 'Stop'

# teardown_ownership_check.ps1 -- 9.690
#
# WHY THIS EXISTS
#
# 9.689 paired every registration with a cancellation the unload path can reach.
# It could not see the other half of the same story: what a FEATURE takes while
# it runs and never gives back, because no unload path knows it exists.
#
# Measured twice in this project:
#
#   * A shadow frame per armed INT3 slot. yghv_bp_remove() and
#     yghv_bp_clear_mode() both released it (9.674), so the tree looked correct -
#     but DriverUnload called neither, so a load/arm/unload cycle kept the frame
#     owned. The ownership registry holds 24 frames, so after enough cycles
#     yghv_view_own_frame() refuses and every later INT3 arm returns -10: the
#     leak reports itself as a broken feature. (9.690)
#   * The clone NPT table. npt_init(&g_npt_alt, ...) runs on every load and
#     npt_cleanup() was called for g_npt and nothing else, so the whole clone
#     leaked per load/unload cycle. (9.690)
#
# Both are invisible to the compiler and to the kernel, and both are textually
# obvious once you ask the right question - which is what this asks.
#
# THE RULES
#   Let U = the closure of functions reachable from DriverUnload.
#
#   R1  Frames, per FILE: a file that claims a frame (yghv_view_own_frame) must
#       define a function in U that gives one back (yghv_view_disown_frame).
#       Per file, not per tree, because 9.690 was exactly that: the release
#       existed in mem_bp.c and was simply not on the unload path, while another
#       feature's release was - a tree-wide rule passed the broken tree.
#   R2  Tables, per NAME: for every npt_init(&X, U must contain npt_cleanup(&X.
#       A table meant to outlive the image says so with YGHV-NPT-PERMANENT on the
#       same line as its npt_init.
#
# DECLARATIONS ARE NOT CALLS. An `extern void f(void);` inside a function body
# reads exactly like a call to a text matcher, and it made the first version of
# this gate pass a tree with the calls deleted (measured: R2 was satisfied by the
# extern declaration alone). Extern declaration lines are removed before the
# closure is built.
#
# WHAT THIS DOES NOT DO
#   * It reads text: a release reached through a function pointer is invisible,
#     and so is one that exists in U but sits behind a branch that does not always
#     run (hv/main.c skips the NPT cleanups when a core is still inside vmrun -
#     that path leaks on purpose).
#   * R1 asks whether the FILE has a release on the path, not whether every claim
#     site does. The per-slot INT3 question belongs to
#     tests/shadow_release_check.ps1 (9.674).

# Comments are removed but their NEWLINES and extern declarations are kept in
# place, so line N of the stripped text is line N of the raw text: R2 reads the
# pattern from code (a comment that mentions npt_init is not a table) and the
# PERMANENT marker from the raw line (the marker is a comment).
function Strip-Comments([string]$Text) {
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
    $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
    # A declaration reads like a call to a text matcher. Measured: an
    # `extern void f(void);` inside DriverUnload alone satisfied R2 for a tree
    # whose actual call had been deleted, so declarations go before the closure
    # is built. Blanked in place to keep the line count for R2.
    $t = [regex]::Replace($t, '\bextern\b[^;{}]*;', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
    return $t
}

# Returns @{ Defs = name -> body; Where = name -> index of the text it came from }
function Get-Definitions([string[]]$texts) {
    $defs = @{}
    $where = @{}
    for ($i = 0; $i -lt $texts.Count; $i++) {
        $code = Strip-Comments $texts[$i]
        foreach ($m in [regex]::Matches($code, '(?m)^[\w\*\s]*?\b(\w+)\s*\([^;{]*?\)\s*\{')) {
            $name = $m.Groups[1].Value
            if ($name -match '^(if|for|while|switch|return|else|sizeof)$') { continue }
            if ($defs.ContainsKey($name)) { continue }
            $start = $m.Index
            $depth = 0
            $end = -1
            for ($k = $start; $k -lt $code.Length; $k++) {
                if ($code[$k] -eq '{') { $depth++ }
                elseif ($code[$k] -eq '}') { $depth--; if ($depth -eq 0) { $end = $k; break } }
            }
            if ($end -lt 0) { continue }
            $defs[$name] = $code.Substring($start, $end - $start)
            $where[$name] = $i
        }
    }
    return @{ Defs = $defs; Where = $where }
}

function Get-Closure([hashtable]$defs, [string[]]$roots) {
    $seen = @{}
    $queue = New-Object 'System.Collections.Generic.Queue[string]'
    foreach ($r in $roots) { if ($defs.ContainsKey($r) -and -not $seen.ContainsKey($r)) { $seen[$r] = $true; $queue.Enqueue($r) } }
    while ($queue.Count -gt 0) {
        $n = $queue.Dequeue()
        foreach ($c in [regex]::Matches($defs[$n], '\b(\w+)\s*\(')) {
            $callee = $c.Groups[1].Value
            if ($seen.ContainsKey($callee)) { continue }
            if (-not $defs.ContainsKey($callee)) { continue }
            $seen[$callee] = $true
            $queue.Enqueue($callee)
        }
    }
    return $seen
}

# Returns @{ Findings; Notes; Unload; Claims; Tables }
function Get-Findings([hashtable]$Defs, [hashtable]$Where, [string[]]$Raw, [string[]]$Names) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $notes = New-Object 'System.Collections.Generic.List[string]'
    $unload = Get-Closure $Defs @('DriverUnload')

    # ---- R1: a file that claims a frame must own a release in U
    $claims = 0
    for ($i = 0; $i -lt $Raw.Count; $i++) {
        $rawLines = @($Raw[$i] -split ([string][char]10))
        $codeLines = @((Strip-Comments $Raw[$i]) -split ([string][char]10))
        $site = 0
        $exempt = 0
        for ($li = 0; $li -lt $codeLines.Count; $li++) {
            $line = $codeLines[$li]
            if ($line -notmatch '\byghv_view_own_frame\s*\(') { continue }
            # A definition or a prototype names the same identifier as a call. Skip
            # the line-start form; `extern` is already blanked by Strip-Comments.
            if ($line -match '^\s*[A-Za-z_][\w\s\*]*\byghv_view_own_frame\s*\(') { continue }
            # The marker is a comment, so it is read from the raw lines - and a short
            # comment normally sits just above the call, not on it.
            $marked = $false
            for ($w = $li - 4; $w -le $li; $w++) {
                if ($w -lt 0 -or $w -ge $rawLines.Count) { continue }
                if ($rawLines[$w].Contains('YGHV-UNLOAD-FREE-OK')) { $marked = $true; break }
            }
            $n = ([regex]::new('\byghv_view_own_frame\s*\(')).Matches($line).Count
            if ($marked) { $exempt += $n; continue }
            $n = ([regex]::new('\byghv_view_own_frame\s*\(')).Matches($line).Count
            $site += $n
        }
        if ($site -eq 0) {
            if ($exempt -gt 0) { $notes.Add(('frames: {0} claim(s), marked caller-owned' -f $exempt)) }
            continue
        }
        $claims += $site
        $who = ''
        if ($Names -and $i -lt $Names.Count) { $who = $Names[$i] } else { $who = ('source #' + $i) }
        $released = $false
        foreach ($n in $unload.Keys) {
            if ($Where[$n] -ne $i) { continue }
            if ([regex]::new('\byghv_view_disown_frame\s*\(').IsMatch($Defs[$n])) { $released = $true; break }
        }
        if ($released) { $notes.Add(('frames: {0} claim(s) in {1}, released from DriverUnload' -f $site, $who)); continue }
        $found.Add(('frames: {0} claim(s) in {1}, and no function in that file releases a frame on the unload path -- every load/arm/unload cycle keeps a registry slot (the arm then fails -10)' -f $site, $who))
    }

    # ---- R2: a table built on load needs its own cleanup in U
    $tables = 0
    for ($i = 0; $i -lt $Raw.Count; $i++) {
        $rawLines = @($Raw[$i] -split ([string][char]10))
        $codeLines = @((Strip-Comments $Raw[$i]) -split ([string][char]10))
        $uText = ''
        foreach ($n in $unload.Keys) { if ($Where[$n] -eq $i) { $uText += $Defs[$n] } }
        for ($li = 0; $li -lt $codeLines.Count; $li++) {
            $rawLine = ''
            if ($li -lt $rawLines.Count) { $rawLine = $rawLines[$li] }
            # Two inits can share a line; match all of them or the second table is
            # never judged (measured: a self-test case passed for the wrong reason).
            foreach ($m in [regex]::Matches($codeLines[$li], '\bnpt_init\s*\(\s*&\s*(\w+)')) {
                $tbl = $m.Groups[1].Value
                $tables++
                if ($rawLine.Contains('YGHV-NPT-PERMANENT')) {
                    $notes.Add(('table {0}: built on load, declared permanent' -f $tbl))
                    continue
                }
                $clean = [regex]::new(('\bnpt_cleanup\s*\(\s*&\s*' + [regex]::Escape($tbl) + '\b'))
                $anywhere = $false
                foreach ($n in $unload.Keys) { if ($clean.IsMatch($Defs[$n])) { $anywhere = $true; break } }
                if ($anywhere) { $notes.Add(('table {0}: freed from DriverUnload' -f $tbl)); continue }
                $found.Add(('table {0}: npt_init on load, and no npt_cleanup(&{0}) reachable from DriverUnload -- the whole table leaks per cycle' -f $tbl))
            }
        }
    }

    return @{ Findings = $found; Notes = $notes; Unload = $unload.Count; Claims = $claims; Tables = $tables }
}

# ------------------------------------------------------------ self-test
$selfCases = @(
    @{ Name = 'a claim and a release in the same file, on the unload path'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { yghv_view_disown_frame(pa); }
void Arm(void) { yghv_view_own_frame(pa, T); }')
       Expect = $false }
    @{ Name = 'a claim whose release lives on a path the unload never reaches'
       Texts = @('void DriverUnload(void) { LegacyStop(); }', 'void LegacyStop(void) { }', 'void Remove(void) { yghv_view_disown_frame(pa); }', 'void Arm(void) { yghv_view_own_frame(pa, T); }')
       Expect = $true }
    @{ Name = 'two features: one releases on unload, the other does not (the tree-wide rule passed this)'
       Texts = @('void DriverUnload(void) { A(); }', 'void A(void) { yghv_view_disown_frame(pa); }', 'void ArmA(void) { yghv_view_own_frame(pa, T); }', 'void ArmB(void) { yghv_view_own_frame(pb, T); }')
       Expect = $true }
    @{ Name = 'a table built on load with no cleanup anywhere'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { }', 'int Init(void) { return npt_init(&g_npt_alt, 0x8000000000ULL); }')
       Expect = $true }
    @{ Name = 'a table freed two hops down the unload path'
       Texts = @('void DriverUnload(void) { A(); }', 'void A(void) { B(); }', 'void B(void) { npt_cleanup(&g_npt_alt); }', 'int Init(void) { return npt_init(&g_npt_alt, 0x8000000000ULL); }')
       Expect = $false }
    @{ Name = 'a table declared permanent at its init'
       Texts = @('void DriverUnload(void) { }', 'int Init(void) { return npt_init(&g_page, 0); } /* YGHV-NPT-PERMANENT: outlives the image */')
       Expect = $false }
    @{ Name = 'two tables, only one of them freed'
       Texts = @('void DriverUnload(void) { npt_cleanup(&g_npt); }', 'int Init(void) { npt_init(&g_npt, 0); return npt_init(&g_npt_alt, 0); }')
       Expect = $true }
    @{ Name = 'the cleanup named only in an extern declaration (a declaration is not a call)'
       Texts = @('void DriverUnload(void) { extern void yghv_protect_alt_cleanup(void); }', 'void yghv_protect_alt_cleanup(void) { npt_cleanup(&g_npt_alt); }', 'int Init(void) { return npt_init(&g_npt_alt, 0); }')
       Expect = $true }
    @{ Name = 'a table named only in a comment (the comment is not a table)'
       Texts = @('void DriverUnload(void) { }', '/* 9.690: init calls npt_init(&g_npt_alt, ...) somewhere else */', 'int Init(void) { return npt_init(&g_npt, 0); /* YGHV-NPT-PERMANENT: fine */ }')
       Expect = $false }
    @{ Name = 'neither a claim nor a table: nothing to say'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { }', 'void Arm(void) { }')
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $pack = Get-Definitions $c.Texts
    $r = Get-Findings $pack.Defs $pack.Where $c.Texts @()
    $hit = $r.Findings.Count -gt 0
    if ($c.Expect) {
        if ($hit) { Write-Host ('[PASS] self-test: {0} was caught' -f $c.Name) }
        else { $selfFailures.Add(('self-test: {0} was NOT caught' -f $c.Name)) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'teardown_ownership_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw "teardown_ownership_check: no hv directory under $root" }
$files = @(Get-ChildItem -Path $hv -Recurse -Include *.c, *.cpp | ForEach-Object { $_.FullName })
if ($files.Count -lt 10) { throw "teardown_ownership_check: only $($files.Count) source file(s) under $hv - wrong tree?" }
$raw = @($files | ForEach-Object { Get-Content -LiteralPath $_ -Raw })
$pack = Get-Definitions $raw

# A blind gate is worse than no gate: without DriverUnload the closure is empty and
# every rule fires. Refuse to report instead of reporting everything.
if (-not $pack.Defs.ContainsKey('DriverUnload')) { throw 'teardown_ownership_check: no DriverUnload definition found - refusing to report' }
$names = @($files | ForEach-Object { Split-Path -Leaf $_ })
$result = Get-Findings $pack.Defs $pack.Where $raw $names
if ($result.Unload -lt 20) { throw "teardown_ownership_check: the unload closure is only $($result.Unload) function(s) - DriverUnload is not being followed, refusing to report" }
if (($result.Claims + $result.Tables) -eq 0) { throw 'teardown_ownership_check: nothing to judge - no frame claim and no npt_init found, the patterns are stale, refusing to report' }

if ($result.Findings.Count -gt 0) {
    foreach ($f in $result.Findings) { Write-Host "[FAIL] $f" }
    Write-Host ('teardown ownership: {0} problem(s) - what a feature takes and never gives back reads as a broken feature later' -f $result.Findings.Count)
    exit 1
}
Write-Host ('[PASS] teardown ownership: {0} table(s) and {1} frame claim(s) inspected, all released from DriverUnload ({2} function(s) in the unload closure)' -f $result.Tables, $result.Claims, $result.Unload)
foreach ($n in $result.Notes) { Write-Host ('       {0}' -f $n) }
exit 0

