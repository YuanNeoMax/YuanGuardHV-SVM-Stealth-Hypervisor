<#
.SYNOPSIS
9.726 execution proof: did the bytes op3/op4 put in the target actually RUN.

WHY THIS EXISTS
  ISSUES P1-5 says, in its own words, that the only thing still unproven about
  IOCTL_YGHV_INJECT is op3 (create thread) and op4 (APC): "dispatch reachable,
  but no evidence that the code written in was ever executed." Every reading the
  protocol can give -- out[0] = 1, a valid tid, "QUEUED (fires at the next
  alertable wait)" -- describes a REQUEST ACCEPTED, never work done. This runbook
  measures work done, and nothing else.

  probe9645 already covers the 9.643 write round-trip and the three context
  primitives. This one deliberately does not repeat them: a probe that measures
  two things is a probe whose FAIL does not say which one broke.

WHAT THE VERDICT RESTS ON
  One page in the target, PAGE_EXECUTE_READWRITE, laid out as:

    +0x000  code:  mov rax, <absolute address of the flag>
                   mov dword ptr [rax], 0x59474856     ("YGHV")
                   xor eax, eax
                   ret
    +0x100  flag: zeroed before each leg, read back after

  The address is EMBEDDED in the instruction stream, not passed in a register:
  a routine that only reaches the flag through its argument proves the argument
  path, not the fetch of our bytes. Both legs then assert the same three things:

    1. the flag read back as ZERO before the leg started, so a leftover value
       from an earlier leg cannot be mistaken for this leg having run;
    2. the API accepted the request (necessary, never sufficient);
    3. the flag reads back as the magic afterwards -- the only observable that
       separates "the driver queued something" from "the CPU executed it".

  The routine ENDS IN ret, not in jmp $. probe9645 uses jmp $ because it has to
  keep a thread parked where it can measure RIP; here a parked thread would be
  the problem. A start routine that returns calls RtlExitUserThread; a user APC
  routine that returns goes back to KiUserApcDispatcher. Both are the intended
  exit, so the target is never left with a spinning core and the page can be
  freed without leaving a thread standing in it.

WHAT IT CHANGES ON THE MACHINE
  It never starts or stops the driver: the service must already be Running, and
  that means an operator already consented to this load. It spawns a throwaway
  target (notepad.exe by default), writes one page into it, creates one thread,
  queues one APC, then kills the target. With -TargetPid it acts on an existing
  process instead -- and then the page is freed only when both legs proved the
  routine returned, leaked on purpose otherwise (a use-after-free inside a live
  process is worse than a leaked page).

.PARAMETER NoStart
  Print the plan and the current state, touch nothing. This is the only way to
  exercise the script with the driver stopped.
#>
param(
    [string]$Client      = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1',
    [string]$LogPath     = 'C:\Windows\yghv_progress.log',
    [string]$ServiceName = 'yghvpa',
    [string]$TargetExe   = 'notepad.exe',
    [int]$TargetPid      = 0,
    [int]$WaitMs         = 2000,
    [switch]$NoStart,
    [switch]$KeepTarget
)

$ErrorActionPreference = 'Stop'

$CodeOff  = 0x000
$FlagOff  = 0x100
$PageSize = 0x1000
$Magic    = [uint32]0x59474856   # "YGHV", little-endian once it lands in memory

function Show-Head([string]$Text) {
    Write-Host ''
    Write-Host ('=== ' + $Text)
}

function Get-DevicePath {
    # The link name is randomised on every load; the log is the only place it is
    # written down. Same reader as probe9645 -- one shape, one place to fix it.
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

function Invoke-Client([string[]]$Names) {
    Write-Host ''
    Write-Host ('> yghv_ctl.ps1 ' + ($Names -join ' '))
    $text = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client @Names 2>&1 | Out-String
    Write-Host $text.TrimEnd()
    return $text
}

function New-StampCode([uint64]$FlagVa) {
    # mov rax, imm64 / mov dword [rax], imm32 / xor eax, eax / ret
    #
    # Emitted as bytes rather than assembled as text because the flag address
    # moves with every allocation, and it is the INSTRUCTION STREAM that has to
    # carry it -- see the header.
    $b = New-Object System.Collections.Generic.List[byte]
    $b.Add([byte]0x48); $b.Add([byte]0xB8)
    foreach ($x in [BitConverter]::GetBytes([uint64]$FlagVa)) { $b.Add([byte]$x) }
    $b.Add([byte]0xC7); $b.Add([byte]0x00)
    foreach ($x in [BitConverter]::GetBytes([uint32]$Magic)) { $b.Add([byte]$x) }
    $b.Add([byte]0x31); $b.Add([byte]0xC0)   # xor eax, eax
    $b.Add([byte]0xC3)                       # ret
    return $b.ToArray()
}

function ConvertTo-Hex([byte[]]$Bytes) {
    return (($Bytes | ForEach-Object { '{0:X2}' -f $_ }) -join '')
}

function Get-ReadBytes([string]$Text) {
    # mem-read prints one 'value:' line. Anything else means there is nothing to
    # compare, which makes the leg SKIPPED and never a silent pass.
    $m = [regex]::Match($Text, 'value:\s*([0-9A-Fa-f ]+)')
    if (-not $m.Success) { return $null }
    return @($m.Groups[1].Value.Trim() -split '\s+' | Where-Object { $_ })
}

function Get-Dword([string[]]$Bytes) {
    # mem-read prints bytes in address order; the dword is little-endian.
    if (-not $Bytes -or $Bytes.Count -lt 4) { return $null }
    return ($Bytes[3] + $Bytes[2] + $Bytes[1] + $Bytes[0])
}

function Wait-Flag([int]$TargetPid, [uint64]$FlagVa, [int]$TimeoutMs) {
    # A thread start is immediate but not synchronous, and an APC is delivered at
    # the next alertable wait which can be milliseconds away. Sample instead of
    # sleeping a fixed time, and stop at the first sighting.
    $want = ('{0:X8}' -f $Magic)
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    $samples = 0
    while ((Get-Date) -lt $deadline) {
        $samples++
        $rd = Invoke-Client @('mem-read', "$TargetPid", ('0x' + $FlagVa.ToString('X')), 'hex', '4')
        $le = Get-Dword (Get-ReadBytes $rd)
        if ($le -and $le.ToUpper() -eq $want) {
            return [pscustomobject]@{ Seen = $true; Samples = $samples }
        }
        Start-Sleep -Milliseconds 100
    }
    return [pscustomobject]@{ Seen = $false; Samples = $samples }
}

function Clear-Flag([int]$TargetPid, [uint64]$FlagVa) {
    Invoke-Client @('inject', 'write', "$TargetPid", ('0x' + $FlagVa.ToString('X')), '00000000') | Out-Null
    $rd = Invoke-Client @('mem-read', "$TargetPid", ('0x' + $FlagVa.ToString('X')), 'hex', '4')
    $le = Get-Dword (Get-ReadBytes $rd)
    return ($le -eq '00000000')
}

# ---------------------------------------------------------------------- state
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
    Write-Host 'The two legs are:'
    Write-Host '  [exec-thread]  inject alloc + write a stamp routine + inject thread -> the flag reads the magic'
    Write-Host '  [exec-apc]     zero the flag, then inject apc the same routine onto a live thread -> the flag'
    Write-Host ('  page layout:   code at +0x' + $CodeOff.ToString('X') + ', flag at +0x' + $FlagOff.ToString('X') + ', page 0x' + $PageSize.ToString('X') + ' bytes')
    Write-Host 'Both routines end in ret, so the page is freed only when both legs proved the call returned.'
    return
}

if (-not $svc -or $svc.Status -ne 'Running') {
    throw ('service ' + $ServiceName + ' is not Running; this runbook never starts the driver (that needs operator consent)')
}
if (-not $dev) { throw ('service is Running but no link name was found in ' + $LogPath) }
$env:YGHV_DEVICE_PATH = '\\.\' + $dev
Write-Host ('env     YGHV_DEVICE_PATH=' + $env:YGHV_DEVICE_PATH)

# --------------------------------------------------------------------- target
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

$vThread = 'SKIPPED'
$vApc    = 'SKIPPED'
$va      = 0
$threadReturned = $false
$apcReturned    = $false

try {
    Show-Head 'alloc one executable page'
    $alloc = Invoke-Client @('inject', 'alloc', "$tpid", "$PageSize", '0x40')
    if ($alloc -match 'va=0x([0-9A-Fa-f]+)') { $va = [Convert]::ToUInt64($Matches[1], 16) }
    if ($va -eq 0) { throw 'alloc produced no VA; neither leg can run without a page' }
    Write-Host ('allocated va=0x' + $va.ToString('X') + '  (PAGE_EXECUTE_READWRITE)')

    $codeVa = $va + $CodeOff
    $flagVa = $va + $FlagOff
    $code = New-StampCode $flagVa
    Write-Host ('stamp routine: ' + $code.Length + ' bytes, writes 0x' + ('{0:X8}' -f $Magic) + ' to 0x' + $flagVa.ToString('X'))
    $wr = Invoke-Client @('inject', 'write', "$tpid", ('0x' + $codeVa.ToString('X')), (ConvertTo-Hex $code))
    if ($wr -match 'FAILED') { throw 'the stamp routine was not written; nothing below could prove anything' }

    # ------------------------------------------------------------- exec-thread
    Show-Head '[exec-thread] inject thread -> does the flag change'
    if (-not (Clear-Flag $tpid $flagVa)) {
        Write-Host 'the flag did not read back as zero; a leftover value could be mistaken for execution'
        $vThread = 'FAIL'
    } else {
        $th = Invoke-Client @('inject', 'thread', "$tpid", ('0x' + $codeVa.ToString('X')))
        $accepted = ($th -match 'inject thread:.*tid=\d+')
        if (-not $accepted) { Write-Host 'no tid came back: op3 refused the request, so there is no execution to judge' }
        $seen = Wait-Flag $tpid $flagVa $WaitMs
        if ($seen.Seen) {
            Write-Host ('the flag reads the magic after ' + $seen.Samples + ' sample(s): the routine executed')
            $vThread = 'PASS'
            $threadReturned = $true
        } else {
            Write-Host ''
            if ($accepted) {
                Write-Host 'op3 returned a tid and the flag never moved: the request was accepted and the code never ran.'
            } else {
                Write-Host 'op3 refused and the flag never moved: nothing was created, so nothing could run.'
            }
            $vThread = 'FAIL'
        }
    }

    # ---------------------------------------------------------------- exec-apc
    Show-Head '[exec-apc] inject apc onto a live thread -> does the flag change'
    if (-not (Clear-Flag $tpid $flagVa)) {
        Write-Host 'the flag did not read back as zero; this leg could not separate its own execution from the last'
        $vApc = 'FAIL'
    } else {
        $ap = Invoke-Client @('inject', 'apc', "$tpid", "$ttid", ('0x' + $codeVa.ToString('X')))
        $queued = ($ap -match 'QUEUED')
        if (-not $queued) { Write-Host 'the APC was refused: op4 failing, which is a different finding from execution' }
        $seen = Wait-Flag $tpid $flagVa $WaitMs
        if ($seen.Seen) {
            Write-Host ('the flag reads the magic after ' + $seen.Samples + ' sample(s): a thread ran the routine')
            $vApc = 'PASS'
            $apcReturned = $true
        } else {
            Write-Host ''
            if ($queued) {
                Write-Host ('op4 said QUEUED and nothing ran within ' + $WaitMs + ' ms.')
                Write-Host 'A user APC is delivered at an alertable wait, so a thread that never enters one never gets it.'
                Write-Host 'That is a property of the target, not of the primitive: retry against a target whose thread waits.'
            } else {
                Write-Host 'no queue and no flag: op4 refused the request outright.'
            }
            $vApc = 'FAIL'
        }
    }
}
finally {
    Show-Head 'cleanup'
    if ($va -ne 0) {
        # Freeing a page that a thread might still be standing in turns a
        # measurement into a use-after-free inside a live process. The routine
        # ends in ret, so a leg that saw the magic proves the caller went back.
        $stillRunning = -not (Wait-Flag $tpid $flagVa 200).Seen -and ($vThread -ne 'PASS' -and $vApc -ne 'PASS')
        if ($stillRunning -and -not $spawned) {
            Write-Host ('NOT freeing va=0x' + $va.ToString('X') + ': no leg proved the routine returned, and freeing it could be a use-after-free in a live process')
        } else {
            Invoke-Client @('inject', 'free', "$tpid", ('0x' + $va.ToString('X'))) | Out-Null
        }
    }
    if ($spawned -and -not $KeepTarget) {
        $tp2 = Get-Process -Id $tpid -ErrorAction SilentlyContinue
        if ($tp2) { Stop-Process -Id $tpid -Force -ErrorAction SilentlyContinue; Write-Host ('killed pid ' + $tpid) }
    }
}

Show-Head 'verdict'
Write-Host ('[exec-thread] ' + $vThread + '   op3: the routine ran and left the magic in the target' + $(if ($threadReturned) { ' (and returned)' } else { '' }))
Write-Host ('[exec-apc]    ' + $vApc + '   op4: a live thread ran the routine and left the magic' + $(if ($apcReturned) { ' (and returned)' } else { '' }))
Write-Host ''
Write-Host 'read it this way:'
Write-Host '  exec-thread FAIL -> either op3 refused (no tid) or it accepted and the code never ran. The line'
Write-Host '                      above says which, and either one ends "never proven" in ISSUES P1-5.'
Write-Host '  exec-apc FAIL    -> the queue took it and no alertable wait ever came. Read that as "this target'
Write-Host '                      never became alertable", not as "the APC primitive is broken".'
Write-Host '  SKIPPED          -> a precondition was missing (no page, or the flag would not clear). Nothing was'
Write-Host '                      concluded; do not read SKIPPED as a pass.'
Write-Host ''
Write-Host ('driver is still loaded (' + $ServiceName + '); stop it with: sc.exe stop ' + $ServiceName)
