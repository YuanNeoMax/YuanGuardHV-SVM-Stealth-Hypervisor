$ErrorActionPreference = 'Stop'

# island_alloc_check.ps1 -- 9.677
#
# WHY THIS EXISTS
#
# tests/island_write_check.ps1 (9.650) forbids memory WRITES on a VMEXIT path,
# because 9.373 measured 0x139 at 20 Hz for one yghv_pa_write() from a #BP exit.
# Writes were only half of it. 2026-11-22 10:02 measured the other half: the #BP
# leaf flip called npt_split_2mb_to_4kb(), which allocated a page table with
# MmAllocateContiguousMemory() from inside the exit, and the machine rebooted
# with 0x139 MISSING_GSFRAME_STACKPTR -- the allocation never returned.
#
# 9.676 fixed that one call site. A static read of the tree then found the same
# allocation reachable from four more island paths (the guard/protect *_bare
# helpers and npt_map_page). 9.677 moved the rule into the primitive
# (npt_split_4k_safe refuses above PASSIVE) and this checker is what keeps the
# rule from being undone by the next edit: an ALLOCATION on a VMEXIT path is the
# same reboot as a write, and it is just as invisible in review.
#
# THE RULE ENFORCED HERE
#   Build the call graph of hv/, take the island set (everything reachable from
#   an Sv* VMEXIT root), and require that NO allocation API is reachable along a
#   path that has not been explicitly exempted. Exemption is per CALL SITE, not
#   per function: a call whose line, or one of the three lines above it, carries
#   the marker
#
#       YGHV-ISLAND-ALLOC-OK: <why this cannot allocate here>
#
#   is not traversed. That is how npt_split_4k_safe() carries its own proof: the
#   call to npt_split_2mb_to_4kb() sits behind an IRQL guard in the same
#   function, and the marker names that guard. Marking a site does not silence
#   the site -- the allocation it reaches is simply not followed, so any UNMARKED
#   route to the same allocation is still a finding.
#
# WHAT THIS DOES NOT DO
#   It reads text. A call through a function pointer is invisible. The API list
#   is a list: a new allocating primitive is not policed until it is named here.
#   And a marker is a claim -- the checker verifies that the exempted call is
#   reachable only through a marked site, not that the reason in the comment is
#   true. The reason is what a reviewer has to read.

$allocApis = @(
    'MmAllocateContiguousMemory',
    'MmAllocateContiguousMemorySpecifyCache',
    'MmAllocatePagesForMdl',
    'MmAllocatePagesForMdlEx',
    'ExAllocatePoolWithTag',
    'ExAllocatePoolWithQuotaTag',
    'ExAllocatePool2',
    'ExAllocatePool3',
    'MmAllocateMappingAddress',
    'IoAllocateMdl',
    'npt_alloc_table',
    'npt_split_2mb_to_4kb'
)

$MARKER = 'YGHV-ISLAND-ALLOC-OK'
$MARKER_WINDOW = 3         # the call line plus this many lines above it

$apAlt = ($allocApis | ForEach-Object { [regex]::Escape($_) }) -join '|'
$allocRe = [regex]::new('\b(?:' + $apAlt + ')\s*\(')
$callRe = [regex]::new('\b(\w+)\s*\(')

# Comments are blanked out in place (same length, newlines kept) so that a call
# offset is valid in both the code view and the raw text. The marker lives in a
# comment, so the raw text is what gets searched for it.
function New-Masked([string]$Text) {
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', { param($m) [regex]::Replace($m.Value, '[^\r\n]', ' ') })
    $t = [regex]::Replace($t, '//[^\r\n]*', { param($m) [regex]::Replace($m.Value, '[^\r\n]', ' ') })
    return $t
}

function New-LineStarts([string]$Text) {
    $starts = New-Object 'System.Collections.Generic.List[int]'
    $starts.Add(0)
    $lf = [char]10
    for ($i = 0; $i -lt $Text.Length; $i++) {
        if ($Text[$i] -eq $lf) { $starts.Add($i + 1) }
    }
    return $starts
}

function Get-LineOf($starts, [int]$offset) {
    $lo = 0; $hi = $starts.Count - 1
    while ($lo -lt $hi) {
        $mid = [int](($lo + $hi + 1) / 2)
        if ($starts[$mid] -le $offset) { $lo = $mid } else { $hi = $mid - 1 }
    }
    return $lo
}

function Get-Definitions($files) {
    $defs = @{}
    for ($fi = 0; $fi -lt $files.Count; $fi++) {
        $code = $files[$fi].Mask
        foreach ($m in [regex]::Matches($code, '(?m)^[\w\*\s]*?\b(\w+)\s*\([^;{]*?\)\s*\{')) {
            $name = $m.Groups[1].Value
            if ($name -match '^(if|for|while|switch|return|else|sizeof)$') { continue }
            if ($defs.ContainsKey($name)) { continue }
            $start = $m.Index
            $depth = 0; $end = -1
            for ($k = $start; $k -lt $code.Length; $k++) {
                if ($code[$k] -eq '{') { $depth++ }
                elseif ($code[$k] -eq '}') { $depth--; if ($depth -eq 0) { $end = $k; break } }
            }
            if ($end -lt 0) { continue }
            $defs[$name] = @{ Body = $code.Substring($start, $end - $start); Start = $start; File = $fi }
        }
    }
    return $defs
}

# Is the call at $absOffset exempt? The marker must be on its line or within
# $MARKER_WINDOW lines above it -- a marker buried further up is not a claim
# about this call. The window also stops at the function's opening brace: a
# marker in the PREVIOUS function is not a claim about this one, and without
# that bound a short function following a marked one inherited its exemption.
function Test-Exempt($files, [int]$fileIndex, [int]$absOffset, [int]$scopeStart) {
    $f = $files[$fileIndex]
    $line = Get-LineOf $f.LineStarts $absOffset
    $lo = [Math]::Max(0, $line - $MARKER_WINDOW)
    $from = [Math]::Max($f.LineStarts[$lo], $scopeStart)
    $to = [Math]::Min($f.Raw.Length, $absOffset)
    if ($to -le $from) { return $false }
    return $f.Raw.Substring($from, $to - $from).Contains($MARKER)
}

# Returns @{ Findings = strings; Island = island size; Sites = alloc sites seen }
function Get-Findings($files) {
    $defs = Get-Definitions $files
    $found = New-Object 'System.Collections.Generic.List[string]'
    $allSites = 0

    # 9.650's lesson, kept: -cmatch, not -match. PowerShell's -match is
    # case-INSENSITIVE, so '^Sv' would also select every svm_* helper.
    $roots = @($defs.Keys | Where-Object { $_ -cmatch '^Sv' })

    # Reachability over UNMARKED call edges only.
    $seen = @{}
    $queue = New-Object 'System.Collections.Generic.Queue[string]'
    foreach ($r in $roots) {
        if ($defs.ContainsKey($r) -and -not $seen.ContainsKey($r)) { $seen[$r] = $true; $queue.Enqueue($r) }
    }
    while ($queue.Count -gt 0) {
        $n = $queue.Dequeue()
        $d = $defs[$n]
        foreach ($c in $callRe.Matches($d.Body)) {
            $callee = $c.Groups[1].Value
            if (-not $defs.ContainsKey($callee)) { continue }
            if ($seen.ContainsKey($callee)) { continue }
            if (Test-Exempt $files $d.File ($d.Start + $c.Index) $d.Start) { continue }
            $seen[$callee] = $true
            $queue.Enqueue($callee)
        }
    }

    # 9.677: the tree-wide count is separate from the island count. After the
    # pool landed, ZERO allocation sites are reachable from an exit -- which is the
    # goal state, not a parse failure -- so "Sites" can no longer prove the API
    # regex matched anything. This second number does that: it counts every
    # allocation call in every definition, island or not.
    foreach ($name in $defs.Keys) {
        foreach ($h in $allocRe.Matches($defs[$name].Body)) { $allSites++ }
    }

    # A finding is an UNMARKED allocation call inside an island function.
    $sites = 0
    foreach ($name in ($seen.Keys | Sort-Object)) {
        $d = $defs[$name]
        foreach ($h in $allocRe.Matches($d.Body)) {
            $sites++
            if (Test-Exempt $files $d.File ($d.Start + $h.Index) $d.Start) { continue }
            $api = $h.Value.TrimEnd('(').Trim()
            $found.Add(('{0} calls {1} and {0} is reachable from a VMEXIT root (an exit runs at DISPATCH with GIF=0 and a small host stack; 9.373 measured 0x139 for a write there, and 2026-11-22 10:02 measured the same 0x139 for an ALLOCATION there)' -f $name, $api))
        }
    }
    return @{ Findings = $found; Island = $seen.Count; Sites = $sites; AllSites = $allSites }
}

function New-Files([string[]]$texts) {
    $files = New-Object 'System.Collections.Generic.List[object]'
    foreach ($t in $texts) {
        $files.Add(@{ Raw = $t; Mask = (New-Masked $t); LineStarts = (New-LineStarts $t) })
    }
    # ,$files keeps the LIST: a bare `return $files` is unrolled by the pipeline, and
    # with one file it collapses into that file's hashtable (Count = number of keys).
    # The self-test caught exactly that -- every positive case reported "not caught".
    return ,$files
}

# ------------------------------------------------------------ self-test
$selfCases = @(
    @{ Name = 'the 10:02 shape: an exit splits a 2MB page'
       Texts = @('void SvHandleVmExit(void) { Flip(); }
int Flip(void) { return npt_split_2mb_to_4kb(m, g); }')
       Expect = $true },
    @{ Name = 'the same call behind a marked guard'
       Texts = @('void SvHandleVmExit(void) { Flip(); }
int Flip(void) {
    /* YGHV-ISLAND-ALLOC-OK: refused above PASSIVE by the IRQL test below */
    return npt_split_2mb_to_4kb(m, g);
}')
       Expect = $false },
    @{ Name = 'a PASSIVE-only helper that no exit can reach'
       Texts = @('void SvHandleVmExit(void) { Done(); }
void Done(void) { }
int Arm(void) { return MmAllocateContiguousMemory(n, hi); }')
       Expect = $false },
    @{ Name = 'two hops with no marker anywhere'
       Texts = @('void SvHandleCpuid(void) { A(); }
void A(void) { B(); }
void B(void) { MmAllocateContiguousMemory(n, hi); }')
       Expect = $true },
    @{ Name = 'a marker far above the call, inside the same function, is not a claim about it'
       Texts = @('void SvHandleVmExit(void) { Flip(); }
int Flip(void) {
    /* YGHV-ISLAND-ALLOC-OK: stale note */



    return npt_split_2mb_to_4kb(m, g);
}')
       Expect = $true },
    @{ Name = 'an unmarked second route to a marked allocation is still a finding'
       Texts = @('void SvHandleVmExit(void) { Safe(); Also(); }
int Safe(void) {
    /* YGHV-ISLAND-ALLOC-OK: guarded */
    return npt_split_2mb_to_4kb(m, g);
}
int Also(void) { return npt_split_2mb_to_4kb(m, g); }')
       Expect = $true },
    @{ Name = 'reads are allowed (MmCopyMemory is verified at DISPATCH)'
       Texts = @('void SvHandleCpuid(void) { yghv_pa_read(pa, d, n); }
int yghv_pa_read(unsigned long long pa, void *d, unsigned long n) { return 1; }')
       Expect = $false },
    @{ Name = 'an allocation API named only in a comment'
       Texts = @('void SvHandleCpuid(void) { /* MmAllocateContiguousMemory(n, hi) used to be here */ }')
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $r = Get-Findings (New-Files $c.Texts)
    $hit = $r.Findings.Count -gt 0
    if ($c.Expect) {
        if ($hit) { Write-Host ('[PASS] self-test: {0} was caught' -f $c.Name) }
        else { $selfFailures.Add(('self-test: {0} was NOT caught' -f $c.Name)) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'island_alloc_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw "island_alloc_check: no hv directory under $root" }
$paths = @(Get-ChildItem -Path $hv -Recurse -Include *.c, *.cpp | ForEach-Object { $_.FullName })
if ($paths.Count -lt 10) { throw "island_alloc_check: only $($paths.Count) source file(s) under $hv - wrong tree?" }
$files = New-Files @($paths | ForEach-Object { Get-Content -LiteralPath $_ -Raw })

$result = Get-Findings $files
# Blind-gate guards. After 9.677 the tree has exactly one allocation site inside
# the island (npt_split_4k_safe's own marked split), so "Sites >= 3" would refuse
# to report on a correct tree. The island size is what proves the graph was built:
# 123 functions the first time it was measured, and the failure mode this guards
# against (roots not matched) collapses it to a handful.
if ($result.Island -lt 60) { throw "island_alloc_check: only $($result.Island) island function(s) - the VMEXIT roots are not being found, refusing to report" }
if ($result.AllSites -lt 3) { throw "island_alloc_check: only $($result.AllSites) allocation call site(s) in the whole tree - the API regex is not matching, refusing to report" }

if ($result.Findings.Count -gt 0) {
    foreach ($f in $result.Findings) { Write-Host "[FAIL] $f" }
    Write-Host ("island alloc: {0} problem(s) -- an allocation on a VMEXIT path is the 2026-11-22 10:02 reboot" -f $result.Findings.Count)
    exit 1
}
if ($result.Sites -eq 0) {
    Write-Host ("[PASS] island alloc: no allocation is reachable from a VMEXIT root ({0} of {1} allocation call site(s) are inside the island; {2} function(s) in the island set)" -f $result.Sites, $result.AllSites, $result.Island)
} else {
    Write-Host ("[PASS] island alloc: {0} allocation call site(s) inside the island, every one carries a YGHV-ISLAND-ALLOC-OK marker ({1} site(s) tree-wide, {2} function(s) reachable from a VMEXIT root)" -f $result.Sites, $result.AllSites, $result.Island)
}
exit 0
