<#
.SYNOPSIS
9.647 mem-bp evidence runbook: NPF write-watch and INT3 breakpoint, each proved
by a hit counter and a drained ring record rather than by "the ioctl said OK".

WHY THIS EXISTS
  PLAN's P0 (2) names mem-bp NPF / INT3 as the replacement for the dead DR path,
  and 9.588 recorded why DR asks the wrong context. Both mechanisms are
  implemented and both have byte-level proof from earlier rounds, but neither has
  been proved with a CALLER: nothing has shown a hit counter move because a guest
  touched the page.

  The reason is the one 9.645 and 9.646 hit: every deployment since 9.637 costs a
  reboot. A sequence typed by hand after a start is a sequence that gets skipped,
  and a skipped step is a reboot spent for nothing. So the sequence is fixed here
  and each phase ends in a verdict line.

WHAT MAKES THE HIT REAL
  A counter that moves without a cause is the class of false pass this project
  has been bitten by before (9.643: "the ioctl said OK"). So each phase pairs the
  counter with a record drained from the ring, matched on the GPA that was armed,
  and with the mode the ring itself reports:

    [npf]   a guest WRITE to the guarded page raises #NPF
    [int3]  a guest FETCH of the 0xCC raises #BP, and the shadow leaf flips

  Both test pages belong to a short-lived child process this script starts, and
  both are resolved through mem-pte rather than assumed.

IT CHANGES MACHINE STATE
  It never starts or stops the driver: the service must already be Running, which
  means an operator already consented to that load. What it does do:
    - selects the PTE memory engine if the current selection is not PTE, and puts
      the old selection back at the end (yghv_bp_add answers stage -2 otherwise)
    - arms and then clears TWO breakpoints
    - spawns two short-lived client processes that own the test pages
  -NoStart prints the plan and the current state and touches nothing.

WHAT IT REFUSES TO DO
  If a breakpoint is already armed it stops instead of clearing it: another
  test's slot is not this runbook's to spend, and mem-bp clear cannot tell whose
  slot it is removing.
#>
param(
    [string]$Client = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1',
    [string]$LogPath = 'C:\Windows\yghv_progress.log',
    [string]$ServiceName = 'yghvpa',
    [string]$WorkDir = 'C:\Windows\Temp',
    [int]$SpinSeconds = 10,
    [switch]$NoStart
)

$ErrorActionPreference = 'Stop'

function Show-Head([string]$Text) {
    Write-Host ''
    Write-Host ('=== ' + $Text)
}

function Get-DevicePath {
    # The link name is randomised on every load; the log's last 'dev: link name'
    # block is the only place it is written down.
    if (-not (Test-Path -LiteralPath $LogPath)) { return $null }
    $all = Get-Content -LiteralPath $LogPath -ErrorAction SilentlyContinue
    if (-not $all) { return $null }
    for ($i = $all.Count - 1; $i -ge 0; $i--) {
        if ($all[$i] -match 'dev: link name') {
            $stop = [Math]::Min($i + 6, $all.Count)
            for ($j = $i; $j -lt $stop; $j++) {
                if ($all[$j] -match '(YuanGuardHV_[0-9a-f]{8})') { return $Matches[1] }
            }
            return $null
        }
    }
    return $null
}

# One client call, captured. Each command is a separate process on purpose: a
# client that throws must not take the runbook down, and the text it printed
# before throwing is what the verdict is built from.
function Invoke-Client([string[]]$Names) {
    Write-Host ''
    Write-Host ('> yghv_ctl.ps1 ' + ($Names -join ' '))
    $text = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client @Names 2>&1 | Out-String
    Write-Host $text.TrimEnd()
    return $text
}

# 'label=0x...' -> ulong, or $null. mem-pte prints 'PA=0x..', the child targets
# print 'va=0x..'.
function Get-HexAfter([string]$Text, [string]$Label) {
    $m = [regex]::Match($Text, [regex]::Escape($Label) + '\s*=\s*0x([0-9A-Fa-f]+)')
    if (-not $m.Success) { return $null }
    return [Convert]::ToUInt64($m.Groups[1].Value, 16)
}

# 'label=N' -> int, or $null. The diagnostics line reads
# "mem-bp: count=.. hits=.. recorded=.. refusals=.. missed=..".
function Get-NumAfter([string]$Text, [string]$Label) {
    $m = [regex]::Match($Text, [regex]::Escape($Label) + '\s*=\s*(-?\d+)')
    if (-not $m.Success) { return $null }
    return [int]$m.Groups[1].Value
}

function Get-Diag([string]$Text, [string]$Mode) {
    $m = [regex]::Match($Text, 'by mode:\s*npf=(\d+)\s+int3=(\d+)\s+dr=(\d+)')
    if (-not $m.Success) { return $null }
    switch ($Mode) {
        'npf'  { return [int]$m.Groups[1].Value }
        'int3' { return [int]$m.Groups[2].Value }
        default { return [int]$m.Groups[3].Value }
    }
}

# Wait for a child to publish its pid + VA, then hand the line back.
function Wait-Info([string]$Path, [int]$Seconds) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        if (Test-Path -LiteralPath $Path) {
            $t = Get-Content -LiteralPath $Path -ErrorAction SilentlyContinue
            if ($t) { return ($t -join ' ') }
        }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

function Start-Child([string]$Command, [string]$Arg1, [string]$Arg2, [string]$Arg3, [string]$Log) {
    $argv = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Client, '-Command', $Command, '-Arg1', $Arg1, '-Arg2', $Arg2, '-Arg3', $Arg3)
    return Start-Process -FilePath 'powershell.exe' -PassThru -WindowStyle Hidden -ArgumentList $argv -RedirectStandardOutput $Log -RedirectStandardError ($Log + '.err')
}

$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
$dev = $null
if ($svc -and $svc.Status -eq 'Running') { $dev = Get-DevicePath }

Show-Head 'state'
if ($svc) { Write-Host ('service ' + $ServiceName + ' = ' + $svc.Status) }
else      { Write-Host ('service ' + $ServiceName + ' = absent') }
Write-Host ('device  ' + $(if ($dev) { $dev } else { '(not running: no link name to read)' }))
Write-Host ('client  ' + $Client)
if (-not (Test-Path -LiteralPath $Client)) { throw ('client not found: ' + $Client) }

if ($NoStart) {
    Write-Host ''
    Write-Host 'NoStart: nothing was run against the driver.'
    Write-Host 'The two phases are: [npf] guest store -> #NPF -> hit + ring record, [int3] guest fetch -> #BP -> hit + ring record.'
    Write-Host 'Both need an armed breakpoint, so both need a loaded driver; this runbook never starts one.'
    return
}

if (-not $svc -or $svc.Status -ne 'Running') {
    throw ('service ' + $ServiceName + ' is not Running; this runbook never starts the driver (that needs operator consent)')
}
if (-not $dev) { throw ('service is Running but no link name was found in ' + $LogPath) }
$env:YGHV_DEVICE_PATH = '\\.\' + $dev
Write-Host ('env     YGHV_DEVICE_PATH=' + $env:YGHV_DEVICE_PATH)
if (-not (Test-Path -LiteralPath $WorkDir)) { throw ('work dir not found: ' + $WorkDir) }

$child = $null
$oldEngine = $null
$verdict = @{ npf = 'SKIPPED'; int3 = 'SKIPPED' }
$reading = @{ npf = ''; int3 = '' }

try {
    # ---- preflight: engine, and somebody else's breakpoints -------------
    Show-Head 'preflight'
    $eng = Invoke-Client @('mem-engine')
    $mSel = [regex]::Match($eng, 'selection=(\w+)')
    if ($mSel.Success) { $oldEngine = $mSel.Groups[1].Value }
    Write-Host ('engine selection before: ' + $oldEngine)
    if ($oldEngine -ne 'pte') {
        # yghv_bp_add answers stage -2 for every engine but PTE. Set it, and put
        # the old selection back in the finally block.
        Invoke-Client @('mem-engine', 'pte') | Out-Null
    }

    $diag0 = Invoke-Client @('mem-bp')
    $count0 = Get-NumAfter $diag0 'count'
    if ($null -eq $count0) { throw 'could not read the breakpoint count from mem-bp diagnostics' }
    if ($count0 -gt 0) {
        throw ('a breakpoint is already armed (count=' + $count0 + '); this runbook will not clear slots it did not arm. Run mem-bp clear yourself if they are yours.')
    }

    # ---- phase 1: NPF write watch ---------------------------------------
    # The target page is an MMF view the child WRITES on a cadence. A write
    # watch revokes the NPT write permission, so every one of those stores
    # faults; a page the target only read would prove nothing.
    Show-Head '[npf] a guest store to a guarded page'
    $mmfPath = Join-Path $WorkDir 'yghv_npf_probe.bin'
    $npfInfo = Join-Path $WorkDir 'yghv_npf_info.txt'
    $npfLog  = Join-Path $WorkDir 'yghv_npf_child.log'
    foreach ($p in @($mmfPath, $npfInfo, $npfLog, ($npfLog + '.err'))) {
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue }
    }
    $child = Start-Child 'mmf-loop' $mmfPath "$SpinSeconds" $npfInfo $npfLog
    Write-Host ('child mmf-loop pid=' + $child.Id + ' (' + $SpinSeconds + 's)')

    $npfLine = Wait-Info $npfInfo 10
    if (-not $npfLine) {
        $verdict.npf = 'FAIL'
        $reading.npf = 'the child never published pid/va; see ' + $npfLog
        throw ('npf: no info file. Child log: ' + $npfLog)
    }
    Write-Host ('child says: ' + $npfLine)
    $mmfPid = [int]([regex]::Match($npfLine, 'pid=(\d+)').Groups[1].Value)
    $mmfVa  = Get-HexAfter $npfLine 'va'
    $pte    = Invoke-Client @('mem-pte', "$mmfPid", ('0x{0:X}' -f $mmfVa))
    $gpa    = Get-HexAfter $pte 'PA'
    if (-not $gpa) {
        $verdict.npf = 'FAIL'
        $reading.npf = 'mem-pte did not resolve the view to a PA'
        throw 'npf: mem-pte returned no PA'
    }
    $page1 = $gpa -band 0xFFFFFFFFFFFFF000L
    Write-Host ('armed GPA will be 0x{0:X} (page 0x{1:X})' -f $gpa, $page1)

    $arm = Invoke-Client @('mem-bp', 'add', ('0x{0:X}' -f $gpa), '0', 'w')
    $armOk = ($arm -match 'mem-bp: add OK')
    Start-Sleep -Seconds 3
    $diag1 = Invoke-Client @('mem-bp')
    $drain1 = Invoke-Client @('mem-bp', 'drain', '48')
    $hits1 = Get-NumAfter $diag1 'hits'
    $npfN = Get-Diag $diag1 'npf'
    $rec1 = [bool](($drain1 -match 'NPF\s+W') -and ($drain1 -match ('gpa=0x{0:X}' -f $page1)))
    $reading.npf = ('add={0} npf_mode={1} hits={2} ring_record={3}' -f $armOk, $npfN, $hits1, $rec1)
    if ($armOk -and $npfN -eq 1 -and $hits1 -ge 1 -and $rec1) { $verdict.npf = 'PASS' } else { $verdict.npf = 'FAIL' }

    Invoke-Client @('mem-bp', 'clear', '1') | Out-Null
    if ($child -and -not $child.HasExited) { Stop-Process -Id $child.Id -Force -ErrorAction SilentlyContinue }

    # ---- phase 2: INT3 breakpoint ---------------------------------------
    # The page is an executable stub the child CALLS in a loop, so the 0xCC is
    # fetched rather than merely present. The shadow-leaf counter is checked as
    # well: the flip is what lets the real instruction run instead of the #BP
    # being reflected straight back to the guest.
    Show-Head '[int3] a guest fetch of a shadowed 0xCC'
    $exeInfo = Join-Path $WorkDir 'yghv_int3_info.txt'
    $exeLog  = Join-Path $WorkDir 'yghv_int3_child.log'
    foreach ($p in @($exeInfo, $exeLog, ($exeLog + '.err'))) {
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue }
    }
    $child = Start-Child 'exec-page' 'spinhit' "$SpinSeconds" $exeInfo $exeLog
    Write-Host ('child exec-page spinhit pid=' + $child.Id + ' (' + $SpinSeconds + 's)')

    $exeLine = Wait-Info $exeInfo 10
    if (-not $exeLine) {
        $verdict.int3 = 'FAIL'
        $reading.int3 = 'the child never published pid/va; see ' + $exeLog
        throw ('int3: no info file. Child log: ' + $exeLog)
    }
    Write-Host ('child says: ' + $exeLine)
    $exePid = [int]([regex]::Match($exeLine, 'pid=(\d+)').Groups[1].Value)
    $exeVa  = Get-HexAfter $exeLine 'va'
    $pte2   = Invoke-Client @('mem-pte', "$exePid", ('0x{0:X}' -f $exeVa))
    $gpa2   = Get-HexAfter $pte2 'PA'
    if (-not $gpa2) {
        $verdict.int3 = 'FAIL'
        $reading.int3 = 'mem-pte did not resolve the stub page to a PA'
        throw 'int3: mem-pte returned no PA'
    }
    $page2 = $gpa2 -band 0xFFFFFFFFFFFFF000L
    Write-Host ('armed GPA will be 0x{0:X} (page 0x{1:X})' -f $gpa2, $page2)

    $arm2 = Invoke-Client @('mem-bp', 'int3', ('0x{0:X}' -f $gpa2), ('0x{0:X}' -f $exeVa), 'x')
    $arm2Ok = ($arm2 -match 'mem-bp: int3 OK')
    # 9.670: arming also has to turn the #BP intercept ON. It never did before
    # this build: the policy flag was only read at prepare, the runtime walk was
    # disabled in 9.374, and two measured runs showed the 0xCC reaching the guest
    # (hits flat, refusals 0) with the target dying on its own breakpoint.
    $pol2 = Invoke-Client @('sys-bp-int3')
    $polOn = -1
    if ($pol2 -match 'intercept=(\d)') { $polOn = [int]$Matches[1] }
    $polNote = ''
    Start-Sleep -Seconds 3
    # 9.671: ask AGAIN after a few seconds of traffic. The first read happens
    # before any core has necessarily reached a VMRUN, so it says only that the
    # flag was stored; the second says whether the cores acted on it. That
    # difference is the one that went unmeasured for four revisions.
    $pol3 = Invoke-Client @('sys-bp-int3')
    $aligns = -1; $mask = -1
    if ($pol3 -match 'core-flip\(s\), mask=0x([0-9A-F]+)') { $mask = [Convert]::ToInt64($Matches[1], 16) }
    if ($pol3 -match 'applied: (\d+) core-flip') { $aligns = [int]$Matches[1] }
    if ($aligns -ge 0) { $polNote = (' aligns={0} mask=0x{1:X}' -f $aligns, $mask) }
    $diag2 = Invoke-Client @('mem-bp')
    $drain2 = Invoke-Client @('mem-bp', 'drain', '48')
    $hits2 = Get-NumAfter $diag2 'hits'
    $int3N = Get-Diag $diag2 'int3'
    $flips = Get-NumAfter $diag2 'shadow leaf flips'
    $rec2 = [bool](($drain2 -match 'INT3\s+X') -and ($drain2 -match ('gpa=0x{0:X}' -f $page2)))
    # 9.669: a refusal reason is part of the reading, not a footnote. "leaf
    # flips=0" has four possible causes and they need different fixes.
    $refCount = Get-NumAfter $diag2 'shadow refusals'
    $refWhy = Get-NumAfter $diag2 'last reason'
    $reading.int3 = ('arm={0} policy={7}{8} int3_mode={1} hits={2} leaf_flips={3} ring_record={4} refusals={5} why={6}' -f $arm2Ok, $int3N, $hits2, $flips, $rec2, $refCount, $refWhy, $polOn, $polNote)
    if ($arm2Ok -and $polOn -eq 1 -and $aligns -ge 1 -and $int3N -eq 1 -and $hits2 -ge 1 -and $flips -ge 1 -and $rec2) { $verdict.int3 = 'PASS' } else { $verdict.int3 = 'FAIL' }

    Invoke-Client @('mem-bp', 'clear', '2') | Out-Null
}
finally {
    # Nothing armed survives this block, whatever happened above. Both clears are
    # by mode, so a phase that never armed costs a no-op.
    if ($env:YGHV_DEVICE_PATH) {
        try { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client -Command 'mem-bp' -Arg1 'clear' -Arg2 '1' 2>&1 | Out-Null } catch { }
        try { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client -Command 'mem-bp' -Arg1 'clear' -Arg2 '2' 2>&1 | Out-Null } catch { }
        if ($oldEngine -and $oldEngine -ne 'pte') {
            try { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client -Command 'mem-engine' -Arg1 $oldEngine 2>&1 | Out-Null } catch { }
            Write-Host ('engine selection restored to ' + $oldEngine)
        }
    }
    if ($child -and -not $child.HasExited) { Stop-Process -Id $child.Id -Force -ErrorAction SilentlyContinue }
}

Show-Head 'verdict'
Write-Host ('  [npf]  ' + $verdict.npf + '  -- ' + $reading.npf)
Write-Host ('  [int3] ' + $verdict.int3 + '  -- ' + $reading.int3)
Write-Host ''
Write-Host 'Reading the verdicts:'
Write-Host '  npf  PASS: a guest store faulted, the handler recorded it, and the ring names the GPA that was armed.'
Write-Host '  int3 PASS: a guest fetch of the 0xCC faulted, the shadow leaf flipped so the instruction could run, and the'
Write-Host '             ring names the page. A hit with no leaf flip would mean the #BP was reflected instead of served.'
Write-Host '  A FAIL is a finding, not a licence to retry: the reading on its line and the child logs in'
Write-Host ('  ' + $WorkDir + ' say which part disagreed.')
