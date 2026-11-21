$ErrorActionPreference = 'Stop'

# island_write_check.ps1 -- 9.650
#
# WHY THIS EXISTS
#
# 9.373 measured the cost of one specific mistake: yghv_pa_write() - MDL +
# MmMapLockedPagesSpecifyCache - called from a #BP exit at DISPATCH with GIF=0.
# Once was survivable; the same 0xCC at 20 Hz produced 0x139
# MISSING_GSFRAME_STACKPTR and a reboot. That is why mem_bp.c has shadow frames
# and the rule "no memory writes in the island".
#
# The rule was never enforced, and 9.595 then built a NEW feature on the broken
# assumption: the CPUID channel's MEM_WRITE / PHYS_WRITE ops called
# yghv_pa_write_u64() straight from the doorbell, which runs inside SvHandleCpuid.
# Its header even said physical writes were "the primitive the INT3 path already
# uses at this IRQL" - the INT3 path had stopped doing exactly that in 9.373.
#
# THE RULE ENFORCED HERE
#   Let W = the set of functions whose body calls one of the write-through-
#   memory-manager APIs below. Then no function in W may be reachable from a
#   VMEXIT root (the island set, computed exactly as irql_contract_check.ps1
#   computes it). Reads are allowed: yghv_pa_read() is MmCopyMemory(PHYSICAL) and
#   is the one physical primitive this tree verified at DISPATCH.
#   A coarser guard keeps the check from passing by seeing nothing: the tree must
#   define at least three island functions, or this checker refuses to report.
#
# WHAT THIS DOES NOT DO: it reads text, so a write reached through a function
# pointer is invisible, and the API list is a list - a new write primitive is not
# policed until it is named here. It also cannot tell a "write" from a call that
# was placed in a branch that never executes at DISPATCH; the rule is deliberately
# the stricter one, because a branch that is dead today is one edit from live.

$writeApis = @(
    'yghv_pa_write',
    'yghv_pa_write_u64',
    'MmMapLockedPagesSpecifyCache',
    'MmProbeAndLockPages',
    'IoAllocateMdl',
    'ZwCreateFile',
    'ZwClose',
    'ZwOpenProcess'
)

$apAlt = ($writeApis | ForEach-Object { [regex]::Escape($_) }) -join '|'
$callRe = [regex]::new('\b(?:' + $apAlt + ')\s*\(')
$readRe = [regex]::new('\byghv_pa_read(_u64)?\s*\(')

function Strip-Comments([string]$Text) {
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', ' ')
    $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
    return $t
}

function Get-Definitions([string[]]$texts) {
    $defs = @{}
    foreach ($text in $texts) {
        $code = Strip-Comments $text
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
        }
    }
    return $defs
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

# Returns @{ Findings = strings; Sites = write-API call sites; Island = island size }
function Get-Findings([hashtable]$defs) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    # 9.650: -cmatch, not -match. PowerShell's -match is case-INSENSITIVE, so '^Sv'
    # also selected every svm_* helper (62 roots instead of 18) and made passive
    # teardown code look like a VMEXIT entry point. The root set is the Sv* handlers.
    $svRoots = @($defs.Keys | Where-Object { $_ -cmatch '^Sv' })
    $island = Get-Closure $defs $svRoots

    $sites = 0
    foreach ($name in ($defs.Keys | Sort-Object)) {
        $body = $defs[$name]
        $hits = $callRe.Matches($body)
        if ($hits.Count -eq 0) { continue }
        $sites += $hits.Count
        if (-not $island.ContainsKey($name)) { continue }
        $apis = @($hits | ForEach-Object { $_.Value.TrimEnd('(').Trim() } | Sort-Object -Unique) -join ', '
        $found.Add(('{0} calls {1}, which goes through the memory manager, but {0} is reachable from a VMEXIT root (an exit runs at DISPATCH with GIF=0; 9.373 measured 0x139 at 20 Hz for exactly this call)' -f $name, $apis))
    }
    return @{ Findings = $found; Sites = $sites; Island = $island.Count }
}

# ------------------------------------------------------------ self-test
function New-Defs([hashtable]$pairs) {
    $d = @{}
    foreach ($k in $pairs.Keys) { $d[$k] = $pairs[$k] }
    return $d
}

$selfCases = @(
    @{ Name = 'the 9.595 shape: a doorbell writes from the CPUID exit'
       Defs = (New-Defs @{ 'SvHandleCpuid' = 'void SvHandleCpuid(void) { yghv_channel_doorbell(); }'; 'yghv_channel_doorbell' = 'void yghv_channel_doorbell(void) { yghv_pa_write_u64(pa, v); }' })
       Expect = $true },
    @{ Name = 'a PASSIVE helper does the write instead'
       Defs = (New-Defs @{ 'SvHandleCpuid' = 'void SvHandleCpuid(void) { Door(); }'; 'Door' = 'void Door(void) { Enq(); }'; 'Enq' = 'void Enq(void) { }'; 'yghv_control_dispatch_ioctl' = 'void yghv_control_dispatch_ioctl(void) { Drain(); }'; 'Drain' = 'int Drain(void) { return yghv_pa_write_u64(pa, v); }' })
       Expect = $false },
    @{ Name = 'two hops from a VMEXIT root'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { Mid(); }'; 'Mid' = 'void Mid(void) { Deep(); }'; 'Deep' = 'int Deep(void) { return MmMapLockedPagesSpecifyCache(m, 0, 1, 0, 0, 0); }' })
       Expect = $true },
    @{ Name = 'reads only (MmCopyMemory is verified at DISPATCH)'
       Defs = (New-Defs @{ 'SvHandleCpuid' = 'void SvHandleCpuid(void) { yghv_pa_read(pa, d, n); }'; 'yghv_pa_read' = 'int yghv_pa_read(unsigned long long pa, void *d, unsigned long n) { return 1; }' })
       Expect = $false },
    @{ Name = 'the write API named only in a comment'
       Defs = (New-Defs @{ 'SvHandleCpuid' = 'void SvHandleCpuid(void) { /* yghv_pa_write_u64(pa, v) used to be here */ }' })
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $defs = @{}
    foreach ($k in $c.Defs.Keys) { $defs[$k] = (Strip-Comments $c.Defs[$k]) }
    $r = Get-Findings $defs
    $hit = $r.Findings.Count -gt 0
    if ($c.Expect) {
        if ($hit) { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
        else { $selfFailures.Add(('self-test: {0} was NOT caught' -f $c.Name)) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'island_write_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw "island_write_check: no hv directory under $root" }
$files = @(Get-ChildItem -Path $hv -Recurse -Include *.c, *.cpp | ForEach-Object { $_.FullName })
if ($files.Count -lt 10) { throw "island_write_check: only $($files.Count) source file(s) under $hv - wrong tree?" }
$texts = @($files | ForEach-Object { Get-Content -LiteralPath $_ -Raw })
$defs = Get-Definitions $texts

$result = Get-Findings $defs
if ($result.Island -lt 3) { throw "island_write_check: only $($result.Island) island function(s) - the VMEXIT roots are not being found, refusing to report" }

if ($result.Findings.Count -gt 0) {
    foreach ($f in $result.Findings) { Write-Host "[FAIL] $f" }
    Write-Host ("island_write: {0} problem(s) -- a memory-manager write on a VMEXIT path is the 9.373 reboot" -f $result.Findings.Count)
    exit 1
}
Write-Host ("[PASS] island write: {0} write-API call site(s) inspected, none reachable from a VMEXIT root ({1} function(s) in the island set; reads are allowed, they are MmCopyMemory)" -f $result.Sites, $result.Island)
exit 0
