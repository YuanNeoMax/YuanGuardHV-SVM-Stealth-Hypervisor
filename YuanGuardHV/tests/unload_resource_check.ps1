$ErrorActionPreference = 'Stop'

# unload_resource_check.ps1 -- 9.691
#
# WHY THIS EXISTS
#
# 9.690 asked one question: what a feature takes while it runs, does the unload
# path give back? It answered it for frames and for NPT tables, because those
# were the two shapes that had already leaked here.
#
# The same question has a second half, and this project had never asked it: the
# resources the kernel hands out through an ALLOCATION or a MAPPING call. A page
# or a mapping stored in a module-level variable lives exactly as long as the
# driver does, so "nobody frees it" is not a slow leak - it is a leak per load,
# and the symptom never looks like the driver:
#
#   * MmMapIoSpace takes a system PTE. Leak a few per cycle and some unrelated
#     mapping fails to be created later, in whatever driver runs out of system
#     PTEs first. (Measured here: two APIC mappings were never unmapped, and the
#     xAPIC shadow page was never freed - 9.691.)
#   * An MDL plus a locked mapping is the same story with an address as well:
#     the reserved address is gone from the allocator's view forever.
#
# THE RULE
#
#   Let U = the closure of functions reachable from DriverUnload.
#
#   For every statement that stores the result of an allocation/mapping call
#   into a MODULE-LEVEL variable (g_...) - directly, or through a local that is
#   stored into the global in the same function - U must contain a release of
#   the matching kind whose argument names that same variable.
#
#   The matching is by FAMILY, not by "something got freed somewhere":
#       contiguous page   MmAllocateContiguousMemory  -> MmFreeContiguousMemory
#       pool block        ExAllocatePool*             -> ExFreePool*
#       IO mapping        MmMapIoSpace*               -> MmUnmapIoSpace
#       MDL               IoAllocateMdl               -> IoFreeMdl
#       locked mapping    MmMapLockedPagesSpecifyCache-> MmUnmapLockedPages
#
#   A resource that is MEANT to outlive the image - the unload record page, the
#   SVP record page whose physical address is printed so a failed boot's dump can
#   be searched for it - says so with YGHV-UNLOAD-KEEP on the line or within the
#   four above it, and the note names it.
#
# DECLARATIONS ARE NOT CALLS, and a comment is not code: extern lines are blanked
# and comments stripped before anything is matched, the way 9.690 learned to.
#
# WHAT THIS DOES NOT DO
#   * It reads text. A release behind a function pointer, or one that exists in U
#     but sits on a branch that does not always run, is not caught (hv/main.c
#     skips its cleanups when a core is still inside vmrun - that leak is on
#     purpose and is recorded in the unload trace).
#   * It only looks at stores into module-level variables. A local allocated and
#     freed inside one function is that function's business, and a pool block
#     that escapes through a struct pointer chain is out of view.
#   * It does not check that the release is CALLED on every path, only that it is
#     reachable from DriverUnload.

function Strip-Comments([string]$Text) {
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
    $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
    $t = [regex]::Replace($t, '\bextern\b[^;{}]*;', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
    return $t
}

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

$script:Family = @(
    @{ Kind = 'contiguous';     Alloc = 'MmAllocateContiguousMemory|MmAllocateContiguousNodeMemory'; Free = 'MmFreeContiguousMemory' },
    @{ Kind = 'pool';           Alloc = 'ExAllocatePoolWithTag|ExAllocatePool2|ExAllocatePoolWithQuotaTag|ExAllocatePool'; Free = 'ExFreePoolWithTag|ExFreePool' },
    @{ Kind = 'iospace';        Alloc = 'MmMapIoSpaceEx|MmMapIoSpace'; Free = 'MmUnmapIoSpace' },
    @{ Kind = 'mdl';            Alloc = 'IoAllocateMdl'; Free = 'IoFreeMdl' },
    @{ Kind = 'locked mapping'; Alloc = 'MmMapLockedPagesSpecifyCache|MmMapLockedPages'; Free = 'MmUnmapLockedPages' }
)
$script:AllocAlt = ($script:Family | ForEach-Object { $_.Alloc }) -join '|'

function Get-FamilyFor([string]$api) {
    foreach ($f in $script:Family) {
        if (($f.Alloc -split '\|') -contains $api) { return $f }
    }
    return $null
}

# Collects every global store whose value came from an allocation family.
# Returns a list of @{ File; Line; Name; Base; Kind; Text }.
function Get-Sites([string[]]$Raw, [string[]]$Names) {
    $sites = New-Object 'System.Collections.Generic.List[object]'
    for ($i = 0; $i -lt $Raw.Count; $i++) {
        $codeLines = @((Strip-Comments $Raw[$i]) -split ([string][char]10))
        $rawLines = @($Raw[$i] -split ([string][char]10))
        for ($li = 0; $li -lt $codeLines.Count; $li++) {
            $line = $codeLines[$li]
            $direct = [regex]::Match($line, ('\b(g_\w+)((?:\s*\[[^\]]*\])?(?:\s*(?:\.|->)\s*\w+)*)\s*=\s*[^;]*?\b(' + $script:AllocAlt + ')\s*\('))
            $name = $null
            $kind = $null
            if ($direct.Success) {
                $name = $direct.Groups[1].Value + $direct.Groups[2].Value.Trim()
                $fam = Get-FamilyFor $direct.Groups[3].Value
                if ($fam) { $kind = $fam.Kind }
            } else {
                $local = [regex]::Match($line, ('\b([a-z_]\w*)\s*=\s*(?:\([^)]*\)\s*)?(' + $script:AllocAlt + ')\s*\('))
                if ($local.Success) {
                    $fam = Get-FamilyFor $local.Groups[2].Value
                    $var = $local.Groups[1].Value
                    for ($j = $li; $j -lt [Math]::Min($codeLines.Count, $li + 40); $j++) {
                        $store = [regex]::Match($codeLines[$j], ('\b(g_\w+)((?:\s*\[[^\]]*\])?(?:\s*(?:\.|->)\s*\w+)*)\s*=\s*(?:\([^)]*\)\s*)?' + [regex]::Escape($var) + '\b'))
                        if ($store.Success) {
                            $name = $store.Groups[1].Value + $store.Groups[2].Value.Trim()
                            if ($fam) { $kind = $fam.Kind }
                            break
                        }
                    }
                }
            }
            if (-not $name -or -not $kind) { continue }
            $marked = $false
            for ($w = $li - 4; $w -le $li; $w++) {
                if ($w -lt 0 -or $w -ge $rawLines.Count) { continue }
                if ($rawLines[$w].Contains('YGHV-UNLOAD-KEEP')) { $marked = $true; break }
            }
            $who = ''
            if ($Names -and $i -lt $Names.Count) { $who = $Names[$i] } else { $who = ('source #' + $i) }
            $sites.Add([pscustomobject]@{
                File = $who; Line = $li + 1; Name = $name
                Base = ($name -split '[\.\[]')[0]; Kind = $kind
                Text = $line.Trim(); Marked = $marked
            })
        }
    }
    return $sites
}

# Returns @{ Findings; Notes; Sites; Kept; Unload }
function Get-Findings([hashtable]$Defs, [string[]]$Raw, [string[]]$Names) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $notes = New-Object 'System.Collections.Generic.List[string]'
    $unload = Get-Closure $Defs @('DriverUnload')

    $sites = Get-Sites $Raw $Names
    $kept = 0
    foreach ($s in $sites) {
        if ($s.Marked) {
            $kept++
            $notes.Add(('keep: {0} at {1}:{2} is declared to outlive the image' -f $s.Name, $s.File, $s.Line))
            continue
        }
        $fam = $null
        foreach ($f in $script:Family) { if ($f.Kind -eq $s.Kind) { $fam = $f } }
        # Judged per FUNCTION, not against one concatenated blob: a blob lets
        # "IoFreeMdl(" at the end of one function pair with "g_window_mdl" in the
        # next, because nothing between them has to be a semicolon. Measured: that
        # false release made a gate report "every one released" for a tree whose
        # selfmap window is only freed on an IOCTL path.
        $re = [regex]::new(('(?m)' + $fam.Free + '\s*\([^;]*\b' + [regex]::Escape($s.Base) + '\b'))
        $released = $false
        foreach ($n in $unload.Keys) { if ($re.IsMatch($Defs[$n])) { $released = $true; break } }
        if ($released) {
            $notes.Add(('{0} ({1}) at {2}:{3}: released from DriverUnload' -f $s.Name, $s.Kind, $s.File, $s.Line))
            continue
        }
        $found.Add(('{0} ({1}) at {2}:{3}: allocated into a module-level variable and no {4} naming it is reachable from DriverUnload -- every load leaks it' -f $s.Name, $s.Kind, $s.File, $s.Line, $fam.Free))
    }
    return @{ Findings = $found; Notes = $notes; Sites = $sites.Count; Kept = $kept; Unload = $unload.Count }
}

# ------------------------------------------------------------ self-test
$selfCases = @(
    @{ Name = 'a page stored in a global and freed from unload'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { MmFreeContiguousMemory(g_pg); }', 'void Start(void) { g_pg = MmAllocateContiguousMemory(4096, hi); }')
       Expect = $false }
    @{ Name = 'a page stored in a global and never freed (the 9.691 shape)'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { }', 'void Start(void) { g_pg = MmAllocateContiguousMemory(4096, hi); }')
       Expect = $true }
    @{ Name = 'the free exists but only on an IOCTL path, not the unload path'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { }', 'void Free(void) { MmFreeContiguousMemory(g_pg); }', 'void Start(void) { g_pg = MmAllocateContiguousMemory(4096, hi); }')
       Expect = $true }
    @{ Name = 'an IO mapping with no unmap'
       Texts = @('void DriverUnload(void) { }', 'void Start(void) { g_io = MmMapIoSpace(pa, 4096, MmNonCached); }')
       Expect = $true }
    @{ Name = 'the wrong family does not count as a release'
       Texts = @('void DriverUnload(void) { ExFreePoolWithTag(g_io, T); }', 'void Start(void) { g_io = MmMapIoSpace(pa, 4096, MmNonCached); }')
       Expect = $true }
    @{ Name = 'a declared keep is not a finding'
       Texts = @('void DriverUnload(void) { }', (@('void Start(void) {', '    /* YGHV-UNLOAD-KEEP: the dump search reads this page */', '    g_pg = MmAllocateContiguousMemory(4096, hi); }') -join ([string][char]10)))
       Expect = $false }
    @{ Name = 'two-step: allocated into a local, stored into a global, freed from unload'
       Texts = @('void DriverUnload(void) { Stop(); }', 'void Stop(void) { IoFreeMdl(g_mdl); }', 'void Start(void) { PMDL m = IoAllocateMdl(va, N, FALSE, FALSE, NULL); (void)m; g_mdl = m; }')
       Expect = $false }
    @{ Name = 'two-step with no release'
       Texts = @('void DriverUnload(void) { }', 'void Start(void) { PMDL m = IoAllocateMdl(va, N, FALSE, FALSE, NULL); g_mdl = m; }')
       Expect = $true }
    @{ Name = 'a release named only in an extern declaration (a declaration is not a call)'
       Texts = @('void DriverUnload(void) { extern void MmFreeContiguousMemory(void *); }', 'void Start(void) { g_pg = MmAllocateContiguousMemory(4096, hi); }')
       Expect = $true }
    @{ Name = 'a local allocated and freed in the same function is not this rule'
       Texts = @('void DriverUnload(void) { }', 'void Work(void) { void *p = MmAllocateContiguousMemory(4096, hi); MmFreeContiguousMemory(p); }')
       Expect = $false }
    @{ Name = 'a commented-out allocation is not an allocation'
       Texts = @('void DriverUnload(void) { }', '/* g_pg = MmAllocateContiguousMemory(4096, hi); */')
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $pack = Get-Definitions $c.Texts
    $r = Get-Findings $pack.Defs $c.Texts @()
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
    throw 'unload_resource_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw "unload_resource_check: no hv directory under $root" }
$files = @(Get-ChildItem -Path $hv -Recurse -Include *.c, *.cpp | ForEach-Object { $_.FullName })
if ($files.Count -lt 10) { throw "unload_resource_check: only $($files.Count) source file(s) under $hv - wrong tree?" }
$raw = @($files | ForEach-Object { Get-Content -LiteralPath $_ -Raw })
$names = @($files | ForEach-Object { Split-Path -Leaf $_ })
$pack = Get-Definitions $raw
if (-not $pack.Defs.ContainsKey('DriverUnload')) { throw 'unload_resource_check: no DriverUnload definition found - refusing to report' }
$result = Get-Findings $pack.Defs $raw $names
if ($result.Unload -lt 20) { throw "unload_resource_check: the unload closure is only $($result.Unload) function(s) - DriverUnload is not being followed, refusing to report" }
if ($result.Sites -eq 0) { throw 'unload_resource_check: no allocation stored into a module-level variable was found - the patterns are stale, refusing to report' }

if ($result.Findings.Count -gt 0) {
    foreach ($f in $result.Findings) { Write-Host "[FAIL] $f" }
    Write-Host ('unload resources: {0} problem(s) - a mapping or a page kept in a global is a leak per load, and it never reports as itself' -f $result.Findings.Count)
    exit 1
}
Write-Host ('[PASS] unload resources: {0} allocation site(s) in module-level variables, every one released from DriverUnload or declared to outlive the image ({1} kept, {2} function(s) in the unload closure)' -f $result.Sites, $result.Kept, $result.Unload)
foreach ($n in $result.Notes) { Write-Host ('       {0}' -f $n) }
exit 0
