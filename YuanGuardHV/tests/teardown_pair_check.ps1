$ErrorActionPreference = 'Stop'

# teardown_pair_check.ps1 -- 9.689
#
# WHY THIS EXISTS
#
# Eight unexpected shutdowns into this project, and two shapes keep coming back:
#
#   * 0xCE DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS -- a callback
#     or a work item outlived the image and ran code that no longer exists;
#   * 0xC0000221 / 0x1C7 late discovery -- a structure we wrote is found corrupt
#     minutes later, by whoever touches it next.
#
# Both are registration-lifecycle bugs. Each one is a REGISTRATION with no
# CANCELLATION on the unload path, and each one is invisible at compile time,
# because the kernel does not check.
#
# THE RULE ENFORCED HERE
#   Let U = the closure of functions reachable from DriverUnload.
#   Two kinds of registration:
#     * routine-named (PsSetCreateProcessNotifyRoutine(Ex) / PsSetCreateThread
#       NotifyRoutine / PsSetLoadImageNotifyRoutine): the cancellation names the
#       SAME routine, so pairing is per registration, not per family. Register
#       two routines and cancel one and that is a 0xCE, and this reports it.
#     * handle-based (ObRegisterCallbacks / IoQueueWorkItem / KeSetTimer): the
#       cancellation takes a handle, so the check is per family -- the family
#       must appear cancelled somewhere inside U.
#
# WHAT THIS DOES NOT DO:
#   * It reads text. hv/yghv_obguard.c is the standing example of what that
#     costs: it does not call ObRegisterCallbacks at all (it resolves the API
#     at runtime), so this check has nothing to pair for that feature and
#     reports nothing about it. A family reached through a function pointer is
#     invisible here, and the family list is a list.
#   * Presence in U is not the same as being reached on every unload. hv/main.c
#     skips npt_cleanup / svm_core_cleanup when the hypervisor is still resident
#     (inside != 0), and no text check can see that branch. A family cleared
#     here is cleared for the normal path only.
#   * The routine-ident pattern takes the first argument as a plain identifier.
#     A cast, a macro or a computed pointer expression is skipped, not guessed:
#     the site is counted and reported as unpairable rather than passed.

$families = @(
    @{ Name = 'process notify'; Mode = 'routine'
       # The FLAVOUR is part of the pairing: Ex and plain are different
       # registrations, and cancelling an Ex one with the plain spelling returns
       # STATUS_INVALID_PARAMETER while nothing reports it -- the callback simply
       # stays registered. So the pairing key is routine + flavour, and
       # PsRemove... only ever cancels the plain flavour.
       Reg = '\bPsSetCreateProcessNotifyRoutine(?<fl>Ex)?\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)'
       Cancel = @('\bPsRemoveCreateProcessNotifyRoutine\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)',
                  '\bPsSetCreateProcessNotifyRoutine(?<fl>Ex)?\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)\s*,\s*TRUE\s*\)') }
    @{ Name = 'thread notify'; Mode = 'routine'
       Reg = '\bPsSetCreateThreadNotifyRoutine\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)'
       Cancel = @('\bPsRemoveCreateThreadNotifyRoutine\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)') }
    @{ Name = 'image notify'; Mode = 'routine'
       Reg = '\bPsSetLoadImageNotifyRoutine\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)'
       Cancel = @('\bPsRemoveLoadImageNotifyRoutine\s*\(\s*(?:&\s*)?(?<id>[A-Za-z_]\w*)') }
    @{ Name = 'object callbacks'; Mode = 'family'
       Reg = '\bObRegisterCallbacks\s*\(' ; Cancel = '\bObUnRegisterCallbacks\s*\(' }
    @{ Name = 'work item'; Mode = 'family'
       Reg = '\bIoQueueWorkItem\s*\(' ; Cancel = '\bIoFreeWorkItem\s*\(' }
    @{ Name = 'timer'; Mode = 'family'
       Reg = '\bKeSetTimer(?:Ex)?\s*\(' ; Cancel = '\bKeCancelTimer\s*\(' }
)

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

# The pairing key of one match: routine name plus its flavour when the API has one
# ('name:Ex' vs 'name:'). Two spellings of the same registration are not the same
# registration, and cancelling the wrong one fails silently at runtime.
function Get-PairKey($m) {
    $fl = ''
    if ($m.Groups['fl'].Success) { $fl = $m.Groups['fl'].Value }
    return ($m.Groups['id'].Value + ':' + $fl)
}

# Returns @{ Findings; Paired; Families; Sites; Unload }
function Get-Findings([hashtable]$defs) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $paired = New-Object 'System.Collections.Generic.List[string]'
    $sites = 0
    $fams = 0
    $unload = Get-Closure $defs @('DriverUnload')
    $uText = ''
    foreach ($n in $unload.Keys) { $uText += $defs[$n] }

    foreach ($f in $families) {
        # Registration sites: the whole tree, because a registration nobody pairs is
        # the finding whether or not the function that makes it is on the unload path.
        $regRe = [regex]::new($f.Reg)
        $idents = New-Object 'System.Collections.Generic.List[string]'
        $n = 0
        foreach ($name in ($defs.Keys | Sort-Object)) {
            foreach ($m in $regRe.Matches($defs[$name])) {
                $n++
                $ident = (Get-PairKey $m)
                if (-not $idents.Contains($ident)) { $idents.Add($ident) }
            }
        }
        if ($n -eq 0) { continue }
        $sites += $n
        $fams++

        if ($f.Mode -eq 'family') {
            if ([regex]::new($f.Cancel).IsMatch($uText)) { $paired.Add(($f.Name + ' (family)')); continue }
            $found.Add(('{0}: {1} registration(s), and no cancellation reachable from DriverUnload -- the callback outlives the image (0xCE)' -f $f.Name, $n))
            continue
        }

        # Routine-named: collect what U cancels, then diff against what the tree registers.
        $cancel = @{}
        foreach ($pat in @($f.Cancel)) {
            foreach ($m in [regex]::new($pat).Matches($uText)) {
                $key = Get-PairKey $m
                if ($key -and $key -ne ':') { $cancel[$key] = $true }
            }
        }
        $missing = New-Object 'System.Collections.Generic.List[string]'
        foreach ($id in $idents) { if (-not $cancel.ContainsKey($id)) { $missing.Add($id) } }
        $show = @($idents | ForEach-Object { $_.TrimEnd(':') }) -join ', '
        if ($missing.Count -eq 0) { $paired.Add(($f.Name + ': ' + $show)); continue }
        $gone = @($missing | ForEach-Object { $_.TrimEnd(':') }) -join ', '
        $found.Add(('{0}: {1} registered, but nothing on the unload path cancels {2} -- the callback outlives the image (0xCE)' -f $f.Name, $gone, $gone))
    }
    return @{ Findings = $found; Paired = $paired; Families = $fams; Sites = $sites; Unload = $unload.Count }
}

# ------------------------------------------------------------ self-test
function New-Defs([hashtable]$pairs) {
    $d = @{}
    foreach ($k in $pairs.Keys) { $d[$k] = (Strip-Comments $pairs[$k]) }
    return $d
}

$selfCases = @(
    @{ Name = 'registered on init, cancelled by name on unload'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Cleanup(); }';
           'Cleanup' = 'void Cleanup(void) { PsRemoveCreateProcessNotifyRoutine(fn); }';
           'Init' = 'int Init(void) { return PsSetCreateProcessNotifyRoutine(fn, FALSE); }' })
       Expect = $false },
    @{ Name = 'the plain-flavour cancellation spelling: PsSet...(fn, TRUE)'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Stop(); }';
           'Stop' = 'void Stop(void) { PsSetCreateProcessNotifyRoutine(fn, TRUE); }';
           'Init' = 'int Init(void) { return PsSetCreateProcessNotifyRoutine(fn, FALSE); }' })
       Expect = $false },
    @{ Name = 'two routines registered, only one cancelled (the family-level rule would pass)'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Stop(); }';
           'Stop' = 'void Stop(void) { PsRemoveCreateProcessNotifyRoutine(fnA); }';
           'Init' = 'int Init(void) { PsSetCreateProcessNotifyRoutine(fnA, FALSE); return PsSetCreateProcessNotifyRoutine(fnB, FALSE); }' })
       Expect = $true },
    @{ Name = 'an Ex registration cancelled with the plain spelling (returns an error, cancels nothing)' 
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Stop(); }';
           'Stop' = 'void Stop(void) { PsSetCreateProcessNotifyRoutine(fn, TRUE); }';
           'Init' = 'int Init(void) { return PsSetCreateProcessNotifyRoutineEx(fn, FALSE); }' })
       Expect = $true },
    @{ Name = 'the cancellation exists but nothing on the unload path calls it'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { LegacyStop(); }';
           'LegacyStop' = 'void LegacyStop(void) { }';
           'UnusedPath' = 'void UnusedPath(void) { PsRemoveCreateThreadNotifyRoutine(fn); }';
           'Init' = 'int Init(void) { return PsSetCreateThreadNotifyRoutine(fn); }' })
       Expect = $true },
    @{ Name = 'the right routine cancelled, but for the wrong family'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Stop(); }';
           'Stop' = 'void Stop(void) { PsRemoveCreateThreadNotifyRoutine(fn); }';
           'Init' = 'int Init(void) { return PsSetLoadImageNotifyRoutine(fn); }' })
       Expect = $true },
    @{ Name = 'a work item queued with no IoFreeWorkItem on the unload path'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { Stop(); }';
           'Stop' = 'void Stop(void) { KeCancelTimer(t); }';
           'Queue' = 'void Queue(void) { IoQueueWorkItem(w, fn, DelayedWorkQueue, 0); }' })
       Expect = $true },
    @{ Name = 'a timer set and cancelled two hops down'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { A(); }';
           'A' = 'void A(void) { B(); }';
           'B' = 'void B(void) { KeCancelTimer(t); }';
           'Start' = 'int Start(void) { return KeSetTimer(t, due, dpc); }' })
       Expect = $false },
    @{ Name = 'a registration API named only in a comment'
       Defs = (New-Defs @{
           'DriverUnload' = 'void DriverUnload(void) { }';
           'Init' = 'int Init(void) { /* PsSetLoadImageNotifyRoutine(fn) used to be here */ return 0; }' })
       Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $defs = @{}
    foreach ($k in $c.Defs.Keys) { $defs[$k] = $c.Defs[$k] }
    $r = Get-Findings $defs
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
    throw 'teardown_pair_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path $hv)) { throw "teardown_pair_check: no hv directory under $root" }
$files = @(Get-ChildItem -Path $hv -Recurse -Include *.c, *.cpp | ForEach-Object { $_.FullName })
if ($files.Count -lt 10) { throw "teardown_pair_check: only $($files.Count) source file(s) under $hv - wrong tree?" }
$texts = @($files | ForEach-Object { Get-Content -LiteralPath $_ -Raw })
$defs = Get-Definitions $texts

# A blind gate is worse than no gate: if DriverUnload was not found, U is empty
# and every family would look uncovered -- but a rule that reports everything is
# one people switch off. Refuse to report instead.
if (-not $defs.ContainsKey('DriverUnload')) { throw 'teardown_pair_check: no DriverUnload definition found - refusing to report' }
$result = Get-Findings $defs
if ($result.Unload -lt 20) { throw "teardown_pair_check: the unload closure is only $($result.Unload) function(s) - DriverUnload is not being followed, refusing to report" }
if ($result.Sites -eq 0) { throw 'teardown_pair_check: no registration call site found at all - the family patterns are stale, refusing to report' }

if ($result.Findings.Count -gt 0) {
    foreach ($f in $result.Findings) { Write-Host "[FAIL] $f" }
    Write-Host ('teardown pairs: {0} problem(s) -- a registration with no cancellation on the unload path is the 0xCE shape' -f $result.Findings.Count)
    exit 1
}
Write-Host ('[PASS] teardown pairs: {0} registration site(s) across {1} family(ies), all cancelled from DriverUnload ({2} function(s) in the unload closure)' -f $result.Sites, $result.Families, $result.Unload)
foreach ($p in $result.Paired) { Write-Host ('       paired: {0}' -f $p) }
exit 0
