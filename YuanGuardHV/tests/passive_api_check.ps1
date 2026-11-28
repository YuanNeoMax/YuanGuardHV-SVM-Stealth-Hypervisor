$ErrorActionPreference = 'Stop'

# passive_api_check.ps1 -- 9.649
#
# WHY THIS EXISTS
#
# irql_contract_check.ps1 answers one direction of the question: "is this helper
# safe to run from a VMEXIT path?" It computes the island set (everything reachable
# from the Sv* handlers) and refuses any island function that gates on
# KeAreAllApcsDisabled() -- the 15th crash's mechanism.
#
# The other direction has no gate at all: a function that calls a PASSIVE-only
# kernel API must never end up on a VMEXIT path, and something must show it is
# reachable from a PASSIVE root at all. 9.645 added three primitives
# (inject ctx / hijack / early) whose bodies call
#
#     PsGetContextThread / PsSetContextThread / PsSuspendProcess / PsResumeProcess
#
# All four may block and require PASSIVE_LEVEL. Today they are reached only from
# the IOCTL dispatch, which is PASSIVE -- and nothing in the tree says so. The
# failure mode is the one this project keeps meeting: the code is right until
# somebody calls it from an NPF handler (where the read of the page is already
# inside GIF=0), and then it is a bugcheck with no stack to read.
#
# THE RULE ENFORCED HERE
#   Let P = the set of functions whose body calls one of the four PASSIVE-only
#   APIs above. Then:
#     (a) no function in P may be reachable from a VMEXIT root (the island set
#         computed exactly as irql_contract_check.ps1 computes it), and
#     (b) every function in P must be reachable from a PASSIVE root:
#         DriverEntry, DriverUnload, SvDriverUnload, or a yghv_control_dispatch_*
#         routine. A function nobody can reach is not evidence of anything -- that
#         is the 9.643 shape (a fix with no caller).
#   A third, coarser guard keeps the check from passing by seeing nothing: the tree
#   must contain at least three such call sites, or this checker refuses to report.
#
# WHAT THIS DOES NOT DO: it reads text. A call made through a function pointer, or
# a PASSIVE API reached through a wrapper this scan cannot name, is invisible. The
# list of four API names is also a list: a fifth blocking API added later is not
# policed until someone adds it here.

$passiveApis = @(
    'PsGetContextThread',
    'PsSetContextThread',
    'PsSuspendProcess',
    'PsResumeProcess'
)

$apAlt = ($passiveApis | ForEach-Object { [regex]::Escape($_) }) -join '|'
$callRe = [regex]::new('\b(?:' + $apAlt + ')\s*\(')

function Strip-Comments([string]$Text) {
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', ' ')
    $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
    return $t
}

# name -> body, for every top-level function definition in the given texts.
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

# Returns @{ Findings = list of strings; Sites = number of PASSIVE-only call sites }
function Get-Findings([hashtable]$defs) {
    $found = New-Object 'System.Collections.Generic.List[string]'

    # 9.650: -cmatch, not -match. PowerShell's -match is case-INSENSITIVE, so '^Sv'
    # also selected every svm_* helper (62 roots instead of 18) and inflated the
    # island with passive teardown code. The root set is the Sv* handlers.
    $svRoots = @($defs.Keys | Where-Object { $_ -cmatch '^Sv' })
    $island = Get-Closure $defs $svRoots

    # 9.700: the IOCTL handlers moved out of the dispatch switch into yghv_ctl_op_*,
    # so they are PASSIVE roots in their own right. Without this the walk finds no
    # root for anything the handlers call and reports it as unreachable -- the
    # failure mode is "the code moved, the gate's notion of a root did not".
    $passiveRoots = @($defs.Keys | Where-Object { $_ -cmatch '^(DriverEntry|DriverUnload|SvDriverUnload|yghv_control_dispatch_|yghv_ctl_op_)' })
    $passiveReach = Get-Closure $defs $passiveRoots

    $sites = 0
    foreach ($name in ($defs.Keys | Sort-Object)) {
        $body = $defs[$name]
        $hits = $callRe.Matches($body)
        if ($hits.Count -eq 0) { continue }
        $sites += $hits.Count
        $apis = @($hits | ForEach-Object { $_.Value.TrimEnd('(').Trim() } | Sort-Object -Unique) -join ', '
        if ($island.ContainsKey($name)) {
            $found.Add(('{0} calls {1}, which needs PASSIVE_LEVEL, but {0} is reachable from a VMEXIT root (an NPF/VMEXIT handler runs at DISPATCH with GIF=0)' -f $name, $apis))
            continue
        }
        if (-not $passiveReach.ContainsKey($name)) {
            $found.Add(('{0} calls {1} but is reachable from no PASSIVE root (DriverEntry, DriverUnload, SvDriverUnload, yghv_control_dispatch_*, yghv_ctl_op_*) -- nothing in the tree shows who runs it, or at what IRQL' -f $name, $apis))
        }
    }
    return @{ Findings = $found; Sites = $sites; Island = $island.Count; PassiveReach = $passiveReach.Count }
}

# ------------------------------------------------------------ self-test
function New-Defs([hashtable]$pairs) {
    $d = @{}
    foreach ($k in $pairs.Keys) { $d[$k] = $pairs[$k] }
    return $d
}

$selfCases = @(
    @{ Name = 'island function calls PsSuspendProcess (the bugcheck shape)'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { PsSuspendProcess(p); }'; 'yghv_control_dispatch_ioctl' = 'void yghv_control_dispatch_ioctl(void) { }' })
       Expect = $true },
    @{ Name = 'PASSIVE root calls it through one helper'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { }'; 'yghv_control_dispatch_ioctl' = 'void yghv_control_dispatch_ioctl(void) { Helper(); }'; 'Helper' = 'int Helper(void) { return PsGetContextThread(t, c, 1); }' })
       Expect = $false },
    @{ Name = 'nobody reaches it'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { }'; 'DriverEntry' = 'NTSTATUS DriverEntry(void) { return 0; }'; 'Lonely' = 'int Lonely(void) { return PsResumeProcess(p); }' })
       Expect = $true },
    @{ Name = 'two hops from a VMEXIT root'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { Mid(); }'; 'Mid' = 'void Mid(void) { Deep(); }'; 'Deep' = 'int Deep(void) { return PsSetContextThread(t, c, 1); }'; 'DriverEntry' = 'NTSTATUS DriverEntry(void) { Mid(); return 0; }' })
       Expect = $true },
    @{ Name = 'PASSIVE API named only in a comment'
       Defs = (New-Defs @{ 'SvFoo' = 'void SvFoo(void) { }'; 'yghv_control_dispatch_ioctl' = 'void yghv_control_dispatch_ioctl(void) { }'; 'Helper' = 'int Helper(void) { /* PsSuspendProcess(p) would go here */ return 0; }' })
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    # the comment case goes through the same comment stripper the tree does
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
    throw 'passive_api_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw ('passive_api_check: {0} not found' -f $hv) }
$files = Get-ChildItem $hv -Recurse -Include '*.c', '*.cpp'
if (-not $files) { throw 'passive_api_check: no sources found' }

$texts = @()
foreach ($f in $files) { $texts += [IO.File]::ReadAllText($f.FullName) }
$treeDefs = Get-Definitions $texts
if ($treeDefs.Count -lt 100) { throw ('passive_api_check: only {0} function definition(s) parsed -- the extractor is not seeing the tree' -f $treeDefs.Count) }

$res = Get-Findings $treeDefs
if ($res.Sites -lt 3) {
    throw ('passive_api_check: {0} PASSIVE-only call site(s) found in {1} function(s) -- this check is not seeing what it polices' -f $res.Sites, $treeDefs.Count)
}
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host ('[FAIL] {0}' -f $p) }
    throw ('passive_api: {0} problem(s) -- a PASSIVE-only API on a VMEXIT path is a bugcheck with no stack' -f $res.Findings.Count)
}
Write-Host ('[PASS] passive api: {0} call site(s) of {1} -- none reachable from a VMEXIT root, all reachable from a PASSIVE root ({2} function(s) in the island set, {3} from the PASSIVE roots)' -f $res.Sites, ($passiveApis -join '/'), $res.Island, $res.PassiveReach)
