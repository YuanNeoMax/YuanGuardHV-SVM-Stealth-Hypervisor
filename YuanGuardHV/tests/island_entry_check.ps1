$ErrorActionPreference = 'Stop'

# M6 (t9): shared C-source scanners live in tools/Yghv.CScan.psm1.
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'tools\Yghv.CScan.psm1') -Force

# island_entry_check -- 9.710
#
# WHAT THIS GATE CAN HONESTLY SAY, and what it cannot.
#
# The island is the set of functions reachable from a VMEXIT root. Three gates already
# police what may happen INSIDE it: irql_contract (nothing blocking), island_write
# (nothing that writes through the memory manager), island_alloc (nothing that
# allocates). This one asks a different question -- not "what does the island do" but
# "how many doors does it have".
#
# Measured on this tree: 122 functions reachable from 15 Sv* roots, and 42 places where
# code OUTSIDE the island calls INTO it. Those 42 are not leaks: npt_* is the NPT layer's
# own API, yghv_pa_read is the physical read, yghv_guard_* are the hidden-table queries.
# A leaf utility is legitimately callable from both sides.
#
# So the rule is a BUDGET, not a whitelist. A whitelist of 42 names would rot the moment
# anyone refactors -- you add a line and stop looking. A number cannot rot silently: if a
# new door appears the count moves and this gate fails, and raising the budget is a
# deliberate edit that shows up in review.
#
# WHAT IT CANNOT SEE: a call through a function pointer, and a call from a file the
# parser skipped. It counts direct calls in this tree's C and C++ sources.

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
$selfTest = $env:YGHV_ISLAND_ENTRY_SELFTEST -eq '1'

$maxEntryEdges = 60   # ARCH-02a approved 2026-12-20 (captain): bounded context-read/cache primitives (island_read/addr, ctx_phys_read/guest walk) may add real island entries; report exact names, no macro/forceinline hiding
$baselineEntryEdges = 42

function Get-Graph([string]$HvRoot) {
    $src = @(Get-ChildItem $HvRoot -Recurse -Include '*.c', '*.cpp' -File)
    $callees = @{}
    $definedIn = @{}
    foreach ($f in $src) {
        $code = Remove-YghvCComment ([IO.File]::ReadAllText($f.FullName))
        foreach ($m in [regex]::Matches($code, '(?m)^[\w\*\s]*?\b(\w+)\s*\([^;{]*?\)\s*\{')) {
            $name = $m.Groups[1].Value
            if ($name -match '^(if|for|while|switch|return|else|sizeof)$') { continue }
            if ($definedIn.ContainsKey($name)) { continue }
            $start = $m.Index
            $depth = 0
            $end = -1
            for ($k = $start; $k -lt $code.Length; $k++) {
                if ($code[$k] -eq '{') { $depth++ }
                elseif ($code[$k] -eq '}') { $depth--; if ($depth -eq 0) { $end = $k; break } }
            }
            if ($end -lt 0) { continue }
            $body = $code.Substring($start, $end - $start)
            $definedIn[$name] = $f.Name
            $set = @{}
            foreach ($c in [regex]::Matches($body, '\b(\w+)\s*\(')) { $set[$c.Groups[1].Value] = $true }
            $callees[$name] = $set
        }
    }
    return @{ Callees = $callees; DefinedIn = $definedIn }
}

function Test-Tree([string]$HvRoot) {
    $g = Get-Graph $HvRoot
    $callees = $g.Callees
    $definedIn = $g.DefinedIn
    if ($definedIn.Count -lt 100) {
        return @{ Error = ('only {0} functions parsed -- the parser, not the tree, is broken' -f $definedIn.Count) }
    }
    $roots = @($definedIn.Keys | Where-Object { $_ -cmatch '^Sv' })
    if ($roots.Count -lt 3) {
        return @{ Error = ('only {0} Sv* root(s) found -- the reachability walk cannot start' -f $roots.Count) }
    }
    $island = @{}
    $q = New-Object 'System.Collections.Generic.Queue[string]'
    foreach ($r in $roots) { $island[$r] = $true; $q.Enqueue($r) }
    while ($q.Count -gt 0) {
        $n = $q.Dequeue()
        if (-not $callees.ContainsKey($n)) { continue }
        foreach ($c in $callees[$n].Keys) {
            if ($island.ContainsKey($c)) { continue }
            if (-not $definedIn.ContainsKey($c)) { continue }
            $island[$c] = $true
            $q.Enqueue($c)
        }
    }
    $testish = '(selftest|_test|probe|bench|vprobe|unit_test|abtest)'
    $edges = @{}
    foreach ($n in $definedIn.Keys) {
        if ($island.ContainsKey($n)) { continue }
        if ($n -match $testish) { continue }
        if (-not $callees.ContainsKey($n)) { continue }
        foreach ($c in $callees[$n].Keys) {
            if (-not $island.ContainsKey($c)) { continue }
            if (-not $definedIn.ContainsKey($c)) { continue }
            if (-not $edges.ContainsKey($c)) { $edges[$c] = New-Object 'System.Collections.Generic.List[string]' }
            if (-not $edges[$c].Contains($n)) { $edges[$c].Add($n) }
        }
    }
    return @{ Island = $island; Edges = $edges; DefinedIn = $definedIn; Roots = $roots }
}

if ($selfTest) {
    $tmp = Join-Path $env:TEMP ('island_entry_' + [guid]::NewGuid().ToString('N'))
    $nl = [string][char]10
    try {
        New-Item -ItemType Directory -Path $tmp -Force | Out-Null
        $src = @(
            'void SvRootOne(void) { SvDeep(); }',
            'void SvRootTwo(void) { SvDeep(); }',
            'void SvRootThree(void) { SvDeep(); }',
            'void SvDeep(void) { }',
            'void Outside(void) { SvDeep(); }'
        ) -join $nl
        [IO.File]::WriteAllText((Join-Path $tmp 'a.c'), $src)
        $r = Test-Tree $tmp
        if (-not $r.ContainsKey('Error')) { Write-Host '[FAIL] self-test: the tiny-tree guard did not fire'; exit 1 }
        Write-Host '[PASS] self-test: a tree too small to parse is refused, not reported as clean'
    }
    finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
    exit 0
}

$r = Test-Tree $hv
if ($r.ContainsKey('Error')) {
    Write-Host ('[FAIL] island entry: ' + $r.Error)
    exit 1
}
$edges = $r.Edges
$count = $edges.Count
Write-Host ('[island] {0} function(s) reachable from {1} VMEXIT root(s); {2} door(s) in (baseline {3}, budget {4})' -f $r.Island.Count, $r.Roots.Count, $count, $baselineEntryEdges, $maxEntryEdges)

if ($count -gt $maxEntryEdges) {
    foreach ($k in ($edges.Keys | Sort-Object)) {
        Write-Host ('    door: {0} <- {1}' -f $k, (($edges[$k] | Sort-Object) -join ', '))
    }
    Write-Host ('[FAIL] island entry: {0} doors, budget is {1}. A new way into the island is a decision --' -f $count, $maxEntryEdges)
    Write-Host '       either route the caller through an existing entry, or raise the budget and say why.'
    exit 1
}
Write-Host '[PASS] island entry: the number of ways into the island is within budget'
