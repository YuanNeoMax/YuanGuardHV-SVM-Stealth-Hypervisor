<#
.SYNOPSIS
9.645 injection-primitive evidence runbook: write round-trip, ctx read-only,
hijack round-trip on a jmp-$ page, and the Early Bird APC.

WHY THIS EXISTS
  Three of the four things this runbook measures have never run on a machine:

    * inject write went its whole life writing the first 24 bytes of every
      payload as zeros (9.643). The fix has never been exercised.
    * inject ctx / hijack / early (9.645) are new and static-only.
    * every deployment since 9.637 has cost a reboot, so a step done by hand
      after a start is a step that gets skipped. The sequence is fixed here.

IT CHANGES MACHINE STATE
  It never starts or stops the driver: the service must already be Running,
  which means an operator already consented to this load. What it does do is
  spawn a throwaway target process (notepad.exe by default) and freeze /
  redirect one of its threads, then put it back. Run it with consent.

  -NoStart      print the plan and the current state, touch nothing
  -KeepTarget   leave the spawned target running (default: kill it)
  -TargetPid    act on an existing process instead of spawning one

HOW IT PUTS A THREAD BACK
  Redirecting a thread's RIP to a buffer that is not code is how you turn a
  test into a crash. So the redirect target is two bytes, EB FE -- "jmp $" --
  written into a page this script allocated PAGE_EXECUTE_READWRITE. The thread
  spins in a one-instruction loop until the same primitive points it back at
  the RIP it came from. Nothing is executed that was not planned.

WHAT IT PRINTS
  Four verdict lines, each PASS / FAIL / SKIPPED with the reading it rests on:
    [write]  the first 24 bytes of the payload arrived (9.643's defect)
    [ctx]    a read-only context round-trip froze, read and resumed the process
    [hijack] RIP moved to the jmp-$ page and back (readback matched both ways)
    [early]  the APC was inserted, RIP had not moved, the process was resumed,
             and a later context read caught the thread standing on the routine
  A FAIL is a finding, not a reason to retry blindly: the same step on a live
  box has a cost, and the text above it says which part disagreed.
#>
param(
    [string]$Client = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1',
    [string]$LogPath = 'C:\Windows\yghv_progress.log',
    [string]$ServiceName = 'yghvpa',
    [string]$TargetExe = 'notepad.exe',
    [int]$TargetPid = 0,
    [switch]$NoStart,
    [switch]$KeepTarget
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

# One client call, captured. Each command is a separate process on purpose:
# a client that throws must not take the runbook down with it, and the text it
# printed before throwing is exactly what the verdict is built from.
function Invoke-Client([string[]]$Names) {
    Write-Host ''
    Write-Host ('> yghv_ctl.ps1 ' + ($Names -join ' '))
    $text = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client @Names 2>&1 | Out-String
    Write-Host $text.TrimEnd()
    return $text
}

function Get-Verdict([string]$Text, [string[]]$Needles) {
    foreach ($n in $Needles) {
        if ($Text -notmatch [regex]::Escape($n)) { return 'FAIL' }
    }
    return 'PASS'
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
    Write-Host 'The four phases are: write round-trip / ctx read-only / hijack round-trip / early APC.'
    return
}

if (-not $svc -or $svc.Status -ne 'Running') {
    throw ('service ' + $ServiceName + ' is not Running; this runbook never starts the driver (that needs operator consent)')
}
if (-not $dev) { throw ('service is Running but no link name was found in ' + $LogPath) }
$env:YGHV_DEVICE_PATH = '\\.\' + $dev
Write-Host ('env     YGHV_DEVICE_PATH=' + $env:YGHV_DEVICE_PATH)

Show-Head 'target'
$spawned = $false
if ($TargetPid -ne 0) {
    $tpid = $TargetPid
    Write-Host ('using the existing pid ' + $tpid)
} else {
    $proc = Start-Process -FilePath $TargetExe -PassThru
    $spawned = $true
    $tpid = $proc.Id
    Write-Host ('spawned ' + $TargetExe + ' pid=' + $tpid)
}
Start-Sleep -Milliseconds 700
$tp = Get-Process -Id $tpid -ErrorAction SilentlyContinue
if (-not $tp) { throw ('target pid ' + $tpid + ' is gone already') }
$ttid = $tp.Threads[0].Id
Write-Host ('pid=' + $tpid + ' tid=' + $ttid + ' threads=' + $tp.Threads.Count)

$w = 'FAIL'; $c = 'FAIL'; $h = 'FAIL'; $e = 'FAIL'
$va = 0
$origRip = 0
$loopVa = 0
$apcFired = $false

try {
    # ---------------------------------------------------------------- write
    Show-Head 'write round-trip (9.643: the first 24 bytes were zeroed)'
    $alloc = Invoke-Client @('inject','alloc', "$tpid", '64', '0x40')
    if ($alloc -match 'va=0x([0-9A-Fa-f]+)') { $va = [Convert]::ToUInt64($Matches[1], 16) }
    if ($va -eq 0) {
        Write-Host 'alloc produced no VA; the rest of the runbook needs one.'
    } else {
        Write-Host ('allocated va=0x' + $va.ToString('X'))
        # The pattern starts at 0x10 and never repeats within 64 bytes, so a
        # payload that lost its head is visible byte by byte instead of as
        # "something is off".
        $bytes = New-Object byte[] 64
        for ($i = 0; $i -lt 64; $i++) { $bytes[$i] = [byte](0x10 + $i) }
        $hex = ($bytes | ForEach-Object { '{0:X2}' -f $_ }) -join ''
        $wr = Invoke-Client @('inject','write', "$tpid", ('0x' + $va.ToString('X')), $hex)
        $rd = Invoke-Client @('mem-read', "$tpid", ('0x' + $va.ToString('X')), 'hex', '64')
        if ($rd -match 'value:\s*([0-9A-Fa-f ]+)') {
            $got = ($Matches[1].Trim() -split '\s+')
            $bad = @()
            for ($i = 0; $i -lt 64; $i++) {
                $want = '{0:X2}' -f $bytes[$i]
                if ($i -lt $got.Count) {
                    if ($got[$i].ToUpper() -ne $want) { $bad += ('[' + $i + '] ' + $want + '!=' + $got[$i]) }
                } else {
                    $bad += ('[' + $i + '] missing')
                }
            }
            if ($bad.Count -eq 0 -and $wr -notmatch 'FAILED') {
                $w = 'PASS'
                Write-Host 'all 64 bytes came back, including the first 24'
            } else {
                Write-Host ('mismatch: ' + (($bad | Select-Object -First 8) -join ' '))
                if ($bad.Count -gt 8) { Write-Host ('... ' + ($bad.Count - 8) + ' more') }
            }
        } else {
            Write-Host 'mem-read printed no value line; nothing to compare'
        }
    }

    # ------------------------------------------------------------------ ctx
    Show-Head 'ctx read-only (freeze, read, resume -- no write)'
    $ctx = Invoke-Client @('inject','ctx', "$tpid", "$ttid", '0')
    if ($ctx -match 'rip 0x([0-9A-Fa-f]+) ->') { $origRip = [Convert]::ToUInt64($Matches[1], 16) }
    $c = Get-Verdict $ctx @('process frozen around the swap')
    if ($ctx -match 'READBACK MISMATCH') { $c = 'FAIL' }
    $alive = Get-Process -Id $tpid -ErrorAction SilentlyContinue
    if (-not $alive) { $c = 'FAIL'; Write-Host 'the target died during the context round-trip' }
    Write-Host ('original rip=0x' + $origRip.ToString('X'))

    # 9.686: the jmp-$ entry exists as soon as the page does, not only when the
    # hijack branch runs. Without this, a failed ctx read (origRip == 0) skipped
    # the Early Bird phase even though the routine it needs was right there.
    if ($va -ne 0) { $loopVa = $va + 0x20 }

    # --------------------------------------------------------------- hijack
    Show-Head 'hijack round-trip (RIP -> jmp $ -> back)'
    if ($va -eq 0 -or $origRip -eq 0) {
        Write-Host 'needs both an allocated page and the original RIP; skipped'
        $h = 'SKIPPED'
    } else {
        # EB FE = jmp $ : one instruction, no operands, no stack use.
        $loopOff = 0x20
        $loopVa = $va + $loopOff
        $mk = Invoke-Client @('inject','write', "$tpid", ('0x' + $loopVa.ToString('X')), 'EBFE')
        $to = Invoke-Client @('inject','hijack', "$tpid", "$ttid", ('0x' + $loopVa.ToString('X')))
        $movedIn = ($to -match ('-> 0x' + $loopVa.ToString('X'))) -and ($to -match 'readback matched')
        $back = Invoke-Client @('inject','hijack', "$tpid", "$ttid", ('0x' + $origRip.ToString('X')))
        $movedOut = ($back -match ('-> 0x' + $origRip.ToString('X'))) -and ($back -match 'readback matched')
        $h = if ($movedIn -and $movedOut) { 'PASS' } else { 'FAIL' }
        if (-not $movedIn) {
            Write-Host 'RIP did not take the jmp-$ page; the thread is NOT spinning -- do not leave it here'
        }
        if (-not $movedOut) {
            Write-Host 'RESTORE FAILED: the thread may still be spinning at the jmp-$ page. The page is freed below only if the restore worked; otherwise it is leaked on purpose.'
        }
    }

    # ---------------------------------------------------------------- early
    Show-Head 'early bird APC (insert, RIP must not have moved, resume)'
    if ($loopVa -eq 0) {
        Write-Host 'needs the jmp-$ page as the APC routine; skipped'
        $e = 'SKIPPED'
    } else {
        # The routine has to be there whether or not the hijack branch ran.
        if ($h -ne 'PASS') {
            Invoke-Client @('inject','write', "$tpid", ('0x' + $loopVa.ToString('X')), 'EBFE') | Out-Null
        }
        $apc = Invoke-Client @('inject','early', "$tpid", "$ttid", ('0x' + $loopVa.ToString('X')))
        $e = Get-Verdict $apc @('APC inserted', 'process resumed', 'RIP did not move')
        if ($apc -match 'NO \(') { $e = 'FAIL' }

        # 9.686: "queued" is not "ran". The routine is jmp $, so the one
        # observable that separates a delivered APC from a refused one is the
        # thread standing on it afterwards. Sample a few times -- an APC is
        # delivered at the next alertable wait, which can be milliseconds away --
        # and only the observation counts, not the queue's return value.
        if ($e -eq 'PASS') {
            Show-Head 'early bird follow-up (did the APC actually run)'
            for ($i = 0; $i -lt 12; $i++) {
                Start-Sleep -Milliseconds 100
                $chk = Invoke-Client @('inject','ctx', "$tpid", "$ttid", '0')
                if ($chk -match ('rip 0x' + $loopVa.ToString('X') + ' ->')) { $apcFired = $true; break }
            }
            if ($apcFired) {
                Write-Host ('the thread is standing at the APC routine (sample ' + ($i + 1) + '): the APC ran')
            } else {
                Write-Host 'the thread never reached the APC routine: the queue accepted it, execution did not'
                $e = 'FAIL'
            }
        }
    }
}
finally {
    # Free the page only when the thread is not standing on it.
    if ($va -ne 0) {
        Show-Head 'cleanup'
        if (($h -eq 'PASS' -or $h -eq 'SKIPPED') -and -not $apcFired) {
            Invoke-Client @('inject','free', "$tpid", ('0x' + $va.ToString('X'))) | Out-Null
        } else {
            Write-Host ('NOT freeing va=0x' + $va.ToString('X') + ': the thread may still be spinning there, and freeing it would be a use-after-free in the target')
        }
        if ($spawned -and -not $KeepTarget) {
            $tp = Get-Process -Id $tpid -ErrorAction SilentlyContinue
            if ($tp) { Stop-Process -Id $tpid -Force -ErrorAction SilentlyContinue; Write-Host ('killed pid ' + $tpid) }
        }
    }
}

Show-Head 'verdict'
Write-Host ('[write]  ' + $w + '   the first 24 bytes of a 64-byte payload arrived intact')
Write-Host ('[ctx]    ' + $c + '   freeze + read + resume round-trip on tid ' + $ttid)
Write-Host ('[hijack] ' + $h + '   RIP -> jmp $ page -> back, readback matched both ways')
Write-Host ('[early]  ' + $e + '   APC inserted, RIP unmoved, resumed, and then seen at the routine')
Write-Host ''
Write-Host 'read it this way:'
Write-Host '  write FAIL   -> 9.643 is not fixed in this image, or mem-read used a different engine'
Write-Host '  ctx FAIL     -> PsGetContextThread/PsSetContextThread refused, or the readback disagreed'
Write-Host '  hijack FAIL  -> the context write does not reach a frozen thread (freeze semantics, not the write)'
Write-Host '  early FAIL   -> the APC was refused, or the thread ran while it was meant to be frozen'
Write-Host ''
Write-Host ('driver is still loaded (' + $ServiceName + '); stop it with: sc.exe stop ' + $ServiceName)
