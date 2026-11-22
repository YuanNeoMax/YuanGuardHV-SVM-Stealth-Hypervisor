<#
.SYNOPSIS
9.640 deployment + evidence runbook for the 271 premise probe.

WHY THIS EXISTS
  The 9.637 deployment killed the box twice in one second per start, so every
  further start is a coin toss with a real cost. The evidence needed to settle
  271's premise is a fixed sequence of client commands, and doing them by hand
  after a start is exactly when a step gets skipped. This script runs the whole
  sequence in one go and prints a verdict block at the end.

IT CHANGES MACHINE STATE
  With -Deploy it copies the image over C:\yghv_pa.sys, and it starts the
  service. Run it only with explicit operator consent.

  -Deploy    copy the image over the target before starting (hash-checked)
  -NoStart   only print the plan and the current state, touch nothing
  -Teardown  after the readings, run 'vprobe teardown' (driver stays loaded)
  -TargetPid a pid to hash with 'integrity image' (9.657); 0 = skip. Use a
             quiet process you do not mind measuring (notepad is ideal: its
             EXECUTE pages do not move while it sits there).

  9.658 extended the evidence list: the 271 probe is still first, but the same
  one start also pulls every reading that 9.649-9.657 added (channel queue,
  kernel tables, CI state, syscall entry, another process's pages). One
  deployment, every judge already in the script -- because after the 9.637
  hang, "run it again to get the other six numbers" is not a plan.

WHAT IT PRINTS, AND HOW TO READ IT
  Three lines decide 271's premise:
    [forced]  the prepare path honoured a forced table  -> the switch runs
    [decoy]   s2 read the decoy frame                   -> the switch is VISIBLE
    [source]  padding1/state matches a live CR3         -> the pick input is live
  forced+decoy     -> the per-CR3 view is usable; only the pick input is wrong.
  forced, no decoy -> invisible to the guest; the pick is moot.
  no forced        -> prepare never ran with the force; the run proves nothing.
#>
param(
    [string]$Image  = 'D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys',
    [string]$Target = 'C:\yghv_pa.sys',
    [string]$ServiceName = 'yghvpa',
    [string]$LogPath = 'C:\Windows\yghv_progress.log',
    [string]$Client = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1',
    [switch]$Deploy,
    [switch]$NoStart,
    [switch]$Teardown,
    [int]$TargetPid = 0
)

$ErrorActionPreference = 'Stop'

function Get-Sha256([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower()
}

function Get-LogSize {
    if (-not (Test-Path -LiteralPath $LogPath)) { return 0 }
    return (Get-Item -LiteralPath $LogPath).Length
}

function Get-DevicePath {
    # The link name is randomised on every load; the log's last 'dev: link name'
    # block is the only place it is written down.
    $name = $null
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

function Show-Head([string]$Text) {
    Write-Host ''
    Write-Host ('=== ' + $Text)
}

$imgHash = Get-Sha256 $Image
$tgtHash = Get-Sha256 $Target
$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue

Show-Head 'state'
Write-Host ('image   ' + $Image)
Write-Host ('        ' + $imgHash)
Write-Host ('target  ' + $Target)
Write-Host ('        ' + $tgtHash)
if ($svc) { Write-Host ('service ' + $ServiceName + ' = ' + $svc.Status) }
else      { Write-Host ('service ' + $ServiceName + ' = absent') }

if ($NoStart) {
    Write-Host ''
    Write-Host 'NoStart: nothing was deployed and nothing was started.'
    return
}

if (-not $imgHash) { throw ('image not found: ' + $Image) }

Show-Head 'deploy'
if ($imgHash -ne $tgtHash) {
    if (-not $Deploy) {
        throw ('target differs from the image; re-run with -Deploy. image=' + $imgHash + ' target=' + $tgtHash)
    }
    if ($svc -and $svc.Status -ne 'Stopped') {
        throw ('service is ' + $svc.Status + '; stop it first (this script never stops a running hypervisor)')
    }
    Copy-Item -LiteralPath $Image -Destination $Target -Force
    $tgtHash = Get-Sha256 $Target
    if ($tgtHash -ne $imgHash) { throw ('copy did not land: target is ' + $tgtHash) }
    Write-Host ('copied; target now ' + $tgtHash)
} else {
    Write-Host 'target is already the image (identical hash)'
}

Show-Head 'start'
$before = Get-LogSize
sc.exe start $ServiceName | Out-Host
Start-Sleep -Seconds 2
$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
if (-not $svc -or $svc.Status -ne 'Running') {
    Write-Host ''
    Write-Host 'THE SERVICE DID NOT REACH RUNNING.'
    Write-Host ('log size before=' + $before + ' after=' + (Get-LogSize))
    Write-Host 'If the box is still alive, read the log tail: the last line names where it stopped.'
    return
}
Write-Host ('service is Running; log grew from ' + $before + ' to ' + (Get-LogSize))

$dev = Get-DevicePath
if (-not $dev) { throw ('could not find a link name in ' + $LogPath) }
$env:YGHV_DEVICE_PATH = '\\.\' + $dev
Write-Host ('device  ' + $env:YGHV_DEVICE_PATH)

function Invoke-Client([string[]]$Names) {
    Write-Host ''
    Write-Host ('> yghv_ctl.ps1 ' + ($Names -join ' '))
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Client @Names
}

Show-Head 'evidence'
Invoke-Client @('mem-view','vprobe','setup')
Invoke-Client @('mem-view','vprobe','abtest','force')
Invoke-Client @('mem-view','vprobe','status')
Invoke-Client @('mem-view','vprobe','source','0')
Invoke-Client @('mem-view','vprobe','abtest')
Invoke-Client @('mem-view','vprobe','status')
Invoke-Client @('mem-view','observers')
Invoke-Client @('mem-view','storm')

# 9.658: everything below is a reading we already know how to take, collected
# while the driver is up -- a second deployment to fetch them is exactly what
# this runbook exists to avoid.
Show-Head 'evidence (9.649-9.657)'
Invoke-Client @('mem-view','chan-selftest')
Invoke-Client @('mem-view','integrity','status')
Invoke-Client @('mem-view','integrity','baseline')
Invoke-Client @('mem-view','integrity','selft')
Invoke-Client @('mem-view','integrity','baseline','sys')
Invoke-Client @('mem-view','integrity','selft','sys')
Invoke-Client @('mem-view','integrity','idt')
Invoke-Client @('mem-view','integrity','major','0')
Invoke-Client @('mem-view','integrity','ci')
Invoke-Client @('mem-view','integrity','syscall','capture')
Invoke-Client @('mem-view','integrity','syscall','check')
if ($TargetPid -gt 0) {
    Invoke-Client @('mem-view','integrity','image',[string]$TargetPid,'capture')
    Invoke-Client @('mem-view','integrity','image',[string]$TargetPid,'check')
} else {
    Write-Host ''
    Write-Host '> (integrity image skipped: pass -TargetPid <pid> to hash a process)'
}

if ($Teardown) {
    Show-Head 'teardown'
    Invoke-Client @('mem-view','vprobe','teardown')
}

Show-Head 'how to read it'
Write-Host 'forced  = "forced run" and "the prepare path honoured the force" both ok'
Write-Host 'decoy   = "s2 DECOY (kernel read reached ALT)" ok'
Write-Host 'source  = "live VPDs matching cr3_now: padding1=<n>" with n > 0'
Write-Host ''
Write-Host 'forced+decoy     -> the per-CR3 view is visible; fix the pick input only'
Write-Host 'forced, no decoy -> the switch is invisible (TLB/NCr3); the pick is moot'
Write-Host 'no forced        -> prepare did not honour it; this run proves nothing'
Write-Host ''
Write-Host '9.658 readings, in the same language:'
Write-Host 'chan-selftest  = the frame was drained -- queued and drained must both be > 0'
Write-Host 'selft / selft sys         -> identical is the expected line; a difference means we watched it change'
Write-Host 'selft sys with [0]=3      -> the baseline is about another image; re-capture, do not read it as a patch'
Write-Host 'major 0 ..                -> follow the continuation until it says 0; any non-image slot is a finding'
Write-Host 'syscall capture/check     -> both hashes equal and LSTAR unchanged; a moved LSTAR is not a patch'
Write-Host 'image capture/check       -> identical; a difference on a process that did nothing is a bug in us'
Write-Host ''
Write-Host ('driver is still loaded (' + $ServiceName + '); stop it with: sc.exe stop ' + $ServiceName)
