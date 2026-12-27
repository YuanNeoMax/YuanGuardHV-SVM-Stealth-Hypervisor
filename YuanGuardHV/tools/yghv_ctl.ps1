<#
.SYNOPSIS
YuanGuardHV control-device client (IOCTL validation tool).

Commands:
  state
  set-target <pid>
  add-page <hex_va>
  remove-page <hex_va>
  start
  stop
  target
  list-targets
  list-pages
  list-hooks
  install-hook <name|hex_va> [hook_id]
  remove-hook <hook_id>
  clear
  config [auto-disarm <0|1> | deny-status <hex>]
  set-auto-start
  unset-auto-start
  harden-service
  unharden-service
  service-name                      (read-only: which name, exists?, start type, SDDL)
  pa-section <hex_pa>               (read-only: which of our sections holds this PA)
  npt-raw <hex_pa> [a|d|ad]          (raw NPT entry; A/D are the DECOY-read observer)
  npt-scan <hex_start> <pages> [clear]  (A/D over a range - the one-command measurement)
  exit-codes                        (per-code exit counters: which codes actually fire)
  handler-cost [reset]              (TSC ticks per #VMEXIT inside the handler)
  virt-counts                       (is the early-return path reached? step-3 diagnostic)
  guest-start [reset]               (what Rip the guest started at / first exit Rip)
  byovd-scan                        (local only: blocklist + KDU provider names, no driver needed)
  selftest
  selftest-abort
  exit-test
  protect-page <pid> <hex_va>      (206-C4: cross-process arm by pid)
  unprotect-page <pid> <hex_va>
  mmf-open <path>                  (map a file-backed MMF, print VA)
  mmf-loop <path> <sec> [info]     (target: write loop on the MMF view)
  mmf-write <path>                 (attacker: one write; BLOCKED or LANDED)
  scan-pid <pid> [count]           (206-C5: enumerate target's private RW pages)
  wpm-write <pid> <hex_va> <hex_val> (cross-process write via kernel API)
#>
param(
    [Parameter(Position = 0)][string]$Command = 'state',
    [Parameter(Position = 1)]$Arg1 = $null,
    [Parameter(Position = 2)]$Arg2 = $null,
    [Parameter(Position = 3)]$Arg3 = $null,
    # 9.305: Arg4 added for mmf-hold's optional mapping size (multi-page tests).
    [Parameter(Position = 4)]$Arg4 = $null,
    # Phase 4: Arg5..Arg7 carry mem-scan's writable/exec flags and range.
    # Without these declarations PowerShell rejects the extra positional
    # arguments outright ("cannot find a positional parameter"), which is why
    # mem-scan failed before its handler ever ran.
    [Parameter(Position = 5)]$Arg5 = $null,
    [Parameter(Position = 6)]$Arg6 = $null,
    [Parameter(Position = 7)]$Arg7 = $null,
    # 9.500: the service the sc.exe commands act on. The tree's real service
    # is yghvpa; the four commands used to hard-code `yuanguard`, which never
    # existed (measured: sc config yuanguard -> 1060). Overridable so a
    # differently-named deployment does not need a source edit.
    [string]$ServiceName = 'yghvpa'
)

$ErrorActionPreference = 'Stop'

Add-Type -Path (Join-Path $PSScriptRoot 'yghv_ctl_native.cs')

if (-not [YghvPrivilege]::EnableSeDebugPrivilege()) {
    throw 'Unable to enable SeDebugPrivilege. Run this script from an elevated PowerShell session.'
}

# 206-C4: file-backed MMF helper. Two processes mapping the same file section
# share the physical pages (GC cannot move a mapped view), so the controller
# can arm the target's mapped VA via protect-page and the attacker's write to
# the same content hits the DENY path. MapViewOfFile returns the native base
# VA directly (MemoryMappedFile views hide it), which protect-page needs.
Add-Type -Path (Join-Path $PSScriptRoot 'yghv_ctl_mmf.cs')

# 9.368 (A4, Tier 5.4): GUEST-SIDE CPUID.
#
# The whole point of the CPUID view is what the GUEST sees, and the driver cannot
# answer that: __cpuidex executed inside the driver runs on the host side of the
# VMRUN boundary, so it returns the REAL hardware and never reaches
# SvHandleCpuid. A test built on a driver-side read would pass at every policy
# level while proving nothing.
#
# This runs CPUID from a normal user-mode process instead. CPUID is intercepted
# for the whole guest regardless of CPL, so this is the path that exercises the
# policy - and it is also exactly what a detector would do.
Add-Type -Path (Join-Path $PSScriptRoot 'yghv_ctl_tsc.cs')
Add-Type -Path (Join-Path $PSScriptRoot 'yghv_ctl_mem.cs')

# 9.500: one place decides the service name for every sc.exe command.
$YghvService = $ServiceName

$sysCommands = @('set-auto-start', 'unset-auto-start', 'harden-service', 'unharden-service', 'byovd-scan', 'service-name')
if ($sysCommands -contains $Command.ToLower()) {
    switch ($Command.ToLower()) {
        'service-name' {
            # 9.500: READ-ONLY. Answers all three questions the four sc commands
            # depend on, without changing anything: which name is in effect, does
            # the service exist, what is its start type, and what is its DACL.
            # It exists because the four commands below had a wrong name for a
            # long time and there was no way to notice short of running one of
            # THEM (which changes machine state to answer a question that did not
            # need changing it).
            $sc = Join-Path $env:SystemRoot 'System32\sc.exe'
            Write-Host ("service-name: resolved = {0}" -f $YghvService)
            if ($YghvService -ne 'yghvpa') {
                Write-Host '  note: not the tree default (yghvpa) - passed with -ServiceName.'
            }
            # Keep the output as an ARRAY. Joining it first made every
            # Select-String match return the whole report, twice.
            $qcLines = @(& $sc qc $YghvService 2>&1 | ForEach-Object { "$_" })
            $qc = ($qcLines -join ' ')
            if ($qc -match '1060') {
                Write-Host ("  EXISTS = NO  (sc qc returned 1060: no service named {0})" -f $YghvService)
                Write-Host '  Every command below would fail with 1060. Pass the right -ServiceName.'
                exit 1
            }
            Write-Host '  EXISTS = YES'
            $seen = @{}
            foreach ($line in @($qcLines)) {
                $text = [string]$line
                foreach ($key in @('START_TYPE', 'BINARY_PATH_NAME')) {
                    if (-not $seen.ContainsKey($key) -and $text.Contains($key)) {
                        # collapse runs of whitespace without a regex escape
                        $joined = ([string]::Join(' ', ($text -split '\s'))).Trim()
                        while ($joined.Contains('  ')) { $joined = $joined.Replace('  ', ' ') }
                        Write-Host ('    ' + $joined)
                        $seen[$key] = $true
                    }
                }
            }
            $sddl = (& $sc sdshow $YghvService 2>&1 | Select-Object -Last 1).Trim()
            if (-not $sddl) {
                Write-Host '  SDDL = (empty) - the DACL could not be read.'
                exit 1
            }
            Write-Host ('  SDDL = ' + $sddl)
            if ($sddl -match 'D;;SDWP;;;BA') {
                Write-Host '  hardened = YES (BA delete is denied - harden-service is in effect)'
            } else {
                Write-Host '  hardened = NO  (BA still holds delete - harden-service not applied)'
            }
            exit 0
        }
        'set-auto-start' {
            # 9.500: was `sc.exe config yuanguard ...` - 1060, never worked.
            $sc = Join-Path $env:SystemRoot 'System32\sc.exe'
            $out = (& $sc config $YghvService start= auto 2>&1) -join ' '
            if ($out -notmatch 'SUCCESS') {
                throw ("set-auto-start: sc config {0} failed: {1}" -f $YghvService, $out)
            }
            Write-Host ("set-auto-start: OK (service {0} start=auto)" -f $YghvService)
            exit 0
        }
        'unset-auto-start' {
            $sc = Join-Path $env:SystemRoot 'System32\sc.exe'
            $out = (& $sc config $YghvService start= demand 2>&1) -join ' '
            if ($out -notmatch 'SUCCESS') {
                throw ("unset-auto-start: sc config {0} failed: {1}" -f $YghvService, $out)
            }
            Write-Host ("unset-auto-start: OK (service {0} start=demand)" -f $YghvService)
            exit 0
        }
        'harden-service' {
            # 9.500: was `sc.exe sdshow yuanguard` / `sdset yuanguard ...`.
            $sc = Join-Path $env:SystemRoot 'System32\sc.exe'
            $backup = (& $sc sdshow $YghvService 2>&1 | Select-Object -Last 1).Trim()
            if (-not $backup) {
                throw ("harden-service: sdshow {0} returned nothing" -f $YghvService)
            }
            Set-Content -LiteralPath 'D:\aaaaaavm\yghv_service_sddl_backup.txt' `
                -Value $backup -Encoding UTF8
            $hardenSddl = 'D:(D;;SDWP;;;BA)(A;;CCLCSWRPWPDTLOCRRC;;;SY)' +
                '(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)' +
                '(A;;CCLCSWLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)' +
                'S:(AU;FA;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;WD)'
            $out = (& $sc sdset $YghvService $hardenSddl 2>&1) -join ' '
            if ($out -notmatch 'SUCCESS') {
                throw ("harden-service: sdset {0} failed: {1}" -f $YghvService, $out)
            }
            Write-Host ("harden-service: OK (service {0} delete denied, backup saved)" -f $YghvService)
            exit 0
        }
        'unharden-service' {
            $sc = Join-Path $env:SystemRoot 'System32\sc.exe'
            $backupPath = 'D:\aaaaaavm\yghv_service_sddl_backup.txt'
            if (-not (Test-Path $backupPath)) {
                throw 'unharden-service: backup SDDL not found'
            }
            $backup = (Get-Content -LiteralPath $backupPath -Raw).Trim()
            $out = (& $sc sdset $YghvService $backup 2>&1) -join ' '
            if ($out -notmatch 'SUCCESS') {
                throw ("unharden-service: sdset {0} failed: {1}" -f $YghvService, $out)
            }
            Write-Host ("unharden-service: OK (service {0} backup SDDL restored)" -f $YghvService)
            exit 0
        }
        'byovd-scan' {
            # 9.499 (Tier 7.1, the other half): we can hide our OWN pages, but until
            # now we could not answer "does this machine hold SOMEONE ELSE'S kernel
            # read/write". That question is what KDU's provider list is, read from
            # the other side of the same table.
            #
            # LOCAL AND READ-ONLY. It never loads, opens or talks to a driver - it
            # returns before CreateFile, so it works whether or not yghvpa runs.
            #
            # TWO NAME SETS, and they are different kinds of evidence:
            #   BLOCK  Microsoft's vulnerable-driver blocklist, parsed out of
            #          System32\CodeIntegrity\driversipolicy.p7b. Authoritative:
            #          Microsoft has already ruled these bad.
            #   KDU    the provider drivers listed in hfiref0x/KDU Help/providers.md.
            #          The attacker's menu - each is a signed driver giving arbitrary
            #          kernel memory read/write. Only part of them is blocklisted,
            #          so "absent from BLOCK" is NOT "not usable". That gap is the
            #          reason both sets are scanned.
            #
            # WHAT IS INSPECTED, with counts printed so that "found nothing" can
            # never be mistaken for "inspected nothing":
            #   1. System32\drivers\*.sys on disk   -> basename match
            #   2. currently loaded kernel drivers -> PathName basename match
            #
            # GRADING. An EXACT basename match is STRONG. A basename that merely
            # CONTAINS a provider name of six or more characters is WEAK and is
            # printed separately, because "winio" also matches "WinIoTool"; the two
            # grades are never merged into one number.
            #
            # KNOWN LIMIT, stated here rather than left to be assumed: STRONG is a
            # NAME match. Version is NOT judged against KDU's ceilings (e.g. it wants
            # RTCore64 <= 4.6.2, ProcExp152 <= 1.5.2). A newer, fixed file with the
            # same name therefore shows up as STRONG - which is why FileVersion is
            # printed beside every STRONG line. Read the version before believing it.
            $kduNames = @(
                'NalDrv','RTCore64','Gdrv','ATSZIO','MsIo64','GLCKIo2','EneIo64',
                'WinRing0x64','EneTechIo64','PhyMemx64','RtkIo64','LHA','AsIO2',
                'DirectIo64','GmerDrv','DBUtil_2_3','mimidrv','KProcessHacker2',
                'ProcExp152','DBUtilDrv2','Dbk64','AsIO3','hw','SysDrv3S','amsdk',
                'inpoutx64','AsrDrv106','ALSysIO64','AMDRyzenMasterDriver','physmem',
                'LDD','pcdsrvc_x64','winio','EtdSupport','KExplore','KObjExp',
                'KRegExp','EchoDrv','nvoclock','IREC','PhyDMACC','rzpnk','PdFwKrnl',
                'AODDriver','wnBios64','EleetX1','AxtuDrv','AppShopDrv103',
                'AsrDrv107n','AsrDrv107','PmxDrv','HwRwDrv','NeacSafe64',
                'ThrottleStop','TPwSav','LnvMSRIO','CorMem','Ipctype','WinHwDrv',
                'affdriver','mtxC9CB','PGRHostControl','LECOMA','RootLaser','KtAPI',
                'hpwks'
            )

            # 9.502: the CSV beside this script is the authority when it exists -
            # FileSHA1 per provider, so a hit can be CONFIRMED instead of argued.
            # The literal list above stays as the fallback for a checkout that
            # lacks the CSV, and the row count is printed so a stale table is
            # visible rather than silent.
            $kduTable = @{}
            $kduCsvCount = 0
            $csvPath = Join-Path $PSScriptRoot 'kdu_providers.csv'
            if (Test-Path -LiteralPath $csvPath) {
                $rows = @(Import-Csv -LiteralPath $csvPath)
                foreach ($r in $rows) {
                    if (-not $r.FileSHA1) { continue }
                    $kduTable[$r.FileSHA1.ToUpperInvariant()] = $r
                    $kduCsvCount++
                }
            }

            # ---- 1. the blocklist --------------------------------------------
            $blNames = @()
            $blNote = ''
            $p7b = Join-Path $env:SystemRoot 'System32\CodeIntegrity\driversipolicy.p7b'
            if (Test-Path -LiteralPath $p7b) {
                # There is no documented API to enumerate a .p7b, so this extracts
                # UTF-16LE strings and keeps anything shaped like a driver file
                # name. It reads the bytes Microsoft's signed policy committed to;
                # it is not a policy query. An entry stored in any other shape
                # would be missed, which is why the name COUNT is printed.
                $blob = [IO.File]::ReadAllBytes($p7b)
                $blTxt = [Text.Encoding]::Unicode.GetString($blob)
                $blNames = @([regex]::Matches($blTxt, '[A-Za-z0-9_\-.]{4,}\.sys') |
                             ForEach-Object { $_.Value.ToLowerInvariant() } |
                             Sort-Object -Unique)
                $blNote = 'parsed'
            } else {
                $blNote = 'NOT FOUND - the BLOCK half did not run'
            }

            # ---- 2. what is on disk and what is loaded -----------------------
            $drvDir = Join-Path $env:SystemRoot 'System32\drivers'
            $onDisk = @(Get-ChildItem -LiteralPath $drvDir -Filter *.sys -ErrorAction SilentlyContinue)
            $loaded = @(Get-CimInstance Win32_SystemDriver -ErrorAction SilentlyContinue)
            $loadedNote = ''
            if ($loaded.Count -eq 0) {
                $loadedNote = 'Win32_SystemDriver returned nothing - the LOADED half did not run'
            }

            $strong = @()
            $weak = @()
            $blMs = $false
            $msDowngraded = 0
            $hits = @()

            foreach ($f in $onDisk) {
                $fileLeaf = $f.Name.ToLowerInvariant()
                $why = @()
                # 9.502: hash first. A FileSHA1 match is the only thing that may
                # be called a HIT; everything else is a candidate at best.
                $fsha1 = ''
                if ($kduCsvCount -gt 0) {

try {
                        $fsha1 = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA1).Hash
                    } catch { $fsha1 = '' }
                }
                if ($fsha1 -and $kduTable.ContainsKey($fsha1)) {
                    $rec = $kduTable[$fsha1]
                    $hits += ('  {0,-26} HIT       KDU #{1} {2}  v={3}  advisory={4}' -f
                              $f.Name, $rec.Id, $rec.DriverName,
                              $f.VersionInfo.FileVersion, $rec.AdvisoryId)
                    continue
                }
                if ($blNames -contains $fileLeaf) {
                    # A name hit is not a verdict. The blocklist also keys files
                    # by page hash and by certificate, so a MICROSOFT-signed file
                    # that merely shares a name with a blocked one (appid.sys,
                    # monitor.sys - both WinBuild files on this machine) is a
                    # FALSE POSITIVE at name level. Downgrade it honestly and say
                    # which channel proved it.
                    $sg = (Get-AuthenticodeSignature -LiteralPath $f.FullName).SignerCertificate
                    if ($sg -and $sg.Subject -match 'Microsoft') {
                        $blMs = $true
                    } else {
                        $why += 'BLOCK'
                    }
                }
                if ($blMs) { $msDowngraded++; $blMs = $false }
                if ($kduNames -contains $f.BaseName) { $why += 'KDU' }
                if ($why.Count -gt 0) {
                    $strong += ('  {0,-26} on disk   v={1,-14} {2}' -f $f.Name,
                                $f.VersionInfo.FileVersion, ($why -join '+'))
                } else {
                    foreach ($n in @($kduNames)) {
                        if ($n.Length -ge 6 -and $fileLeaf.Contains($n.ToLowerInvariant())) {
                            $weak += ('  {0,-26} on disk   contains "{1}"' -f $f.Name, $n)
                            break
                        }
                    }
                }
            }

            foreach ($d in @($loaded)) {
                # Win32_SystemDriver.PathName comes in as \??\C:\... - a native
                # path. Strip the device prefix before touching the file, or every
                # version read fails and the column shows 'unreadable'.
                $pn = "$($d.PathName)"
                $pn = $pn.TrimStart('\??\')
                if ($pn -notmatch '\.sys$') { continue }
                $pn = $pn.TrimStart('\??\')
                $leaf = [IO.Path]::GetFileName($pn)
                $leafLower = $leaf.ToLowerInvariant()
                $base = [IO.Path]::GetFileNameWithoutExtension($pn)
                $why = @()
                $msSigned = $false
                $lsha1 = ''
                if ($kduCsvCount -gt 0 -and (Test-Path -LiteralPath $pn)) {
                    try { $lsha1 = (Get-FileHash -LiteralPath $pn -Algorithm SHA1).Hash } catch { $lsha1 = '' }
                }
                if ($lsha1 -and $kduTable.ContainsKey($lsha1)) {
                    $rec2 = $kduTable[$lsha1]
                    $hits += ('  {0,-26} HIT+LOADED KDU #{1} {2}  state={3}  advisory={4}' -f
                              $leaf, $rec2.Id, $rec2.DriverName, $d.State, $rec2.AdvisoryId)
                    continue
                }
                if ($blNames -contains $leafLower) {
                    $sg2 = (Get-AuthenticodeSignature -LiteralPath $pn -ErrorAction SilentlyContinue).SignerCertificate
                    if ($sg2 -and $sg2.Subject -match 'Microsoft') { $msSigned = $true }
                    else { $why += 'BLOCK' }
                }
                if ($kduNames -contains $base) { $why += 'KDU' }
                if ($why.Count -eq 0) { continue }
                $vv = ''
                try { $vv = (Get-Item -LiteralPath $pn -ErrorAction Stop).VersionInfo.FileVersion }
                catch { $vv = 'unreadable' }
                $strong += ('  {0,-26} LOADED    v={1,-14} {2}  state={3}' -f $leaf,
                            $vv, ($why -join '+'), $d.State)
            }

            # ---- 3. report --------------------------------------------------
            Write-Host ("byovd-scan: block={0} name(s) [{1}]  kdu={2} name(s)  hash-table={3}  on-disk={4}  loaded={5}" -f
                $blNames.Count, $blNote, $kduNames.Count, $kduCsvCount, $onDisk.Count, $loaded.Count)
            if ($loadedNote) { Write-Host ("  {0}" -f $loadedNote) }

            # 9.502: three grades, never merged into one number.
            if ($hits.Count -gt 0) {
                Write-Host ("  HIT ({0}) - FileSHA1 matches a KDU provider record. This IS the file:" -f $hits.Count)
                foreach ($s in @($hits)) { Write-Host $s }
            }
            if ($strong.Count -gt 0) {
                Write-Host ("  CANDIDATE ({0}) - right NAME, wrong FILE; usable only if its version is in range:" -f $strong.Count)
                foreach ($s in @($strong)) { Write-Host $s }
            }
            if ($weak.Count -gt 0) {
                Write-Host ("  WEAK ({0}) - name merely contained, NOT a hit until a hash says so:" -f $weak.Count)
                foreach ($s in @($weak)) { Write-Host $s }
            }

            $nLoad = 0
            foreach ($s in @($strong)) { if ($s -match ' LOADED ') { $nLoad++ } }
            Write-Host ("  verdict: hit={0} candidate={1} weak={2} candidate-and-loaded={3} block-name-but-Microsoft-signed={4} kdu-table-rows={5}" -f
                $hits.Count, $strong.Count, $weak.Count, $nLoad, $msDowngraded, $kduCsvCount)

            if ($blNames.Count -eq 0) {
                Write-Host '  INCOMPLETE: the blocklist yielded no names, so a zero hit count here means nothing.'
            } elseif ($strong.Count -eq 0 -and $onDisk.Count -gt 0 -and $loaded.Count -gt 0) {
                Write-Host '  clean: no blocklisted driver and no KDU provider by name, on disk or loaded.'
            }
            # Local command: return before the device handle is opened. Falling
            # through reached CreateFile and threw ERROR_FILE_NOT_FOUND whenever
            # yghvpa was not running - a read-only scan that failed because the
            # driver was stopped, which is exactly when you want to run it.
            return
        }
    }
}

# 9.608: 9.600 gave the device a RANDOM 8-character suffix at load time, and
# this constant never followed. Every command then failed with Win32 error 2
# (ERROR_FILE_NOT_FOUND) -- the client was looking for a name that no longer
# exists, and the failure looks exactly like 'the driver is not loaded'.
# Override with:  $env:YGHV_DEVICE_PATH = '\\.\YuanGuardHV_ab12cd34'
# DEF-01: explicit override -> driver-published registry value (same key as the driver) -> static fallback.
$devicePath = $null
if ($env:YGHV_DEVICE_PATH) {
    $devicePath = $env:YGHV_DEVICE_PATH
} else {
    try {
        $disc = (Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\YghvDevice' -Name 'DeviceName' -ErrorAction Stop).DeviceName
        if ($disc) { $devicePath = '\\.\' + $disc }
    } catch { }
    if (-not $devicePath) { $devicePath = '\\.\YuanGuardHV' }
}

# 9.765: ONE hex parser, defined once, visible to every command.
#
# It used to exist only INSIDE the pt arm (see the 9.717 note there). A second
# arm that needed it -- hidepage -- therefore threw CommandNotFoundException on
# every call, which reads as "the command is missing" rather than "the helper is
# out of scope". Hoisted rather than copied: two parsers that disagree about
# whether '0x' is required is exactly the class of defect this tree keeps finding.
function ConvertTo-HexVa([string]$s) {
    return [Convert]::ToUInt64(($s -replace '^0[xX]', ''), 16)
}

$handle = [YghvCtlNative]::CreateFile(
    $devicePath,
    [YghvCtlNative]::GENERIC_READ -bor [YghvCtlNative]::GENERIC_WRITE,
    [YghvCtlNative]::FILE_SHARE_READ -bor [YghvCtlNative]::FILE_SHARE_WRITE,
    [IntPtr]::Zero,
    [YghvCtlNative]::OPEN_EXISTING,
    0,
    [IntPtr]::Zero)
if ($handle -eq [IntPtr]::Zero) {
    throw ("CreateFile {0} failed, Win32 error 0x{1:X8}" -f $devicePath,
        [Runtime.InteropServices.Marshal]::GetLastWin32Error())
}
if ($handle -eq [IntPtr](-1)) {
    throw ("CreateFile {0} failed, Win32 error 0x{1:X8}" -f $devicePath,
        [Runtime.InteropServices.Marshal]::GetLastWin32Error())
}

# 9.699: transport library moved out (IOCTL call, qword split, request builders)
. "$PSScriptRoot/core.ps1"

# ===== Phase 3-5 helpers (2026-10-11) =====

# sizeof(yghv_ioctl_scan_req_t) = 4*4 + 8*3 + 64 + 64 = 168
$sizeofYghvScanReq = 168

try {
    switch ($Command.ToLower()) {
        'state' {
            $st = Read-YghvState
            Write-Host ("state: active={0} pid={1} page_count={2}" -f
                $st.active, $st.pid, $st.pageCount)
        }
        'lasthit' {
            # 9.258 (206-C3): last protection verdict hit (exact faulting gpa)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80F)) -OutputLength 8
            $hit = [BitConverter]::ToUInt64($out, 0)
            Write-Host ("lasthit: 0x{0:X}" -f $hit)
        }
        'set-target' {
            $pidVal = [uint32]::Parse($Arg1)
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x800)) `
                -InBytes ([BitConverter]::GetBytes($pidVal)) | Out-Null
            Write-Host ("set-target: pid={0} OK" -f $pidVal)
        }
        'add-page' {
            $va = [Convert]::ToUInt64($Arg1, 16)
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x801)) `
                -InBytes ([BitConverter]::GetBytes($va)) | Out-Null
            Write-Host ("add-page: va=0x{0:X} OK" -f $va)
        }
        'remove-page' {
            $va = [Convert]::ToUInt64($Arg1, 16)
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x802)) `
                -InBytes ([BitConverter]::GetBytes($va)) | Out-Null
            Write-Host ("remove-page: va=0x{0:X} OK" -f $va)
        }
        'start' {
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x803)) | Out-Null
            Write-Host 'start: OK'
        }
        'stop' {
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x804)) | Out-Null
            Write-Host 'stop: OK'
        }
        'target' {
            $t = Read-YghvTarget
            Write-Host ("target: active={0} pid={1} cr3=0x{2:X} page_count={3} hook_count={4}" -f
                $t.active, $t.pid, $t.cr3, $t.pageCount, $t.hookCount)
        }
        'list-targets' {
            $r = Read-YghvTargets
            Write-Host ("list-targets: returned={0}" -f $r.returned)
            foreach ($t in $r.targets) {
                Write-Host ("  active={0} pid={1} cr3=0x{2:X} pages={3} hooks={4}" -f
                    $t.active, $t.pid, $t.cr3, $t.pageCount, $t.hookCount)
            }
        }
        'list-pages' {
            $r = Read-YghvPages
            #
            # 9.748: total vs returned. These used to be the same number, so a
            # reply cut at 64 rows looked exactly like a table holding 64 pages.
            # Printing both makes truncation visible instead of indistinguishable.
            #
            Write-Host ("list-pages: total={0} returned={1}" -f $r.total, $r.returned)
            if ($null -ne $r.total -and $r.total -gt $r.returned) {
                Write-Host ("  NOTE: {0} page(s) exist but do not fit this reply (buffer holds {1})" -f
                    ($r.total - $r.returned), $r.returned)
            }
            foreach ($p in $r.pages) {
                Write-Host ("  gpa={0} va={1} flags={2} armed={3}" -f
                    $p.gpa, $p.targetVa, $p.flags, $p.armed)
            }
            if ($null -ne $r.mirror) {
                Write-Host ("  armed mirror: listed={0} cap={1} refused={2}" -f
                    $r.mirror.listed, $r.mirror.cap, $r.mirror.refused)
                if ($r.mirror.refused -gt 0) {
                    Write-Host ("  VERDICT: {0} arm(s) were REFUSED because the mirror was full --" -f $r.mirror.refused)
                    Write-Host "           those pages are NOT protected, and the write path will allow stores into them."
                }
            } else {
                Write-Host '  armed mirror: driver returned the old reply size (no mirror readings)'
            }
        }
        'list-hooks' {
            $r = Read-YghvHooks
            Write-Host ("list-hooks: returned={0}" -f $r.returned)
            foreach ($h in $r.hooks) {
                Write-Host ("  id={0} va={1} installed={2} patch_len={3}" -f
                    $h.hookId, $h.funcVa, $h.installed, $h.patchLen)
            }
        }
        'install-hook' {
            $hid = if ($null -eq $Arg2) { [uint32]2 } else { [uint32]::Parse($Arg2) }
            $buf = New-YghvHookInstallBuffer -NameOrVa $Arg1 -HookId $hid
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80C)) `
                -InBytes $buf | Out-Null
            Write-Host ("install-hook: id={0} target={1} OK" -f $hid, $Arg1)
        }
        'remove-hook' {
            $hid = [uint32]::Parse($Arg1)
            $buf = New-Object byte[] 8
            [BitConverter]::GetBytes($hid).CopyTo($buf, 0)
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80D)) `
                -InBytes $buf | Out-Null
            Write-Host ("remove-hook: id={0} OK" -f $hid)
        }
        'clear' {
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x809)) | Out-Null
            $st = Read-YghvState
            Write-Host ("clear: OK (active={0} pid={1} page_count={2})" -f
                $st.active, $st.pid, $st.pageCount)
        }
        'sync-stats' {
            # 9.582 (ISSUES P1-3): the sync guard's counters, which had no door.
            #
            # WHY THIS EXISTS. yghv_protect_sync_diag() has been in the driver since
            # 9.304 and IOCTL_YGHV_SET_SYNC already returns its eight qwords when the
            # input length is zero - but the client never asked, so in practice the
            # guard's behaviour was unobservable from user mode.
            #
            # The consequence showed up immediately when P1-3 was attempted: the
            # question "does the target's own write get rolled back, and how often"
            # could not be answered because nothing could read `hits`, and `hits` IS
            # the rollback count. A criterion nobody can read is not a criterion.
            #
            # WHAT THE NUMBERS MEAN (from the driver's own comment block):
            #   mode     master switch
            #   polls    poll passes completed
            #   hits     pages RESTORED - i.e. drift was found and undone
            #   ms       configured interval
            #   running  poll thread alive
            #   refused  arm attempts rejected because the table was full
            #   pages    pages currently guarded
            #   cpu_100ns cumulative poll CPU time
            #
            # `hits` is the whole story for P1-3 and it is ALSO the ambiguity: the
            # poll sees "the page changed", never who changed it. A target restoring
            # its own write and a foreign writer being blocked increment the SAME
            # counter. This command makes that limitation measurable rather than
            # merely stated.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x814)) -OutputLength 64
            $mode    = [BitConverter]::ToUInt64($out, 0)
            $polls   = [BitConverter]::ToUInt64($out, 8)
            $hits    = [BitConverter]::ToUInt64($out, 16)
            $ms      = [BitConverter]::ToUInt64($out, 24)
            $running = [BitConverter]::ToUInt64($out, 32)
            $refused = [BitConverter]::ToUInt64($out, 40)
            $pages   = [BitConverter]::ToUInt64($out, 48)
            $cpu     = [BitConverter]::ToUInt64($out, 56)

            Write-Host ("sync-stats: mode={0} running={1} interval={2}ms pages={3}" -f $mode, $running, $ms, $pages)
            Write-Host ("  polls={0}  hits(restores)={1}  refused={2}" -f $polls, $hits, $refused)
            if ($polls -gt 0) {
                Write-Host ("  cpu={0:F3} ms total, {1:F1} us/poll" -f ($cpu / 10000.0), ($cpu / 10.0 / $polls))
            }
            if ($mode -ne 0 -and $pages -eq 0) {
                Write-Host '  NOTE: the guard is on but no page is armed - hits can only stay 0.'
            }
        }
        'config' {
            if ($null -eq $Arg1) {
                $c = Read-YghvConfig
                Write-Host ("config: auto_disarm={0} deny_status=0x{1:X} sync={2} sync_ms={3}" -f
                    $c.autoDisarm, $c.denyStatus, $c.syncEnable, $c.syncMs)
            } elseif ($Arg1.ToLower() -eq 'auto-disarm') {
                $val = [uint32]::Parse($Arg2)
                if ($val -gt 1) { throw 'config: auto-disarm must be 0 or 1' }
                $cur = Read-YghvConfig
                $cfg = New-Object byte[] 16
                [BitConverter]::GetBytes($val).CopyTo($cfg, 0)
                [BitConverter]::GetBytes([uint32]$cur.denyStatus).CopyTo($cfg, 4)
                [BitConverter]::GetBytes([uint32]$cur.syncEnable).CopyTo($cfg, 8)
                [BitConverter]::GetBytes([uint32]$cur.syncMs).CopyTo($cfg, 12)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80A)) `
                    -InBytes $cfg | Out-Null
                Write-Host ("config: auto_disarm={0} OK" -f $val)
            } elseif ($Arg1.ToLower() -eq 'deny-status') {
                $val = [uint32]([Convert]::ToUInt64($Arg2, 16))
                if ($val -eq 0) { throw 'config: deny-status must be non-zero' }
                $cur = Read-YghvConfig
                $cfg = New-Object byte[] 16
                [BitConverter]::GetBytes([uint32]$cur.autoDisarm).CopyTo($cfg, 0)
                [BitConverter]::GetBytes($val).CopyTo($cfg, 4)
                [BitConverter]::GetBytes([uint32]$cur.syncEnable).CopyTo($cfg, 8)
                [BitConverter]::GetBytes([uint32]$cur.syncMs).CopyTo($cfg, 12)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80A)) `
                    -InBytes $cfg | Out-Null
                Write-Host ("config: deny_status=0x{0:X} OK" -f $val)
            } elseif ($Arg1.ToLower() -eq 'sync') {
                # 9.303: set the guard in the same call as the other options,
                # so a session can configure-then-arm without a separate
                # config-sync round trip.
                #   config sync <0|1> [interval_ms]
                $en = [uint32]::Parse($Arg2)
                if ($en -gt 1) { throw 'config: sync must be 0 or 1' }
                $cur = Read-YghvConfig
                $ms = if ($null -ne $Arg3) { [uint32]::Parse($Arg3) } else { [uint32]$cur.syncMs }
                if ($ms -lt 1) { throw 'config: sync interval must be >= 1 ms' }
                $cfg = New-Object byte[] 16
                [BitConverter]::GetBytes([uint32]$cur.autoDisarm).CopyTo($cfg, 0)
                [BitConverter]::GetBytes([uint32]$cur.denyStatus).CopyTo($cfg, 4)
                [BitConverter]::GetBytes($en).CopyTo($cfg, 8)
                [BitConverter]::GetBytes($ms).CopyTo($cfg, 12)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80A)) `
                    -InBytes $cfg | Out-Null
                $now = Read-YghvConfig
                Write-Host ("config: sync={0} sync_ms={1} OK (readback sync={2} sync_ms={3})" -f
                    $en, $ms, $now.syncEnable, $now.syncMs)
            } else {
                throw ("config: unknown option {0}" -f $Arg1)
            }
        }
        'selftest' {
            $bytes = New-Object byte[] 4096
            $gc = [Runtime.InteropServices.GCHandle]::Alloc(
                $bytes, [Runtime.InteropServices.GCHandleType]::Pinned)
            try {
                $addr = $gc.AddrOfPinnedObject().ToInt64()
                $pidVal = [YghvCtlNative]::GetCurrentProcessId()
                Write-Host ("selftest: pid={0} buf_va=0x{1:X}" -f $pidVal, $addr)
                $base = Read-YghvState
                $baseCount = $base.pageCount
                Write-Host ("selftest: baseline page_count={0}" -f $baseCount)

                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x800)) `
                    -InBytes ([BitConverter]::GetBytes([uint32]$pidVal)) | Out-Null
                Write-Host 'selftest: set-target OK'
                $targets = Read-YghvTargets
                $mySlot = $targets.targets | Where-Object { $_.pid -eq $pidVal }
                if ($null -eq $mySlot -or $mySlot.pageCount -ne 0) {
                    throw 'selftest: own target slot not registered/empty'
                }

                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x801)) `
                    -InBytes ([BitConverter]::GetBytes([uint64]$addr)) | Out-Null
                Write-Host 'selftest: add-page OK'
                $targets = Read-YghvTargets
                $mySlot = $targets.targets | Where-Object { $_.pid -eq $pidVal }
                if ($null -eq $mySlot -or $mySlot.pageCount -ne 1) {
                    throw 'selftest: add-page did not register in own slot'
                }
                $pages = Read-YghvPages
                $addrText = '0x{0:X}' -f $addr
                if (-not ($pages.pages.targetVa -contains $addrText)) {
                    throw ("selftest: list-pages mismatch (returned={0})" -f
                        $pages.returned)
                }
                Write-Host 'selftest: list-pages OK'

                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x803)) | Out-Null
                Write-Host 'selftest: start OK'

                $st = Read-YghvState
                if ($st.active -ne 1) {
                    throw ("selftest: not active after start (active={0})" -f
                        $st.active)
                }

                [Runtime.InteropServices.Marshal]::WriteInt64(
                    [IntPtr]$addr, 0x1122334455667788)
                $readback = [Runtime.InteropServices.Marshal]::ReadInt64([IntPtr]$addr)
                if ($readback -ne 0x1122334455667788) {
                    throw 'selftest: write/read mismatch on protected page'
                }
                # 9.258 (206-C3): the verdict must have recorded a hit
                $hitOut = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80F)) -OutputLength 8
                $lastHit = [BitConverter]::ToUInt64($hitOut, 0)
                if ($lastHit -eq 0) {
                    throw 'selftest: no protection hit recorded (last-hit==0)'
                }
                Write-Host 'selftest: user write/read OK (page armed in NPT)'

                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x804)) | Out-Null
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x802)) `
                    -InBytes ([BitConverter]::GetBytes([uint64]$addr)) | Out-Null

                $st = Read-YghvState
                if ($st.active -ne 0) {
                    throw ("selftest: still active after stop (active={0})" -f
                        $st.active)
                }
                $pages = Read-YghvPages
                if ($pages.pages.targetVa -contains $addrText) {
                    throw 'selftest: own page still listed after remove'
                }
                Write-Host 'selftest: PASS'
            } finally {
                $gc.Free()
            }
        }
        'selftest-abort' {
            # 9.258 (206-C3): watchdog test - arm a page then die WITHOUT any
            # cleanup (the deliberate c12 leak scenario). The driver's process
            # -exit watchdog must disarm + free the slot; a state probe right
            # after this process exits must show page_count=0 for this pid.
            $bytes = New-Object byte[] 4096
            $gc = [Runtime.InteropServices.GCHandle]::Alloc(
                $bytes, [Runtime.InteropServices.GCHandleType]::Pinned)
            try {
                $addr = $gc.AddrOfPinnedObject().ToInt64()
                $pidVal = [YghvCtlNative]::GetCurrentProcessId()
                Write-Host ("selftest-abort: pid={0} buf_va=0x{1:X}" -f
                    $pidVal, $addr)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x800)) `
                    -InBytes ([BitConverter]::GetBytes([uint32]$pidVal)) | Out-Null
                Write-Host 'selftest-abort: set-target OK'
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x801)) `
                    -InBytes ([BitConverter]::GetBytes([uint64]$addr)) | Out-Null
                Write-Host 'selftest-abort: add-page OK'
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x803)) | Out-Null
                Write-Host 'selftest-abort: start OK - dying WITHOUT cleanup'
            } finally {
                $gc.Free()
            }
            # process exits here with the page still armed; the driver's
            # watchdog does the disarm+free during teardown
        }
        'exit-test' {
            $child = Start-Process -FilePath 'cmd.exe' `
                -ArgumentList '/c ping -n 3 127.0.0.1 >nul' `
                -PassThru -WindowStyle Hidden
            try {
                $childPid = $child.Id
                Write-Host ("exit-test: child pid={0}" -f $childPid)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x800)) `
                    -InBytes ([BitConverter]::GetBytes([uint32]$childPid)) | Out-Null
                Write-Host 'exit-test: set-target OK'

                $targets = Read-YghvTargets
                $childSlot = $targets.targets | Where-Object { $_.pid -eq $childPid }
                if ($null -eq $childSlot) {
                    throw 'exit-test: child slot not registered'
                }

                $deadline = (Get-Date).AddSeconds(20)
                while ((Get-Date) -lt $deadline) {
                    $child.Refresh()
                    if ($child.HasExited) { break }
                    Start-Sleep -Milliseconds 200
                }
                if (-not $child.HasExited) {
                    throw 'exit-test: child did not exit in time'
                }

                $deadline = (Get-Date).AddSeconds(10)
                do {
                    Start-Sleep -Milliseconds 250
                    $targets = Read-YghvTargets
                    $childSlot = $targets.targets |
                        Where-Object { $_.pid -eq $childPid -and $_.cr3 -ne 0 }
                } while ($null -ne $childSlot -and
                    (Get-Date) -lt $deadline)
                $targets = Read-YghvTargets
                $childSlot = $targets.targets |
                    Where-Object { $_.pid -eq $childPid -and $_.cr3 -ne 0 }
                if ($null -ne $childSlot) {
                    throw 'exit-test: child slot auto disarm not observed'
                }
                Write-Host 'exit-test: PASS (child slot auto cleared)'
            } finally {
                if (-not $child.HasExited) {
                    Stop-Process -Id $child.Id -Force -ErrorAction SilentlyContinue
                }
                $child.Dispose()
            }
        }
        'protect-page' {
            # 206-C4: cross-process arm. The target slot must already exist
            # (set-target <pid>); the page VA is resolved in the TARGET's
            # address space by the driver (KeStackAttachProcess), so the
            # controller never needs the target's CR3 itself.
            #
            # 9.584: THAT PARAGRAPH WAS THE BUG REPORT AND NOBODY READ IT.
            #
            # 9.582 recorded this command failing with "0x490 ERROR_NOT_READY" and
            # concluded the driver "has a special restriction on mmf pages". It does
            # not. 0x490 is 1168 = ERROR_NOT_FOUND, the only NTSTATUS that maps to it
            # is STATUS_NOT_FOUND, and its one source on this path is protect.c:1099
            # -- "pid is not in the target table". The requirement was written in the
            # comment above and enforced nowhere the caller could see: a missing
            # `set-target` produced a bare hex code that named the wrong thing.
            #
            # Measured 9.584, same page / same pid:
            #   without set-target -> 0x490
            #   with    set-target -> OK
            #
            # So the failure is TRANSLATED here, in the layer that knows the
            # precondition. A caller who has not registered the target is told
            # exactly that, instead of being handed a number to look up.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'protect-page: usage: protect-page <pid> <hex_va>'
            }
            $pidVal = [uint32]::Parse($Arg1)
            # .NET Framework Convert.ToUInt64(s,16) rejects the 0x prefix
            $va = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]', ''), 16)
            $buf = New-Object byte[] 16
            [BitConverter]::GetBytes($pidVal).CopyTo($buf, 0)
            [BitConverter]::GetBytes([uint64]$va).CopyTo($buf, 8)
            try {
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x810)) `
                    -InBytes $buf | Out-Null
            }
            catch {
                # ERROR_NOT_FOUND == the target slot does not exist. Say so, and say
                # what fixes it; do not let the caller rediscover it from a hex code.
                if ("$_" -match '0x00000490') {
                    throw ("protect-page: pid {0} is not a registered target (Win32 0x490 = ERROR_NOT_FOUND). " -f $pidVal) +
                          ("Run 'set-target {0}' first, then repeat this command." -f $pidVal)
                }
                throw
            }
            Write-Host ("protect-page: pid={0} va=0x{1:X} OK" -f $pidVal, $va)
        }
        'unprotect-page' {
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'unprotect-page: usage: unprotect-page <pid> <hex_va>'
            }
            $pidVal = [uint32]::Parse($Arg1)
            $va = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]', ''), 16)
            $buf = New-Object byte[] 16
            [BitConverter]::GetBytes($pidVal).CopyTo($buf, 0)
            [BitConverter]::GetBytes([uint64]$va).CopyTo($buf, 8)
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x811)) `
                -InBytes $buf | Out-Null
            Write-Host ("unprotect-page: pid={0} va=0x{1:X} OK" -f $pidVal, $va)
        }
        'config-fake' {
            # 206-C6: shadow fake-write mode -- foreign KERNEL writes (cpl=0,
            # e.g. WriteProcessMemory) to an armed page are redirected to a
            # scratch page (writer sees success, real page untouched).
            # No arg = read diagnostics {mode, attempts, ok, last_reject}.
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x812)) -OutputLength 40
                Write-Host ("config-fake: mode={0} attempts={1} ok={2} last_reject={3} restores={4}" -f
                    [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8),
                    [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24),
                    [BitConverter]::ToUInt64($out, 32))
            } else {
                $val = [uint32]::Parse($Arg1)
                if ($val -gt 1) { throw 'config-fake: must be 0 or 1' }
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x812)) `
                    -InBytes ([BitConverter]::GetBytes($val)) | Out-Null
                Write-Host ("config-fake: {0} OK" -f $val)
            }
        }
        'config-fake-tlb' {
            # 9.297 (A'): runtime TLB-flush strategy for the fake-write path.
            # No arg = read back {mode, times_consulted}.
            # Modes: 0=legacy(TlbControl=1+INVLPGA) 1=TlbControl=2+INVLPGA
            #        2=TlbControl=2 no-INVLPGA      3=TlbControl=1+INVLPGA
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x813)) -OutputLength 16
                $names = @('legacy(TC=1+INVLPGA)', 'flushall(TC=2+INVLPGA)',
                           'flushall-noINVLPGA', 'legacy-noVmcbClean',
                           'reopen-main+TC=2')
                $m = [BitConverter]::ToUInt64($out, 0)
                $nm = if ($m -lt $names.Count) { $names[$m] } else { '?' }
                Write-Host ("config-fake-tlb: mode={0} [{1}] consulted={2}" -f
                    $m, $nm, [BitConverter]::ToUInt64($out, 8))
            } else {
                $val = [uint32]::Parse($Arg1)
                if ($val -gt 4) { throw 'config-fake-tlb: must be 0..4' }
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x813)) `
                    -InBytes ([BitConverter]::GetBytes($val)) | Out-Null
                Write-Host ("config-fake-tlb: set {0} OK" -f $val)
            }
        }
        'config-sync' {
            # 9.299 (C line): SYNC GUARD - snapshot + poll, no NPT permission
            # flip. The page stays writable so the hardware never needs to
            # invalidate a translation; a guard thread detects drift by
            # comparison and rolls the page back.
            # No arg = read {mode, polls, hits, interval_ms, running, pages}.
            # 1 arg = enable/disable; 2 args = also set the interval (ms).
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x814)) -OutputLength 64
                Write-Host ("config-sync: mode={0} polls={1} hits={2} interval_ms={3} running={4} refused={5} pages={6} tsc_cycles={7}" -f
                    [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8),
                    [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24),
                    [BitConverter]::ToUInt64($out, 32), [BitConverter]::ToUInt64($out, 40), [BitConverter]::ToUInt64($out, 48), [BitConverter]::ToUInt64($out, 56))
            } else {
                $en = [uint32]::Parse($Arg1)
                if ($en -gt 1) { throw 'config-sync: enable must be 0 or 1' }
                $ms = 50
                if ($null -ne $Arg2) { $ms = [uint32]::Parse($Arg2) }
                $cfg = New-Object byte[] 8
                [BitConverter]::GetBytes($en).CopyTo($cfg, 0)
                [BitConverter]::GetBytes($ms).CopyTo($cfg, 4)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x814)) `
                    -InBytes $cfg | Out-Null
                Write-Host ("config-sync: set enable={0} interval_ms={1} OK" -f $en, $ms)
            }
        }
        'mmf-open' {
            if ($null -eq $Arg1) { throw 'mmf-open: usage: mmf-open <path>' }
            $size = [uint32]4096
            $map = [YghvMmf]::MapFile($Arg1, $size)
            try {
                $probe = [long]0x59474856   # 'YGHV'
                [YghvMmf]::WriteVal($map.View, $probe)
                $back = [YghvMmf]::ReadVal($map.View)
                Write-Host ("mmf-open: pid={0} va=0x{1:X} probe=0x{2:X} file={3}" -f
                    [YghvCtlNative]::GetCurrentProcessId(),
                    $map.View.ToInt64(), $back, $Arg1)
            } finally {
                [YghvMmf]::UnmapFile($map)
            }
        }
        'mmf-loop' {
            # Target side: map the section, report pid + mapped VA (the
            # controller feeds both to set-target/protect-page), then write
            # the slot on a cadence so the armed page exercises the full
            # ALLOW -> reopen -> TF -> #DB -> re-arm cycle per store.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'mmf-loop: usage: mmf-loop <path> <seconds> [info_path]'
            }
            $path = $Arg1
            $secs = [int]$Arg2
            $map = [YghvMmf]::MapFile($path, [uint32]4096)
            $pidVal = [YghvCtlNative]::GetCurrentProcessId()
            $line = ("mmf-loop: pid={0} va=0x{1:X}" -f $pidVal, $map.View.ToInt64())
            Write-Host $line
            if ($null -ne $Arg3) {
                Set-Content -LiteralPath $Arg3 -Value $line -Encoding ASCII
            }
            try {
                $deadline = (Get-Date).AddSeconds($secs)
                $i = 0
                while ((Get-Date) -lt $deadline) {
                    $i++
                    $val = [long]0x00C4C40000000000 + $i
                    try {
                        [YghvMmf]::WriteVal($map.View, $val)
                        Write-Host ("mmf-loop: wrote i={0} val=0x{1:X}" -f $i, $val)
                    } catch [System.AccessViolationException] {
                        Write-Host ("mmf-loop: i={0} WRITE AVE" -f $i)
                    }
                    Start-Sleep -Milliseconds 400
                }
            } finally {
                [YghvMmf]::UnmapFile($map)
            }
            Write-Host 'mmf-loop: done'
        }
        'mmf-hold' {
            # 9.302 (A phase): a PASSIVE target - maps the section, publishes
            # pid + VA, then just sleeps. It never writes the page itself.
            # Needed because mmf-loop writes every 400ms, which makes it
            # impossible to tell "the guard rolled my write back" from "the
            # target's own next write overwrote it". With a holder that never
            # writes, a read after our write is unambiguous.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'mmf-hold: usage: mmf-hold <path> <seconds> [info_path] [size_bytes]'
            }
            $path = $Arg1
            $secs = [int]$Arg2
            # 9.305: optional mapping size, so a multi-page test can arm several
            # CONTROLLED pages instead of scan-pid's arbitrary process pages.
            # Arming those made the guard roll back live code/data - that is how
            # the 0x7E crash was reached, and it was a test-design error.
            $mapSize = if ($null -ne $Arg4) { [uint32]::Parse($Arg4) } else { [uint32]4096 }
            $map = [YghvMmf]::MapFile($path, $mapSize)
            $pidVal = [YghvCtlNative]::GetCurrentProcessId()
            # Seed a recognisable, constant pattern ONCE so the page has a
            # known baseline (the guard snapshots it at arm time).
            #
            # 9.529: COMMIT EVERY PAGE, AND COMMIT BY READING.
            #
            # MapViewOfFile reserves the range; the pages are only committed when
            # touched. The old code touched page 1 and nothing else, so a
            # multi-page hold left pages 2..N with no mapping at all - `mem-pte`
            # reported NOT MAPPED for them, which is exactly what tripped 9.511
            # (`t12_3.bin`, pages 2..N).
            #
            # A READ is used, not a write, for two reasons that both matter:
            #   1. this command's whole contract is "a target that NEVER writes" -
            #      that is what makes a read after our own write unambiguous;
            #   2. once the guard arms a page, our write is DENIED by design and
            #      .NET raises an AccessViolation. The old `catch {}` hid that,
            #      which read as "seeded" when nothing had been touched.
            #
            # Failures are REPORTED, not swallowed: a page that did not commit is
            # indistinguishable from a genuinely unmapped one at the next step,
            # and silently pretending otherwise is how 9.511 was misled.
            # 9.529: [int] ROUNDS in PowerShell - (32768+4095)/4096 = 8.9997 -> 9, one
            # page past the mapping. Ceiling of the plain quotient is exact.
            $pageCount = [int][math]::Ceiling($mapSize / 4096)
            $committed = 0
            $failed    = 0
            #
            # 9.529: SEED EVERY PAGE, because a store is the only thing that commits
            # a mapped-file page (measured - see SeedPage).
            #
            # Each page gets a value carrying its own index in the low 16 bits, so a
            # later roll-back can be attributed to a specific page. One repeated
            # constant would make "restored page N" and "restored the wrong page"
            # look the same.
            #
            # This write happens BEFORE the guard arms the page (mmf-hold runs first,
            # guard add comes after) - that ordering is what makes a store safe here.
            $seedBase = [long]0x00C4C40000000000
            for ($i = 0; $i -lt $pageCount; $i++) {
                [YghvMmf]::SeedPage($map.View, $i * 4096, ($seedBase -bor [long]$i))
                $committed++
            }
            #
            # 9.529: flush the whole range, or the tail stays uncommitted
            # (measured: 6 of 8 pages mapped without this).
            [YghvMmf]::FlushAll($map.View, $mapSize)
            $line = ("mmf-hold: pid={0} va=0x{1:X} seed=0x{2:X} size=0x{3:X} pages={4} seeded={5}" -f $pidVal, $map.View.ToInt64(), $seedBase, $mapSize, $pageCount, $committed)
            Write-Host $line
            if ($null -ne $Arg3) { Set-Content -LiteralPath $Arg3 -Value $line -Encoding ASCII }
            try {
                Start-Sleep -Seconds $secs
            } finally {
                [YghvMmf]::UnmapFile($map)
            }
            Write-Host 'mmf-hold: done'
        }
        'mem-pte' {
            # Phase 1 (2026-10-11): page-table walk probe (Engine B foundation).
            #
            # Resolves a VA through the target's CR3 by hand -
            # CR3 -> PML4 -> PDPT -> PD -> PT - reading only the table pages
            # (system pages). It does NOT read the target's memory; it proves
            # the translation works, which is what everything else builds on.
            #
            # usage:
            #   mem-pte reset                    clear walk statistics
            #   mem-pte <pid> <hex_va>           resolve one VA
            #
            # Reported: PA, page size (4K/2M/1G), depth, attribute bits, and
            # cumulative walk stats (so large-page awareness is observable).
            if ($null -eq $Arg1) {
                throw 'mem-pte: usage: mem-pte reset | mem-pte <pid> <hex_va>'
            }
            if ($Arg1 -eq 'reset') {
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x815)) -InBytes @() | Out-Null
                Write-Host 'mem-pte: stats reset'
                return
            }
            if ($null -eq $Arg2) {
                throw 'mem-pte: usage: mem-pte reset | mem-pte <pid> <hex_va>'
            }

            $tpid = [uint32]::Parse($Arg1)
            $tva  = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]', ''), 16)

            $req = New-Object byte[] 16
            [BitConverter]::GetBytes($tpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$tva).CopyTo($req, 8)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x815)) `
                                    -InBytes $req -OutputLength 128
            if ($out.Length -lt 128) { throw "mem-pte: short reply ($($out.Length) bytes)" }

            $ok        = [BitConverter]::ToUInt64($out, 0)
            $cr3       = [BitConverter]::ToUInt64($out, 8)
            $vaEcho    = [BitConverter]::ToUInt64($out, 16)
            $pa        = [BitConverter]::ToUInt64($out, 24)
            $pageBase  = [BitConverter]::ToUInt64($out, 32)
            $pageSize  = [BitConverter]::ToUInt64($out, 40)
            $kind      = [BitConverter]::ToUInt64($out, 48)
            $levels    = [BitConverter]::ToUInt64($out, 56)
            $attrs     = [BitConverter]::ToUInt64($out, 64)
            $walks     = [BitConverter]::ToUInt64($out, 72)
            $h4k       = [BitConverter]::ToUInt64($out, 80)
            $h2m       = [BitConverter]::ToUInt64($out, 88)
            $h1g       = [BitConverter]::ToUInt64($out, 96)
            $np        = [BitConverter]::ToUInt64($out, 104)
            $badcr3    = [BitConverter]::ToUInt64($out, 112)
            $treads    = [BitConverter]::ToUInt64($out, 120)

            $kindName = switch ($kind) { 1 { '4K' } 2 { '2M' } 3 { '1G' } default { 'none' } }
            $attrStr = @()
            if ($attrs -band 0x01) { $attrStr += 'P' }
            if ($attrs -band 0x02) { $attrStr += 'W' }
            if ($attrs -band 0x04) { $attrStr += 'U' }
            if ($attrs -band 0x08) { $attrStr += 'A' }
            if ($attrs -band 0x10) { $attrStr += 'D' }
            if ($attrs -band 0x20) { $attrStr += 'NX' }
            if ($attrs -band 0x40) { $attrStr += 'G' }
            if ($attrStr.Count -eq 0) { $attrStr = @('-') }

            Write-Host ("mem-pte: pid={0} va=0x{1:X} -> {2}" -f $tpid, $vaEcho,
                        $(if ($ok) { "PA=0x$('{0:X}' -f $pa)" } else { 'NOT MAPPED' }))
            #
            # 9.531: a NOT-MAPPED reply used to print the same field labels as a hit -
            # "base=0x0 size=0 kind=none depth=0 attrs=-" - which reads like a resolved
            # page whose values happen to be zero. They are not values: nothing was
            # resolved, so every one of those fields is untouched-garbage-free zero.
            #
            # Printing them anyway is the same defect this tree keeps paying for:
            # a MISS rendered in the shape of a HIT. When the walk found nothing, say
            # that and say WHY (which translation level rejected it) - the stats line
            # below already carries the level counters.
            if ($ok) {
                Write-Host ("         cr3=0x{0:X}  base=0x{1:X}  size={2}  kind={3}  depth={4}  attrs={5}" -f
                            $cr3, $pageBase, $pageSize, $kindName, $levels, ($attrStr -join ''))
            } else {
                #
                # cr3=0 is not a translation failure, it is a LOOKUP failure: the pid
                # was not found, so no table was ever walked. Saying so separately
                # keeps "not mapped" and "no such process" from reading alike.
                if ($cr3 -eq 0) {
                    Write-Host ("         no tables: pid {0} not found (cr3=0) - nothing was walked" -f $tpid)
                } else {
                    Write-Host ("         no translation: cr3=0x{0:X} walked, one level was not present" -f $cr3)
                }
            }
            Write-Host ("         stats: walks={0} 4K={1} 2M={2} 1G={3} np={4} badcr3={5} reads={6}" -f
                        $walks, $h4k, $h2m, $h1g, $np, $badcr3, $treads)
        }
        'mmf-write' {
            # Attacker side: same section, foreign CR3. One store; while the
            # page is armed this must come back BLOCKED (DENY -> injected #PF
            # -> AccessViolationException caught in TryWrite). After the
            # target dies and the watchdog disarms, the same command must
            # report LANDED. 9.284: every access is CSE-guarded and AVEs are
            # reported (never fatal) so the fake-state read behavior is fully
            # visible in the output.
            if ($null -eq $Arg1) { throw 'mmf-write: usage: mmf-write <path>' }
            $map = [YghvMmf]::MapFile($Arg1, [uint32]4096)
            try {
                $before = 0L
                $st1 = [YghvMmf]::TryRead($map.View, [ref]$before)
                Write-Host ("mmf-write: pid={0} va=0x{1:X} current={2} 0x{3:X}" -f
                    [YghvCtlNative]::GetCurrentProcessId(),
                    $map.View.ToInt64(), $st1, $before)
                try {
                    $r = [YghvMmf]::TryWrite($map.View, [long]0xDEADBEEF00000001)
                    if ($r -eq 'BLOCKED') {
                        $after = 0L
                        $st2 = [YghvMmf]::TryRead($map.View, [ref]$after)
                        Write-Host ("mmf-write: BLOCKED (post-read {0} 0x{1:X})" -f
                            $st2, $after)
                    } else {
                        Write-Host 'mmf-write: LANDED'
                    }
                } catch [System.AccessViolationException] {
                    Write-Host 'mmf-write: WRITE AVE (uncaught by TryWrite)'
                }
            } finally {
                [YghvMmf]::UnmapFile($map)
            }
        }
        'exec-page' {
            # 9.372 (C1): a guest-EXECUTABLE page, ALLOCATED rather than mapped.
            #
            # Measured twice that a file mapping is the wrong tool:
            #   CreateFileMapping(PAGE_EXECUTE_READWRITE) -> Win32 error 5
            #     (a section object has no notion of executability)
            #   VirtualProtect on a mapped view          -> Win32 error 87
            # VirtualAlloc with MEM_COMMIT|MEM_RESERVE and PAGE_EXECUTE_READWRITE
            # is the shape that already works in this file for the CPUID/RDTSC
            # stubs, and it is also exactly what mem-pte can resolve to a GPA -
            # which is the property the INT3 test needs.
            #
            # usage:
            #   exec-page hold <sec> <info_path>   allocate, write stub, publish VA, sleep
            #   exec-page run                      allocate, write stub, CALL it
            #   exec-page call <hex_va>            call an address in an existing page
            if ($null -eq $Arg1) { throw 'exec-page: hold, run or call is required' }
            $mode = "$Arg1".ToLower()
            if ($mode -eq 'call') {
                if ($null -eq $Arg2) { throw 'exec-page call: a hex va is required' }
                $va = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $r = [YghvMmf]::CallAddress($va)
                Write-Host ("exec-page: called 0x{0:X} -> {1}" -f $va, $r)
                return
            }
            $secs = 0
            $infoPath = $null
            # hold and spinhit share the same argument shape: <sec> [info_path].
            if ($mode -eq 'hold' -or $mode -eq 'spinhit') {
                if ($null -eq $Arg2) { throw ('exec-page ' + $mode + ': a duration in seconds is required') }
                $secs = [int]$Arg2
                if ($null -ne $Arg3) { $infoPath = "$Arg3" }
            } elseif ($mode -ne 'run') {
                throw 'exec-page: mode must be hold, spinhit, run or call'
            }
            $va = [YghvMmf]::AllocExecStub()
            $pidVal = [YghvCtlNative]::GetCurrentProcessId()
            $line = ("exec-page: pid={0} va=0x{1:X}" -f $pidVal, $va)
            Write-Host $line
            if ($null -ne $infoPath) { Set-Content -LiteralPath $infoPath -Value $line -Encoding ASCII }
            if ($mode -eq 'run') {
                $r = [YghvMmf]::CallAddress($va)
                Write-Host ("exec-page: returned {0}" -f $r)
            } elseif ($mode -eq 'spinhit') {
#
# 9.372 (C1): HOLD AND REPEATEDLY CALL, in the SAME process.
# 
# A VA belongs to the process that allocated it, so a controller
# calling into a holder's address from another process is calling
# a wild pointer - measured: G42 step 3 produced NO output at all
# (the child died silently), while steps 5/6 showed the patch and
# the restore had both worked. The chain was fine; the caller was
# wrong.
# 
# So the process that owns the page is also the one that fetches
# it. The controller patches the GPA; this loop keeps executing
# the same page, and any 0xCC placed underneath becomes a #BP on
# the next iteration.
# /
                $end = (Get-Date).AddSeconds($secs)
                $n = 0
                while ((Get-Date) -lt $end) {
                    $r = [YghvMmf]::CallAddress($va)
                    $n++
                    if ($r -ne 'returned 0') {
                        Write-Host ("exec-page: iteration {0} -> {1}" -f $n, $r)
                    }
                    Start-Sleep -Milliseconds 50
                }
                Write-Host ("exec-page: spinhit done, {0} calls, last={1}" -f $n, $r)
            } else {
                Start-Sleep -Seconds $secs
                Write-Host 'exec-page: done'
            }
        }
        'mmf-read' {
            # 9.366: THE GUEST'S OWN READ OF THE PAGE - the half `mmf-write`
            # never covered.
            #
            # Why a separate command: `mem-read` reads through the DRIVER
            # (Engine A/B, our image's RIP), so it cannot distinguish a page the
            # guest can see from one it cannot - both return whatever our side
            # resolves. The decoy question is about the GUEST path: a CPL=3
            # store/load from a foreign process whose page we hid. That needs a
            # read issued by a process we are not, on the same section, so the
            # fault reaches the NPF handler as a foreign access.
            #
            # Reported values, each of which means something different:
            #   OK + the seeded value   page is visible (baseline, or after del)
            #   OK + 0                  a hidden page served by the DECOY: present
            #                           and zero, not a hole
            #   AVE                     UNMAP mode: the read faulted, i.e. the
            #                           address space has a hole in it
            #
            # usage: mmf-read <path>
            if ($null -eq $Arg1) { throw 'mmf-read: usage: mmf-read <path>' }
            $map = [YghvMmf]::MapFile($Arg1, [uint32]4096)
            try {
                $v = 0L
                $st = [YghvMmf]::TryRead($map.View, [ref]$v)
                Write-Host ("mmf-read: pid={0} va=0x{1:X} state={2} value=0x{3:X}" -f
                    [YghvCtlNative]::GetCurrentProcessId(),
                    $map.View.ToInt64(), $st, $v)
            } finally {
                [YghvMmf]::UnmapFile($map)
            }
        }
        'mem-read' {
            # Phase 3 (2026-10-11): typed cross-process read, dual engine.
            # usage: mem-read <pid> <hex_va> <type> [count]
            if ($null -eq $Arg1 -or $null -eq $Arg2 -or $null -eq $Arg3) {
                throw 'mem-read: usage: mem-read <pid> <hex_va> <type> [count]'
            }
            $tpid = [uint32]::Parse($Arg1)
            $tva  = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]',''), 16)
            $tname = "$Arg3"
            $type = Get-YghvMemTypeId $tname
            if ($type -lt 0) { throw "mem-read: unknown type '$tname'" }

            $count = 1
            if ($null -ne $Arg4) { $count = [uint32]::Parse($Arg4) }
            $fixed = Get-YghvMemTypeSize $type
            $want = if ($fixed -gt 0) { $fixed * $count } else { $count }
            if ($want -le 0) { $want = 1 }

            $req = New-Object byte[] (64 + $want)
            [BitConverter]::GetBytes($tpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint32]$type).CopyTo($req, 4)
            [BitConverter]::GetBytes([uint64]$tva).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint32]$count).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint32]0).CopyTo($req, 20)   # engine auto
            [BitConverter]::GetBytes([uint32]0).CopyTo($req, 24)   # flags

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x816)) `
                                    -InBytes $req -OutputLength (64 + $want)
            $ok    = [BitConverter]::ToUInt64($out, 0)
            $eng   = [BitConverter]::ToUInt64($out, 8)
            $done  = [BitConverter]::ToUInt64($out, 16)
            $engName = switch ($eng) { 1 { 'api' } 2 { 'pte' } 3 { 'pte-selfmap' } default { '?' } }

            if (-not $ok) {
                $st = [BitConverter]::ToUInt64($out, 48)
                Write-Host ("mem-read: FAILED status=0x{0:X8}" -f $st)
                return
            }
            $payload = New-Object byte[] $done
            [Array]::Copy($out, 64, $payload, 0, $done)
            Write-Host ("mem-read: pid={0} va=0x{1:X} type={2} engine={3} bytes={4}" -f
                        $tpid, $tva, $tname, $engName, $done)
            Write-Host ("  value: " + (Format-YghvMemValue -Type $type -Bytes $payload -Count $count))
        }
        'mem-write' {
            # Phase 3: typed cross-process write, dual engine.
            # usage: mem-write <pid> <hex_va> <type> <value>
            if ($null -eq $Arg1 -or $null -eq $Arg2 -or $null -eq $Arg3 -or $null -eq $Arg4) {
                throw 'mem-write: usage: mem-write <pid> <hex_va> <type> <value>'
            }
            $tpid = [uint32]::Parse($Arg1)
            $tva  = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]',''), 16)
            $tname = "$Arg3"
            $type = Get-YghvMemTypeId $tname
            if ($type -lt 0) { throw "mem-write: unknown type '$tname'" }

            $payload = ConvertTo-YghvMemBytes -Type $type -Value "$Arg4"
            if ($payload.Length -eq 0) { throw 'mem-write: empty payload' }

            $count = if ((Get-YghvMemTypeSize $type) -gt 0) {
                        [int]($payload.Length / (Get-YghvMemTypeSize $type))
                     } else { $payload.Length }

            $req = New-Object byte[] (64 + $payload.Length)
            [BitConverter]::GetBytes($tpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint32]$type).CopyTo($req, 4)
            [BitConverter]::GetBytes([uint64]$tva).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint32]$count).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint32]0).CopyTo($req, 20)
            [BitConverter]::GetBytes([uint32]0).CopyTo($req, 24)
            $payload.CopyTo($req, 64)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x817)) `
                                    -InBytes $req -OutputLength 64
            $ok   = [BitConverter]::ToUInt64($out, 0)
            $eng  = [BitConverter]::ToUInt64($out, 8)
            $done = [BitConverter]::ToUInt64($out, 16)
            $engName = switch ($eng) { 1 { 'api' } 2 { 'pte' } 3 { 'pte-selfmap' } default { '?' } }
            if ($ok) {
                Write-Host ("mem-write: pid={0} va=0x{1:X} type={2} engine={3} bytes={4} OK" -f
                            $tpid, $tva, $tname, $engName, $done)
            } else {
                $st = [BitConverter]::ToUInt64($out, 48)
                Write-Host ("mem-write: FAILED status=0x{0:X8}" -f $st)
            }
        }
        'mem-engine' {
            # Phase 3: engine selection + diagnostics.
            # usage: mem-engine            (read)
            #        mem-engine auto|api|pte (set)
            #        mem-engine reset        (clear stats)
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x818)) -OutputLength 152
                $sel = [BitConverter]::ToUInt64($out, 0)
                $selName = switch ($sel) { 1 { 'api' } 2 { 'pte' } 3 { 'selfmap' } default { 'auto' } }
                Write-Host ("mem-engine: selection={0}" -f $selName)
                Write-Host ("  api : reads={0} writes={1} fail={2}" -f `
                    [BitConverter]::ToUInt64($out,8), [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24))
                Write-Host ("  pte : reads={0} writes={1} fail={2}" -f `
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40), [BitConverter]::ToUInt64($out,48))
                Write-Host ("  fallbacks={0}  auto: api={1} pte={2}" -f `
                    [BitConverter]::ToUInt64($out,56), [BitConverter]::ToUInt64($out,64), [BitConverter]::ToUInt64($out,72))
                Write-Host ("  pa  : reads={0} rfail={1} writes={2} wfail={3} bytes_r={4} mapfail={5}" -f `
                    [BitConverter]::ToUInt64($out,80), [BitConverter]::ToUInt64($out,88),
                    [BitConverter]::ToUInt64($out,96), [BitConverter]::ToUInt64($out,104),
                    [BitConverter]::ToUInt64($out,112), [BitConverter]::ToUInt64($out,120))
                Write-Host ("  B-wfail: irql={0} walk={1} pa={2}" -f `
                    [BitConverter]::ToUInt64($out,128), [BitConverter]::ToUInt64($out,136),
                    [BitConverter]::ToUInt64($out,144))
                return
            }
            $v = "$Arg1".ToLower()
            if ($v -eq 'reset') {
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x818)) -InBytes @() | Out-Null
                Write-Host 'mem-engine: stats reset'
                return
            }
            $sel = switch ($v) { 'auto' { 0 } 'api' { 1 } 'pte' { 2 } 'selfmap' { 3 } default { -1 } }
            if ($sel -lt 0) { throw 'mem-engine: use auto|api|pte|selfmap|reset' }
            Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x818)) `
                             -InBytes ([BitConverter]::GetBytes([uint32]$sel)) | Out-Null
            Write-Host ("mem-engine: set to $v")
        }
        'mem-bench' {
            # 9.449 (Tier 1.5): Engine A vs Engine B, same range, same pattern.
            #
            # This replaces "B should be 5-20x faster" with a stopwatch. Both
            # engines read the same bytes and match the same pattern; A pays one
            # MmCopyVirtualMemory per ADDRESS, B pays one walk per PAGE plus one
            # physical read.
            #
            # usage: mem-bench <pid> <hex_pattern> [start_hex] [end_hex] [budget]
            #
            # HOW TO READ IT
            #   reads  A's unit is an address, B's is a page. On a range with holes
            #          B's count is smaller by the number of absent pages - that IS
            #          the page-table-driven claim, in numbers.
            #   hits   printed SEPARATELY, never averaged. If A and B disagree, the
            #          disagreement is the finding; folding it into a speed number
            #          would hide the more important result.
            #   faster B ran FIRST, so A had the warmer cache. Above 1.00x means B
            #          won despite that.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'mem-bench: usage: mem-bench <pid> <hex_pattern> [start_hex] [end_hex] [budget]'
            }
            $bpid = [uint32]::Parse($Arg1)
            $toks = ("$Arg2" -split '[\s,]+') | Where-Object { $_ -ne '' }
            $patLen = $toks.Count
            if ($patLen -lt 1 -or $patLen -gt 64) { throw 'mem-bench: pattern must be 1..64 bytes' }

            $pat = New-Object byte[] 64
            $msk = New-Object byte[] 64
            for ($i = 0; $i -lt $patLen; $i++) {
                if ($toks[$i] -eq '??') { $pat[$i] = 0; $msk[$i] = 0 }
                else {
                    $pat[$i] = [Convert]::ToByte(($toks[$i] -replace '^0x',''), 16)
                    $msk[$i] = 0xFF
                }
            }

            $bstart = [uint64]0x10000
            $bend   = [uint64]0x7FFFFFFF0000
            if ($null -ne $Arg3) { $bstart = [Convert]::ToUInt64(($Arg3 -replace '^0x',''), 16) }
            if ($null -ne $Arg4) { $bend   = [Convert]::ToUInt64(($Arg4 -replace '^0x',''), 16) }
            $budget = 0
            if ($null -ne $Arg5) { $budget = [uint32]::Parse($Arg5) }

            # yghv_ioctl_bench_req_t is 160 bytes, not 152:
            #   pid(4) pat_len(4) page_budget(4) flags(4) = 16
            #   range_start(8) range_end(8)             = 32
            #   pattern[64]                             = 96
            #   mask[64]                                = 160
            # Copying mask at offset 96 into a 152-byte buffer is what threw
            # "destination array is not long enough" on the first attempt.
            $req = New-Object byte[] 160
            [BitConverter]::GetBytes($bpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint32]$patLen).CopyTo($req, 4)
            [BitConverter]::GetBytes([uint32]$budget).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint32]0).CopyTo($req, 12)
            [BitConverter]::GetBytes([uint64]$bstart).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint64]$bend).CopyTo($req, 24)
            $pat.CopyTo($req, 32)
            $msk.CopyTo($req, 96)

            # 11 qwords = 88 bytes. Asking for less produces STATUS_BUFFER_TOO_SMALL
            # (0x7A), not a truncated reply - the driver refuses rather than lies.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82B)) `
                                     -InBytes $req -OutputLength 88

            $ac  = [BitConverter]::ToUInt64($out, 0)
            $ar  = [BitConverter]::ToUInt64($out, 8)
            $ab  = [BitConverter]::ToUInt64($out, 16)
            $ah  = [BitConverter]::ToUInt64($out, 24)
            $bc  = [BitConverter]::ToUInt64($out, 32)
            $brd = [BitConverter]::ToUInt64($out, 40)
            $bb  = [BitConverter]::ToUInt64($out, 48)
            $bh  = [BitConverter]::ToUInt64($out, 56)
            $pv  = [BitConverter]::ToUInt64($out, 64)
            $sp  = [BitConverter]::ToUInt64($out, 72)
            $wcr3 = [BitConverter]::ToUInt64($out, 80)

            Write-Host ("mem-bench: pid={0} range=0x{1:X}-0x{2:X} pattern={3} byte(s)" -f $bpid, $bstart, $bend, $patLen)
            Write-Host ("  A (api) : {0} cycles, {1} reads, {2} bytes, {3} hits" -f $ac, $ar, $ab, $ah)
            Write-Host ("  B (pte) : {0} cycles, {1} reads, {2} bytes, {3} hits  (pages visited {4})" -f $bc, $brd, $bb, $bh, $pv)
            Write-Host ("  walk    : cr3=0x{0:X}" -f $wcr3)

            # 9.491: TWO BUGS IN ONE THREE-LINE BLOCK, AND BOTH CHANGED THE VERDICT.
            #
            # (a) `$brid` WAS NEVER DEFINED ANYWHERE IN THIS FILE - the variable is
            #     `$brd` (B's read count, read from out[40] above). In PowerShell an
            #     undefined variable is $null, and `$null -eq 0` is FALSE, so the
            #     second half of the INVALID test never fired. A run where B visited
            #     pages but read ZERO bytes (a walk that resolves but every page
            #     misses) printed no warning at all.
            #
            # (b) The ratio was printed BEFORE the check, so a meaningless
            #     "0.00x" appeared above a warning that called it an artefact. The
            #     reader sees the number first and the caveat second; measured
            #     consequence in this tree's own history is that the number is what
            #     gets quoted (9.463 quoted a bogus "CPU 0%" the same way).
            #
            # Fixed by computing the verdict first, printing the ratio only when it
            # means something, and naming it INVALID otherwise.
            $invalid = ($pv -eq 0 -or $brd -eq 0 -or $bc -eq 0)

            if ($invalid) {
                if ($bc -eq 0) {
                    Write-Host '  INVALID : B measured 0 cycles, so no ratio exists.'
                } elseif ($pv -eq 0) {
                    Write-Host '  INVALID : B visited 0 pages, so the ratio is an artefact,'
                    Write-Host '            NOT a speedup. Check the walk CR3 (0 = the target'
                    Write-Host '            DTB could not be read) and the range.'
                } else {
                    Write-Host ("  INVALID : B visited {0} page(s) but read 0 bytes, so the" -f $pv)
                    Write-Host '            ratio is an artefact, NOT a speedup. The walk' 
                    Write-Host '            resolved but every page missed.'
                }
            } else {
                Write-Host ("  faster  : {0:N2}x  (B ran first, so A had the warmer cache)" -f ($sp / 100.0))
            }

            if ($ar -gt 0 -and $brd -gt 0) {
                Write-Host ("  reads   : A/B = {0:N1}x more reads for A" -f ($ar / [double]$brd))
            }
            if ($ah -ne $bh) {
                Write-Host ("  WARNING : hits DISAGREE (A={0} B={1}) - a functional finding," -f $ah, $bh)
                Write-Host  '            worth more than the timing above.'
            }
            if ($ac -gt 0 -and $bc -gt 0 -and $sp -lt 100) {
                Write-Host '  NOTE    : B was not faster here. That is a result, not a failure -'
                Write-Host '            the range has too few absent pages for the walk to pay off.'
            }
        }
        'mem-scan' {
            # Phase 4 (2026-10-11): page-table driven signature scan.
            # usage: mem-scan <pid> <hex_pattern> [max_results] [writable] [exec]
            #   pattern: hex bytes, '??' = wildcard, e.g. "48 8B 05 ?? ?? ?? ??"
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'mem-scan: usage: mem-scan <pid> <hex_pattern> [max] [writable] [exec]'
            }
            $tpid = [uint32]::Parse($Arg1)
            $toks = ("$Arg2" -split '[\s,]+') | Where-Object { $_ -ne '' }
            $patLen = $toks.Count
            if ($patLen -lt 1 -or $patLen -gt 64) { throw 'mem-scan: pattern must be 1..64 bytes' }

            $pat = New-Object byte[] 64
            $msk = New-Object byte[] 64
            for ($i = 0; $i -lt $patLen; $i++) {
                $t = $toks[$i]
                if ($t -eq '??' -or $t -eq '?') { $pat[$i] = 0; $msk[$i] = 0 }
                else { $pat[$i] = [Convert]::ToByte(($t -replace '^0[xX]',''), 16); $msk[$i] = 0xFF }
            }

            $maxR = 32
            if ($null -ne $Arg3) { $maxR = [uint32]::Parse($Arg3) }
            # Flags: bit0 writable, bit1 executable, bit2 dirty-only.
            # Arg4/Arg5 take a letter set: 'w', 'x', 'd', or a combination
            # ('wx', 'd', ...). 'x' alone keeps meaning "executable only", so
            # the letters are matched explicitly instead of "anything not x".
            $flags = 0
            $f4 = if ($null -ne $Arg4) { "$Arg4".ToLower() } else { '' }
            $f5 = if ($null -ne $Arg5) { "$Arg5".ToLower() } else { '' }
            if ($f4 -match 'w') { $flags = $flags -bor 1 }
            if ($f4 -match 'x' -or $f5 -match 'x') { $flags = $flags -bor 2 }
            if ($f4 -match 'd' -or $f5 -match 'd') { $flags = $flags -bor 4 }

            # Optional explicit range: mem-scan <pid> <pat> <max> <fl> <ex> <start> <end>
            $rStart = [uint64]0
            $rEnd   = [uint64]0
            if ($null -ne $Arg6 -and "$Arg6" -ne '' -and "$Arg6" -ne 'x') { $rStart = [Convert]::ToUInt64(("$Arg6" -replace '^0[xX]',''),16) }
            if ($null -ne $Arg7 -and "$Arg7" -ne '' -and "$Arg7" -ne 'x') { $rEnd   = [Convert]::ToUInt64(("$Arg7" -replace '^0[xX]',''),16) }

            $req = New-Object byte[] $sizeofYghvScanReq
            [BitConverter]::GetBytes($tpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint32]$patLen).CopyTo($req, 4)
            [BitConverter]::GetBytes([uint32]$maxR).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint32]$flags).CopyTo($req, 12)
            [BitConverter]::GetBytes($rStart).CopyTo($req, 16)   # range_start
            [BitConverter]::GetBytes($rEnd).CopyTo($req, 24)     # range_end
            [BitConverter]::GetBytes([uint64]0).CopyTo($req, 32) # align
            [Array]::Copy($pat, 0, $req, 40, 64)
            [Array]::Copy($msk, 0, $req, 104, 64)

            $outLen = 40 + $maxR * 8
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x819)) `
                                    -InBytes $req -OutputLength $outLen
            $ok    = [BitConverter]::ToUInt64($out, 0)
            $hits  = [BitConverter]::ToUInt64($out, 8)
            $pr    = [BitConverter]::ToUInt64($out, 16)
            $psk   = [BitConverter]::ToUInt64($out, 24)
            $bs    = [BitConverter]::ToUInt64($out, 32)
            if (-not $ok) { Write-Host 'mem-scan: FAILED'; return }
            Write-Host ("mem-scan: hits={0} pages_read={1} pages_skipped={2} bytes={3}" -f $hits,$pr,$psk,$bs)
            for ($i = 0; $i -lt $hits; $i++) {
                $va = [BitConverter]::ToUInt64($out, 40 + $i*8)
                Write-Host ("  hit[{0}] va=0x{1:X}" -f $i, $va)
            }
        }
        'mem-selfmap' {
            # Phase 2b (2026-10-11): self-built physical mapping window.
            #   mem-selfmap            read diagnostics
            #   mem-selfmap init|stop|reset
            #
            # The window is one reserved VA whose leaf PTE is rewritten to
            # alias a target frame, so a later access is a plain load/store -
            # no MmCopyMemory, no per-page MDL. Requires PASSIVE_LEVEL, so it
            # is set up from here rather than from the island.
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81A)) -OutputLength 88
                $up = [BitConverter]::ToUInt64($out, 0)
                $va = [BitConverter]::ToUInt64($out, 8)
                Write-Host ("mem-selfmap: ready={0} window_va=0x{1:X}" -f $up, $va)
                Write-Host ("  inits={0} retargets={1} reads={2} writes={3} failures={4} tlb_flushes={5}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40),
                    [BitConverter]::ToUInt64($out,48), [BitConverter]::ToUInt64($out,56))
                $eng = [BitConverter]::ToUInt64($out, 64)
                $engName = switch ($eng) { 1 { 'api' } 2 { 'pte' } 3 { 'pte-selfmap' } default { 'auto' } }
                Write-Host ("  engine={0}" -f $engName)
                return
            }
            $op = switch ("$Arg1".ToLower()) {
                'init'  { 1 }  'stop' { 0 }  'reset' { 2 }
                default { -1 }
            }
            if ($op -lt 0) { throw 'mem-selfmap: use init|stop|reset' }
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81A)) `
                                    -InBytes ([BitConverter]::GetBytes([uint32]$op)) `
                                    -OutputLength 8
            Write-Host ("mem-selfmap: {0} OK" -f "$Arg1")
        }
                                        'mem-cache' {
            # Tier 4.7 (2026-10-17): cache behaviour control (NPT PWT/PCD).
            #
            # PWT/PCD live in the NPT entry, so they are set per GPA and the
            # guest sees them on every access through that entry. Modes:
            #   0 writeback (default)  1 write-through  2 uncached  3 uncacheable-strong
            #
            # HONEST: this changes the GUEST's behaviour too - uncached memory
            # is dramatically slower for the guest, and a target that measures
            # its own throughput can detect it. This is not a stealth feature.
            # "Per-observer" needs the split-view mechanism: set the mode in
            # the ALT table and register an observer (mem-view).
            # usage: mem-cache [set <gpa> <mode> | setalt <gpa> <mode> | reset <gpa>]
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x822)) -OutputLength 88
                Write-Host ("mem-cache: tracked={0} sets={1} resets={2} failures={3}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40))
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0
            switch ($v) {
                'set'     { $op = 0 }
                'setalt'  { $op = 1 }
                'reset'   { $op = 2 }
                'verify'  { $op = 3 }
                default   { throw 'mem-cache: use set|setalt|reset|verify' }
            }
            if ($null -eq $Arg2) { throw 'mem-cache: needs a hex_gpa' }
            $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
            if ($op -eq 0 -or $op -eq 1) {
                if ($null -eq $Arg3) { throw 'mem-cache set: needs a mode (0-3)' }
                $b = [uint64]::Parse($Arg3)
            }
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)
            if ($op -eq 3) {
                # 9.329: read the NPT entry back. "The call returned success"
                # is not evidence that PWT/PCD landed in the table.
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x822)) -InBytes $req -OutputLength 32
                if ([BitConverter]::ToUInt64($out,0)) {
                    Write-Host ("mem-cache verify: gpa=0x{0:X}  PWT={1}  PCD={2}  entry=0x{3:X}" -f `
                        $a, [BitConverter]::ToUInt64($out,8), [BitConverter]::ToUInt64($out,16),
                        [BitConverter]::ToUInt64($out,24))
                } else {
                    Write-Host 'mem-cache verify: entry not found'
                }
                return
            }
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x822)) -InBytes $req -OutputLength 8
            Write-Host ("mem-cache: {0} {1}" -f $v, $(if([BitConverter]::ToUInt64($out,0)){'OK'}else{'FAILED'}))
        }
        'pa-io' {
            # 9.338 (2026-10-18): direct physical-frame access.
            #
            # WHY THIS EXISTS: mem-write takes a VIRTUAL address and walks the
            # page tables. A test that wanted to touch a physical frame had no
            # entry point and handed a PHYSICAL address to mem-write instead -
            # which crashed the machine twice:
            #     0x3B  Engine A faults, the "VA" is not mapped
            #     0x1A  the memory manager then tries to make it resident
            # Rather than keep abusing an interface, this one says what it does.
            #
            # usage:
            #   pa-io read <hex_pa> [len] [off]
            #   pa-io write <hex_pa> <u64 value>
            if ($null -eq $Arg1 -or $null -eq $Arg2) { throw 'pa-io: usage: pa-io read <hex_pa> [len] [off] | pa-io write <hex_pa> <value>' }
            $v = "$Arg1".ToLower()
            $pa = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint64]$pa).CopyTo($req, 8)
            if ($v -eq 'read') {
                $len = 64; $off = 0
                if ($null -ne $Arg3) { $len = [int]::Parse($Arg3) }
                if ($null -ne $Arg4) { $off = [int]::Parse($Arg4) }
                [BitConverter]::GetBytes([uint64]$len).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64]$off).CopyTo($req, 24)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x827)) -InBytes $req -OutputLength 264
                $got = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("pa-io read: 0x{0:X} -> {1} byte(s)" -f $pa, $got)
                if ($got -gt 0) {
                    $n = [Math]::Min(32, [int]$got)
                    Write-Host ("  " + (($out[8..(8+$n-1)] | ForEach-Object { $_.ToString('X2') }) -join ' '))
                }
                return
            }
            if ($v -eq 'write') {
                if ($null -eq $Arg3) { throw 'pa-io write: usage: pa-io write <hex_pa> <value>' }
                $val = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16)
                [BitConverter]::GetBytes([uint64]1).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$val).CopyTo($req, 16)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x827)) -InBytes $req -OutputLength 8
                Write-Host ("pa-io: write 0x{0:X} <- 0x{1:X} : {2}" -f $pa, $val, $(if([BitConverter]::ToUInt64($out,0)){'OK'}else{'FAILED'}))
                return
            }
            throw 'pa-io: use read|write'
        }
        'sys-crypto' {
            # Tier 7.3 (9.342): SHA-256 self-test.
            #
            # The integrity monitor's whole claim is "this object did not
            # change". If the hash itself is silently wrong, that claim is
            # false in the worst way: it says "unchanged" forever. These are
            # the published FIPS 180-4 vectors (empty, "abc", and a 56-byte
            # multi-block case that exercises the padding-into-a-new-block
            # path), checked at runtime rather than trusted.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -OutputLength 64
            $ok = [BitConverter]::ToUInt64($out, 56)
            Write-Host ("sys-crypto: SHA-256 selftest " + $(if($ok -eq 1){'PASS (fips-180-4 vectors match)'}else{'FAIL - hashes are NOT trustworthy'}))
        }
        'sys-sentry' {
            # Tier 7.4/7.5/7.6 (2026-10-18): three sides of one subject - how
            # the hypervisor behaves when someone is looking at it or attacking.
            #
            # 7.4 WHAT A GUEST CAN MEASURE ABOUT US
            #   Time-based detection is the probe a guest can always run on
            #   itself: rdtsc around a hypervisor call, cpuidex leaf 1 /
            #   0x40000000. The cost of a VMEXIT is what leaks. This keeps a
            #   running worst case so a regression that makes us slow - and
            #   therefore loud - is visible here first.
            #   HONEST LIMIT: this measures and reports. Hiding the cost needs
            #   TSC scaling, which Tier 5 (5.1) owns and is a much larger change.
            #
            # 7.5 WHAT IS BEING TRIED ON US
            #   Every value reaching an emulation path is untrusted: MSR index,
            #   port number, CR value, VMCB field. Rejections are recorded with
            #   context instead of being silently clamped.
            #
            # 7.6 WHAT WE EXPOSE
            #   The cheapest defence is not having the feature. This lists what
            #   is currently intercepted and which IOCTLs are accepted, so "what
            #   can be attacked" is a list that can be read rather than a claim.
            #
            # usage:
            #   sys-sentry                    counters + timing
            #   sys-sentry surface            current intercept/IOCTL inventory
            #   sys-sentry reset
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -OutputLength 112
                $names = @('msr-index','io-port','cr-value','vmcb-field','ioctl-arg','guarded-page')
                $tot = [BitConverter]::ToUInt64($out,48)
                Write-Host ("sys-sentry: escapes={0}" -f $tot)
                for ($i=0; $i -lt 6; $i++) {
                    $v = [BitConverter]::ToUInt64($out, $i*8)
                    if ($v -gt 0) { Write-Host ("  {0,-14} {1}" -f $names[$i], $v) }
                }
                if ($tot -gt 0) {
                    $lk = [BitConverter]::ToUInt64($out,56)
                    Write-Host ("  last: {0} detail=0x{1:X} a=0x{2:X} b=0x{3:X}" -f `
                        $(if($lk -lt 6){$names[[int]$lk]}else{"kind=$lk"}), `
                        [BitConverter]::ToUInt64($out,64), [BitConverter]::ToUInt64($out,72),
                        [BitConverter]::ToUInt64($out,80))
                }
                $exits = [BitConverter]::ToUInt64($out,88)
                Write-Host ("  exit timing: measured={0} worst={1} cycles  avg={2}" -f `
                    $exits, [BitConverter]::ToUInt64($out,96), `
                    $(if($exits -gt 0){[Math]::Round([BitConverter]::ToUInt64($out,104) / $exits, 0)}else{0}))
                if ($exits -eq 0) {
                    Write-Host "  (no exit measurements yet - the VMEXIT path records them)"
                }
                return
            }
            $v = "$Arg1".ToLower()
            if ($v -eq 'reset') {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]2).CopyTo($req, 0)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $req -OutputLength 8
                Write-Host 'sys-sentry: counters reset'
                return
            }
            if ($v -eq 'surface') {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]1).CopyTo($req, 0)
                # 9.366: the inventory is populated from the intercept mask (9
                # entries) plus one per IOCTL code actually exercised (41). The
                # old 256-byte request could only carry 10 entries, so a full
                # inventory would have been TRUNCATED SILENTLY - the count would
                # have said 10 and the list would have looked complete.
                # 64 entries * 24 bytes + 8 header = 1544.
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $req -OutputLength 1544
                $n = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("sys-sentry surface: {0} entry(s)" -f $n)
                for ($i = 0; $i -lt $n; $i++) {
                    $o = 8 + $i*24
                    $nm = -join (0..11 | ForEach-Object { $ch = $out[$o + $_]; if ($ch -ne 0) { [char]$ch } })
                    $meta = [BitConverter]::ToUInt64($out, $o + 16)
                    $kind = if ($meta -band 1) { 'ioctl' } else { 'intercept' }
                    Write-Host ("  {0,-10} {1,-16} hits={2}" -f $kind, $nm.Trim(), ($meta -shr 8))
                }
                if ($n -eq 0) {
                    Write-Host '  (empty: no VMRUN has run on this boot, so no core has armed an intercept yet)'
                }
                return
            }
            if ($v -eq 'cpuid-view') {
                # 9.368 (A4, Tier 5.4): what CPUID tells the guest about us.
                #
                # Levels:
                #   0 honest          hypervisor bit SET, vendor string answers
                #                     (this is what the code always did)
                #   1 no-vendor-bit   bit 31 CLEARED, leaves 0x40000000+ still
                #                     answer a vendor string
                #   2 off             bit 31 cleared AND leaves answer zero,
                #                     i.e. "no hypervisor here"
                #
                # The field that cannot be faked: `altered`. A policy that is
                # set but never fires leaves it at 0 while the level still reads
                # back correctly, so the readout distinguishes "configured" from
                # "in effect".
                if ($null -eq $Arg2) {
                    $r0 = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]3).CopyTo($r0, 0)
                    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r0 -OutputLength 24
                    $lvl = [BitConverter]::ToUInt64($out, 0)
                    $sets = [BitConverter]::ToUInt64($out, 8)
                    $alt = [BitConverter]::ToUInt64($out, 16)
                    # A nested switch inside an expression is legal but the
                    # default arm's string interpolation is where this tripped
                    # the 5.1 parser. Build the name with if/elseif instead: no
                    # nested pipeline assignment, no interpolation.
                    $nm = 'unknown(' + $lvl + ')'
                    if ($lvl -eq 0) { $nm = 'honest (bit31 set, vendor answers)' }
                    elseif ($lvl -eq 1) { $nm = 'no-vendor-bit (bit31 cleared, vendor still answers)' }
                    elseif ($lvl -eq 2) { $nm = 'off (bit31 cleared, leaves answer zero)' }
                    Write-Host ("sys-sentry cpuid-view: {0}" -f $nm)
                    Write-Host ("  set {0} time(s); CPUID answers actually altered: {1}" -f $sets, $alt)
                    if ($sets -gt 0 -and $alt -eq 0 -and $lvl -ne 0) {
                        Write-Host '  NOTE: the level is not honest but nothing was altered'
                        Write-Host '        either no CPUID left 1/0x40000000+ has run since, or'
                        Write-Host '        the policy is set on a core that never exits.'
                    }
                    return
                }
                $want = [int]$Arg2
                if ($want -lt 0 -or $want -gt 2) { throw 'sys-sentry cpuid-view: level must be 0, 1 or 2' }
                $r2 = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]4).CopyTo($r2, 0)
                [BitConverter]::GetBytes([uint64]$want).CopyTo($r2, 8)
                $o2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r2 -OutputLength 8
                $ok = [BitConverter]::ToUInt64($o2, 0)
                Write-Host ("sys-sentry cpuid-view: set to {0} -> {1}" -f $want, $(if($ok){'OK'}else{'REJECTED (out of range)'}))
                return
            }
            if ($v -eq 'tsc') {
                # 9.368 (B1/B2, Tier 5.1): the guest's clock.
                #
                #   sys-sentry tsc                 read policy + counters
                #   sys-sentry tsc offset <hex>    set a constant shift
                #   sys-sentry tsc freeze 1|0      freeze / thaw
                #
                # WHAT EACH CAN DO, because they are not interchangeable:
                #   offset  hardware adds it to every RDTSC. NO exit, no cost.
                #           It hides WHEN, not HOW LONG: a measured interval is
                #           unchanged because a constant cancels in a subtraction.
                #   freeze  needs the RDTSC intercept (one exit per read) and makes
                #           every reading identical, so intervals become 0.
                if ($null -eq $Arg2) {
                    $r3 = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]5).CopyTo($r3, 0)
                    $o3 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r3 -OutputLength 136
                    $offs = [BitConverter]::ToUInt64($o3, 0)
                    $mode = [BitConverter]::ToUInt64($o3, 8)
                    $froze = [BitConverter]::ToUInt64($o3, 16)
                    $icpt = [BitConverter]::ToUInt64($o3, 24)
                    $supp = [BitConverter]::ToUInt64($o3, 32)
                    $armed = [BitConverter]::ToUInt64($o3, 40)
                    $real = [BitConverter]::ToUInt64($o3, 48)
                    $mn = 'normal'
                    if ($mode -eq 1) { $mn = 'FROZEN' }
                    Write-Host ("sys-sentry tsc: offset=0x{0:X} mode={1}" -f $offs, $mn)
                    Write-Host ("  rdtsc exits handled={0}  answers changed={1}" -f $icpt, $supp)
                    Write-Host ("  intercept bit armed={0}  real rdtsc now={1}" -f $armed, $real)
                    # 9.369: scoping fields. Without them "FROZEN" was ambiguous:
                    # it could mean the OS clock was held, which is what hung the
                    # machine, or that one address space was.
                    $scope = 0; $exp = 0; $expired = 0; $sco = 0
                    if ($o3.Length -ge 136) {
                        $scope   = [BitConverter]::ToUInt64($o3, 56)
                        $exp     = [BitConverter]::ToUInt64($o3, 64)
                        $expired = [BitConverter]::ToUInt64($o3, 72)
                        $sco     = [BitConverter]::ToUInt64($o3, 80)
                    }
                    Write-Host ("  scope cr3=0x{0:X} expires-at={1}" -f $scope, $exp)
                    $budget = 0; $budgetHits = 0
                    if ($o3.Length -ge 136) {
                        $budget     = [BitConverter]::ToUInt64($o3, 88)
                        $budgetHits = [BitConverter]::ToUInt64($o3, 96)
                    }
                    Write-Host ("  self-thawed={0}  reads let through (not in scope)={1}" -f $expired, $sco)
                    $selfdis = 0
                    if ($o3.Length -ge 136) { $selfdis = [BitConverter]::ToUInt64($o3, 104) }
                    Write-Host ("  exit budget left={0}  freezes cut short by budget={1}" -f $budget, $budgetHits)
                    Write-Host ("  cores that disarmed themselves={0}" -f $selfdis)
                    $walkFail = 0
                    if ($o3.Length -ge 136) { $walkFail = [BitConverter]::ToUInt64($o3, 112) }
                    Write-Host ("  per-core walk failures={0}" -f $walkFail)
                    $hits = 0; $misses = 0
                    if ($o3.Length -ge 136) {
                        $hits   = [BitConverter]::ToUInt64($o3, 120)
                        $misses = [BitConverter]::ToUInt64($o3, 128)
                    }
                    Write-Host ("  walk: cores reached={0} cores missed={1}" -f $hits, $misses)
                    if ($walkFail -gt 0) {
                        Write-Host '  WARNING: a per-core walk did not complete. Some cores may'
                        Write-Host '           still be armed - that is the 0x101 condition.'
                    }
                    if ($mode -eq 1 -and $scope -eq 0) {
                        Write-Host '  WARNING: frozen with NO scope - this shape is refused by'
                        Write-Host '           the setter now, so seeing it means an older driver.'
                    }
                    if ($mode -eq 1 -and $armed -eq 0) {
                        Write-Host '  WARNING: frozen but the intercept is NOT armed'
                        Write-Host '           the guest reads hardware and never asks us, so'
                        Write-Host '           the freeze will not take effect until a core re-enters'
                        Write-Host '           prepare (CPUID handshake).'
                    }
                    if ($mode -eq 0 -and $offs -eq 0 -and $armed -eq 0) {
                        Write-Host '  (nothing set: the guest reads the real clock, no exits)'
                    }
                    return
                }
                $what = "$Arg2".ToLower()
                if ($what -eq 'offset') {
                    if ($null -eq $Arg3) { throw 'sys-sentry tsc offset: a hex value is required' }
                    $ov = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16)
                    $r4 = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]6).CopyTo($r4, 0)
                    [BitConverter]::GetBytes([uint64]$ov).CopyTo($r4, 8)
                    $o4 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r4 -OutputLength 8
                    Write-Host ("sys-sentry tsc offset: set to 0x{0:X} -> {1}" -f $ov, $(if([BitConverter]::ToUInt64($o4,0)){'OK'}else{'REJECTED'}))
                    return
                }
                if ($what -eq 'freeze') {
                    # 9.369: THE SHAPE OF THIS COMMAND CHANGED BECAUSE THE OLD ONE
                    # HUNG THE MACHINE.
                    #
                    # The first freeze had no scope and no deadline: it stopped
                    # every RDTSC, including the ones Windows uses for its
                    # scheduler and timers, and the box stopped making progress
                    # with no bugcheck and no dump. Manual reboot.
                    #
                    # So freeze now REQUIRES a cr3 and a deadline, and refuses to
                    # run without them. The deadline is real milliseconds, capped
                    # at 10000, after which the driver thaws itself.
                    #
                    #   sys-sentry tsc freeze <cr3> [max_ms]
                    #   sys-sentry tsc freeze 0            thaw
                    if ($null -eq $Arg3) { throw 'sys-sentry tsc freeze: a cr3 is required, or the word thaw' }
                    $ms = 2000
                    if ($null -ne $Arg4) { $ms = [int]$Arg4 }
                    # 9.369: `thaw` is an EXPLICIT intent, not "cr3 == 0".
                    #
                    # The first version treated a cr3 of 0 as thaw. But 0 is also
                    # the value a test passes to check that a GLOBAL freeze is
                    # refused, so that check was silently answered with a thaw and
                    # the safety gate could never fire. Two intents, two tokens:
                    #   freeze thaw            -> thaw (on=0)
                    #   freeze 0x0 [ms]        -> forwarded as a freeze request, so
                    #                             the DRIVER's refusal is the answer
                    #
                    # 9.369c: and the token is checked BEFORE the hex parse. The
                    # first version parsed "$Arg3" as a number first, so the literal
                    # word `thaw` threw FormatException instead of thawing - the
                    # script's own thaw was broken by the check meant to make it
                    # explicit.
                    if ("$Arg3" -eq 'thaw') {
                        $r5 = New-Object byte[] 32
                        [BitConverter]::GetBytes([uint64]7).CopyTo($r5, 0)
                        [BitConverter]::GetBytes([uint64]0).CopyTo($r5, 8)
                        $o5 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r5 -OutputLength 8
                        Write-Host ("sys-sentry tsc freeze: THAW -> {0}" -f $(if([BitConverter]::ToUInt64($o5,0)){'OK'}else{'REJECTED'}))
                        return
                    }
                    $cr3 = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16)
                    if ($ms -lt 1)  { $ms = 1 }
                    if ($ms -gt 10000) { $ms = 10000 }
                    $r5 = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]7).CopyTo($r5, 0)
                    [BitConverter]::GetBytes([uint64]1).CopyTo($r5, 8)
                    [BitConverter]::GetBytes([uint64]$cr3).CopyTo($r5, 16)
                    [BitConverter]::GetBytes([uint64]$ms).CopyTo($r5, 24)
                    $o5 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r5 -OutputLength 8
                    $rc = [BitConverter]::ToUInt64($o5, 0)
                    if ($rc) {
                        Write-Host ("sys-sentry tsc freeze: cr3=0x{0:X} for {1}ms -> OK (self-thaws at the deadline)" -f $cr3, $ms)
                    } else {
                        Write-Host ("sys-sentry tsc freeze: cr3=0x{0:X} -> REFUSED" -f $cr3)
                        Write-Host '  A cr3 of 0 means "every address space", which stops the OS'
                        Write-Host '  clock and hung this machine once (9.369). Pass the address'
                        Write-Host '  space to hold instead.'
                    }
                    return
                }
                if ($what -eq 'probe') {
                    # 9.370c: walk every core and VALIDATE the VPD pointer, arming
                    # NOTHING. 0x3B at SvTscApplyOnCore+0x36 came from dereferencing
                    # a physical address as a pointer, so the fix gets checked by a
                    # path that touches nothing even if the pointer is still wrong.
                    $rp = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]8).CopyTo($rp, 0)
                    $op2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $rp -OutputLength 24
                    $hits   = [BitConverter]::ToUInt64($op2, 0)
                    $misses = [BitConverter]::ToUInt64($op2, 8)
                    $st     = [BitConverter]::ToUInt64($op2, 16)
                    Write-Host ("sys-sentry tsc probe: cores reached={0} missed={1} walk={2}" -f $hits, $misses, $(if($st){'completed'}else{'FAILED'}))
                    if ($hits -eq 0) {
                        Write-Host '  No core answered the VPD handshake, so no walk can'
                        Write-Host '  reach a VMCB. Arming would be a no-op (or a crash).'
                    }
                    return
                }
                throw 'sys-sentry tsc: offset takes a hex value, freeze takes 1 or 0, or probe'
            }
            throw 'sys-sentry: use surface, reset, cpuid-view, or tsc'
        }
        'sys-bp-int3' {
            # 9.372 (C1): the #BP exception intercept, opt-in.
            #
            # WHY A SWITCH AND NOT ALWAYS-ON: measured in 9.367.3, bit 3 of
            # InterceptException was never set, so `case VMEXIT_EXCEPTION_BP` has
            # never executed. Turning an exception intercept on has already cost
            # this project a bugcheck once (#GP, PatchGuard, 0xE2 - 9.244). The
            # default boot path stays exactly as the 13/13 suite verified it; a
            # test asks for the intercept, measures the chain, and turns it off.
            #
            # usage:
            #   sys-bp-int3          state
            #   sys-bp-int3 on|off
            if ($null -eq $Arg1) {
                $r0 = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]9).CopyTo($r0, 0)
                # 9.683: ask for the counters too. Reading the flag alone made the
                # probe wait for an `applied:` line only the WRITE path printed,
                # so a run with hits=14 and a flipped leaf still read FAIL.
                $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $r0 -OutputLength 32
                $v = [BitConverter]::ToUInt64($o, 0)
                Write-Host ("sys-bp-int3: intercept={0} ({1})" -f $v, $(if($v){'#BP exits are ours'}else{'default: the guest handles its own #BP'}))
                if ($v -and $v -ne 1) { Write-Host '  WARNING: reported value is not 0/1' }
                if ($o.Length -ge 32) {
                    $ra = [BitConverter]::ToUInt64($o, 16)
                    $rm = [BitConverter]::ToUInt64($o, 24)
                    $rc2 = 0
                    for ($bit = 0; $bit -lt 64; $bit++) { if (($rm -band ([uint64]1 -shl $bit)) -ne 0) { $rc2++ } }
                    Write-Host ("  applied: {0} core-flip(s), mask=0x{1:X} ({2} core(s))" -f $ra, $rm, $rc2)
                }
                return
            }
            $w = "$Arg1".ToLower()
            if ($w -ne 'on' -and $w -ne 'off') { throw 'sys-bp-int3: use on or off' }
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint64]10).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$(if($w -eq 'on'){1}else{0})).CopyTo($req, 8)
            # 9.671: 32 bytes now - out[2] flips, out[3] core mask.
            $o2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x828)) -InBytes $req -OutputLength 32
            $ok = [BitConverter]::ToUInt64($o2, 0)
            $walk = 0
            if ($o2.Length -ge 16) { $walk = [BitConverter]::ToUInt64($o2, 8) }
            $aligns = 0; $mask = 0
            if ($o2.Length -ge 32) { $aligns = [BitConverter]::ToUInt64($o2, 16); $mask = [BitConverter]::ToUInt64($o2, 24) }
            # 9.670: THE FLAG IS THE WHOLE OPERATION NOW.
            # Each core compares this flag against its own VMCB before every VMRUN
            # and fixes the difference there, in its own context (the 0x139 that
            # killed the old per-core WALK cannot arise when no other core's VMCB is
            # touched). So no reload is needed and `walk=0` no longer means "not
            # applied" - out[1] carries the flag that the cores will honour.
            if ($ok) {
                Write-Host ("sys-bp-int3: policy flag -> {0}" -f $(if($w -eq 'on'){'ON'}else{'OFF'}))
            } else {
                Write-Host ("sys-bp-int3: {0} -> REFUSED" -f $w)
            }
            Write-Host ("  every core applies it on its next VMRUN (flag now {0})" -f $walk)
            # 9.671: the flag is what was ASKED. These two are what the cores DID -
            # written on the VMRUN path that flips the bit, so they cannot be green
            # while nothing happened (which is how 9.637-9.669 hid this).
            $mset = 0
            for ($bit = 0; $bit -lt 64; $bit++) { if (($mask -band ([uint64]1 -shl $bit)) -ne 0) { $mset++ } }
            Write-Host ("  applied: {0} core-flip(s), mask=0x{1:X} ({2} core(s))" -f $aligns, $mask, $mset)
            if ($ok -and $w -eq 'on') {
                if ($aligns -eq 0) {
                    Write-Host '  mask still empty: no core has reached its VMRUN since the'
                    Write-Host '  write. That is normal within a second of the switch, and it'
                    Write-Host '  is the shape of a broken path if it stays 0 under load.'
                } else {
                    Write-Host '  N core(s) flipped their own VMCB bit - the policy is live.'
                }
            }
            if (-not $ok) {
                Write-Host '  The write was refused, so nothing changed.'
            }
        }
        'unload-trace' {
            # 9.390: the unload progress record.
            #
            # WHY THIS EXISTS: five bugchecks died on the unload path with nothing
            # observable afterwards. Two scripts wrote a file as their FIRST action
            # and the file did not appear - a user-mode write cannot survive. So the
            # driver stamps its teardown steps into a page that is never freed and
            # never hidden, and a crash dump carries the last stamp.
            #
            # Reading it here proves the mechanism works on a LIVE machine; if this
            # returns step=0, no dump would show anything either.
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint64]7).CopyTo($req, 0)
            $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x827)) -InBytes $req -OutputLength 24
            $pa   = [BitConverter]::ToUInt64($o, 0)
            $step = [BitConverter]::ToUInt32($o, 8)
            $val  = [BitConverter]::ToUInt64($o, 16)
            Write-Host ("unload-trace: page PA=0x{0:X}  last step={1}  value={2}" -f $pa, $step, $val)
            if ($step -eq 0) {
                Write-Host '  step=0 means nothing has been stamped yet: a driver that'
                Write-Host '  has only loaded never runs DriverUnload. This is expected'
                Write-Host '  before any unload attempt.'
            }
            if ($pa -eq 0) {
                Write-Host '  PA=0 means the page could not be resolved, so a dump would'
                Write-Host '  not find it either. That is a real problem for the record.'
            }
        }
        'npt-range' {
            # 9.384: the physical addresses this driver allocated for NPT tables.
            #
            # WHY THIS EXISTS: three recent bugchecks faulted on two ADJACENT pages
            # that looked like NPT tables, and the .map could not name the crashing
            # instruction (an import thunk table sits right after 0x24120, making
            # every offset in that range ambiguous). This turns "does it look like
            # NPT" into arithmetic against what was actually allocated.
            #
            # usage:
            #   npt-range            count, lowest and highest NPT page
            #   npt-range <hexpa>    is this address one of ours?
            if ($null -eq $Arg1) {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]5).CopyTo($req, 0)
                $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x827)) -InBytes $req -OutputLength 24
                $cnt = [BitConverter]::ToUInt64($o, 0)
                $lo  = [BitConverter]::ToUInt64($o, 8)
                $hi  = [BitConverter]::ToUInt64($o, 16)
                Write-Host ("npt-range: {0} page(s) allocated" -f $cnt)
                if ($cnt -gt 0) {
                    Write-Host ("  lowest  0x{0:X}" -f $lo)
                    Write-Host ("  highest 0x{0:X}" -f $hi)
                }
                return
            }
            $pa = [Convert]::ToUInt64(("$Arg1" -replace '^0[xX]',''),16)
            $req2 = New-Object byte[] 32
            [BitConverter]::GetBytes([uint64]6).CopyTo($req2, 0)
            [BitConverter]::GetBytes([uint64]$pa).CopyTo($req2, 8)
            $o2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x827)) -InBytes $req2 -OutputLength 8
            $ours = [BitConverter]::ToUInt64($o2, 0)
            Write-Host ("npt-range: 0x{0:X} -> {1}" -f $pa, $(if($ours){'IS one of our NPT pages'}else{'not an NPT page'}))
        }
        'guest-start' {
            # 9.546: what Rip the guest was actually started at, and where it was
            # found on its first #VMEXIT.
            #
            # WHY: RealGuestMode hands the guest ContextRecord->Rip, which is the output
            # of RtlCaptureContext inside SvVirtualizeProcessor. If that were true, the
            # guest would resume past that call, fall through the CPUID probe and reach
            # the early return - so early-returns would climb. It stays 0, which means
            # one of the assumptions is false, and this decides which:
            #
            #   ripSet points INSIDE yghv_pa   -> started where we think
            #   ripSet points elsewhere        -> the VMCB got a different value
            #   firstExitRip inside yghv_pa    -> it ran that code and exited from it
            #   firstExitRip outside           -> it never ran our code at all
            #
            # usage: guest-start [reset]
            $op = [uint64]0
            if ($null -ne $Arg1 -and "$Arg1".ToLower() -eq 'reset') { $op = [uint64]1 }

            $req = New-Object byte[] 8
            [BitConverter]::GetBytes([uint64]$op).CopyTo($req, 0)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x837)) `
                                    -InBytes $req -OutputLength 48

            $ripSet   = [BitConverter]::ToUInt64($out, 0)
            $rspSet   = [BitConverter]::ToUInt64($out, 8)
            $exitRip  = [BitConverter]::ToUInt64($out, 16)
            $realMode = [BitConverter]::ToUInt64($out, 24)
            $writers  = [BitConverter]::ToUInt64($out, 32)
            $exits    = [BitConverter]::ToUInt64($out, 40)

            Write-Host ("guest-start: realGuestMode={0}  writers={1}  exits={2}" -f $realMode, $writers, $exits)
            if ($ripSet -ne 0) {
                Write-Host ("  guest Rip given     = 0x{0:X}" -f $ripSet)
                Write-Host ("  guest Rsp given     = 0x{0:X}" -f $rspSet)
            } else {
                Write-Host '  no setup recorded yet.'
            }
            if ($exitRip -ne 0) {
                Write-Host ("  first #VMEXIT Rip   = 0x{0:X}" -f $exitRip)
            } else {
                Write-Host '  no exit recorded yet.'
            }
            Write-Host '  compare both against the driver base from: pa-section 0x0'
        }
        'virt-counts' {
            # 9.543: is SvVirtualizeProcessor's early-return path REACHED?
            #
            # That function already has the reference implementation's shape:
            # RtlCaptureContext, then 'if not installed -> VMRUN', then return. On the
            # second pass it exits immediately, so the C frame is unwound normally -
            # which is exactly what makes iretq safe there and unsafe when it never
            # happens.
            #
            # Stub mode   : entries climb, early-returns climb with them (every VMRUN
            #               resume re-enters the function).
            # Real guest  : entries stop climbing after startup, because a Windows
            #               thread never comes back through this function.
            #
            # Read-only. No state is changed by this command.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x836)) -OutputLength 32

            $entries    = [BitConverter]::ToUInt64($out, 0)
            $early      = [BitConverter]::ToUInt64($out, 8)
            $secondPass = [BitConverter]::ToUInt64($out, 16)
            $disagrees  = [BitConverter]::ToUInt64($out, 24)

            # 9.544 STAGE A: disagrees must stay 0 while the CPUID probe still
            # decides. A non-zero value means the explicit flag is not tracking the
            # probe, and stage B (letting the flag decide) would change behaviour.
            Write-Host ("virt-counts: entries={0}  early-returns={1}  cores-marked={2}  disagrees={3}" -f $entries, $early, $secondPass, $disagrees)
            if ($entries -eq 0) {
                Write-Host '  the function was never entered - no core has virtualized yet.'
            } elseif ($early -eq 0) {
                # 9.577: THIS MESSAGE USED TO BE A DIAGNOSIS, AND IT WAS ONLY TRUE IN
                # ONE MODE. `early-returns == 0` means "the guest is our stub", which
                # is a NORMAL and CORRECT state -- the stub never returns into
                # SvVirtualizeProcessor by construction. Printing "the C frame is never
                # unwound" made the healthy stub configuration read as a defect, and
                # it was reprinted on every stub-mode run for weeks.
                #
                # The real reading depends on which guest the build is running, and
                # this command cannot see that flag, so it now names both meanings
                # instead of asserting one.
                Write-Host '  early-returns=0 -> the guest never returned into the C frame.'
                Write-Host '  NORMAL in stub mode (YghvHvGuestStub never returns by design).'
                Write-Host '  In real-guest mode the same reading would mean the early-out never fired.'
            } else {
                Write-Host ("  ratio early/entries = {0:N3}" -f ($early / [double]$entries))
            }
        }
        'handler-cost' {
            # 9.521: how many TSC ticks ONE #VMEXIT costs inside SvHandleVmExit.
            #
            # usage: handler-cost            read the window since the last reset
            #        handler-cost reset      read, then start a new window
            #
            # WHY IT EXISTS: 9.520 measured 22,700 exits/s across twelve cores and
            # throughput 6.3x slower than unloaded. What was never measured is the
            # cost of ONE exit inside the handler - and every optimisation idea
            # depends on it. CPU utilisation cannot see inside a function.
            #
            # READ THIS BEFORE BELIEVING THE NUMBER:
            #   * the total INCLUDES the instrumentation (2 TSC reads + 1 interlocked
            #     add per exit). It is not subtracted - that correction was never
            #     measured either, and an invented correction reads as precision.
            #   * sample count is NOT exit count. The sanity gate can skip a sample,
            #     so dividing by your own exit tally mixes two denominators.
            #   * TSC ticks at a FIXED rate regardless of core P-state. This machine
            #     runs a pinned 3600 MHz, so ticks == cycles here - and the command
            #     computes the frequency from the reply rather than assuming it.
            $op = [uint64]0
            if ($null -ne $Arg1 -and "$Arg1".ToLower() -eq 'reset') { $op = [uint64]1 }

            $req = New-Object byte[] 8
            [BitConverter]::GetBytes([uint64]$op).CopyTo($req, 0)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x835)) `
                                    -InBytes $req -OutputLength 24

            $total = [BitConverter]::ToUInt64($out, 0)
            $count = [BitConverter]::ToUInt64($out, 8)
            $tsc   = [BitConverter]::ToUInt64($out, 16)

            $mode = if ($op -eq 1) { 'reset' } else { 'read' }
            Write-Host ("handler-cost: mode={0}  total={1} ticks  samples={2}" -f $mode, $total, $count)
            Write-Host ("  tsc now = {0}" -f $tsc)

            if ($count -eq 0) {
                Write-Host '  no samples yet - no #VMEXIT has completed since the last reset.'
                Write-Host '  That is a reading, not a default.'
                return
            }

            $per = $total / $count
            # ticks -> time needs the TSC frequency, which is NOT the core clock.
            # Report per-exit ticks and let the caller divide by a measured rate.
            Write-Host ("  per exit = {0:N0} ticks (this includes the instrumentation)" -f $per)
            if ($per -lt 1000) {
                Write-Host ("             = {0:N1} us at a 3.6 GHz TSC" -f ($per / 3600.0))
            } elseif ($per -lt 1000000) {
                Write-Host ("             = {0:N1} us at a 3.6 GHz TSC" -f ($per / 3600.0))
            } else {
                Write-Host ("             = {0:N2} ms at a 3.6 GHz TSC" -f ($per / 3600000.0))
            }
            $lifetime = 0.0
            if ($count -gt 0) { $lifetime = ($total / 3.6e9) }
            Write-Host ("  total CPU time inside the handler = {0:N3} s over {1:N0} exits" -f $lifetime, $count)
        }
        'exit-codes' {
            # 9.515: which exit codes are ACTUALLY firing, per code.
            #
            # `exit-mask` prints `distinct observed = 2` and never says which two
            # (control_device.c:1747 states the reason: CPUID and VMMCALL are both
            # armed by default, so the count of DISTINCT codes is 2 either way).
            # That made "the rest is CPUID" an inference. This command replaces it
            # with counters.
            #
            # Read-only. Prints only non-zero codes; the number of rows shown is
            # stated so an empty result cannot be mistaken for a command that did
            # not run.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x834)) -OutputLength 800

            $base = [BitConverter]::ToUInt64($out, 0)
            $n    = [BitConverter]::ToUInt64($out, 8)

            if ($n -eq 0) {
                Write-Host 'exit-codes: the driver returned no rows - the reply did not fit'
                return
            }

            # Names for the codes this tree handles. Anything not listed is still
            # printed (with its number) - an unlabelled code that is firing is
            # exactly the kind of thing this command exists to reveal.
            $names = @{
                0x40='CR0_READ'; 0x41='CR1_READ'; 0x42='CR2_READ'; 0x43='CR3_READ'
                0x44='CR4_READ'; 0x45='CR5_READ'; 0x46='CR6_READ'; 0x47='CR7_READ'
                0x48='CR8_READ'; 0x49='CR9_READ'; 0x4A='CR10_READ'; 0x4B='CR11_READ'
                0x4C='CR12_READ'; 0x4D='CR13_READ'; 0x4E='CR14_READ'; 0x4F='CR15_READ'
                0x50='CR0_WRITE'; 0x51='CR1_WRITE'; 0x52='CR2_WRITE'; 0x53='CR3_WRITE'
                0x54='CR4_WRITE'; 0x55='CR5_WRITE'; 0x56='CR6_WRITE'; 0x57='CR7_WRITE'
                0x58='CR8_WRITE'; 0x59='CR9_WRITE'; 0x5A='CR10_WRITE'; 0x5B='CR11_WRITE'
                0x5C='CR12_WRITE'; 0x5D='CR13_WRITE'; 0x5E='CR14_WRITE'; 0x5F='CR15_WRITE'
                0x60='DR0_READ'; 0x61='DR1_READ'; 0x62='DR2_READ'; 0x63='DR3_READ'
                0x64='DR6_READ'; 0x65='DR7_READ'; 0x66='DR8_READ'; 0x67='DR9_READ'
                0x68='DR10_READ'; 0x69='DR11_READ'; 0x6A='DR12_READ'; 0x6B='DR13_READ'
                0x6C='DR14_READ'; 0x6D='DR15_READ'; 0x6E='DR0_WRITE'; 0x6F='DR1_WRITE'
                0x70='DR2_WRITE'; 0x71='DR3_WRITE'; 0x72='DR6_WRITE'; 0x73='DR7_WRITE'
                0x74='DR8_WRITE'; 0x75='DR9_WRITE'; 0x76='DR10_WRITE'; 0x77='DR11_WRITE'
                0x78='DR12_WRITE'; 0x79='DR13_WRITE'; 0x7A='DR14_WRITE'; 0x7B='DR15_WRITE'
                0x7C='EXCP_BASE'; 0x7D='EXCP_DB'; 0x7E='EXCP_BP'; 0x7F='EXCP_UD'
                0x80='INTR'; 0x81='VMMCALL'; 0x82='VMRUN'; 0x83='VMLOAD'
                0x84='VMSAVE'; 0x85='STGI'; 0x86='CLGI'; 0x87='SKINIT'
                0x88='ICEBP'; 0x89='INVD'; 0x8A='WBINVD'; 0x8B='PAUSE'
                0x8C='HLT'; 0x8D='SHUTDOWN'
            }

            Write-Host ("exit-codes: base=0x{0:X}  rows={1}" -f $base, $n)
            $shown = 0
            $total = [uint64]0
            for ($i = 0; $i -lt [int]$n; $i++) {
                $v = [BitConverter]::ToInt64($out, 16 + $i * 8)
                $code = [uint64]$base + [uint64]$i
                if ($v -gt 0) { $total += [uint64]$v }
                if ($v -le 0) { continue }
                $nm = if ($names.ContainsKey([int]$code)) { $names[[int]$code] } else { '(unlabelled)' }
                Write-Host ("  0x{0:X2}  {1,-12} {2}" -f $code, $nm, $v)
                $shown++
            }
            Write-Host ("  summary: {0} non-zero code(s) of {1}   sum={2}" -f $shown, $n, $total)
            if ($shown -eq 0) {
                Write-Host '  NOTE: nothing has fired yet in this load. That is a reading,'
                Write-Host '        not a default - it means no exit occurred since prepare.'
            }
        }
        'exit-mask' {
            # 9.448: exit-coverage control and measurement.
            #
            # The 206 handler covers 35 exit codes. Which of them are ARMED
            # decides which can ever fire, and a case whose bit is not armed can
            # never fire - so "the case exists" and "the case works" differ by
            # exactly the counters this command reads.
            #
            # usage: exit-mask                     (read back)
            #        exit-mask quiet                 (arm HLT + PAUSE)
            #        exit-mask full                  (arm every defined bit)
            #        exit-mask set <m1hex> <m2hex>   (arm an explicit mask)
            #        exit-mask clear                 (back to the default set)
            #
            # THE MASK IS NOT LIVE: the bits are OR'd into each VMCB at prepare
            # time, so a new mask takes effect on the next load. Said out loud
            # rather than silently half-applied.
            $op = 0; $m1 = [uint64]0; $m2 = [uint64]0; $ap = [int64]-1
            # -not [string]::IsNullOrWhiteSpace, not just $null -eq: an explicit
            # empty argument (``exit-mask ''``) must read back, not fall through
            # to the "unknown option" throw.
            if (-not [string]::IsNullOrWhiteSpace("$Arg1")) {
                # Deliberately NOT a switch: the parity checker derives the
                # command list from lines shaped like `'name' {`, so a switch
                # whose cases look like commands would report those words as
                # commands of this client. if/elseif cannot be misread that way.
                $v = "$Arg1".ToLower()
                if ($v -eq 'quiet') { $op = 3 }
                elseif ($v -eq 'full') { $op = 4 }
                elseif ($v -eq 'events') { $op = 5 }
                elseif ($v -eq 'host-insn') { $op = 6 }
                elseif ($v -eq 'clear') { $op = 2 }
                elseif ($v -eq 'explicit') {
                    $op = 1
                    if ($null -eq $Arg2 -or $null -eq $Arg3) {
                        throw 'exit-mask: explicit needs <m1hex> <m2hex>'
                    }
                    $m1 = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]',''), 16)
                    $m2 = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]',''), 16)
                }
                else {
                    throw 'exit-mask: use quiet|full|clear|explicit <m1> <m2>'
                }
            }

            if ($op -ne 0) {
                $req = New-Object byte[] 16
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint32]$m1).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint32]$m2).CopyTo($req, 12)
                # 9.482: 88 BYTES, NOT 40 - the driver now replies with 11 qwords.
                #
                # YGHV_EXITMASK_OUT_QWORDS grew 5 -> 6 -> 11 as the vmmcall
                # counter and the guest-state block were added. The read-back call
                # below was updated each time; THIS call was not. Setting a mask
                # therefore asked for 40 bytes, the driver's `out_len >= 11 qwords`
                # test failed, and it returned STATUS_BUFFER_TOO_SMALL - so
                # `applied` (out[4]) was never delivered and `exit-mask quiet`
                # reported a failure it had actually performed.
                #
                # Both calls use the same size now because they hit the same
                # handler, whose reply shape does not depend on the op.
                $rr = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82A)) `
                                       -InBytes $req -OutputLength 88
                $ap = [BitConverter]::ToInt64($rr, 32)
            }

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82A)) -OutputLength 88
            $rm1 = [BitConverter]::ToUInt64($out, 0)
            $rm2 = [BitConverter]::ToUInt64($out, 8)
            $obs = [BitConverter]::ToUInt64($out, 16)
            $tot = [BitConverter]::ToUInt64($out, 24)
            if ($op -eq 0) { $ap = [BitConverter]::ToInt64($out, 32) }
            # 9.464: the stub's own instruction count - the only direct proof that
            # the guest stub is executing at all.
            $vmm = [BitConverter]::ToUInt64($out, 40)
            $grf = [BitConverter]::ToUInt64($out, 48)
            $gvi = [BitConverter]::ToUInt64($out, 56)
            $gsd = [BitConverter]::ToUInt64($out, 64)
            $gev = [BitConverter]::ToUInt64($out, 72)
            $gix = [BitConverter]::ToUInt64($out, 80)
            Write-Host ("exit-mask: extra Misc1=0x{0:X8}  Misc2=0x{1:X8}" -f $rm1, $rm2)
            if ($op -ne 0) {
                if ($ap -lt 0) {
                    Write-Host '  applied: (read-back only, nothing changed)'
                } elseif ($ap -eq 0) {
                    Write-Host '  applied: 0 live VMCBs - no core is virtualized, so this'
                    Write-Host '           mask is only staged for the next prepare.'
                } else {
                    Write-Host ("  applied: {0} live VMCB(s) NOW - no reload needed" -f $ap)
                }
            }
            Write-Host ("  distinct exit codes observed={0}  total exits={1}" -f $obs, $tot)
            Write-Host ("  vmmcall (stub ticks)={0}" -f $vmm)
            Write-Host ("  guest core#{0}: Rflags=0x{1:X}  IF={2}  VIntr=0x{3:X}  shadow={4}  EventInj=0x{5:X}" -f $gix, $grf, $(if($grf -band 0x200){1}else{0}), $gvi, $gsd, $gev)
            if ($rm1 -eq 0 -and $rm2 -eq 0) {
                Write-Host '  no extra bits armed - 25 of the 35 handled codes cannot'
                Write-Host '  fire this run. Use: exit-mask quiet (HLT+PAUSE) or full'
            }
        }
        'sys-auth' {
            # 9.371 (Tier 9.2): authenticated control commands.
            #
            # usage:
            #   sys-auth                        stats
            #   sys-auth key <hexbytes>         install a shared key
            #   sys-auth mode off|monitor|enforce
            #   sys-auth reset
            #   sys-auth sign <seq> <fn> [hexargs]
            #
            # WHAT EACH PART IS FOR
            #   key      authority that is NOT a handle. The device already checks
            #            owner process/CR3/SeDebugPrivilege; a key survives a handle
            #            being duplicated or inherited, an ACL does not.
            #   seq      monotonic; the driver refuses anything not STRICTLY greater
            #            than the last accepted. Without it a captured command
            #            replays forever and the MAC cannot tell the two apart.
            #   mode     off (default) / monitor (verify and count, but allow) /
            #            enforce (refuse). monitor exists so the key can be tested
            #            on a live machine before a wrong key locks it out.
            #   sign     the DRIVER produces the tag, so this client never
            #            re-derives the signed layout. A client that signs a
            #            different layout than the driver verifies looks exactly
            #            like a wrong key - the worst possible error message.
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -OutputLength 80
                $mode = [BitConverter]::ToUInt64($out, 0)
                $klen = [BitConverter]::ToUInt64($out, 8)
                $acc  = [BitConverter]::ToUInt64($out, 16)
                $rej  = [BitConverter]::ToUInt64($out, 24)
                $wld  = [BitConverter]::ToUInt64($out, 32)
                $bad  = [BitConverter]::ToUInt64($out, 40)
                $nt   = [BitConverter]::ToUInt64($out, 48)
                $seq  = [BitConverter]::ToUInt64($out, 56)
                $st   = [BitConverter]::ToUInt64($out, 64)
                $mn = 'off'
                if ($mode -eq 1) { $mn = 'monitor' }
                elseif ($mode -eq 2) { $mn = 'enforce' }
                Write-Host ("sys-auth: mode={0}  key={1} byte(s)" -f $mn, $klen)
                Write-Host ("  accepted={0} rejected={1} would-reject={2}" -f $acc, $rej, $wld)
                Write-Host ("  bad-seq={0} no-tag={1} last-seq={2}" -f $bad, $nt, $seq)
                Write-Host ("  HMAC self-test: " + $(if($st -eq 1){'PASS (RFC 4231 case 2)'}else{'FAIL - tags are NOT trustworthy'}))
                if ($klen -eq 0 -and $mode -ne 0) {
                    Write-Host '  WARNING: a mode is set but no key is installed. Enforce'
                    Write-Host '           with no key would refuse every command including'
                    Write-Host '           the one that turns it off, so the driver refuses'
                    Write-Host '           that combination; seeing it means something reset.'
                }
                return
            }
            $v = "$Arg1".ToLower()
            if ($v -eq 'key') {
                # 9.371b: PASSING AN EMPTY STRING DOES NOT ARRIVE AS AN EMPTY STRING.
                # 'sys-auth key ""' reaches here as $Arg2 == $null, so the clearing
                # case threw "a hex byte string is required" and a test that
                # cleared the key then tried enforce saw key=16B still installed.
                # Measured on G41 step 7: exactly that, and it read as "enforce
                # accepted with no key" - a security finding invented by a caller
                # convention.
                #
                # So clearing is an explicit token. A command that removes a key is
                # worth being explicit about anyway: it is the one that drops the
                # channel back to ACL-only.
                if ("$Arg2".ToLower() -eq 'clear') {
                    $req = New-Object byte[] 32
                    [BitConverter]::GetBytes([uint64]1).CopyTo($req, 0)
                    [BitConverter]::GetBytes([uint64]0).CopyTo($req, 8)
                    $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -InBytes $req -OutputLength 8
                    Write-Host ("sys-auth key: cleared -> {0}" -f $(if([BitConverter]::ToUInt64($o,0)){'OK'}else{'REJECTED'}))
                    return
                }
                if ($null -eq $Arg2) { throw 'sys-auth key: a hex byte string, or the word clear' }
                $hex = ("$Arg2" -replace '^0[xX]','') -replace '[^0-9A-Fa-f]',''
                if ($hex.Length % 2 -ne 0) { throw 'sys-auth key: odd number of hex digits' }
                $n = $hex.Length / 2
                if ($n -gt 64) { throw 'sys-auth key: at most 64 bytes' }
                $bytes = New-Object byte[] $n
                for ($i = 0; $i -lt $n; $i++) { $bytes[$i] = [Convert]::ToByte($hex.Substring($i*2,2),16) }
                $req = New-Object byte[] (32 + $n)
                [BitConverter]::GetBytes([uint64]1).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$n).CopyTo($req, 8)
                $bytes.CopyTo($req, 32)
                $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -InBytes $req -OutputLength 8
                Write-Host ("sys-auth key: {0} byte(s) -> {1}" -f $n, $(if([BitConverter]::ToUInt64($o,0)){'installed'}else{'REJECTED'}))
                return
            }
            if ($v -eq 'mode') {
                if ($null -eq $Arg2) { throw 'sys-auth mode: off, monitor or enforce is required' }
                $m = 0
                if ("$Arg2".ToLower() -eq 'monitor') { $m = 1 }
                elseif ("$Arg2".ToLower() -eq 'enforce') { $m = 2 }
                elseif ("$Arg2".ToLower() -ne 'off') { throw 'sys-auth mode: off, monitor or enforce only' }
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]2).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$m).CopyTo($req, 8)
                $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -InBytes $req -OutputLength 8
                Write-Host ("sys-auth mode: {0} -> {1}" -f "$Arg2", $(if([BitConverter]::ToUInt64($o,0)){'OK'}else{'REFUSED'}))
                if ([BitConverter]::ToUInt64($o,0) -eq 0 -and $m -eq 2) {
                    Write-Host '  enforce with no key installed would lock out every command,'
                    Write-Host '  including the one that turns it back off. Install a key first.'
                }
                return
            }
            if ($v -eq 'reset') {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]3).CopyTo($req, 0)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -InBytes $req -OutputLength 8 | Out-Null
                Write-Host 'sys-auth: stats reset'
                return
            }
            if ($v -eq 'sign') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'sys-auth sign: a seq and a function number are required' }
                $seq  = [uint64]::Parse($Arg2)
                $fn   = [uint64]::Parse($Arg3)
                $argsLen = 0
                $argsBytes = New-Object byte[] 0
                if ($null -ne $Arg4) {
                    $h = ("$Arg4" -replace '^0[xX]','') -replace '[^0-9A-Fa-f]',''
                    if ($h.Length % 2 -ne 0) { throw 'sys-auth sign: odd number of hex digits in args' }
                    $argsLen = $h.Length / 2
                    $argsBytes = New-Object byte[] $argsLen
                    for ($i = 0; $i -lt $argsLen; $i++) { $argsBytes[$i] = [Convert]::ToByte($h.Substring($i*2,2),16) }
                }
                $req = New-Object byte[] (32 + $argsLen)
                [BitConverter]::GetBytes([uint64]4).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$seq).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64]$argsLen).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64]$fn).CopyTo($req, 24)
                if ($argsLen -gt 0) { $argsBytes.CopyTo($req, 32) }
                $o = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x829)) -InBytes $req -OutputLength 40
                if ([BitConverter]::ToUInt64($o,0) -eq 0) { Write-Host 'sys-auth sign: FAILED'; return }
                $tag = -join (8..39 | ForEach-Object { '{0:x2}' -f $o[$_] })
                Write-Host ("sys-auth sign: seq={0} fn=0x{1:X} args={2}B -> {3}" -f $seq, $fn, $argsLen, $tag)
                return
            }
            throw 'sys-auth: use key, mode, reset or sign'
        }
        'guest-cpuid' {
            # 9.368 (A4, Tier 5.4): read CPUID the way a DETECTOR reads it.
            #
            # Driver-side __cpuidex answers from the host side of the boundary, so
            # it can never show what the policy did. This stub executes CPUID in a
            # plain user-mode process, which is intercepted for the whole guest.
            #
            # usage:
            #   guest-cpuid [leaf]           default leaf 1
            #   guest-cpuid 0x40000000       vendor + max leaf
            #
            # Reported: EAX EBX ECX EDX, plus the two bits that matter most:
            #   leaf 1 ECX bit31 = "hypervisor present"
            #   leaf 0x40000000  = vendor string, all zero when told there is none
            $leaf = 1
            if ($null -ne $Arg1) { $leaf = [int]([Convert]::ToUInt32(("$Arg1" -replace '^0[xX]',''), 16)) }
            $r = [YghvCpuid]::Query($leaf, 0)
            # The stub returns CPUID's registers as SIGNED int32, so ECX with
            # bit 31 set comes back negative. `[uint32]$negativeInt` throws
            # InvalidCast in PowerShell 5.1 -- the conversion has to go through
            # [uint32]::Parse or a mask, not a cast. Reinterpret the bits:
            #   ($r[n] -band 0xFFFFFFFFL) is wrong for a negative int32 (it stays
            #   negative), so use the .NET BitConverter round trip instead.
            function As-U32([int]$v) {
                return [BitConverter]::ToUInt32([BitConverter]::GetBytes($v), 0)
            }
            $eax = As-U32 $r[0]; $ebx = As-U32 $r[1]
            $ecx = As-U32 $r[2]; $edx = As-U32 $r[3]
            Write-Host ("guest-cpuid: leaf=0x{0:X8}  eax=0x{1:X8} ebx=0x{2:X8} ecx=0x{3:X8} edx=0x{4:X8}" -f `
                $leaf, $eax, $ebx, $ecx, $edx)
            if ($leaf -eq 1) {
                $hv = ($ecx -shr 31) -band 1
                Write-Host ("  hypervisor-present bit (ECX.31) = {0}" -f $hv)
            }
            if ($leaf -eq 0x40000000) {
                # Vendor string = EBX||ECX||EDX, 12 ASCII bytes (leaf 0x40000000).
                # Built with an explicit loop: the pipeline form
                #   -join ($vb | ForEach-Object { if ($_ -ne 0) { [char]$_ } })
                # tripped the 5.1 parser inside this switch arm, and there is no
                # reason to depend on a pipeline for twelve characters.
                $sb = New-Object System.Text.StringBuilder
                for ($bi = 0; $bi -lt 12; $bi++) {
                    $src = As-U32 $r[1 + [Math]::Floor($bi / 4)]
                    $byte = ($src -shr (8 * ($bi % 4))) -band 0xFF
                    if ($byte -ne 0) { [void]$sb.Append([char]$byte) }
                }
                $vs = $sb.ToString()
                Write-Host ("  max-leaf={0}  vendor='{1}'" -f $eax, $vs)
                if ($vs.Length -eq 0) { Write-Host '  (all zero: the guest is told no hypervisor exists here)' }
            }
        }
        'guest-rdtsc' {
            # 9.368 (B1/B2, Tier 5.1): read the clock the GUEST sees.
            #
            # usage:
            #   guest-rdtsc                 one reading
            #   guest-rdtsc interval <n>    n spaced readings + the deltas
            #
            # The interval form is the one that matters: a constant TscOffset
            # cancels out of a delta, while a freeze makes every delta zero. Those
            # are different claims and a single reading cannot tell them apart.
            $n = 1
            if ($Arg1 -eq 'interval') {
                $n = 5
                if ($null -ne $Arg2) { $n = [int]$Arg2 }
            }
            $vals = @()
            for ($i = 0; $i -lt $n; $i++) {
                $vals += [YghvTsc]::Read()
                if ($n -gt 1) { Start-Sleep -Milliseconds 20 }
            }
            if ($n -eq 1) {
                Write-Host ("guest-rdtsc: {0} (0x{1:X})" -f $vals[0], $vals[0])
            } else {
                Write-Host ("guest-rdtsc interval: {0} readings" -f $n)
                for ($i = 0; $i -lt $vals.Count; $i++) { Write-Host ("  [{0}] {1}" -f $i, $vals[$i]) }
                $zeros = 0
                for ($i = 1; $i -lt $vals.Count; $i++) {
                    $d = [Int64]($vals[$i] - $vals[$i-1])
                    if ($d -eq 0) { $zeros++ }
                    Write-Host ("  delta[{0}] = {1}" -f $i, $d)
                }
                Write-Host ("  zero deltas: {0} of {1}" -f $zeros, ($vals.Count - 1))
            }
        }
        'sys-guard' {
            # Tier 7.1/7.3 (2026-10-18): self-hiding + integrity self-check.
            #
            # THE EXPOSURE this answers: our tables are ordinary physical pages
            # below 4GB (MmAllocateContiguousMemory). The NPT identity-maps
            # physical memory for the guest, so a guest walking its own address
            # space can read AND WRITE them - an NPT entry, a breakpoint slot, a
            # frame reservation. Nothing detected it and nothing stopped it.
            #
            # Two answers, and they are complementary:
            #
            #   hide  (7.1)  remove the page's leaf entry from the guest's
            #                identity map. The guest's access raises #NPF and we
            #                deliver an access violation, so the range simply is
            #                not there. Our own code never uses the guest
            #                mapping (tables use the recorded direct VA, 9.280),
            #                so this costs us nothing.
            #                HONEST LIMIT: the address space is now
            #                discontinuous. A guest that compares its memory
            #                descriptors against what it can touch sees holes.
            #
            #   hash  (7.3)  FNV-1a over the page at arm time, re-checked on
            #                demand. Hiding is not perfect, so assume someone
            #                gets through: a changed hash names the page.
            #
            # usage:
            #   sys-guard                     diagnostics
            #   sys-guard arm                 hash the Tier-4 tables (no hide)
            #   sys-guard add <hex_pa> [hide] [hash] [tag]
            #   sys-guard del <hex_pa>
            #   sys-guard verify              re-hash everything; count changes
            #   sys-guard hidecore            hide them too (RIP-whitelist ALLOW loop)
            #   sys-guard uncovered <hex> <len>  pages with no guard entry
            #   sys-guard list
            if ($null -eq $Arg1) {
                #
                # 9.748: 88 bytes, not 64. The reply grew three qwords for the
                # guard-state registry (attempts / stored / refused). Asking for
                # the larger size is what makes the driver fill them; a reply cut
                # at 64 still works and simply has no registry readings.
                #
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -OutputLength 88
                Write-Host ("sys-guard: guarded={0} hidden={1} verified={2} changed={3}" -f `
                    [BitConverter]::ToUInt64($out,0), [BitConverter]::ToUInt64($out,8),
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24))
                Write-Host ("  probes={0}  hide_fail={1}  hash_fail={2}" -f `
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40),
                    [BitConverter]::ToUInt64($out,48))
                if ([BitConverter]::ToUInt64($out,24) -gt 0) {
                    Write-Host '  WARNING: a guarded page changed since it was armed'
                }
                #
                # 9.749: did every guard-state object actually get described?
                #
                # attempts == stored and refused == 0 is the healthy case. A gap
                # means the initializer registers more objects than the list holds,
                # and the ones past the end answer "not guard state" to the hide
                # refusal -- which is a page that could then be hidden from under
                # the guard. Before this reading existed the two numbers were one,
                # so a short list looked complete.
                #
                if ($out.Length -ge 88) {
                    $attempts = [BitConverter]::ToUInt64($out, 64)
                    $stored   = [BitConverter]::ToUInt64($out, 72)
                    $refused  = [BitConverter]::ToUInt64($out, 80)
                    Write-Host ("  state registry: attempts={0} stored={1} refused={2}" -f $attempts, $stored, $refused)
                    #
                    # 9.749: 0/0 IS NOT "ALL GOOD".
                    #
                    # The registry is built lazily -- the first question about a
                    # page's guard state triggers it. Reading the counters before
                    # that returns zeros, and the first version of this branch
                    # printed "every registered object is described" for that,
                    # which is the same category as a gate that passes because it
                    # saw nothing. Say "not initialised yet" instead, and say how
                    # to trigger it.
                    #
                    if ($attempts -eq 0 -and $stored -eq 0) {
                        Write-Host '  VERDICT: NOT INITIALISED YET -- the registry is built on first use.'
                        Write-Host '           Run "sys-guard why <hex_pa>" once, then read this again.'
                    }
                    elseif ($refused -gt 0 -or $stored -ne $attempts) {
                        Write-Host ("  VERDICT: {0} object(s) were NOT described -- their pages answer" -f ($attempts - $stored))
                        Write-Host "           "not guard state", so hide may accept them."
                    } else {
                        Write-Host "  VERDICT: every registered object is described."
                    }
                } else {
                    Write-Host "  state registry: driver returned the old 64-byte reply"
                }
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]1; $c=[uint64]1
            $tag = 'user'
            switch ($v) {
                'add'    { $op = 0 }
                'del'    { $op = 1; $b=[uint64]0; $c=[uint64]0 }
                'verify' { $op = 2 }
                'list'   { $op = 3 }
                'arm'    { $op = 4 }
                'uncovered' { $op = 5 }
                'hidecore'  { $op = 6 }
                'why'       { $op = 7 }
                # 9.581 (ISSUES P2-3b): does the `hidden` flag still match the entry?
                'consistent' { $op = 8 }
                default  { throw 'sys-guard: use arm|hidecore|add|del|verify|list|uncovered|why|consistent' }
            }
            if ($op -eq 0) {
                if ($null -eq $Arg2) { throw 'sys-guard add: usage: sys-guard add <hex_pa> [hide] [hash] [tag]' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                if ($null -ne $Arg3) { $b = [uint64]::Parse($Arg3) }
                if ($null -ne $Arg4) { $c = [uint64]::Parse($Arg4) }
                if ($null -ne $Arg5) { $tag = "$Arg5" }
            } elseif ($op -eq 1) {
                if ($null -eq $Arg2) { throw 'sys-guard del: usage: sys-guard del <hex_pa>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
            } elseif ($op -eq 5) {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'sys-guard uncovered: usage: sys-guard uncovered <hex_start> <len>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $b = [uint64]::Parse($Arg3)
            } elseif ($op -eq 7) {
                # 9.366: ask ONE page why a hide would be refused - without
                # performing one. See control_device.c case 7 for the answer's
                # layout and yghv_guard.c for why a bitmask rather than a code.
                if ($null -eq $Arg2) { throw 'sys-guard why: usage: sys-guard why <hex_pa>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $req7 = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64]7).CopyTo($req7, 0)
                [BitConverter]::GetBytes([uint64]$a).CopyTo($req7, 8)
                # 9.484: 64 BYTES, NOT 40 - the driver refuses anything smaller.
                #
                # control_device.c `case IOCTL_YGHV_GUARD` gates on
                # `out_len >= 8 * sizeof(UINT64)`, i.e. 64 bytes. This call asked
                # for 40 and read offsets 0..32, so the offsets FIT (40 >= 32+8)
                # while the driver's own gate did not - meaning it returned
                # STATUS_BUFFER_TOO_SMALL and none of those offsets were ever
                # delivered.
                #
                # A size that satisfies "what I read" but not "what the driver
                # sends" is the shape that keeps recurring here: the call looks
                # self-consistent and the feature looks broken.
                $o7 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -InBytes $req7 -OutputLength 64
                $why    = [BitConverter]::ToUInt64($o7, 0)
                $isTgt  = [BitConverter]::ToUInt64($o7, 8)
                $slot   = [BitConverter]::ToInt64($o7, 16)
                $hidF   = [BitConverter]::ToInt64($o7, 24)
                $mode   = [BitConverter]::ToInt64($o7, 32)
                $reasons = @()
                if ($why -band 0x01) { $reasons += 'span(g_guard..g_guard_count)' }
                if ($why -band 0x02) { $reasons += 'code_start' }
                if ($why -band 0x04) { $reasons += 'code_size' }
                if ($why -band 0x08) { $reasons += 'decoy_pa' }
                if ($why -band 0x10) { $reasons += 'decoy_va' }
                if ($why -band 0x20) { $reasons += 'npt manager' }
                if ($why -band 0x40) { $reasons += 'protect table' }
                Write-Host ("sys-guard why: pa=0x{0:X} page=0x{1:X}" -f $a, ($a -band 0xFFFFF000))
                Write-Host ("  guard state   : {0} (0x{1:X})" -f $(if($why){($reasons -join ' + ')}else{'no'}), $why)
                Write-Host ("  target table  : {0}" -f $(if($isTgt){'yes'}else{'no'}))
                Write-Host ("  guard slot    : {0}  hidden={1}  hide_mode={2}" -f $slot, $hidF, $mode)
                return
            }
            $req = New-Object byte[] 64
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint64]$c).CopyTo($req, 24)
            if ($op -eq 0) {
                $tb = [Text.Encoding]::ASCII.GetBytes($tag)
                $n = [Math]::Min($tb.Length, 15)
                [Array]::Copy($tb, 0, $req, 32, $n)
            }
            if ($op -eq 3) {
                # 9.460: SIZE THE BUFFER FROM THE REPORTED COUNT, NOT A GUESS.
                #
                # 256 bytes was enough for three entries (8 + 3*80 = 248) and
                # produced IndexOutOfRangeException on the fourth. Worse, the
                # first version had a DUPLICATED `for` line, so the exception
                # arrived while the header line had already printed "4 page(s)" -
                # i.e. the count and the rows disagreed and nothing said why.
                #
                # Asking for a size big enough for the header plus the maximum the
                # driver will ever return means the loop can never overrun: YGHV_GUARD_MAX
                # entries at 80 bytes. 8 + 32*80 = 2568.
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -InBytes $req -OutputLength 2600
                $n = [BitConverter]::ToUInt64($out, 0)
                $maxRows = [math]::Floor(($out.Length - 8) / 80)
                if ($n -gt $maxRows) {
                    Write-Host ("sys-guard list: driver reports {0} page(s) but only {1} fit in the reply" -f $n, $maxRows)
                    $n = $maxRows
                }
                Write-Host ("sys-guard list: {0} page(s)" -f $n)
                for ($i = 0; $i -lt $n; $i++) {
                    # 9.363: stride is 10 qwords = 80 bytes, per the C side
                    # (control_device.c case 3):
                    #   e[0]=gpa  e[1]=checks  e[2]=changes  e[3]=hidden
                    #   e[4]=hash_off|hash_len  e[5..8]=digest  e[9]=tag|armed
                    #
                    # The parser had $o = 8 + $i*48, i.e. 48-byte entries, so it read
                    # checks from +32 and changes from +16 - both wrong, and the tag
                    # from +40..47, which is inside the digest. It looked plausible
                    # only because a stale value happened to sit where it read.
                    # Measured: "pa=0x1F1952000 ... tag=lñµ}Yç" - one real entry
                    # followed by address-shaped garbage, printed with no error.
                    $o = 8 + $i*80
                    $tg = -join (0..7 | ForEach-Object {
                        $ch = $out[$o + 72 + $_]
                        if ($ch -ne 0) { [char]$ch } else { "" }
                    })
                    Write-Host ("  [{0}] pa=0x{1:X} checks={2} changes={3} hidden={4} tag={5}" -f `
                        $i, [BitConverter]::ToUInt64($out,$o),
                        [BitConverter]::ToUInt64($out,$o+8),
                        [BitConverter]::ToUInt64($out,$o+16),
                        [BitConverter]::ToUInt64($out,$o+24), $tg)
                }
                return
            }
            # 9.581: op=8 replies with TWO qwords (mismatches, examined), so the
            # request has to ask for 16 or the driver answers BUFFER_TOO_SMALL and
            # the client reads zeros - which would look exactly like "no mismatch".
            $outLen = 8
            if ($op -eq 8) { $outLen = 16 }
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -InBytes $req -OutputLength $outLen
            $rc = [BitConverter]::ToInt64($out, 0)
            switch ($op) {
                0 { if ($rc -ge 0) { Write-Host ("sys-guard: add OK slot={0}" -f $rc) }
                    else { Write-Host ("sys-guard: add FAILED rc={0}" -f $rc) } }
                1 { Write-Host ("sys-guard: del {0}" -f $(if($rc -gt 0){'OK'}else{'FAILED'})) }
                2 { Write-Host ("sys-guard: verify -> {0} page(s) changed" -f $rc) }
                4 { Write-Host ("sys-guard: armed {0} page(s)" -f $rc) }
                6 { Write-Host ("sys-guard: hid {0} page(s)" -f $rc) }
                8 {
                    $examined = [BitConverter]::ToUInt64($out, 8)
                    Write-Host ("sys-guard: consistency -> {0} mismatch(es) across {1} armed page(s)" -f $rc, $examined)
                    if ($rc -gt 0) {
                        Write-Host '  A page whose `hidden` flag disagrees with its NPT entry.'
                        Write-Host '  Cause so far: npt-remap rewrites the leaf without telling the guard.'
                        Write-Host '  Any "how many pages are hidden" count is unreliable until this is 0.'
                    }
                    elseif ($examined -eq 0) {
                        Write-Host '  (nothing armed - 0 mismatches here means nothing was examined)'
                    }
                }
            }
            if ($op -eq 5) {
                # 9.343 #3: pages in [start, start+len) with no guard entry.
                # Reported separately because it uses the 256-byte output form.
                $out5 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x826)) -InBytes $req -OutputLength 256
                $n5 = [BitConverter]::ToUInt64($out5, 0)
                Write-Host ("sys-guard uncovered: {0} page(s) in [0x{1:X}, +{2}) have no guard entry" -f $n5, $a, $b)
                $show = [Math]::Min($n5, 6)
                for ($i = 0; $i -lt $show; $i++) {
                    Write-Host ("  0x{0:X}" -f [BitConverter]::ToUInt64($out5, 8 + $i*8))
                }
                if ($n5 -gt $show) { Write-Host ("  ... and {0} more" -f ($n5 - $show)) }
                return
            }
        }
        'sys-health' {
            # Tier 7.2/7.7 (2026-10-18): failure isolation / graceful degradation.
            #
            # Before this existed, every abnormal condition ended in
            # KeBugCheckEx - a feature hitting an unexpected state and the
            # machine being broken looked identical, and the price was a reboot
            # each time (12 of them in one day).
            #
            # Now an unexpected condition is DEGRADED first: unknown VMEXIT is
            # recorded and skipped, an unexpected CR write is dropped, a stalled
            # watchdog is reported. A bugcheck happens only when the framework
            # says nothing safe is left.
            #
            # total    = abnormal conditions seen
            # fatal    = of those, how many could not be survived
            # degraded = 1 once anything was degraded
            if ($null -ne $Arg1 -and "$Arg1" -eq 'reset') {
                $req = New-Object byte[] 32
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x825)) -OutputLength 64 | Out-Null
                Write-Host 'sys-health: counters are per-boot; nothing to reset yet'
                return
            }
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x825)) -OutputLength 64
            $tot  = [BitConverter]::ToUInt64($out, 0)
            $deg  = [BitConverter]::ToUInt64($out, 8)
            $fat  = [BitConverter]::ToUInt64($out, 16)
            $lr   = [BitConverter]::ToUInt64($out, 24)
            $la   = [BitConverter]::ToUInt64($out, 32)
            $lb   = [BitConverter]::ToUInt64($out, 40)
            $lc   = [BitConverter]::ToUInt64($out, 48)
            $names = @('unknown-vmexit','unexpected-cr','watchdog-stall','npf-unresolved','table-full')
            $nm = if ($lr -lt 5) { $names[[int]$lr] } else { "reason=$lr" }
            Write-Host ("sys-health: degraded={0} total={1} fatal={2}" -f $deg, $tot, $fat)
            if ($tot -gt 0) {
                Write-Host ("  last: {0}  a=0x{1:X} b=0x{2:X} c=0x{3:X}" -f $nm, $la, $lb, $lc)
                Write-Host ("  survived={0}  died={1}" -f ($tot - $fat), $fat)
            } else {
                Write-Host '  no abnormal conditions recorded'
            }
        }
        'mem-frame' {
            # Tier 4.5 (2026-10-17): frame ownership takeover.
            #
            # Reserve copies a frame's content into a private nonpaged buffer
            # that ONLY we hold. The content then survives:
            #   - the owner process exiting (the frame returns to the PFN free list)
            #   - the frame being handed to a different process
            #   - the original page being reused for something else
            #
            # That is the property the host kernel cannot give you: once a
            # frame is freed, Windows may recycle it at any moment, so reading
            # it "later" is a race you lose. Our own copy makes "later" unbounded.
            #
            # NOT claimed: intercepting the free path, or serving forged
            # content to whoever gets the frame next. For the second half use
            # mem-view (Tier 4.1): register the new owner as an observer.
            #
            # usage:
            #   mem-frame                            diagnostics
            #   mem-frame reserve <hex_gpa> [len]    copy the frame, keep it
            #   mem-frame read <slot> [off] [len]    read the retained bytes
            #   mem-frame list                       what is retained
            #   mem-frame release <slot>
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x824)) -OutputLength 64
                Write-Host ("mem-frame: active={0} reserved={1} released={2} bytes={3} fail={4}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40),
                    [BitConverter]::ToUInt64($out,48))
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0
            switch ($v) {
                'reserve' { $op = 0 }
                'release' { $op = 1 }
                'read'    { $op = 2 }
                'list'    { $op = 3 }
                default   { throw 'mem-frame: use reserve|read|list|release' }
            }
            if ($op -eq 0) {
                if ($null -eq $Arg2) { throw 'mem-frame reserve: usage: mem-frame reserve <hex_gpa> [len]' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $b = 4096
                if ($null -ne $Arg3) { $b = [uint64]::Parse($Arg3) }
            } elseif ($op -eq 1) {
                if ($null -eq $Arg2) { throw 'mem-frame release: usage: mem-frame release <slot>' }
                $a = [uint64]::Parse($Arg2)
            } elseif ($op -eq 2) {
                if ($null -eq $Arg2) { throw 'mem-frame read: usage: mem-frame read <slot> [off] [len]' }
                $a = [uint64]::Parse($Arg2)
                if ($null -ne $Arg3) { $b = [uint64]::Parse($Arg3) }
            }
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)

            if ($op -eq 0 -or $op -eq 1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x824)) -InBytes $req -OutputLength 8
                $rc = [BitConverter]::ToInt64($out, 0)
                if ($op -eq 0) {
                    if ($rc -ge 0) { Write-Host ("mem-frame: reserve OK slot={0}" -f $rc) }
                    else { Write-Host 'mem-frame: reserve FAILED' }
                } else {
                    Write-Host ("mem-frame: release {0}" -f $(if($rc -gt 0){'OK'}else{'FAILED'}))
                }
                return
            }
            if ($op -eq 3) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x824)) -InBytes $req -OutputLength 264
                $n = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("mem-frame list: {0} reservation(s)" -f $n)
                for ($i = 0; $i -lt $n; $i++) {
                    $o = 8 + $i*32
                    Write-Host ("  [{0}] gpa=0x{1:X} seq={2} len={3} alive={4}" -f `
                        $i, [BitConverter]::ToUInt64($out,$o), [BitConverter]::ToUInt64($out,$o+8),
                        [BitConverter]::ToUInt64($out,$o+16), [BitConverter]::ToUInt64($out,$o+24))
                }
                return
            }
            # read
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x824)) -InBytes $req -OutputLength 4136
            $got = [BitConverter]::ToUInt64($out, 0)
            Write-Host ("mem-frame read: {0} byte(s)" -f $got)
            if ($got -gt 0) {
                $n = [Math]::Min(64, [int]$got)
                $hex = ($out[8..(8+$n-1)] | ForEach-Object { $_.ToString('X2') }) -join ' '
                Write-Host ("  {0}" -f $hex)
            }
        }
        'mem-bp' {
            # Tier 4.4 (2026-10-17): instruction-level access control, three mechanisms.
            #
            #   npf   page's NPT permission revoked. No code byte changes, no DR
            #         register touched -> invisible to the target. PAGE granularity,
            #         one VMEXIT per access.
            #   int3  0xCC written at the instruction. True instruction granularity,
            #         no per-access exit cost. The code byte REALLY changes (a target
            #         that checksums its own code sees it).
            #   dr    one of the four hardware debug registers. Exact per address,
            #         free until it fires, but only four slots.
            #
            #         9.588 (P1-1) corrected what this actually does. The old note
            #         said the guest's DR access was intercepted so it saw a shadow
            #         bank - never true: nothing writes InterceptDrRead/InterceptDrWrite
            #         and no VMEXIT_DR* case exists. What happens now is real: the
            #         address goes into a physical DRn and the Ln/RW/LEN bits go into
            #         every core's VMCB Dr7, so a guest that writes DR7 itself sees
            #         our bits, and clearing them disarms the breakpoint. Kind is
            #         honoured (r/w/x) and LEN is always one byte - see the note at
            #         yghv_bp_dr_snapshot. The guest still cannot read DR0-DR3 to
            #         find the address, because those are only visible to the host.
            #
            # usage:
            #   mem-bp                                 diagnostics (mode breakdown)
            #   mem-bp add <gpa> <rip|0> [kinds]       NPF mode (default)
            #   mem-bp int3 <gpa> <hex_va> [kinds]     INT3 mode (needs the VA's PA)
            #   mem-bp dr <hex_va> [kinds]             DR mode
            #   mem-bp del <gpa> <rip|0>               remove one
            #
            # 9.530: `add`/`del`/`int3` take a PHYSICAL address (GPA), `dr` takes a
            # VIRTUAL one. That is not an accident - NPF and INT3 operate on the page
            # the CPU translates, so they need the GPA; DR is programmed with a linear
            # address because that is what the hardware compares against.
            #
            # The gap this closes: passing a VA to `add` used to fail deep inside the
            # split path with "stage -3: could not split 2MB page", which reads like
            # a driver bug rather than "you gave the wrong kind of address". Get the
            # GPA first:
            #     mem-pte <pid> <hex_va>      -> PA column
            #   mem-bp clear [1|2|4]                   remove all / one mode
            #   mem-bp drain [max]                     drain the hit ring
            # kinds: r (read), w (write), x (execute); default w for npf, x for int3/dr
            if ($null -eq $Arg1) {
                # 9.680: 25 qwords - the last three are the #BP exit's
                # translation counters (live-walk misses, arm-time gpa, uses).
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x823)) -OutputLength 200
                Write-Host ("mem-bp: count={0}  hits={1} recorded={2} refusals={3} missed={4}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40),
                    [BitConverter]::ToUInt64($out,72))
                Write-Host ("  by mode: npf={0}  int3={1}  dr={2}" -f `
                    [BitConverter]::ToUInt64($out,48), [BitConverter]::ToUInt64($out,56),
                    [BitConverter]::ToUInt64($out,64))
                Write-Host ("  last add raw: gpa=0x{0:X} va=0x{1:X} rip=0x{2:X} kinds={3} mode={4}" -f `
                    [BitConverter]::ToUInt64($out,80), [BitConverter]::ToUInt64($out,88),
                    [BitConverter]::ToUInt64($out,96),
                    (Get-QwordLo32 ([BitConverter]::ToUInt64($out,104))),
                    (Get-QwordHi32 ([BitConverter]::ToUInt64($out,104))))
                # 9.373: leaf flips to/from the shadow frame. For INT3 mode this
                # replaces "the byte changed" as the proof the chain ran: with a
                # shadow the guest page keeps 0xCC and the original byte only
                # exists in the shadow copy.
                if ($out.Length -ge 128) {
                    Write-Host ("  shadow leaf flips={0}" -f [BitConverter]::ToUInt64($out,112))
                    # 9.669: refusals of the shadow switch, and WHY the last one
                    # refused. "leaf flips=0" alone cannot tell "the #BP arrived
                    # for a page I could not translate" from "the NPT refused the
                    # split", and those have different fixes.
                    $fsRaw = [BitConverter]::ToUInt64($out,120)
                    $fsCount = $fsRaw -band 0xFFFFFFFFL
                    $fsWhy = ($fsRaw -shr 32) -band 0xFFFFFFFFL
                    $whyText = switch ($fsWhy) {
                        1 { 'the faulting gpa was 0 - the exit CR3 could not walk the RIP' }
                        2 { 'no INT3 slot owns that page' }
                        3 { 'the slot has no shadow frame' }
                        4 { 'npt_split_2mb_to_4kb refused' }
                        5 { 'npt_map_page refused' }
                        default { 'none recorded' }
                    }
                    Write-Host ("  shadow refusals={0}  last reason={1} ({2})" -f $fsCount, $fsWhy, $whyText)
                }
                if ($out.Length -ge 152) {
                    Write-Host ("  dr7 apply: cores={0} unresolved={1} walk-failed={2}" -f [BitConverter]::ToUInt64($out,128), [BitConverter]::ToUInt64($out,136), [BitConverter]::ToUInt64($out,144))
                }
                if ($out.Length -ge 200) {
                    $miss = [BitConverter]::ToUInt64($out,176)
                    $armGpa = [BitConverter]::ToUInt64($out,184)
                    $used = [BitConverter]::ToUInt64($out,192)
                    Write-Host ("  #BP exit translation: live-walk misses={0}  served from arm gpa={1}  last arm gpa=0x{2:X}" -f $miss, $used, $armGpa)
                    if ($miss -gt 0 -and $used -eq 0) {
                        Write-Host '    VERDICT: the walk failed and there was no arm-time gpa to fall back on - those #BP were reflected.'
                    } elseif ($used -gt 0) {
                        Write-Host '    VERDICT: the walk failed but the slot remembered the page - those #BP were serviced, not reflected.'
                    }
                }
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0; $k=[uint64]0; $va=[uint64]0; $mode=[uint64]0
            $defk = 'w'
            switch ($v) {
                'add'   { $op = 0; $mode = 1 }
                'int3'  { $op = 0; $mode = 2; $defk = 'x' }
                'dr'    { $op = 0; $mode = 4; $defk = 'x' }
                'del'   { $op = 1 }
                'drain' { $op = 2 }
                'clear' { $op = 3 }
                default { throw 'mem-bp: use add|int3|dr|del|drain|clear' }
            }

            if ($op -eq 0) {
                if ($mode -eq 4) {
                    if ($null -eq $Arg2) { throw 'mem-bp dr: usage: mem-bp dr <hex_va> [kinds]' }
                    $va = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                    if ($null -ne $Arg3) { $defk = "$Arg3" }
                } elseif ($mode -eq 2) {
                    if ($null -eq $Arg3) { throw 'mem-bp int3: usage: mem-bp int3 <hex_gpa> <hex_va> [kinds]' }
                    $a  = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                    $va = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16)
                    if ($null -ne $Arg4) { $defk = "$Arg4" }
                } else {
                    if ($null -eq $Arg2) { throw 'mem-bp add: usage: mem-bp add <hex_gpa> <rip|0> [kinds]' }
                    $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                    if ($null -ne $Arg3) { $b = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16) }
                    if ($null -ne $Arg4) { $defk = "$Arg4" }
                }
                $ks = "$defk".ToLower(); $k = 0
                if ($ks -match 'r') { $k = $k -bor 1 }
                if ($ks -match 'w') { $k = $k -bor 2 }
                if ($ks -match 'x') { $k = $k -bor 4 }
                if ($k -eq 0) { $k = 2 }
                if ($mode -eq 1) { $b = $b } else { $b = $va }
            } elseif ($op -eq 1) {
                if ($null -eq $Arg2) { throw 'mem-bp del: usage: mem-bp del <hex_gpa> <rip|0>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                if ($null -ne $Arg3) { $b = [Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16) }
            } elseif ($op -eq 3) {
                if ($null -ne $Arg2) { $a = [uint64]::Parse($Arg2) }
            } elseif ($op -eq 2) {
                $a = 48
                if ($null -ne $Arg2) { $a = [uint64]::Parse($Arg2) }
            }

            if ($env:YGHV_BP_DEBUG) { Write-Host ("  DBG op=$op gpa=0x{0:X} rip=0x{1:X} kinds={2} va=0x{3:X} mode={4}" -f $a,$b,$k,$va,$mode) }
            $req = New-Object byte[] 48
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint64]$k).CopyTo($req, 24)
            [BitConverter]::GetBytes([uint64]$va).CopyTo($req, 32)
            [BitConverter]::GetBytes([uint64]$mode).CopyTo($req, 40)

            if ($op -eq 2) {
                $outLen = 8 + [int]$a * 8
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x823)) -InBytes $req -OutputLength $outLen
                $got = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("mem-bp drain: {0} qword(s)" -f $got)
                $names = @{ 1='NPF'; 2='INT3'; 4='DR' }
                for ($i = 0; $i -lt $got; $i += 6) {
                    $rip = [BitConverter]::ToUInt64($out, 8 + $i*8)
                    $gpa = [BitConverter]::ToUInt64($out, 8 + ($i+1)*8)
                    $kd  = [BitConverter]::ToUInt64($out, 8 + ($i+2)*8)
                    $cr3 = [BitConverter]::ToUInt64($out, 8 + ($i+3)*8)
                    $hva = [BitConverter]::ToUInt64($out, 8 + ($i+4)*8)
                    $seq = [BitConverter]::ToUInt64($out, 8 + ($i+5)*8)
                    $kind = $kd -band 0xFF
                    $cpl  = ($kd -shr 8) -band 0xFF
                    $md   = ($kd -shr 16) -band 0xFF
                    $ks = @(); if ($kind -band 1) { $ks += 'R' }
                    if ($kind -band 2) { $ks += 'W' }; if ($kind -band 4) { $ks += 'X' }
                    Write-Host ("  #{0} {1,-4} {2} cpl={3} rip=0x{4:X} va=0x{5:X} gpa=0x{6:X} cr3=0x{7:X}" -f `
                        $seq, $names[[int]$md], ($ks -join ''), $cpl, $rip, $hva, $gpa, $cr3)
                }
                return
            }
            $out2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x823)) -InBytes $req -OutputLength 8
            $rc = [BitConverter]::ToInt64($out2, 0)
            $stage = switch ($rc) {
                1  { 'OK' }
                -1 { 'FAILED (stage -1: wrong IRQL, must be PASSIVE)' }
                -2 { 'FAILED (stage -2: engine is not PTE - run mem-engine pte first)' }
                -3 { 'FAILED (stage -3: could not split the 2MB page to 4K - for INT3 this now happens at ARM time (9.676), because the split allocates and the #BP exit may not)' }
                -4 { 'FAILED (stage -4: could not set NPT permission)' }
                -5 { 'FAILED (stage -5: breakpoint table full)' }
                -6 { 'FAILED (stage -6: bad mode or arguments)' }
                -7 { 'FAILED (stage -7: INT3 needs a VA)' }
            -11 { 'REFUSED (stage -11: the breakpoint registry page is hidden, so registration cannot complete; arming is refused rather than leaving an armed page with no handler)' }
                -8 { 'FAILED (stage -8: no DR slot free)' }
                -13 { 'FAILED (stage -13: could not program the hardware debug registers on every core)' }
                -9 { 'FAILED (stage -9: could not patch the instruction byte)' }
                -10 { 'FAILED (stage -10: kinds is 0)' }
                0  { 'FAILED (stage 0: bad arguments)' }
                default { "FAILED (rc=$rc)" }
            }
            if ($op -eq 0) { Write-Host ("mem-bp: {0} {1}" -f $v, $stage) }
            else {
                if ($rc -gt 0) { Write-Host ("mem-bp: {0} OK ({1})" -f $v, $rc) }
                else { Write-Host ("mem-bp: {0} FAILED" -f $v) }
            }
        }
        'mem-watch' {
            # Tier 4.6 (2026-10-17): NPF watchpoints - the debug-register superset.
            #
            # x86 gives a debugger FOUR hardware breakpoints (DR0-DR3), and
            # software breakpoints need int3 (a code byte the target can see).
            # This takes the page's NPT permission away instead: any access
            # raises #NPF, the island handler records (CR3, RIP, GPA, kind,
            # CPL) into a ring, and the ring is drained here. Unlimited
            # watchpoints, no code modified, DR registers untouched.
            #
            # Granularity is per-PAGE, not per-byte: a watch reports any
            # access to the page. (x86 NPT has no finer execute fault.)
            # usage:
            #   mem-watch                      diagnostics
            #   mem-watch add <hex_gpa> <r|w|rw>
            #   mem-watch del <hex_gpa>
            #   mem-watch drain [max]      consume: the events are gone after this
            #   mem-watch snapshot [max]   non-destructive: read the same window again
            #   mem-watch reset
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x820)) -OutputLength 88
                Write-Host ("mem-watch: pages={0} hits={1} recorded={2} dropped={3} seq={4}" -f `
                    [BitConverter]::ToUInt64($out,0), [BitConverter]::ToUInt64($out,8),
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32))
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0
            switch ($v) {
                'add'   { $op = 0 }
                'del'   { $op = 1 }
                'drain' { $op = 2 }
                'reset' { $op = 3 }
                'snapshot' { $op = 4 }
                default { throw 'mem-watch: use add|del|drain|snapshot|reset' }
            }
            if ($op -eq 0) {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'mem-watch add: usage: mem-watch add <hex_gpa> <r|w|rw>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $k = "$Arg3".ToLower()
                $b = 0
                if ($k -match 'r') { $b = $b -bor 1 }
                if ($k -match 'w') { $b = $b -bor 2 }
                if ($k -match 'x') { $b = $b -bor 4 }
                if ($b -eq 0) { $b = 3 }
            } elseif ($op -eq 1) {
                if ($null -eq $Arg2) { throw 'mem-watch del: usage: mem-watch del <hex_gpa>' }
                $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
            } elseif ($op -eq 2 -or $op -eq 4) {
                $a = 32
                if ($null -ne $Arg2) { $a = [uint64]::Parse($Arg2) }
            }

            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)

            if ($op -eq 2 -or $op -eq 4) {
                # 9.368 (A3, Tier 5.6): op 4 uses the SAME layout as op 2 and one
                # parse path serves both. The difference is not in the bytes, it is
                # in out[1]:
                #   op 2 drain     -> out[1] is always 0 (a drain either got them or
                #                     the ring was empty)
                #   op 4 snapshot  -> out[1] = ring depth BEFORE the copy, so
                #                     `copied < depth` names a truncated buffer
                #                     instead of looking like an empty ring
                $outLen = 16 + [int]$a * 32
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x820)) -InBytes $req -OutputLength $outLen
                $got = [BitConverter]::ToUInt64($out, 0)
                $depth = [BitConverter]::ToUInt64($out, 8)
                if ($op -eq 4) {
                    Write-Host ("mem-watch snapshot: {0} event(s) of {1} retained (non-destructive)" -f $got, $depth)
                    if ($got -lt $depth) {
                        Write-Host ("  TRUNCATED: pass a larger max (currently {0}) to read all {1}" -f $a, $depth)
                    }
                } else {
                    Write-Host ("mem-watch drain: {0} event(s)" -f $got)
                }
                for ($i = 0; $i -lt $got; $i++) {
                    $o = 16 + $i*32
                    $cr3  = [BitConverter]::ToUInt64($out, $o)
                    $rip  = [BitConverter]::ToUInt64($out, $o+8)
                    $gpa  = [BitConverter]::ToUInt64($out, $o+16)
                    $kd   = [BitConverter]::ToUInt64($out, $o+24)
                    $kind = $kd -band 0xFF
                    $cpl  = ($kd -shr 8) -band 0xFF
                    $ks = @()
                    if ($kind -band 1) { $ks += 'R' }
                    if ($kind -band 2) { $ks += 'W' }
                    if ($kind -band 4) { $ks += 'X' }
                    Write-Host ("  [{0}] {1} cr3=0x{2:X} rip=0x{3:X} gpa=0x{4:X} cpl={5}" -f `
                        $i, ($ks -join ''), $cr3, $rip, $gpa, $cpl)
                }
                return
            }
            $out2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x820)) -InBytes $req -OutputLength 8
            Write-Host ("mem-watch: {0} {1}" -f $v, $(if([BitConverter]::ToUInt64($out2,0)){'OK'}else{'FAILED'}))
        }
        'mem-time' {
            # Tier 4.2 (2026-10-17): time-dimension control - O(1) snapshot/rollback.
            #
            # Keep several physical copies of one page and switch between them
            # by rewriting ONE NPT entry. Rollback costs a store, not a 4KB
            # copy, so a page can be reverted instantly and repeatedly.
            #
            # The host cannot express this: in the host one VA has exactly one
            # content, so "version 0 and version 1 both exist for this
            # address" is not representable. Only the translation layer can.
            # usage:
            #   mem-time                       diagnostics
            #   mem-time track <hex_gpa>
            #   mem-time untrack <hex_gpa>
            #   mem-time snapshot <hex_gpa>    capture current content as new version
            #   mem-time goto <hex_gpa> <ver>  O(1) switch to that version
            #   mem-time current <hex_gpa>
            if ($null -eq $Arg1) {
                # Zero-length input: the driver treats that as "read diagnostics".
                # (Note: the parameter is -InBytes; an unknown name is silently
                # ignored by PowerShell and the call goes out with no input.)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x821)) -OutputLength 88
                Write-Host ("mem-time: pages={0} snapshots={1} switches={2} failures={3}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40))
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0
            switch ($v) {
                'track'    { $op = 0 }
                'untrack'  { $op = 1 }
                'snapshot' { $op = 2 }
                'goto'     { $op = 3 }
                'current'  { $op = 4 }
                default    { throw 'mem-time: use track|untrack|snapshot|goto|current' }
            }
            if ($null -eq $Arg2) { throw 'mem-time: needs a hex_gpa' }
            $a = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
            if ($op -eq 3) {
                if ($null -eq $Arg3) { throw 'mem-time goto: usage: mem-time goto <hex_gpa> <ver>' }
                $b = [uint64]::Parse($Arg3)
            }
            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x821)) -InBytes $req -OutputLength 88
            $ok  = [BitConverter]::ToUInt64($out, 0)
            $cur = [BitConverter]::ToInt64($out, 8)
            Write-Host ("mem-time: {0} {1}  current={2} pages={3} snapshots={4} switches={5}" -f `
                $v, $(if($ok){'OK'}else{'FAILED'}), $cur,
                [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                [BitConverter]::ToUInt64($out,32))
        }
        'mem-view' {
            # Tier 4.1/4.3 (2026-10-11): split-view memory + cross-process aliasing.
            #
            # 4.1: the SAME guest-physical page shows different content
            #      depending on who reads it - the target sees its real frame,
            #      a registered observer sees a decoy frame.
            # 4.3: process A's VA points at process B's frame, established
            #      unilaterally (no IPC, no handle, neither process told).
            #
            # Both reduce to one primitive, and 9.311 measured that it works
            # on this CPU: rewriting an NPT entry so a GPA resolves to a
            # different SPA IS observed. (9.297/9.298's "NPT ignores software
            # flushes" was about PERMISSION flips - a different mechanism.)
            #
            # Selection is per-CORE (VMCB is per-VCPU), not per-access.
            # usage:
            #   mem-view                                   diagnostics
            #   mem-view init | stop
            #   mem-view split <hex_gpa> <hex_real> <hex_decoy>
            #   mem-view unsplit <hex_gpa>
            #   mem-view observer <hex_cr3>
            #   mem-view unobserver <hex_cr3>
            #   mem-view pick <hex_cr3>                    which NPT that CR3 gets
            #   mem-view vprobe [status|setup|abtest [force]|obs-on|obs-off|teardown|source <n>|force <alt|main|off>]
            #                                              9.636 selection probe
            #   mem-view own <hex_spa>                    9.637 register a decoy frame
            #   mem-view disown <hex_spa>                 9.637 release that claim
            #   mem-view allow <0|1>                       9.637 permit foreign decoys
            #   mem-view observers [0..7]                  9.637 slot: cr3, pid, dead
            #   mem-view storm                             9.637 exit-storm watchdog
            #   mem-view storm-arm <on|off>                9.638 arm/disarm it
            #   mem-view chan [drain]                      9.651 channel queue counters
            #   mem-view chan-selftest                     9.652 end-to-end queue run
            #   mem-view integrity [status|idt|major|selft|baseline|ci] [sys]
            #   mem-view integrity sysmsr [capture|check]  9.661 CSTAR/STAR/SFMASK
            #   mem-view integrity selfprot [capture|check] 9.662 our own dispatch table
            #   mem-view integrity notify                  9.663 is our callback still registered
            #   mem-view integrity nfyimage                9.664 and the load-image one
            #   mem-view integrity syscall [capture|check]
            #   mem-view integrity image <pid> [capture|check]
            #                                              9.653 kernel tables; 'sys'
            #                                              (9.654) targets ntoskrnl.exe
            if ($null -eq $Arg1) {
                # 9.683: 80 bytes, not 64. The two extra qwords are the counters
                # that would have named the silent split refusal; a driver older
                # than 9.683 answers with 64 and they are simply absent.
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81F)) -OutputLength 80
                Write-Host ("mem-view: ready={0} main=0x{1:X} alt=0x{2:X}" -f `
                    [BitConverter]::ToUInt64($out,0), [BitConverter]::ToUInt64($out,8), [BitConverter]::ToUInt64($out,16))
                Write-Host ("  pages={0} observers={1} to_alt={2} to_main={3} failures={4}" -f `
                    [BitConverter]::ToUInt64($out,24), [BitConverter]::ToUInt64($out,32),
                    [BitConverter]::ToUInt64($out,40), [BitConverter]::ToUInt64($out,48),
                    [BitConverter]::ToUInt64($out,56))
                if ($out.Length -ge 80) {
                    Write-Host ("  not_ready={0} lazy_init={1}" -f `
                        [BitConverter]::ToUInt64($out,64), [BitConverter]::ToUInt64($out,72))
                    if ([BitConverter]::ToUInt64($out,64) -gt 0 -and [BitConverter]::ToUInt64($out,0) -eq 0) {
                        Write-Host '  VERDICT: the view is DOWN and something asked for a split -- on a'
                        Write-Host '           9.683+ driver that means the ALT table itself is missing.'
                    }
                }
                return
            }
            $v = "$Arg1".ToLower()
            $op = -1; $a=[uint64]0; $b=[uint64]0; $c2=[uint64]0
            $integArgsSet = $false
            switch ($v) {
                'init'        { $op = 0 }
                'stop'        { $op = 1 }
                'split'       { $op = 2 }
                'unsplit'     { $op = 3 }
                'observer'    { $op = 4 }
                'unobserver'  { $op = 5 }
                'pick'        { $op = 6 }
                'diff'        { $op = 7 }
                'cid'         { $op = 8 }
                'vprobe'      { $op = 9 }
                'own'         { $op = 10 }
                'disown'      { $op = 10 }
                'allow'       { $op = 10 }
                'observers'   { $op = 11 }
                'storm'       { $op = 12 }
                'storm-arm'   { $op = 13 }
                'chan'        { $op = 14 }
                'chan-selftest' { $op = 15 }
                'integrity'   { $op = 16 }
                default       { throw 'mem-view: use init|stop|split|unsplit|observer|unobserver|pick|diff|cid|vprobe|own|disown|allow|observers|storm|storm-arm|chan|chan-selftest|integrity' }
            }
            #
            # 9.633: THE HEX ARGUMENTS ARRIVE AS DECIMAL SOMETIMES, AND THAT IS
            # NOT THE CALLER BEING CARELESS.
            #
            # Measured: `mem-view observer 0x8EBC4000` answered "A parameter cannot
            # be found that matches parameter name '1900265472'". The value had
            # been through a PowerShell HEX LITERAL first, and 0x8EBC4000 exceeds
            # Int32.MaxValue -- so it was stored as Int32 -1900265472, handed to
            # the child powershell as "-1900265472", and read there as a PARAMETER
            # NAME because it begins with a minus sign.
            #
            # This is the same family as 9.627/9.628 (0xFFFFFFFF is Int32 -1, and
            # -band 0xFFFFFFFF promotes to signed int64). Four occurrences now,
            # each in a different position: mask, shift, literal, and argument
            # transport.
            #
            # The fix is not in this file -- a client cannot repair a value that
            # was already destroyed before it was called. What it CAN do is refuse
            # a negative address loudly instead of folding it back to a huge
            # positive one: silently adding 2^32 would make -1900265472 look like
            # a legitimate CR3.
            #
            #
            # 9.634: A BARE NUMBER IS DECIMAL, ONLY 0x IS HEX.
            #
            # This used to force base 16 on everything, so `mem-view cid 13904`
            # sent 0x13904 = 80132 and the probe answered "no such process" about a
            # pid that was running at the time. Both spellings are legitimate -- a
            # CR3 is almost always written 0x..., a pid almost never -- so the
            # prefix decides, and a bare digit string is what it looks like.
            #
            # The negative check stays, and stays FIRST: a PowerShell hex literal
            # above 0x7FFFFFFF is stored as Int32 and arrives here already negative,
            # and silently adding 2^32 would turn a destroyed value into a
            # plausible-looking address.
            function ConvertFrom-ViewNum($Value, [string]$What) {
                if ($null -eq $Value) { return [uint64]0 }
                $t = ("$Value").Trim()
                if ($t.Length -eq 0) { return [uint64]0 }
                if ($t.StartsWith('-')) {
                    throw ("mem-view: $What got a NEGATIVE number ($t). A PowerShell hex literal above 0x7FFFFFFF is stored as Int32 and loses its sign; pass it as a quoted string '0x...' instead.")
                }
                if ($t.StartsWith('0x') -or $t.StartsWith('0X')) {
                    $h = $t.Substring(2)
                    if ($h.Length -eq 0) { return [uint64]0 }
                    return [Convert]::ToUInt64($h, 16)
                }
                return [Convert]::ToUInt64($t, 10)
            }
            #
            # 9.636: op 9's first argument is an ACTION NAME, not an address.
            # Mapped here, after ConvertFrom-ViewNum exists but before it is
            # used, so 'vprobe setup' cannot be mistaken for a hex number. A
            # numeric action still works for scripting.
            #
            if ($op -eq 10) {
                # 9.637: a = sub-action, b = the frame (or the on/off). The name is
                # the argument, so 'own 0xC7946000' and 'allow 1' both work without
                # the caller having to know the numbering.
                switch ($v) {
                    'own'    { $a = [uint64]0; $b = ConvertFrom-ViewNum $Arg2 'frame' }
                    'disown' { $a = [uint64]1; $b = ConvertFrom-ViewNum $Arg2 'frame' }
                    'allow'  { $a = [uint64]2; $b = ConvertFrom-ViewNum $Arg2 'on/off' }
                }
                $c2 = [uint64]0
            } elseif ($op -eq 9) {
                $actNames = @{ 'setup'=0; 'abtest'=1; 'obs-on'=2; 'obs-off'=3; 'teardown'=4; 'status'=5; 'source'=6; 'force'=7 }
                # A missing argument arrives as an EMPTY STRING in this client, not as
                # $null, so both have to mean "status" -- otherwise a bare
                # "mem-view vprobe" would silently run setup and allocate frames.
                $actName  = $(if ($null -eq $Arg2 -or "$Arg2".Trim().Length -eq 0) { 'status' } else { "$Arg2".Trim().ToLower() })
                if ($actNames.ContainsKey($actName)) { $a = [uint64]$actNames[$actName] }
                else { $a = ConvertFrom-ViewNum $Arg2 'action' }
                #
                # 9.639: the SECOND word is a mode, not a number, for two actions
                # ('abtest force' and 'force alt|main|off'). It has to be caught
                # here because the generic Arg3 conversion below would throw on a
                # word, and the selector rides in b.
                #
                $modeWord = $(if ($null -eq $Arg3) { '' } else { "$Arg3".Trim().ToLower() })
                $modeSet  = $false
                if ($modeWord.Length -gt 0) {
                    $isForceAct = ($actName -eq 'force')
                    $isForcedAb = ($actName -eq 'abtest' -and $modeWord -eq 'force')
                    if ($isForceAct -or $isForcedAb) {
                        $w = $(if ($isForceAct) { $modeWord } else { 'alt' })
                        $b = $(if ($w -eq 'alt' -or $w -eq '1') { [uint64]1 } elseif ($w -eq 'main' -or $w -eq '0') { [uint64]2 } else { [uint64]0 })
                        $modeSet = $true
                    }
                }
            } elseif ($op -eq 13) {
                # 9.638: the argument is the STATE, not an address.
                $onName = $(if ($null -eq $Arg2) { '' } else { "$Arg2".Trim().ToLower() })
                if ($onName -eq 'on' -or $onName -eq '1' -or $onName -eq 'arm') { $a = [uint64]1 }
                elseif ($onName -eq 'off' -or $onName -eq '0' -or $onName -eq 'disarm') { $a = [uint64]2 }
                else { $a = [uint64]0 }
            } elseif ($op -eq 16) {
                #
                # 9.653: 'integrity <action> [slot]'. Both words, both mapped
                # here -- the generic conversion below would throw on either.
                #
                # No argument means STATUS, for the same reason as op 9: a bare
                # 'mem-view integrity' must not silently run a scan that walks
                # every IDT gate.
                #
                $integNames = @{ 'status'=0; 'idt'=1; 'major'=2; 'selft'=3; 'baseline'=4; 'ci'=5; 'syscall'=6; 'image'=7; 'sysmsr'=8; 'selfprot'=9; 'notify'=10; 'nfyimage'=11 }
                $integName  = $(if ($null -eq $Arg2 -or "$Arg2".Trim().Length -eq 0) { 'status' } else { "$Arg2".Trim().ToLower() })
                if ($integNames.ContainsKey($integName)) { $a = [uint64]$integNames[$integName] }
                else { $a = ConvertFrom-ViewNum $Arg2 'action' }
                # 9.654: the second word means different things by action. For
                # MAJOR it is the first slot to look at (a number); for STATUS /
                # SELFTEXT / BASELINE it is WHICH image -- 'sys' or 'kernel' for
                # ntoskrnl.exe. 'sys' must not reach ConvertFrom-ViewNum, which
                # would throw on a word (9.651 learned this for op 14).
                $integWord = $(if ($null -eq $Arg3) { '' } else { "$Arg3".Trim().ToLower() })
                if ($a -eq 2) {
                    $b = $(if ($integWord.Length -eq 0) { [uint64]0 } else { ConvertFrom-ViewNum $Arg3 'slot' })
                }
                elseif ($a -eq 7) {
                    # 9.657: 'image <pid> [capture|check]' -- a pid, then a
                    # word. Neither may reach the generic conversion.
                    $b = $(if ($integWord.Length -eq 0) { [uint64]0 } else { ConvertFrom-ViewNum $Arg3 'pid' })
                    $modeWord2 = $(if ($null -eq $Arg4) { '' } else { "$Arg4".Trim().ToLower() })
                    $c2 = $(if ($modeWord2 -eq 'capture' -or $modeWord2 -eq 'save' -or $modeWord2 -eq 'base') { [uint64]1 }
                            elseif ($modeWord2 -eq 'check' -or $modeWord2 -eq 'compare') { [uint64]2 }
                            else { [uint64]0 })
                }
                elseif ($a -eq 9) {
                    # 9.662: 'selfprot [capture|check]' -- a word again.
                    $b = $(if ($integWord -eq 'capture' -or $integWord -eq 'save' -or $integWord -eq 'base') { [uint64]1 }
                            elseif ($integWord -eq 'check' -or $integWord -eq 'compare') { [uint64]2 }
                            else { [uint64]0 })
                }
                elseif ($a -eq 8) {
                    # 9.661: 'sysmsr [capture|check]' -- the same word mapping
                    # as syscall, for CSTAR / STAR / SFMASK.
                    $b = $(if ($integWord -eq 'capture' -or $integWord -eq 'save' -or $integWord -eq 'base') { [uint64]1 }
                            elseif ($integWord -eq 'check' -or $integWord -eq 'compare') { [uint64]2 }
                            else { [uint64]0 })
                }
                elseif ($a -eq 6) {
                    # 9.656: 'syscall [capture|check]' -- a word again, never an
                    # address, so it must not reach ConvertFrom-ViewNum.
                    $b = $(if ($integWord -eq 'capture' -or $integWord -eq 'save' -or $integWord -eq 'base') { [uint64]1 }
                            elseif ($integWord -eq 'check' -or $integWord -eq 'compare') { [uint64]2 }
                            else { [uint64]0 })
                }
                elseif ($integWord -eq 'sys' -or $integWord -eq 'kernel' -or $integWord -eq 'nt') {
                    $b = [uint64]1
                }
                elseif ($integWord.Length -eq 0) {
                    $b = [uint64]0
                }
                else {
                    $b = ConvertFrom-ViewNum $Arg3 'which'
                }
                $c2 = [uint64]0
                $integArgsSet = $true
            } elseif ($op -eq 14) {
                # 9.651: the argument is a WORD, not an address. Anything the
                # caller types other than 'drain' just reads the counters; a
                # word would otherwise reach ConvertFrom-ViewNum and throw.
                $chName = $(if ($null -eq $Arg2) { '' } else { "$Arg2".Trim().ToLower() })
                $a = $(if ($chName -eq 'drain' -or $chName -eq '1') { [uint64]1 } else { [uint64]0 })
                $b = [uint64]0
                $c2 = [uint64]0
            } elseif ($op -eq 11) {
                # No argument means "walk all slots" -- 9.637: a dead observer is
                # invisible in the stats (obs_count already went down), so the
                # only way to see one is to read the slots themselves.
                $a = $(if ($null -eq $Arg2 -or "$Arg2".Trim().Length -eq 0) { [uint64]255 } else { ConvertFrom-ViewNum $Arg2 'slot' })
            } else {
                $a  = ConvertFrom-ViewNum $Arg2 'a'
            }
            # op 10 derived b from the NAME ('own'/'disown'/'allow' is the second
            # word, Arg2), so re-parsing Arg3 here would overwrite it with 0.
            if ($op -ne 10 -and -not $modeSet -and -not $integArgsSet) {
                $b  = ConvertFrom-ViewNum $Arg3 'b'
                $c2 = ConvertFrom-ViewNum $Arg4 'c'
            }

            $req = New-Object byte[] 32
            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$a).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$b).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint64]$c2).CopyTo($req, 24)

            if ($env:YGHV_TRACE_ARGS) {
                # 9.665: 'the numbers I typed are not the numbers the driver
                # got' has now cost three rounds (9.651 op14, 9.657 act 7,
                # 9.665 acts 6/8/9). One variable prints them; off by default.
                Write-Host ("[args] op={0} a={1} b={2} c={3}" -f $op, $a, $b, $c2)
            }
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81F)) -InBytes $req -OutputLength 64
            if ($env:YGHV_TRACE_ARGS) {
                $raw = @(); for ($i = 0; $i -lt 8; $i++) { $raw += ('{0:X}' -f [BitConverter]::ToUInt64($out, $i * 8)) }
                Write-Host ('[out] ' + ($raw -join ' '))
            }
            #
            # 9.633: op 7 answers with the DISAGREEMENT between the two tables.
            # Reported here rather than as a bare ok/0 because "the tables agree"
            # and "the read failed" are different answers and the caller has to be
            # able to tell them apart.
            #
            # 9.634: op 8 -- the CID table, an enumeration that is NOT
            # ActiveProcessLinks. 271 has to be judged against this one: a process
            # absent from NtQuerySystemInformation but still resolvable by pid is
            # hidden only from programs that do not know how to look.
            #
            # 9.634: the CID question, answered by PsLookupProcessByProcessId --
            # the exported function whose ONLY input is that table. A pid that does
            # not resolve has two causes that mean opposite things, so the raw status
            # is reported: absent (a hide) versus refused (still present).
            #
            # 9.636: op 9 -- THE SELECTION PROBE.
            #
            # Settles the one link 271-274 has never measured: does a per-CR3
            # NPT choice change what a KERNEL-MODE read sees? 9.635 answered no
            # and 271 was parked; that answer assumed the read's CR3 decided the
            # table, but with KVA shadow off the kernel half is ONE shared frame,
            # so the GPA a kernel read produces is identical in every process --
            # the table the VCPU was started on is what differs, and that is
            # chosen per-CR3 at VMRUN.
            #
            # abtest stages, and what each one proves:
            #   s0  observer off + CPUID -> REAL     baseline
            #   s1  observer on,  no exit-> REAL     the choice is made at VMRUN
            #   s2  observer on + CPUID  -> DECOY    <<< the answer
            #   s3  write through the VA, read back  the decoy frame is writable,
            #                                        which is what makes 271 usable
            #   s4  observer off, no exit-> DECOY    still the run that started
            #   s5  observer off + CPUID -> REAL     reversible
            #
            #
            # 9.683: OP 2 SAID ONLY "0", AND NOTHING AT ALL WAS PRINTED.
            #
            # Measured on a fresh boot of 9.680: "mem-view split" produced no
            # output whatsoever -- not a refusal line, not a counter -- because
            # this client had no branch for op 2. The one probe that does print
            # something is yghv_hide_check.ps1, and what it printed was "split
            # refused" with no reason. The driver now answers a reason code in
            # out[1] plus readiness and the ALT base, so the next refusal names
            # itself.
            #
            #   reason 1 not ready (no ALT NPT)   2 bad argument
            #          3 not PASSIVE              4 the decoy is not our frame
            #          5 all 32 slots in use      6 MAIN remap failed
            #          7 ALT remap failed
            #
            if ($op -eq 2) {
                $okv  = [BitConverter]::ToUInt64($out,0)
                $why  = [BitConverter]::ToUInt64($out,8)
                $rdy  = [BitConverter]::ToUInt64($out,16)
                $altp = [BitConverter]::ToUInt64($out,24)
                $whyText = switch ($why) {
                    0       { 'installed' }
                    1       { 'not ready -- no ALT NPT to split into' }
                    2       { 'gpa or decoy frame is 0' }
                    3       { 'not PASSIVE (a split remaps page tables)' }
                    4       { 'the decoy is not a frame we own -- "mem-view own <pa>" or "mem-view allow 1"' }
                    5       { 'all 32 split slots are in use' }
                    6       { 'the identity remap in MAIN failed' }
                    7       { 'the decoy remap in ALT failed' }
                    default { "reason $why" }
                }
                Write-Host ("mem-view split: {0}  reason={1} ({2})" -f `
                    $(if ($okv -ne 0) { 'OK' } else { 'REFUSED' }), $why, $whyText)
                Write-Host ("  view ready={0} alt=0x{1:X}" -f $rdy, $altp)
                if ($okv -eq 0 -and $rdy -eq 0) {
                    Write-Host '  the view was DOWN: 9.683 makes add bring it up itself, so on a'
                    Write-Host '  9.683+ driver this line means the ALT table is missing entirely.'
                }
                return
            }
            if ($op -eq 9) {
                $act = $a
                $r0 = [BitConverter]::ToUInt64($out,0)
                $r1 = [BitConverter]::ToUInt64($out,8)
                $r2 = [BitConverter]::ToUInt64($out,16)
                $r3 = [BitConverter]::ToUInt64($out,24)
                $r4 = [BitConverter]::ToUInt64($out,32)
                $r5 = [BitConverter]::ToUInt64($out,40)
                $r6 = [BitConverter]::ToUInt64($out,48)
                $r7 = [BitConverter]::ToUInt64($out,56)

                if ($act -eq 0) {
                    if ($r0 -eq 1) {
                        Write-Host ("mem-view vprobe setup: OK  gpa=0x{0:X} decoy=0x{1:X}" -f $r2, $r3)
                        Write-Host ("  real_va=0x{0:X} decoy_va=0x{1:X} alt=0x{2:X}" -f $r4, $r5, $r6)
                        Write-Host ("  observer cr3=0x{0:X}  view_ready={1}" -f $r1, $r7)
                    } else {
                        Write-Host 'mem-view vprobe setup: FAILED (no contiguous frame pair, or the view is not up)'
                    }
                    return
                }

                if ($act -eq 1) {
                    if ($r0 -eq 0) {
                        Write-Host 'mem-view vprobe abtest: not set up -- run "mem-view vprobe setup" first'
                        return
                    }
                    $flagBits = @(
                        @( 0, 'probe set up (frames allocated)'),
                        @( 1, 'pinned to one core'),
                        @( 2, 's0 real (baseline)'),
                        @( 3, 's1 real (chosen at VMRUN)'),
                        @( 4, 's2 DECOY (kernel read reached ALT)'),
                        @( 5, 's3 write visible through the VA'),
                        @( 6, 's4 still decoy (no exit yet)'),
                        @( 7, 's5 back to real'),
                        @( 8, 'decoy frame received the write'),
                        @( 9, 'real frame untouched'),
                        @(10, 'the two NPT leaves disagree'),
                        @(11, 'observer slot accepted (fresh registration)'),
                        @(12, 'observer slot carries this pid'),
                        @(17, 'forced run (table chosen without the pick)'),
                        @(18, 'the prepare path honoured the force')
                    )
                    Write-Host 'mem-view vprobe abtest:'
                    foreach ($fb in $flagBits) {
                        $bit = [int]$fb[0]
                        $on  = (($r1 -band ([uint64]1 -shl $bit)) -ne 0)
                        $tag = $(if ($on) { 'ok  ' } else { 'NO  ' })
                        Write-Host ("  [{0}] {1}" -f $tag, $fb[1])
                    }
                    Write-Host ("  s0=0x{0:X}  s1=0x{1:X}  s2=0x{2:X}" -f $r2, $r3, $r4)
                    Write-Host ("  s3=0x{0:X}  s4=0x{1:X}  s5=0x{2:X}" -f $r5, $r6, $r7)
                    if ((($r1 -band 16) -ne 0) -and (($r1 -band 0x20000) -ne 0)) {
                        Write-Host '  VERDICT: FORCED table reached the read -- the table switch itself'
                        Write-Host '           works; what failed on the observed run is the PICK INPUT.'
                    } elseif ((($r1 -band 16) -eq 0) -and (($r1 -band 0x20000) -ne 0)) {
                        Write-Host '  VERDICT: the table was forced and the read still saw REAL.'
                        Write-Host '           The switch is not visible to the guest (TLB or NCr3), so the'
                        Write-Host '           pick input is irrelevant until that is solved.'
                    } elseif (($r1 -band 16) -ne 0) {
                        Write-Host '  VERDICT: the per-CR3 view DOES reach a kernel-mode read;'
                        Write-Host '           271-274 premise stands (decoy content, writable, reversible)'
                    } else {
                        Write-Host '  VERDICT: s2 did not see the decoy -- the selection did not take effect.'
                        Write-Host '           Check "mem-view vprobe status": to_alt delta 0 means the pick'
                        Write-Host '           never matched this CR3 (pick input), non-zero means the table'
                        Write-Host '           did switch and the frame did not follow.'
                    }
                    return
                }

                if ($act -eq 5) {
                    Write-Host ("mem-view vprobe status: up={0} cr3=0x{1:X}" -f $r0, $r1)
                    Write-Host ("  gpa=0x{0:X} decoy=0x{1:X}" -f $r2, $r3)
                    Write-Host ("  abtest runs={0}  to_alt+{1}  to_main+{2}  last_flags=0x{3:X}" -f $r6, $r4, $r5, $r7)
                    return
                }

                if ($act -eq 6) {
                    # 9.638: WHERE THE PICK'S CR3 COMES FROM. out[0] is the caller's
                    # own CR3 here (not an ok flag); the live bit says the slot
                    # exists, and the rest is comparison, not a verdict by itself.
                    $cr3Now = $r0
                    $live   = $r3
                    $padHit = $r4
                    $stHit  = $r5
                    Write-Host ("mem-view vprobe source: slot={0} cr3_now=0x{1:X}" -f $b, $cr3Now)
                    Write-Host ("  live_vpds={0} vpd=0x{1:X}" -f $live, $r6)
                    if (($r7 -band 0x2000) -ne 0) {
                        Write-Host ("  Padding1      = 0x{0:X}" -f $r1)
                        Write-Host ("  StateSaveArea = 0x{0:X}" -f $r2)
                        Write-Host ("  pad == state  : {0}" -f $(if (($r7 -band 0x4000) -ne 0) { 'yes' } else { 'NO' }))
                    } else {
                        Write-Host ("  slot {0} has no live VPD" -f $b)
                    }
                    Write-Host ("  live VPDs matching cr3_now: padding1={0} state={1}" -f $padHit, $stHit)
                    if ($live -gt 0 -and $padHit -eq 0 -and $stHit -eq 0) {
                        Write-Host '  VERDICT: NEITHER field tracks the caller CR3 -- the pick input is'
                        Write-Host '           stale whichever field it reads; it needs a live source.'
                    } elseif ($padHit -gt 0) {
                        Write-Host '  VERDICT: Padding1 matches a running core -- the pick input is live;'
                        Write-Host '           a missed alt selection is the observer CR3, not the input.'
                    }
                    return
                }

                if ($act -eq 7) {
                    # 9.639: force the NPT base the next VMRUN uses, bypassing the
                    # pick. -1 released, 0 MAIN, 1 ALT; out[2] counts how often the
                    # prepare path actually honoured it.
                    $cur = [int64]$r1
                    $word = $(if ($cur -eq 1) { 'ALT' } elseif ($cur -eq 0) { 'MAIN' } else { 'released' })
                    Write-Host ("mem-view vprobe force: now={0} hits={1}" -f $word, $r2)
                    Write-Host '  (read a probe page from another process now: ALT shows the decoy frame)'
                    return
                }

                Write-Host ("mem-view vprobe: action {0} -> {1}" -f $act, $(if ($r0 -ne 0) { 'OK' } else { 'FAILED' }))
                return
            }
            #
            # 9.637: op 10 -- THE DECOY WHITELIST.
            #
            # yghv_view_add now refuses a decoy frame this driver did not
            # allocate itself, because a remapped leaf pointing at someone
            # else's page is one of the mechanisms behind the 0x1C7 store
            # corruption (a page the store owns, aliased into an unrelated GPA
            # and written through). 'foreign_allowed' exists only so a
            # deliberate experiment can be run with the gate open; it is off
            # unless someone turns it on, and 'refusals' counts what the gate
            # stopped.
            #
            if ($op -eq 10) {
                $r0 = [BitConverter]::ToUInt64($out,0)
                $r1 = [BitConverter]::ToUInt64($out,8)
                $r2 = [BitConverter]::ToUInt64($out,16)
                $r3 = [BitConverter]::ToUInt64($out,24)
                $what = $(if ($a -eq 0) { 'own' } elseif ($a -eq 1) { 'disown' } else { 'allow' })
                Write-Host ("mem-view {0}: {1}  owned={2}  foreign_allowed={3}  refusals={4}" -f $what, $(if ($r0 -ne 0) { 'OK' } else { 'REFUSED' }), $r1, $r2, $r3)
                if ($a -eq 0 -and $r0 -eq 0) {
                    Write-Host '  the frame was not claimed: either the 24-entry table is full'
                    Write-Host '  or it was already owned by something else'
                }
                return
            }
            #
            # 9.637: op 11 -- THE OBSERVER SLOTS, INCLUDING THE DEAD ONES.
            #
            # An observer is a CR3 plus the process that owned it. When that
            # process exits, yghv_view_pid_exit marks the slot dead instead of
            # clearing it, so a still-running VCPU that matches the stale CR3
            # can be told apart from a live one. 'dead=1' on a slot whose pid
            # is gone is the exact state that produced 2400 to_alt hits for a
            # process that had already exited.
            #
            if ($op -eq 11) {
                $r3 = [BitConverter]::ToUInt64($out,24)
                if ($a -eq 255) {
                    Write-Host ("mem-view observers: owned frames={0}" -f $r3)
                    for ($i = 0; $i -lt 8; $i++) {
                        $req2 = New-Object byte[] 32
                        [BitConverter]::GetBytes([uint32]11).CopyTo($req2, 0)
                        [BitConverter]::GetBytes([uint64]$i).CopyTo($req2, 8)
                        $o2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81F)) -InBytes $req2 -OutputLength 64
                        $c0 = [BitConverter]::ToUInt64($o2,0)
                        $c1 = [BitConverter]::ToUInt64($o2,8)
                        $c2d = [BitConverter]::ToUInt64($o2,16)
                        if ($c0 -ne 0 -or $c1 -ne 0) {
                            Write-Host ("  [{0}] cr3=0x{1:X}  pid={2}  dead={3}" -f $i, $c0, $c1, $c2d)
                        } else {
                            Write-Host ("  [{0}] empty" -f $i)
                        }
                    }
                    return
                }
                $r0 = [BitConverter]::ToUInt64($out,0)
                $r1 = [BitConverter]::ToUInt64($out,8)
                $r2 = [BitConverter]::ToUInt64($out,16)
                if ($r0 -eq 0 -and $r1 -eq 0) {
                    Write-Host ("mem-view observers [{0}]: empty   owned frames={1}" -f $a, $r3)
                } else {
                    Write-Host ("mem-view observers [{0}]: cr3=0x{1:X}  pid={2}  dead={3}  owned={4}" -f $a, $r0, $r1, $r2, $r3)
                }
                return
            }
            #
            # 9.637: op 12 -- THE EXIT-STORM WATCHDOG.
            #
            # The 0x101 clock-watchdog dump was a core spinning in the exit
            # handler with interrupts off. A single intercept bit that keeps
            # firing on the same instruction (an exit that does not make
            # progress) is the shape that does it, so SvHandleVmExit now counts
            # repeats of the same (code, RIP) per core and disarms that bit
            # after 200000 in a row. 'disarms' is the number of times it had to:
            # non-zero means some intercept was fighting the guest, and the
            # recorded code/RIP says which one.
            #
            #
            # 9.651: op 14 -- THE DOORBELL'S WRITE QUEUE.
            #
            # 9.650 stopped the CPUID exit from writing memory (a memory-manager
            # call at DISPATCH with GIF=0; 9.373 measured 0x139 at 20 Hz for
            # exactly that) and queued the write for a PASSIVE thread instead.
            # The five counters it records had no reader until this op existed,
            # so "watch queued and drained" was advice with no window.
            #
            #
            # 9.653: op 16 -- THE TABLES THE KERNEL DISPATCHES THROUGH.
            #
            # Everything else this client can ask is about memory we chose to
            # touch. This is the opposite direction: is the IDT, is our own
            # MajorFunction table, is our own .text still saying what the image
            # says? A trampoline in pool memory cannot fake being inside a
            # loaded module, so RtlPcToFileHeader naming an address (or not) is
            # the whole test -- "in an image" is not "unmodified", which is why
            # action 4 exists and why the text hashes are ours only.
            #
            # Argument words, both of them: 'mem-view integrity <action> [slot]'
            # with action in status|idt|major|selft|baseline, and slot only for
            # the paginated MajorFunction walk.
            #
            if ($op -eq 16) {
                $x0 = [BitConverter]::ToUInt64($out,0)
                $x1 = [BitConverter]::ToUInt64($out,8)
                $x2 = [BitConverter]::ToUInt64($out,16)
                $x3 = [BitConverter]::ToUInt64($out,24)
                $x4 = [BitConverter]::ToUInt64($out,32)
                $x5 = [BitConverter]::ToUInt64($out,40)
                $x6 = [BitConverter]::ToUInt64($out,48)
                $x7 = [BitConverter]::ToUInt64($out,56)
                if ($a -eq 0 -and $b -eq 1) {
                    # 9.654: the kernel's own executable sections.
                    Write-Host 'mem-view integrity (status sys):'
                    Write-Host ("  flags          0x{0:X}" -f $x0)
                    $fs = @(
                        @{ bit = 8;  name = 'SYS_BASE       a kernel .text baseline exists' },
                        @{ bit = 9;  name = 'SYS_OK         kernel .text still hashes to it' },
                        @{ bit = 10; name = 'SYS_PARTIAL    only the first 2048 executable pages were hashed' }
                    )
                    foreach ($one in $fs) {
                        $mark = $(if (($x0 -band (([uint64]1 -shl $one.bit))) -ne 0) { 'yes' } else { ' no' })
                        Write-Host ("  [{0}] {1}" -f $mark, $one.name)
                    }
                    Write-Host ("  image base     0x{0:X}" -f $x1)
                    Write-Host ("  pages          {0} executable page(s) in the baseline" -f $x2)
                    Write-Host ("  partial        {0}" -f $x3)
                    if ($x4 -eq 0) {
                        Write-Host '  re-hash        not taken -- bit8 is 0, run: mem-view integrity baseline sys'
                    } elseif ($x4 -eq 2) {
                        Write-Host '  re-hash        FAILED -- a page could not be read; not a clean reading'
                    } elseif ($x4 -eq 3) {
                        Write-Host '  re-hash        stale -- the baseline belongs to a different image'
                        Write-Host '                 (kernel replaced since capture). Re-run: mem-view integrity baseline sys'
                    } else {
                        Write-Host '  re-hash        taken'
                        if ($x5 -ne 0) {
                            Write-Host ("  first bad page {0}  at 0x{1:X}" -f $x5, $x5)
                            Write-Host ("  hash now       0x{0:X}" -f $x6)
                            Write-Host ("  hash baseline  0x{0:X}" -f $x7)
                            Write-Host '  VERDICT: the kernel image changed under us -- a byte patch that'
                            Write-Host '           RtlPcToFileHeader would have called "in an image".'
                        } else {
                            Write-Host '  VERDICT: every hashed kernel page still matches its baseline.'
                        }
                    }
                    Write-Host '  NOTE: this can only see what the baseline saw; capture it on this boot.'
                    return
                }
                if ($a -eq 0) {
                    Write-Host 'mem-view integrity (status):'
                    Write-Host ("  flags         0x{0:X}   idt base 0x{1:X} limit 0x{2:X}" -f $x0, $x1, $x2)
                    $f = @(
                        @{ bit = 0;  name = 'READY          something has been measured' },
                        @{ bit = 1;  name = 'IDT_OK         every present gate points into an image' },
                        @{ bit = 2;  name = 'IDT_RAN        the IDT has been walked at least once' },
                        @{ bit = 3;  name = 'MAJOR_RAN      MajorFunction has been walked at least once' },
                        @{ bit = 4;  name = 'MAJOR_OK       no non-image handler in what was walked' },
                        @{ bit = 5;  name = 'TEXT_BASE      a .text baseline exists' },
                        @{ bit = 6;  name = 'TEXT_OK        our .text still hashes to the baseline' },
                        @{ bit = 7;  name = 'TEXT_PARTIAL   only the first 192 executable pages were hashed' },
                        @{ bit = 8;  name = 'SYS_BASE       a kernel .text baseline exists (9.654)' },
                        @{ bit = 9;  name = 'SYS_OK         kernel .text still hashes to it' },
                        @{ bit = 10; name = 'SYS_PARTIAL    kernel .text was truncated to 2048 pages' },
                        @{ bit = 11; name = 'CI_RAN         the code-integrity query succeeded (9.655)' },
                        @{ bit = 12; name = 'CI_ENABLED     code integrity is enforcing' },
                        @{ bit = 13; name = 'CI_TESTSIGN    test signing is ON' },
                        @{ bit = 14; name = 'CI_UMCI        user-mode code integrity is on' },
                        @{ bit = 15; name = 'CI_HVCI        memory integrity (HVCI) is on' },
                        @{ bit = 16; name = 'CI_DEBUGGER    a kernel debugger is enabled' },
                        @{ bit = 17; name = 'SC_INIMAGE     LSTAR points into a loaded image (9.656)' },
                        @{ bit = 18; name = 'SC_HOOKJMP     the syscall entry starts with E9 / FF25' },
                        @{ bit = 19; name = 'SC_BASE        a syscall prologue baseline was captured' },
                        @{ bit = 20; name = 'SC_SAME        the prologue still hashes the same' },
                        @{ bit = 21; name = 'SC_DIFF        it does NOT -- this is the finding' },
                        @{ bit = 22; name = 'SC_LSTARMOVED  LSTAR is not the address the baseline was taken at' },
                        @{ bit = 23; name = 'SC_GATE2E_OK   the int 2E gate points into an image' },
                        @{ bit = 24; name = 'SC_GATE2E_BAD  ...or it does not' },
                        @{ bit = 25; name = 'MSR_BASE       a CSTAR baseline was captured (9.661)' },
                        @{ bit = 26; name = 'MSR_SAME       CSTAR prologue + STAR + SFMASK unchanged' },
                        @{ bit = 27; name = 'MSR_DIFF       at least one of them changed' },
                        @{ bit = 28; name = 'MSR_CSTARMOVED CSTAR is not the captured address' },
                        @{ bit = 29; name = 'MSR_CSTAR_SHAPE the compat entry starts with E9 / FF25' },
                        @{ bit = 30; name = 'MSR_CSTAR_NOIMG CSTAR is not inside any loaded image' },
                        @{ bit = 31; name = 'MSR_SFMASK_WEAK SFMASK does not clear IF / DF / AC' },
                        @{ bit = 32; name = 'MSR_STAR_ODD   STAR kernel CS is not the documented 0x10' },
                        @{ bit = 33; name = 'SP_BASE        a pointer baseline was captured (9.662)' },
                        @{ bit = 34; name = 'SP_SAME        every MajorFunction slot still points where it did' },
                        @{ bit = 35; name = 'SP_DIFF        at least one does not' },
                        @{ bit = 36; name = 'SP_UNLOAD      DriverUnload was replaced' },
                        @{ bit = 37; name = 'SP_HANDLER_NOIMG a handler is not claimed by any image' },
                        @{ bit = 38; name = 'SP_DEVOBJ      the device object DriverObject is not ours' },
                        @{ bit = 39; name = 'NFY_RAN        the notify scan has been run (9.663)' },
                        @{ bit = 40; name = 'NFY_PROC       the process callback is still in kernel data' },
                        @{ bit = 41; name = 'NFY_THREAD     the thread callback is still in kernel data' },
                        @{ bit = 42; name = 'NFY_PARTIAL    the scan stopped at its 4096-page cap' }
                        @{ bit = 43; name = 'NFY_IMAGE      the load-image callback is still in kernel data (9.664)' }
                    )
                    foreach ($one in $f) {
                        $mark = $(if (($x0 -band (([uint64]1 -shl $one.bit))) -ne 0) { 'yes' } else { ' no' })
                        Write-Host ("  [{0}] {1}" -f $mark, $one.name)
                    }
                    Write-Host ("  idt: {0} present gate(s), {1} not in an image" -f $x3, $x4)
                    Write-Host ("  major: {0} slot(s) checked, {1} not in an image" -f $x5, $x6)
                    Write-Host ("  text: {0} executable page(s) in the baseline" -f $x7)
                    if (($x0 -band ([uint64]2)) -ne 0 -and ($x0 -band ([uint64]16)) -ne 0) {
                        Write-Host '  VERDICT: nothing here is dispatching into pool memory.'
                    } elseif (($x0 -band ([uint64]2)) -eq 0 -or ($x0 -band ([uint64]16)) -eq 0) {
                        Write-Host '  VERDICT: an offender was found -- re-run the matching action to'
                        Write-Host '           get the (vector|slot, handler) pairs.'
                    }
                    Write-Host '  NOTE: bit3/bit4 zero means the walk never ran, not that it is clean.'
                    return
                }
                if ($a -eq 1) {
                    Write-Host ("mem-view integrity (idt): {0} present gate(s), {1} not in an image" -f $x0, $x1)
                    $pairs = @(@{ v = $x2; h = $x3 }, @{ v = $x4; h = $x5 }, @{ v = $x6; h = $x7 })
                    $shown = 0
                    foreach ($one in $pairs) {
                        if ($one.h -ne 0) {
                            Write-Host ("  vector 0x{0:X2}  handler 0x{1:X}" -f $one.v, $one.h)
                            $shown++
                        }
                    }
                    if ($shown -eq 0) { Write-Host '  (no offender reported)' }
                    if ($x0 -eq 0) {
                        Write-Host '  VERDICT: the IDT could not be read -- this is NOT a clean result.'
                    } elseif ($x1 -eq 0) {
                        Write-Host '  VERDICT: every present gate points inside a loaded image.'
                        Write-Host '           Still not proof of no hook: a patch INSIDE ntoskrnl passes this.'
                    } else {
                        Write-Host ("  VERDICT: {0} gate(s) dispatch into memory that belongs to no image." -f $x1)
                        Write-Host '           A trampoline in pool cannot be named by RtlPcToFileHeader;'
                        Write-Host '           that is what these pairs are.'
                    }
                    return
                }
                if ($a -eq 2) {
                    Write-Host ("mem-view integrity (major {0}..): {1} checked, {2} not in an image" -f $x0, $x2, $x1)
                    if ($x4 -ne 0 -or $x6 -ne 0) {
                        if ($x4 -ne 0) { Write-Host ("  slot 0x{0:X2}  handler 0x{1:X}" -f $x4, $x5) }
                        if ($x6 -ne 0) { Write-Host ("  slot 0x{0:X2}  handler 0x{1:X}" -f $x6, $x7) }
                    } else {
                        Write-Host '  (no offender in this chunk)'
                    }
                    if ($x3 -ne 0) {
                        Write-Host ("  resume at slot 0x{0:X2}: mem-view integrity major {0}" -f $x3)
                    } else {
                        Write-Host '  VERDICT: the whole table was walked (resume 0 = end).'
                    }
                    return
                }
                if ($a -eq 3) {
                    $whoWord = $(if ($b -eq 1) { 'sys (ntoskrnl.exe)' } else { 'self' })
                    if ($x0 -eq 0) {
                        Write-Host ("mem-view integrity (selft {0}): NO BASELINE -- mem-view integrity baseline {1} first." -f $whoWord, $(if ($b -eq 1) { 'sys' } else { 'self' }))
                        Write-Host '           An empty comparison is not a clean comparison.'
                        return
                    }
                    if ($x0 -eq 2) {
                        Write-Host ("mem-view integrity (selft {0}): the pages could not be read." -f $whoWord)
                        return
                    }
                    if ($x0 -eq 3) {
                        Write-Host ("mem-view integrity (selft {0}): the baseline is about a DIFFERENT image." -f $whoWord)
                        Write-Host ("  loaded now: base 0x{0:X} size 0x{1:X}" -f $x1, $x2)
                        Write-Host '  Comparing pages of two different images would print a difference that'
                        Write-Host '  means nothing. Re-capture: mem-view integrity baseline ' -NoNewline
                        Write-Host $(if ($b -eq 1) { 'sys' } else { 'self' })
                        return
                    }
                    if ($x0 -eq 4) {
                        Write-Host ("mem-view integrity (selft {0}): the image we measured is gone." -f $whoWord)
                        return
                    }
                    Write-Host ("mem-view integrity (selft {0}): {1} page(s), partial={2}, identical={3}" -f $whoWord, $x2, $x3, $x1)
                    if ($x1 -eq 1) {
                        Write-Host ("  VERDICT: the executable sections of {0} still hash to the baseline." -f $whoWord)
                        Write-Host '           Only the pages the baseline saw, and only since it was taken.'
                    } else {
                        Write-Host ("  first difference: page #{0} at 0x{1:X}" -f $x4, $x5)
                        Write-Host ("    now  0x{0:X16}" -f $x6)
                        Write-Host ("    then 0x{0:X16}" -f $x7)
                    }
                    return
                }
                if ($a -eq 7) {
                    #
                    # 9.657: a target process's own executable pages. The driver
                    # reads them through yghv_mem_read (the same path every other
                    # read uses) and hashes 4 KB at a time; this prints the
                    # status, the page count and -- when there is a difference --
                    # the one page that differs.
                    #
                    $tstat = [uint64]$x0
                    if ($tstat -ne 1) {
                        $why = switch ($tstat) {
                            2 { 'no such process (or it is gone)' }
                            3 { 'the process has no image base yet' }
                            4 { 'the PE headers of the target image did not parse' }
                            5 { 'the image has no EXECUTE pages' }
                            6 { 'a page read failed -- NOTHING was compared (this is not "unchanged")' }
                            default { 'nothing was measured' }
                        }
                        Write-Host ("mem-view integrity (image): {0}" -f $why)
                        if ($tstat -eq 6) {
                            Write-Host ("  pages read before the failure: {0}" -f $x4)
                        }
                        return
                    }
                    $verdict = [uint64]$x5
                    $trunc = (($verdict -band [uint64]0x100) -ne 0)
                    $v = $verdict -band [uint64]0xFF
                    Write-Host ("mem-view integrity (image): pid {0}  base 0x{1:X16}  SizeOfImage 0x{2:X}" -f $x1, [uint64]$x2, [uint64]$x3)
                    Write-Host ("  pages hashed: {0}{1}" -f $x4, $(if ($trunc) { "  (TRUNCATED -- the first 192 EXECUTE pages only)" } else { '' }))
                    switch ($v) {
                        1 { Write-Host '  VERDICT: baseline captured for this process. Run again with "check" to compare.' }
                        2 { Write-Host '  VERDICT: every hashed page is unchanged since the baseline.' }
                        3 {
                            Write-Host ("  VERDICT: page {0} differs (0x{1:X16})." -f $x6, [uint64]$x7)
                            Write-Host '           The rest of the pages match, so this is a localised patch, not a reload.'
                        }
                        4 { Write-Host '  VERDICT: no baseline yet -- run "image <pid> capture" first.' }
                        5 { Write-Host '  VERDICT: the baseline belongs to another process or the image moved; comparison would be noise. Re-capture.' }
                        default { Write-Host '  VERDICT: reported only, nothing captured or compared.' }
                    }
                    return
                }
                if ($a -eq 11) {
                    #
                    # 9.664: the load-image registration, found the same way as
                    # the other two. It gets its own action rather than a mode of
                    # op 10 so that the published eight-slot layout of op 10 stays
                    # exactly as it was.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (nfyimage): nothing was scanned -- the load-image callback is not registered,'
                        Write-Host '  or there is no kernel image to search. The driver logs the registration failure at load.'
                        return
                    }
                    $if2 = [uint64]$x5
                    Write-Host ("mem-view integrity (nfyimage): pages scanned {0}{1}" -f [uint64]$x4, $(if (($if2 -band ([uint64]1 -shl 42)) -ne 0) { '  (CAPPED at 4096 -- a zero below proves less)' } else { '' }))
                    Write-Host ("  image callback 0x{0:X16}  slots holding it: {1}" -f [uint64]$x1, [uint64]$x2)
                    if (([uint64]$x2) -gt 0) { Write-Host ("    first at 0x{0:X16}" -f [uint64]$x3) }
                    if (($if2 -band ([uint64]1 -shl 43)) -ne 0) {
                        Write-Host '  VERDICT: the load-image registration is still referenced in kernel data on this boot.'
                        Write-Host '           A hit is a reference; the array slot itself has no symbol.'
                    } else {
                        Write-Host '  the load-image callback is referenced nowhere in the scanned kernel data:'
                        Write-Host '  that is what an un-linked registration looks like -- the slot zeroed, no API called,'
                        Write-Host '  nothing reported an error.'
                    }
                    return
                }
                if ($a -eq 10) {
                    #
                    # 9.663: the classic way to switch a notify registration off
                    # is to zero the slot in the kernel's array. No symbol exists
                    # for that array, so this looks for the one value it must
                    # contain -- our own callback address.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (notify): nothing was scanned (no kernel image, or no callback address).'
                        return
                    }
                    $nf = [uint64]$x7
                    Write-Host ("mem-view integrity (notify): pages scanned {0}{1}" -f [uint64]$x6, $(if (($nf -band ([uint64]1 -shl 42)) -ne 0) { '  (CAPPED at 4096 -- a zero below proves less)' } else { '' }))
                    Write-Host ("  process callback 0x{0:X16}  slots holding it: {1}" -f [uint64]$x1, [uint64]$x2)
                    if (([uint64]$x2) -gt 0) { Write-Host ("    first at 0x{0:X16}" -f [uint64]$x3) }
                    Write-Host ("  thread  callback 0x{0:X16}  slots holding it: {1}" -f [uint64]$x4, [uint64]$x5)
                    if (([uint64]$x5) -gt 0) { Write-Host ("    first at 0x{0:X16}" -f [uint64]$x5) }
                    if (($nf -band ([uint64]1 -shl 40)) -eq 0) {
                        Write-Host '  the PROCESS callback is referenced nowhere in the scanned kernel data:'
                        Write-Host '  that is what an un-linked registration looks like (the slot was zeroed,'
                        Write-Host '  no API was called, nothing reported an error).'
                    }
                    if (($nf -band ([uint64]1 -shl 41)) -eq 0) {
                        Write-Host '  the THREAD callback is referenced nowhere in the scanned kernel data.'
                    }
                    if (($nf -band ([uint64]1 -shl 40)) -ne 0 -and ($nf -band ([uint64]1 -shl 41)) -ne 0) {
                        Write-Host '  VERDICT: both callbacks are still referenced in kernel data on this boot.'
                        Write-Host '           A hit is a reference, not proof of the array slot -- but zero hits is a finding.'
                    }
                    return
                }
                if ($a -eq 9) {
                    #
                    # 9.662: the table we installed, compared pointer by pointer.
                    # No hash and no symbol: if a slot no longer holds the
                    # function it held at capture time, that is the finding,
                    # whatever the bytes at the new address look like.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (selfprot): no device object -- nothing to compare.'
                        return
                    }
                    $pf = [uint64]$x5
                    $differ = [uint64]$x1
                    Write-Host ("mem-view integrity (selfprot): device 0x{0:X16}  driver 0x{1:X16}" -f [uint64]$x6, [uint64]$x7)
                    # 9.665: mode-aware, same reason as act 6 / act 8. BASE is a
                    # CAPTURE-time flag; a check that answered from it was always
                    # going to say "no baseline" on a machine that had one.
                    $spMode = [uint64]$b
                    if ($spMode -eq 1) {
                        if (($pf -band ([uint64]1 -shl 33)) -ne 0) {
                            Write-Host '  VERDICT: pointer baseline captured (MajorFunction + DriverUnload + device object).'
                            Write-Host '           Run "integrity selfprot check" to compare.'
                        } else {
                            Write-Host '  VERDICT: the capture did NOT take -- no baseline was stored.'
                        }
                    } elseif ($spMode -eq 2) {
                        Write-Host ("  MajorFunction slots differing: {0}" -f $differ)
                        if ($differ -gt 0) {
                            Write-Host ("  first: slot 0x{0:X}  now 0x{1:X16}  then 0x{2:X16}" -f [uint64]$x2, [uint64]$x3, [uint64]$x4)
                        }
                        if (($pf -band ([uint64]1 -shl 36)) -ne 0) {
                            Write-Host '  DriverUnload is not the function that was there when the baseline was taken.'
                        }
                        if (($pf -band ([uint64]1 -shl 37)) -ne 0) {
                            Write-Host '  a handler is not claimed by any loaded image: a pool trampoline has no PE header.'
                        }
                        if (($pf -band ([uint64]1 -shl 38)) -ne 0) {
                            Write-Host '  the device object no longer points back at our driver object.'
                        }
                        if (($pf -band ([uint64]1 -shl 34)) -ne 0) {
                            Write-Host '  VERDICT: every slot still points where it pointed at capture time.'
                            Write-Host '           That is the table, not the code at those addresses -- selft covers the code.'
                        } elseif (($pf -band ([uint64]1 -shl 35)) -ne 0) {
                            Write-Host '  VERDICT: the dispatch table was rewritten after the baseline. Pointer equality is the'
                            Write-Host '           whole evidence here; it holds even when the new target is inside our own image,'
                            Write-Host '           which is exactly the case an image-ownership test cannot see.'
                        } else {
                            Write-Host '  VERDICT: neither SAME nor DIFF was set -- the driver had no baseline to compare against.'
                        }
                    } else {
                        Write-Host '  VERDICT: reported only -- add "capture" or "check" to get a comparison.'
                    }
                    return
                }
                if ($a -eq 8) {
                    #
                    # 9.661: the compat entry and the two MSRs around it. Every
                    # number printed here is read out of the MSR by the driver, so
                    # it is what the CPU will do on the next sysenter -- not what
                    # the linker believed.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (sysmsr): nothing was measured.'
                        return
                    }
                    $mf = [uint64]$x5
                    $cstarPa = [uint64]$x1
                    $starRaw = [uint64]$x3
                    $sfRaw = [uint64]$x4
                    $sfIf = $(if (($sfRaw -band [uint64]0x200) -ne 0) { 'yes' } else { 'NO' })
                    $sfDf = $(if (($sfRaw -band [uint64]0x400) -ne 0) { 'yes' } else { 'NO' })
                    $sfAc = $(if (($sfRaw -band [uint64]0x40000) -ne 0) { 'yes' } else { 'NO' })
                    Write-Host ("mem-view integrity (sysmsr): CSTAR = 0x{0:X16}   in an image: {1}" -f $cstarPa, $(if (([uint64]$x2) -eq 1) { 'yes' } else { 'NO' }))
                    Write-Host ("  STAR   = 0x{0:X16}   kernel CS = 0x{1:X4}" -f $starRaw, (($starRaw -shr 32) -band 0xFFFF))
                    Write-Host ("  SFMASK = 0x{0:X16}   clears IF: {1}  DF: {2}  AC: {3}" -f $sfRaw, $sfIf, $sfDf, $sfAc)
                    Write-Host ("  CSTAR prologue FNV-1a (32 bytes): now 0x{0:X16}  baseline 0x{1:X16}" -f [uint64]$x6, [uint64]$x7)
                    if (([uint64]$x6) -eq 0) {
                        Write-Host '  the prologue could not be read -- neither same nor different is claimed below'
                    }
                    if (($mf -band ([uint64]1 -shl 29)) -ne 0) {
                        Write-Host '  the prologue starts with a jump (E9 / FF25) -- shape test, not a verdict'
                    }
                    if (($mf -band ([uint64]1 -shl 30)) -ne 0) {
                        Write-Host '  CSTAR is NOT inside any loaded image: a pool trampoline has no PE header,'
                        Write-Host '  so this is a hook by construction -- or an MSR the platform never set.'
                    }
                    if (($mf -band ([uint64]1 -shl 31)) -ne 0) {
                        Write-Host '  SFMASK does not clear all of IF / DF / AC: the entry no longer forces them.'
                    }
                    if (($mf -band ([uint64]1 -shl 32)) -ne 0) {
                        Write-Host '  STAR kernel CS is not the documented 0x10: the CPU would enter another code segment.'
                    }
                    # 9.665: same fix as act 6 -- BASE is set by CAPTURE only, so
                    # the mode the caller asked for decides which question this is.
                    $msMode = [uint64]$b
                    if ($msMode -eq 1) {
                        if (($mf -band ([uint64]1 -shl 25)) -ne 0) {
                            Write-Host '  VERDICT: baseline captured for this boot. Run "integrity sysmsr check" to compare.'
                        } else {
                            Write-Host '  VERDICT: the capture did NOT take -- there is no baseline even though this was a capture.'
                        }
                    } elseif ($msMode -eq 2) {
                        if (($mf -band ([uint64]1 -shl 28)) -ne 0) {
                            Write-Host '  VERDICT: CSTAR is not the address the baseline was taken at. It moved, and the'
                            Write-Host '           hash comparison is meaningless until you capture again.'
                        } elseif (($mf -band ([uint64]1 -shl 27)) -ne 0) {
                            Write-Host '  VERDICT: one of CSTAR prologue / STAR / SFMASK differs from the baseline on this boot.'
                        } elseif (($mf -band ([uint64]1 -shl 26)) -ne 0) {
                            Write-Host '  VERDICT: CSTAR prologue and both routing MSRs still match the baseline on this boot.'
                            Write-Host '           Only the first 32 bytes, and only since the baseline was taken.'
                        } else {
                            Write-Host '  VERDICT: no baseline yet -- this was a check, and the driver had nothing to compare against.'
                        }
                    } else {
                        Write-Host '  VERDICT: reported only -- add "capture" or "check" to get a comparison.'
                    }
                    return
                }
                if ($a -eq 6) {
                    #
                    # 9.656: the address the CPU itself jumps to on a syscall.
                    # LSTAR is read from the MSR inside the driver, so this is
                    # not "the symbol the linker knew about" -- it is the entry
                    # in use right now. Everything printed here is a fact; the
                    # two verdict lines say what a fact of this shape may mean.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (syscall): nothing was measured.'
                        return
                    }
                    $fl = [uint64]$x4
                    $lst = [uint64]$x1
                    $gate = [uint64]$x5
                    Write-Host ("mem-view integrity (syscall): LSTAR = 0x{0:X16}   in an image: {1}" -f $lst, $(if (($fl -band ([uint64]1 -shl 17)) -ne 0) { 'yes' } else { 'NO' }))
                    Write-Host ("  first 8 prologue bytes as a qword: 0x{0:X16}" -f [uint64]$x3)
                    Write-Host ("  prologue FNV-1a (32 bytes): now 0x{0:X16}  baseline 0x{1:X16}" -f [uint64]$x6, [uint64]$x7)
                    Write-Host ("  IDT 0x2E (legacy int 2E path): 0x{0:X16}   {1}" -f $gate, $(if (($fl -band ([uint64]1 -shl 23)) -ne 0) { 'in an image' } elseif (($fl -band ([uint64]1 -shl 24)) -ne 0) { 'NOT in an image' } else { 'gate absent or unreadable' }))
                    if (($fl -band ([uint64]1 -shl 18)) -ne 0) {
                        Write-Host '  the prologue starts with a jump (E9 / FF25) -- that is a shape test, not a verdict'
                    }
                    #
                    # 9.665: the verdict used to be read off the flag bits alone, and
                    # the BASE bit is only set by a CAPTURE -- so a successful capture
                    # fell through to "could not be read" and every check answered
                    # "no baseline yet" while printing a non-zero baseline. The mode
                    # the caller asked for is the only thing that can say which
                    # question this was.
                    #
                    $scMode = [uint64]$b
                    if ($scMode -eq 1) {
                        if (($fl -band ([uint64]1 -shl 19)) -ne 0) {
                            Write-Host '  VERDICT: baseline captured for this boot. Run "integrity syscall check" to compare.'
                        } else {
                            Write-Host '  VERDICT: the capture did NOT take -- there is no baseline even though this was a capture.'
                        }
                    } elseif ($scMode -eq 2) {
                        if (($fl -band ([uint64]1 -shl 22)) -ne 0) {
                            Write-Host '  VERDICT: LSTAR is not the address the baseline was taken at. The hash comparison below'
                            Write-Host '           is meaningless until you capture again -- and LSTAR moving is itself a finding.'
                        } elseif (($fl -band ([uint64]1 -shl 21)) -ne 0) {
                            Write-Host '  VERDICT: the syscall prologue changed since the baseline. Somebody patched the entry'
                            Write-Host '           the CPU jumps to; 32-byte scope means a patch past byte 32 is invisible here.'
                        } elseif (($fl -band ([uint64]1 -shl 20)) -ne 0) {
                            Write-Host '  VERDICT: the prologue hashes exactly as captured, and LSTAR still points into an image.'
                        } else {
                            Write-Host '  VERDICT: no baseline yet -- this was a check, and the driver had nothing to compare against.'
                        }
                    } else {
                        Write-Host '  VERDICT: reported only -- add "capture" or "check" to get a comparison.'
                    }
                    return
                }
                if ($a -eq 5) {
                    #
                    # 9.655: the state of the box. Nothing here is a table this
                    # driver owns -- it is the four words the kernel will tell
                    # any caller, plus the one shared-page byte that says a
                    # debugger is attached. Two of those states are normal on a
                    # developer machine, so the output counts them instead of
                    # calling them bad.
                    #
                    if ($x0 -ne 1) {
                        Write-Host 'mem-view integrity (ci): the query FAILED -- nothing was measured.'
                        Write-Host ("  NTSTATUS 0x{0:X8}" -f $x2)
                        return
                    }
                    $opt = [uint32]$x1
                    $bits = @(
                        @{ m = 0x00000001; name = 'CI enabled' },
                        @{ m = 0x00000002; name = 'TEST SIGNING on' },
                        @{ m = 0x00000004; name = 'user-mode CI on' },
                        @{ m = 0x00000008; name = 'UMCI audit mode' },
                        @{ m = 0x00000100; name = 'HVCI (memory integrity) on' },
                        @{ m = 0x00001000; name = 'flighting' },
                        @{ m = 0x00002000; name = 'enforced' }
                    )
                    Write-Host ("mem-view integrity (ci): options 0x{0:X8}  length {1}  NTSTATUS 0x{2:X8}" -f $opt, $x3, $x2)
                    foreach ($one in $bits) {
                        $mark = $(if (($opt -band $one.m) -ne 0) { 'yes' } else { ' no' })
                        Write-Host ("  [{0}] 0x{1:X8} {2}" -f $mark, $one.m, $one.name)
                    }
                    if ($x6 -eq 1) {
                        Write-Host '  kernel debugger: COULD NOT READ the shared page -- not the same as off'
                    } elseif ($x4 -eq 1) {
                        Write-Host '  kernel debugger: ENABLED'
                    } else {
                        Write-Host '  kernel debugger: off'
                    }
                    Write-Host ("  loosened indicators: {0} of 3 (CI off / test signing / debugger)" -f $x5)
                    # 9.665: the literal 0xFFFFD0F0 is an Int32 negative number in PowerShell, so
                    # both [uint32] and [uint64] casts of it throw 'cannot convert -12048'.
                    # Hexadecimal literals above 0x7FFFFFFF must be built from a string.
                    $ciRest = $opt -band ([System.Convert]::ToUInt64('FFFFD0F0', 16))
                    Write-Host ("  raw options bits beyond the ones named above: 0x{0:X8}" -f $ciRest)
                    if ($x5 -eq 0) {
                        Write-Host '  VERDICT: the box is in its normal enforcing state.'
                    } else {
                        Write-Host '  VERDICT: at least one loosened indicator -- expected on a test rig,'
                        Write-Host '           suspicious on a machine that is supposed to be locked down.'
                    }
                    return
                }
                if ($a -eq 4) {
                    $whoWord = $(if ($b -eq 1) { 'sys (ntoskrnl.exe)' } else { 'self' })
                    if ($x0 -eq 1) {
                        Write-Host ("mem-view integrity (baseline {0}): captured {1} page(s), partial={2}" -f $whoWord, $x2, $x3)
                        Write-Host ("  image base 0x{0:X}  size 0x{1:X}" -f $x4, $x5)
                    } else {
                        Write-Host ("mem-view integrity (baseline {0}): capture FAILED -- no image went into it." -f $whoWord)
                        if ($x7 -eq 1) {
                            Write-Host '           The module itself could not be resolved by name.'
                        } else {
                            Write-Host '           The image was found but its executable pages were not.'
                        }
                        Write-Host '           A failed capture is not a clean read.'
                    }
                    return
                }
                Write-Host ("mem-view integrity: unknown action {0}" -f $a)
                return
            }
            #
            # 9.652: op 15 -- RUN THE QUEUE ON A DRIVER FRAME.
            #
            # 9.650 made the exit queue its writes and 9.651 let you read the
            # counters, but nothing in this repository can raise the CPUID
            # doorbell, so "the queue publishes and PASSIVE writes the frame"
            # had no exerciser. This op does it end to end on a page the driver
            # owns and reports what the FRAME reads back -- success is the value
            # arriving, not the call returning.
            #
            if ($op -eq 15) {
                $st  = [BitConverter]::ToUInt64($out,0)
                $sq  = [BitConverter]::ToUInt64($out,8)
                $pa  = [BitConverter]::ToUInt64($out,16)
                $bk  = [BitConverter]::ToUInt64($out,24)
                $dn  = [BitConverter]::ToUInt64($out,32)
                $up  = [BitConverter]::ToUInt64($out,40)
                $qd  = [BitConverter]::ToUInt64($out,48)
                $fd  = [BitConverter]::ToUInt64($out,56)
                Write-Host 'mem-view chan-selftest:'
                Write-Host ("  frame pa      0x{0:X}" -f $pa)
                Write-Host ("  sequence      {0}" -f $sq)
                Write-Host ("  frame readback 0x{0:X}" -f $bk)
                Write-Host ("  drained       {0}" -f $dn)
                Write-Host ("  thread up     {0}" -f $up)
                Write-Host ("  queued delta  {0}   drain_fail delta {1}" -f $qd, $fd)
                if ($st -eq 1) {
                    Write-Host '  VERDICT: PASS -- the value the publisher queued is IN the frame.'
                    Write-Host '           The queue, the drain and the MDL write all work at PASSIVE.'
                    Write-Host '           Still unproven: the CPUID interception that publishes, and'
                    Write-Host '           that the thread wakes on its own (this op drains explicitly).'
                } elseif ($st -eq 2) {
                    Write-Host '  VERDICT: INCONCLUSIVE -- the request was queued but never drained.'
                    Write-Host '           The driver LEAKED that page on purpose (a queued write may'
                    Write-Host '           still target it). Check drain_fail delta and thread up.'
                } elseif ($sq -eq 0) {
                    Write-Host '  VERDICT: FAIL -- the publisher refused: there is no drain thread.'
                    Write-Host '           yghv_channel_init() did not create it, so every doorbell'
                    Write-Host '           write is refused with FAULT.'
                } else {
                    Write-Host '  VERDICT: FAIL -- the request was drained but the frame did not'
                    Write-Host '           take the value: the write path itself is broken, not the queue.'
                }
                return
            }
            if ($op -eq 14) {
                $qn  = [BitConverter]::ToUInt64($out,0)
                $dr  = [BitConverter]::ToUInt64($out,8)
                $df  = [BitConverter]::ToUInt64($out,16)
                $qw  = [BitConverter]::ToUInt64($out,24)
                $nt  = [BitConverter]::ToUInt64($out,32)
                $cl  = [BitConverter]::ToUInt64($out,40)
                $fa  = [BitConverter]::ToUInt64($out,48)
                $ls  = [BitConverter]::ToUInt64($out,56)
                Write-Host 'mem-view chan:'
                Write-Host ("  {0,-12} {1}" -f 'queued', $qn)
                Write-Host ("  {0,-12} {1}" -f 'drained', $dr)
                Write-Host ("  {0,-12} {1}" -f 'drain_fail', $df)
                Write-Host ("  {0,-12} {1}" -f 'queue_wrap', $qw)
                Write-Host ("  {0,-12} {1}" -f 'no_thread', $nt)
                Write-Host ("  {0,-12} {1}" -f 'calls', $cl)
                Write-Host ("  {0,-12} {1}" -f 'fault', $fa)
                Write-Host ("  {0,-12} 0x{1:X}" -f 'last_seq', $ls)
                if ($nt -gt 0) {
                    Write-Host '  VERDICT: writes were REFUSED because no drain thread exists.'
                    Write-Host '           The thread is created in DriverEntry; non-zero here means'
                    Write-Host '           init failed and the whole write path is closed.'
                } elseif ($qw -gt 0) {
                    Write-Host '  VERDICT: the queue wrapped -- an undrained slot was overwritten,'
                    Write-Host '           so some writes were LOST. The 32-slot ring is too small for'
                    Write-Host '           this write rate, or the drain thread never ran.'
                } elseif ($qn -eq 0) {
                    Write-Host '  VERDICT: no channel write has been attempted since load.'
                    Write-Host '           Nothing to judge -- drive one and read this again.'
                } elseif ($dr -eq $qn -and $df -eq 0) {
                    Write-Host '  VERDICT: every queued write reached its frame at PASSIVE.'
                } elseif ($df -gt 0) {
                    Write-Host '  VERDICT: the drain thread could not perform a queued write.'
                    Write-Host '           Compare with mem-pa stats: map failures point at the frame.'
                } else {
                    Write-Host ("  VERDICT: {0} write(s) still queued -- drain with: mem-view chan drain" -f ($qn - $dr - $df))
                }
                return
            }
            if ($op -eq 13) {
                $armed = [BitConverter]::ToUInt64($out,0)
                $ess   = [BitConverter]::ToUInt64($out,8)
                $fr    = [BitConverter]::ToUInt64($out,16)
                Write-Host ("mem-view storm-arm: armed={0} essential_storms={1} firings={2}" -f $armed,$ess,$fr)
                if ($armed -eq 0) {
                    Write-Host '  the watchdog is OFF: the exit path is byte-for-byte the pre-9.637 one'
                } else {
                    Write-Host '  the watchdog is ON: 200000 repeats of one (code,RIP) will disarm a'
                    Write-Host '  performance-only intercept; essential bits are recorded, never cleared'
                }
                return
            }
            if ($op -eq 12) {
                $n = @('fires','disarms','last_code','last_rip','last_streak','last_core','last_disarmed','limit')
                Write-Host 'mem-view storm:'
                for ($i = 0; $i -lt 8; $i++) {
                    $val = [BitConverter]::ToUInt64($out, 8*$i)
                    if ($i -eq 3 -or $i -eq 1 -or $i -eq 2 -or $i -eq 6) {
                        Write-Host ("  {0,-14} 0x{1:X}" -f $n[$i], $val)
                    } else {
                        Write-Host ("  {0,-14} {1}" -f $n[$i], $val)
                    }
                }
                if ([BitConverter]::ToUInt64($out,8) -eq 0) {
                    Write-Host '  VERDICT: no exit storm seen -- no intercept had to be disarmed'
                    Write-Host '           (last_disarmed 2 = an ESSENTIAL bit stormed and was left alone)'
                } else {
                    Write-Host '  VERDICT: an intercept kept re-firing on one instruction and was'
                    Write-Host '           disarmed automatically; last_code/last_rip name it'
                }
                return
            }
            if ($op -eq 8) {
                $v   = [BitConverter]::ToUInt64($out,0)
                $prb = [BitConverter]::ToUInt64($out,8)
                $den = [BitConverter]::ToUInt64($out,16)
                $mis = [BitConverter]::ToUInt64($out,24)
                $mx  = [BitConverter]::ToUInt64($out,32)
                $raw = [BitConverter]::ToUInt64($out,40)

                if ($prb -eq 1) {
                    Write-Host ("mem-view cid: pid={0} resolvable={1} status=0x{2:X8}" -f $a, $v, $raw)
                    if ($v -eq 1) {
                        Write-Host '  the CID table still answers for this pid'
                    } elseif ($raw -eq 0xC0000022) {
                        Write-Host '  REFUSED by a protection rule -- the process is PRESENT;'
                        Write-Host '  this is not evidence of a hide, it is evidence of a gate'
                    } else {
                        Write-Host '  absent from the CID table (no such process)'
                    }
                    return
                }

                Write-Host ("mem-view cid sweep: pids 4..{0} probed={1} resolved={2}" -f $mx, $prb, $v)
                Write-Host ("  denied={0} missing={1}" -f $den, $mis)
                if ($prb -ge 512) {
                    Write-Host '  NOTE: the sweep hit its 512-lookup cap; this is a PREFIX of the pid space'
                }
                return
            }
            if ($op -eq 7) {
                if ([BitConverter]::ToUInt64($out,0) -eq 0) {
                    Write-Host ("mem-view diff: could not read both tables for gpa=0x{0:X}" -f $a)
                    Write-Host '  (the view is not initialised, or the page is not mapped in both)'
                    return
                }
                $mf = [BitConverter]::ToUInt64($out,16)
                $af = [BitConverter]::ToUInt64($out,24)
                $mp = [BitConverter]::ToUInt64($out,32)
                $ap = [BitConverter]::ToUInt64($out,40)
                $df = [BitConverter]::ToUInt64($out,48)
                $sl = [BitConverter]::ToInt64($out,56)
                Write-Host ("mem-view diff: gpa=0x{0:X} slot={1}" -f $a, $sl)
                Write-Host ("  MAIN : present={0} frame=0x{1:X}" -f $mp, $mf)
                Write-Host ("  ALT  : present={0} frame=0x{1:X}" -f $ap, $af)
                if ($df -eq 1) {
                    Write-Host '  VERDICT: SPLIT - an observer running on ALT sees a different frame'
                } else {
                    Write-Host '  VERDICT: IDENTICAL - both tables resolve this page the same way'
                }
                return
            }
            if ($op -eq 6) {
                Write-Host ("mem-view: cr3=0x{0:X} -> ncr3=0x{1:X}" -f $a, [BitConverter]::ToUInt64($out,0))
            } else {
                Write-Host ("mem-view: {0} {1}" -f $v, $(if([BitConverter]::ToUInt64($out,0)){'OK'}else{'FAILED'}))
            }
        }
        'link-hide' {
            # 9.452 (Tier 7.1): take the \\.\ name off the enumeration surface.
            #
            # usage: link-hide            (read back)
            #        link-hide on         (remove IoDeleteSymbolicLink)
            #        link-hide off        (restore IoCreateSymbolicLink)
            #
            # WHAT THIS BUYS AND WHAT IT DOES NOT
            #   buys     a `\\.\`-style enumeration no longer resolves the name -
            #            that is where user mode and most scanners look.
            #   does NOT hide the DEVICE. It stays in the driver's device list at
            #            \Device\YuanGuardHV. Calling that "invisible" would be the
            #            overclaim Tier 7.1 keeps warning about.
            #
            # WARNING: the rest of this client goes through \\.\YuanGuardHV. After
            # `on`, the client cannot reach the driver - use `off` from a session
            # that still holds the handle, or reload the driver.
            $op = 0
            if ($null -ne $Arg1) {
                $v = "$Arg1".ToLower()
                if ($v -eq 'on') { $op = 1 }
                elseif ($v -eq 'off') { $op = 2 }
                else { throw 'link-hide: use on|off' }
            }

            if ($op -ne 0) {
                $req = [BitConverter]::GetBytes([uint32]$op)
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82E)) `
                                      -InBytes $req -OutputLength 32
            } else {
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82E)) -OutputLength 32
            }

            $lp = [BitConverter]::ToUInt64($r, 0)
            $dp = [BitConverter]::ToUInt64($r, 8)
            $rc = [BitConverter]::ToInt64($r, 16)
            $ch = [BitConverter]::ToUInt64($r, 24)

            Write-Host ("link-hide: link_present={0}  device_present={1}  changes={2}" -f $lp, $dp, $ch)
            if ($rc -ne 0) {
                Write-Host ("  last op status = 0x{0:X8}" -f $rc)
            }
            if ($lp -eq 1) {
                Write-Host '  \\.\YuanGuardHV RESOLVES - enumerable.'
            } else {
                Write-Host '  \\.\YuanGuardHV does not resolve - name removed.'
                Write-Host '  (the DEVICE is still at \Device\YuanGuardHV - not hidden)'
            }
        }
        'share' {
            # 9.451 (Tier 2.4): the zero-copy shared window.
            #
            # The NPT is an identity map, so a frame the driver allocates is the
            # SAME frame a guest reaches by touching its physical address.
            # Nothing is copied - what this adds is the handshake and the proof.
            #
            # usage: share            (stats: PA, counters)
            #        share init       (bring the window up)
            #        share read       (consume one guest message)
            #        share write <kind> [arg]
            #        share reset
            #
            # NOTE ON TIER 7.1: this page is DELIBERATELY guest-visible. 7.1 hides
            # pages from the guest; this one exists so the guest can touch it. The
            # PA is printed so it can be audited against the 7.1 exclusion list
            # rather than quietly contradicting it.
            $op = 0; $ka = [uint64]0; $kb = [uint64]0
            if ($null -ne $Arg1) {
                $v = "$Arg1".ToLower()
                if ($v -eq 'init') { $op = 0 }
                elseif ($v -eq 'read') { $op = 1 }
                elseif ($v -eq 'reset') { $op = 3 }
                elseif ($v -eq 'write') {
                    $op = 2
                    if ($null -eq $Arg2) { throw 'share: write needs <kind> [arg]' }
                    # 9.479: ACCEPT 0x LIKE EVERY OTHER COMMAND IN THIS CLIENT.
                    #
                    # `[uint64]::Parse('0xCAFEBABE')` throws FormatException, so
                    # `share write 0x11 0xCAFEBABE` failed with a .NET parser error
                    # instead of doing the write - while `npt-view 0x...`,
                    # `sys-guard add 0x...` and `exit-mask` all accept hex. One
                    # command reading hex and its neighbour not doing so is how a
                    # client teaches people to distrust it.
                    #
                    # Done inline (not via a helper function) because a `function`
                    # declared inside this switch arm would leak into the caller's
                    # scope and stay defined for the rest of the session.
                    $ka = if ($Arg2 -match '^0[xX]') {
                              [uint64]::Parse($Arg2.Substring(2),
                                  [System.Globalization.NumberStyles]::HexNumber)
                          } else { [uint64]::Parse($Arg2) }
                    if ($null -ne $Arg3) {
                        $kb = if ($Arg3 -match '^0[xX]') {
                                  [uint64]::Parse($Arg3.Substring(2),
                                      [System.Globalization.NumberStyles]::HexNumber)
                              } else { [uint64]::Parse($Arg3) }
                    }
                }
                else { throw 'share: use init|read|write <kind> [arg]|reset' }
            }

            if ($op -ne 0 -or $null -ne $Arg1) {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$ka).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64]$kb).CopyTo($req, 16)
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82D)) `
                                      -InBytes $req -OutputLength 72
            } else {
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82D)) -OutputLength 72
            }

            $o0 = [BitConverter]::ToUInt64($r, 0)
            $o1 = [BitConverter]::ToUInt64($r, 8)
            $o2 = [BitConverter]::ToUInt64($r, 16)
            $o3 = [BitConverter]::ToUInt64($r, 24)
            $o4 = [BitConverter]::ToUInt64($r, 32)
            $o5 = [BitConverter]::ToUInt64($r, 40)
            $o6 = [BitConverter]::ToUInt64($r, 48)
            $o7 = [BitConverter]::ToUInt64($r, 56)
            $o8 = [BitConverter]::ToUInt64($r, 64)

            if ($op -eq 1) {
                if ($o0 -eq 1) {
                    Write-Host ("share read: GOT message kind={0} arg0={1} arg1={2} seq={3}" -f $o1, $o2, $o3, $o4)
                } else {
                    Write-Host 'share read: nothing new (seq unchanged or a write raced the read)'
                }
                Write-Host ("  window pa=0x{0:X}" -f $o6)
            } else {
                Write-Host ("share: up={0}  pa=0x{1:X}  page={2}  payload_max={3}" -f $o0, $o1, $o7, $o8)
                Write-Host ("  host writes={0} reads={1}  guest writes seen={2}  seq-mismatch={3}" -f $o2, $o3, $o5, $o4)
                Write-Host ("  last seq={0}" -f $o6)
                if ($o0 -eq 0) {
                    Write-Host '  window is DOWN - run: share init'
                }
            }
        }
        'sections' {
            # 9.455 (Tier 7.1): the driver's own PE sections, read-only.
            #
            # The last 7.1 item is "exclude the driver's data pages from the guest
            # NPT". That CANNOT be done for CODE pages - present=0 stops our own
            # fetch and there is no ALLOW loop (9.450b) - so the hide has to know
            # which sections are executable. This answers that and nothing else.
            #
            # parsed=0 means "treat every page as unhideable", NOT "nothing to
            # hide": guessing which pages are data is how a code page gets
            # excluded and the machine dies in a fetch fault.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82F)) -OutputLength 784

            $parsed = [BitConverter]::ToUInt64($out, 0)
            $pflag  = [BitConverter]::ToUInt64($out, 8)
            $nsec   = [BitConverter]::ToUInt64($out, 16)
            $isize  = [BitConverter]::ToUInt64($out, 24)
            $iunp   = [BitConverter]::ToUInt64($out, 32)

            $kind = switch ($pflag) { 1 {'PE32'} 2 {'PE32+'} default {'unknown'} }
            Write-Host ("sections: parsed={0}  fmt={1}  image=0x{2:X} byte  sections={3}" -f $parsed, $kind, $isize, $nsec)

            if ($parsed -eq 0) {
                Write-Host '  PARSE FAILED - treat every page as UNHIDEABLE (do not guess)'
                return
            }

            # 9.474: the IAT was located but NO section contains it. section-hide
            # refuses everything in that state (0x28), because hiding a page whose
            # IAT role we cannot see is exactly how 9.458 crashed
            # (rip=0 from `call [IAT slot]` reading a zeroed entry).
            if ($iunp -eq 1) {
                Write-Host '  *** IAT NOT PLACED IN ANY SECTION - section-hide will REFUSE everything'
                Write-Host '      (truncated section table or unusual linker layout; hiding is'
                Write-Host '       unsafe while we cannot tell which page holds the IAT)'
            }

            $hideable = 0
            $locked = 0
            for ($i = 0; $i -lt [int]$nsec; $i++) {
                # 7 qwords per entry (9.458 added has_iat), 8 bytes each.
                $b = 40 + $i * 56
                $lo = [BitConverter]::ToUInt64($out, $b)
                $hi = [BitConverter]::ToUInt64($out, $b + 8)
                $nm = ''
                for ($k = 0; $k -lt 8; $k++) {
                    $ch = ($lo -shr (8 * $k)) -band 0xFF
                    if ($ch -ne 0) { $nm += [char]$ch }
                }
                for ($k = 0; $k -lt 4; $k++) {
                    $ch = ($hi -shr (8 * $k)) -band 0xFF
                    if ($ch -ne 0) { $nm += [char]$ch }
                }
                $va  = [BitConverter]::ToUInt64($out, $b + 16)
                $sz  = [BitConverter]::ToUInt64($out, $b + 24)
                $ex  = [BitConverter]::ToUInt64($out, $b + 32)
                $iat = [BitConverter]::ToUInt64($out, $b + 48)

                $pages = [math]::Ceiling($sz / 4096)
                if ($ex -eq 1) {
                    $verdict = 'CODE - must NOT be hidden'
                    $locked += [int]$pages
                } elseif ($iat -eq 1) {
                    $verdict = 'HOLDS THE IAT - must NOT be hidden'
                    $locked += [int]$pages
                } else {
                    $verdict = 'data - hideable'
                    $hideable += [int]$pages
                }

                Write-Host ("  [{0}] {1,-9} va=0x{2:X6} size=0x{3:X6} ({4,3} pages)  {5}" -f $i, $nm, $va, $sz, $pages, $verdict)
            }
            Write-Host ("  totals: hideable={0} page(s)  must-stay-visible={1} page(s)" -f $hideable, $locked)
        }
        'section-hide' {
            # 9.456 (Tier 7.1): hide ONE data section of our own image.
            #
            # usage: section-hide <index>     (index comes from `sections`)
            #
            # WHY ONE AT A TIME, BY NAME
            #   Hiding all 62 data pages at once is one experiment with 62 chances
            #   to lock ourselves out, and a failure arrives as a bugcheck in
            #   whatever code touched the page first - not as "section X is unsafe".
            #
            # SUGGESTED ORDER: .reloc first (the loader consumed it, nothing reads
            # it afterwards), then .rdata/.pdata, and .data LAST (it holds live
            # state and is the one that can actually hurt).
            #
            # Refusals are named: 0x21 not parsed / 0x22 bad index /
            # 0x23 section is EXECUTABLE (refused on purpose) / 0x25 size zero /
            # 0x26 guard_add_va: APC disabled / 0x27 guard_add_va: bad VA.
            if ($null -eq $Arg1) { throw 'section-hide: usage: section-hide <index>' }
            $idx = [uint64]::Parse($Arg1)

            $req = New-Object byte[] 16
            [BitConverter]::GetBytes($idx).CopyTo($req, 0)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x830)) `
                                    -InBytes $req -OutputLength 32

            $ok  = [BitConverter]::ToUInt64($out, 0)
            $hid = [BitConverter]::ToUInt64($out, 8)
            $rc  = [BitConverter]::ToUInt64($out, 16)
            $e   = [BitConverter]::ToUInt64($out, 24)

            if ($ok -eq 1) {
                Write-Host ("section-hide: index={0} -> hid {1} page(s)" -f $e, $hid)
                if ($rc -ne 0) {
                    $rx = switch ($rc) {
                        0x25 { 'section size is ZERO - nothing to hide (wrong index?)' }
                        0x26 { 'guard_add_va refused: APC disabled in this context' }
                        0x27 { 'guard_add_va refused: bad VA (MmGetPhysicalAddress returned 0)' }
                        default { ("code 0x{0:X}" -f $rc) }
                    }
                    Write-Host ("  WHY ZERO: {0}" -f $rx)
                } else {
                    Write-Host '  verify with: sys-guard list   and   npt-view <pa of the page>'
                }
            } else {
                $why = switch ($rc) {
                    0x21 { 'not parsed - image headers unreadable' }
                    0x22 { 'index out of range' }
                    0x23 { 'section is EXECUTABLE - refused (no ALLOW loop to serve a fetch fault)' }
                    0x24 { 'guard table full' }
                    0x28 { 'section HOLDS OUR IAT - refused (hiding it would zero our own import calls)' }
                    0x29 { 'IAT NOT LOCATED in any section - refusing everything (no index will work)' }
                    default { ("code 0x{0:X}" -f $rc) }
                }
                Write-Host ("section-hide: index={0} REFUSED {1}" -f $e, $why)
            }
        }
        'pa-section' {
            # 9.508 (Tier 7.1): which of OUR OWN sections holds this physical page.
            #
            # usage: pa-section <hex_pa>
            #
            # WHY IT EXISTS: the .data hide needs to know what a page IS before
            # touching it. `sections` answers in RVAs; the NPT works in PAs; only
            # the kernel can join them, because only it knows where the image was
            # loaded. Guessing which page is data is exactly how 9.458 crashed
            # (hid its own IAT, then `call [IAT slot]` read 0 and jumped to 0).
            #
            # The answer is a CANDIDATE range, not a verdict - see the header note.
            # Confirm with npt-view before hiding anything.
            if ($null -eq $Arg1) { throw 'pa-section: usage: pa-section <hex_pa>' }
            $pa = [Convert]::ToUInt64(("$Arg1" -replace '^0[xX]',''), 16)
            $pa = $pa -band (-bnot 0xFFF)

            $req = New-Object byte[] 8
            [BitConverter]::GetBytes([uint64]$pa).CopyTo($req, 0)
            # 6 header + 32 sections * 5 = 166 qwords, rounded up generously.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x831)) `
                                    -InBytes $req -OutputLength 1408

            $parsed = [BitConverter]::ToUInt64($out, 0)
            $pflag  = [BitConverter]::ToUInt64($out, 8)
            $nsec   = [BitConverter]::ToUInt64($out, 16)
            $basepa = [BitConverter]::ToUInt64($out, 24)
            $endpa  = [BitConverter]::ToUInt64($out, 32)
            $found  = [BitConverter]::ToUInt64($out, 40)

            Write-Host ("pa-section: pa=0x{0:X}  parsed={1}  sections={2}" -f $pa, $parsed, $nsec)
            if ($parsed -eq 0) {
                Write-Host '  PARSE FAILED - no image span, so this page cannot be attributed.'
                return
            }
            if ($basepa -ne 0) {
                Write-Host ("  image PA span = [0x{0:X}, 0x{1:X})" -f $basepa, $endpa)
            }

            # 9.508c: NOT `-eq 0xFFFFFFFF`. PowerShell parses that literal as
            # Int32 -1, so an Int64 4294967295 never matches it and this branch
            # silently did not run - the script then used 4294967295 as a section
            # index and died on the cast. Compare against [uint64] 4294967295.
            $NONE = [uint64]4294967295
            if ($found -eq $NONE) {
                if ($pa -ge $basepa -and $pa -lt $endpa) {
                    Write-Host '  VERDICT: inside the image span but in NO parsed section'
                    Write-Host '           (a gap between sections, or the section table does not cover it)'
                } else {
                    Write-Host '  VERDICT: OUTSIDE the image - not ours'
                }
                return
            }

            $b = 48 + [int]$found * 40
            $lo   = [BitConverter]::ToUInt64($out, $b)
            $hi   = [BitConverter]::ToUInt64($out, $b + 8)
            $rva  = [BitConverter]::ToUInt64($out, $b + 16)
            $sz   = [BitConverter]::ToUInt64($out, $b + 24)
            $fl   = [BitConverter]::ToUInt64($out, $b + 32)

            $ex = ($fl -band 1) -ne 0
            $wr = ($fl -band 2) -ne 0
            $ia = ($fl -band 4) -ne 0

            # names are not in this reply; the index is, and `sections` prints names
            Write-Host ("  section [{0}]  rva=0x{1:X}  size=0x{2:X}  PA=[0x{3:X}, 0x{4:X})" -f
                $found, $rva, $sz, $lo, $hi)
            Write-Host ("  flags: executable={0}  writable={1}  has_iat={2}" -f $ex, $wr, $ia)

            if ($ex) {
                Write-Host '  VERDICT: CODE - must NOT be hidden (present=0 stops our own fetch)'
            } elseif ($ia) {
                Write-Host '  VERDICT: HOLDS THE IAT - must NOT be hidden (we call through it)'
            } else {
                Write-Host '  VERDICT: data candidate - hideable IN PRINCIPLE; confirm with npt-view first'
            }
        }
        'npt-raw' {
            # 9.510 (Tier 7.1): the RAW NPT entry for one page - and the observer
            # 9.509 said was missing.
            #
            # usage: npt-raw <hex_pa>            (read)
            #        npt-raw <hex_pa> a          (clear accessed)
            #        npt-raw <hex_pa> d          (clear dirty)
            #        npt-raw <hex_pa> ad         (clear both)
            #        npt-raw <hex_pa> p          (attempt to clear present -> REFUSED)
            #
            # WHY THIS MATTERS: a DECOY-hidden page keeps present=1, so a guest read
            # raises no #NPF and no counter moves. But the CPU SETS the entry's
            # A(accessed) bit when it walks it. So "was this hidden page read?"
            # is answerable - read A, clear it, wait, read again.
            #
            # Clearing is restricted to A and D by the driver: anything else comes
            # back as a refusal with the mask echoed, never applied.
            if ($null -eq $Arg1) { throw 'npt-raw: usage: npt-raw <hex_pa> [a|d|ad]' }
            $pa = [Convert]::ToUInt64(("$Arg1" -replace '^0[xX]',''), 16)
            $pa = $pa -band (-bnot 0xFFF)

            $clr = [uint64]0
            $what = 'read'
            if ($null -ne $Arg2) {
                $what = "$Arg2".ToLower()

                # 9.580 (ISSUES P2-3a): 'f' asks for a TLB flush in the SAME call.
                #
                # WHY IT IS A SUFFIX AND NOT A SEPARATE COMMAND: the A bit only
                # means anything after a flush, and "clear A then flush" has to be
                # one round trip or a reader can land between the two. Combining
                # them removes that race instead of documenting it.
                #
                # WHY IT IS NOT npt-remap: 9.579 used npt-remap as a flush and it
                # REPLACED the DECOY frame with the real one - the measurement
                # destroyed the thing it measured. This flag writes no entry.
                if ($what -match 'f') { $clr = $clr -bor (1L -shl 63) }
                if ($what -match 'a') { $clr = $clr -bor (1L -shl 5) }
                if ($what -match 'd') { $clr = $clr -bor (1L -shl 6) }
                if ($clr -eq 0) {
                    # not a|d|f: pass a mask outside A|D on purpose so the driver
                    # refuses and echoes it - the refusal is what this demonstrates.
                    $clr = [uint64]1
                }
            }

            $req = New-Object byte[] 16
            [BitConverter]::GetBytes([uint64]$pa).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$clr).CopyTo($req, 8)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x832)) `
                                    -InBytes $req -OutputLength 32

            $ok     = [BitConverter]::ToUInt64($out, 0)
            $before = [BitConverter]::ToUInt64($out, 8)
            $after  = [BitConverter]::ToUInt64($out, 16)
            $done   = [BitConverter]::ToUInt64($out, 24)

            if ($ok -eq 0) {
                Write-Host ("npt-raw: pa=0x{0:X}  NOT REACHABLE  (requested clear=0x{1:X})" -f $pa, $clr)
                if ($clr -ne 0) {
                    Write-Host '  (a mask outside A|D is refused; 0x1 here means the driver echoed it)'
                }
                return
            }

            $acc  = ($after  -band (1L -shl 5)) -ne 0
            $dty  = ($after  -band (1L -shl 6)) -ne 0
            $prs  = ($after  -band 1L) -ne 0
            $wrt  = ($after  -band 2L) -ne 0
            $nx   = ($after  -band (([uint64]1 -shl 63))) -ne 0
            $fr   = $after -band 0x000FFFFFFFFFF000
            $accB = ($before -band (1L -shl 5)) -ne 0
            $dtyB = ($before -band (1L -shl 6)) -ne 0

            # 9.580: `done` carries TWO different things now - the A/D mask that was
            # cleared, and (in bit 63) whether a flush happened. Splitting them here
            # matters: before this, the "cleared mask" line would have printed
            # 0x8000000000000020 for a plain "af" call and read as nonsense.
            $flushed = ($done -band (1L -shl 63)) -ne 0
            $doneAD  = $done -band 0x60

            Write-Host ("npt-raw: pa=0x{0:X}  mode={1}" -f $pa, $what)
            Write-Host ("  before = 0x{0:X16}  A={1} D={2}" -f $before, $accB, $dtyB)
            Write-Host ("  after  = 0x{0:X16}  A={1} D={2}" -f $after, $acc, $dty)
            Write-Host ("  entry: present={0} writable={1} nx={2} frame=0x{3:X}" -f $prs, $wrt, $nx, $fr)
            if ($doneAD -ne 0) { Write-Host ("  cleared mask = 0x{0:X}  (A={1} D={2})" -f $doneAD,
                (($doneAD -band (1L -shl 5)) -ne 0), (($doneAD -band (1L -shl 6)) -ne 0)) }
            if ($flushed) { Write-Host '  TLB flushed on every live core - mapping untouched' }
            if ($doneAD -eq 0 -and $clr -ne 0 -and -not $flushed) {
                Write-Host '  clear NOT applied (write refused, or large page)' }
        }
        'npt-scan' {
            # 9.511 (Tier 7.1): read (or clear) the A/D bits over a PAGE RANGE.
            #
            # usage: npt-scan <hex_start> <pages>          (read)
            #        npt-scan <hex_start> <pages> clear    (clear A|D per page)
            #
            # WHY IT EXISTS: npt-raw is one page per call, so measuring the 54
            # .data pages cost 109 round trips (~1.5 h). This does it in one.
            #
            # WHAT THE NUMBERS MEAN: A(accessed) is set BY THE CPU when it walks
            # that NPT entry. A DECOY-hidden page stays present, so a guest read
            # still walks it and still sets A - that is the whole observer.
            # D(dirty) is set on a WRITE. Neither is set for our own accesses
            # (we use host CR3), so a set bit means a GUEST touched the page.
            #
            # THE PREREQUISITE, and it is not optional: TLB hits SUPPRESS the walk,
            # so a page already in the TLB will never re-set A. Clear A, then force
            # a flush (npt-remap any page sets TlbControl=1), then observe.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'npt-scan: usage: npt-scan <hex_start> <pages> [clear]' }
            $start = [Convert]::ToUInt64(("$Arg1" -replace '^0[xX]',''), 16)
            $start = $start -band (-bnot 0xFFF)
            $pages = [uint64]::Parse($Arg2)
            if ($pages -lt 1 -or $pages -gt 512) { throw 'npt-scan: pages must be 1..512' }

            $op = [uint64]0
            $what = 'read'
            if ($null -ne $Arg3 -and "$Arg3".ToLower() -eq 'clear') { $op = [uint64]1; $what = 'clear' }

            $req = New-Object byte[] 24
            [BitConverter]::GetBytes([uint64]$start).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$pages).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$op).CopyTo($req, 16)

            # 2 header + 512 entries = 514 qwords = 4112 bytes; ask for 8192.
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x833)) `
                                    -InBytes $req -OutputLength 8192

            $visited = [BitConverter]::ToUInt64($out, 0)
            $requested = [BitConverter]::ToUInt64($out, 8)

            Write-Host ("npt-scan: start=0x{0:X}  pages={1}  mode={2}" -f $start, $pages, $what)
            if ($visited -lt $requested) {
                Write-Host ("  *** CLAMPED: visited {0} of {1} - the reply ran out of room" -f $visited, $requested)
            }

            if ($op -eq 1) {
                Write-Host ("  cleared A|D on {0} page(s); the values below are what the hardware" -f $visited)
                Write-Host '  had recorded BEFORE the clear.'
            }

            $accCount = 0
            $dtyCount = 0
            $unreach = 0
            for ($i = 0; $i -lt [int]$visited; $i++) {
                $e = [BitConverter]::ToUInt64($out, 16 + $i * 8)
                $pa = $start + ([uint64]$i * 4096)
                if ($e -eq 0) {
                    $unreach++
                    Write-Host ("  [0x{0:X}] --  NOT REACHABLE" -f $pa)
                    continue
                }
                $a = ($e -band (1L -shl 5)) -ne 0
                $d = ($e -band (1L -shl 6)) -ne 0
                $p = ($e -band 1L) -ne 0
                if ($a) { $accCount++ }
                if ($d) { $dtyCount++ }
                Write-Host ("  [0x{0:X}] A={1,-5} D={2,-5} present={3,-5} frame=0x{4:X}" -f
                    $pa, $a, $d, $p, ($e -band 0x000FFFFFFFFFF000))
            }

            Write-Host ("  summary: visited={0}/{1}  A-set={2}  D-set={3}  unreachable={4}" -f
                $visited, $requested, $accCount, $dtyCount, $unreach)
            if ($accCount -eq 0 -and $op -eq 0) {
                Write-Host '  NOTE: zero A-set. That is a claim, not a default - check the TLB'
                Write-Host '        prerequisite above before believing it.'
            }
        }
        'npt-view' {
            # 9.450 (Tier 7.1): what would a GUEST see at this physical page.
            #
            # The NPT is an identity map, so one PA is one GPA. Read-only: this
            # never writes an entry, so it is safe to call on a page mid-hide.
            #
            # usage: npt-view <hex_pa>
            #
            # HOW TO READ IT
            #   guest    present=0 means the guest CANNOT reach this frame - that is
            #            what hiding means here.
            #   host     must still be 1, or we locked OURSELVES out. The pair
            #            (guest=0, host=1) is correct hiding; (0,0) is the 9.343
            #            failure; (1,*) means not hidden at all.
            if ($null -eq $Arg1) { throw 'npt-view: usage: npt-view <hex_pa>' }
            $pa = [Convert]::ToUInt64(($Arg1 -replace '^0x',''), 16)
            $req = [BitConverter]::GetBytes([uint64]$pa)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x82C)) `
                                     -InBytes $req -OutputLength 56

            $pres = [BitConverter]::ToUInt64($out, 0)
            $perm = [BitConverter]::ToUInt64($out, 8)
            $frame = [BitConverter]::ToUInt64($out, 16)
            $large = [BitConverter]::ToUInt64($out, 24)
            $hostv = [BitConverter]::ToUInt64($out, 32)
            $code  = [BitConverter]::ToUInt64($out, 40)
            $decoy = [BitConverter]::ToUInt64($out, 48)

            if ($code -ne 0) {
                Write-Host ("npt-view: pa=0x{0:X} -> state=0x{1:X} (not identity mapped)" -f $pa, $code)
                return
            }

            $permStr = @()
            if ($perm -band 1) { $permStr += 'R' }
            if ($perm -band 2) { $permStr += 'W' }
            if ($perm -band 4) { $permStr += 'X' }
            if ($permStr.Count -eq 0) { $permStr = @('none') }

            Write-Host ("npt-view: pa=0x{0:X}" -f $pa)
            Write-Host ("  guest   : present={0}  perm={1}" -f $pres, ($permStr -join ''))
            Write-Host ("  frame   : 0x{0:X}  large={1}" -f $frame, $large)
            Write-Host ("  host    : {0}" -f $hostv)

            # 9.459: a hidden page can keep present=1 (DECOY). The test is not
            # "is it present" but "does it still resolve to its own frame".
            if ($large -eq 1) {
                Write-Host '  VERDICT : LARGE PAGE - not split, so the 4K page is not hidden'
                Write-Host '            (frame shown is the 2MB base, not this page)'
            } elseif ($pres -eq 0) {
                if ($hostv -eq 1) {
                    Write-Host '  VERDICT : HIDDEN (UNMAP) - guest excluded, our access intact.'
                } else {
                    Write-Host '  VERDICT : LOCKED OUT - guest and host both excluded (9.343).'
                }
            } elseif ($decoy -eq 1) {
                Write-Host '  VERDICT : HIDDEN (DECOY) - entry stays present but points at a'
                Write-Host '            zeroed frame; the guest reads zeros, not our data.'
            } else {
                Write-Host '  VERDICT : VISIBLE to the guest - not hidden.'
            }
        }
        'npt-remap' {
            # Tier 4 prerequisite (2026-10-11): rewrite one NPT entry so a GPA
            # points at a different frame, then let the caller observe whether
            # the guest actually sees the change.
            #
            # This answers a question rather than shipping a feature. 9.297/
            # 9.298 proved NPT *permission* flips are not observed on this CPU;
            # a remap changes the same GPA->SPA translation the CPU may have
            # cached, so split-view (4.1), cross-process aliasing (4.3) and
            # frame takeover (4.5) all rest on whether this works.
            #
            # usage: npt-remap <hex_gpa> <hex_spa> [alt]
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'npt-remap: usage: npt-remap <hex_gpa> <hex_spa> [alt]'
            }
            $gpa = [Convert]::ToUInt64(("$Arg1" -replace '^0[xX]',''), 16)
            $spa = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''), 16)
            $mode = 0
            if ($null -ne $Arg3 -and "$Arg3" -eq 'alt') { $mode = 1 }

            $req = New-Object byte[] 24
            [BitConverter]::GetBytes([uint64]$gpa).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint64]$spa).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint32]$mode).CopyTo($req, 16)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81E)) `
                                    -InBytes $req -OutputLength 24
            $ok   = [BitConverter]::ToUInt64($out, 0)
            $prev = [BitConverter]::ToUInt64($out, 8)
            $new  = [BitConverter]::ToUInt64($out, 16)
            Write-Host ("npt-remap: gpa=0x{0:X} prev=0x{1:X} -> spa=0x{2:X} ok={3} mode={4}" -f
                        $gpa, $prev, $new, $ok, $(if($mode){'alt'}else{'main'}))
        }
        'mem-island' {
            # Phase 6 (2026-10-11): island (direct-map) access.
            #
            # The NPF handler runs at DISPATCH with GIF=0 and cannot call any
            # of the transfer primitives: MmCopyMemory is APC_LEVEL max,
            # MmMapLockedPagesSpecifyCache and MmMapIoSpace are PASSIVE, and
            # MmGetVirtualForPhysical only maps system pages. What is left is
            # the kernel's direct map - reading a frame becomes a plain load
            # at (base + pa), which works at any IRQL.
            #
            # The base is not exported, so it is derived from two (VA, PA)
            # pairs that must agree, then cached.
            #   mem-island                          read diagnostics
            #   mem-island init <va_a> <pa_a> <va_b> <pa_b>
            #   mem-island read <hex_pa> [len]      island read probe
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81D)) -OutputLength 64
                $rdy = [BitConverter]::ToUInt64($out, 0)
                $base = [BitConverter]::ToUInt64($out, 8)
                Write-Host ("mem-island: ready={0} base=0x{1:X}" -f $rdy, $base)
                Write-Host ("  reads={0} writes={1} refusals={2} probes={3}" -f `
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24),
                    [BitConverter]::ToUInt64($out,32), [BitConverter]::ToUInt64($out,40))
                return
            }
            $v = "$Arg1".ToLower()
            if ($v -eq 'init') {
                if ($null -eq $Arg5) { throw 'mem-island init: usage: mem-island init <va_a> <pa_a> <va_b> <pa_b>' }
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint64][Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64][Convert]::ToUInt64(("$Arg3" -replace '^0[xX]',''),16)).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64][Convert]::ToUInt64(("$Arg4" -replace '^0[xX]',''),16)).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64][Convert]::ToUInt64(("$Arg5" -replace '^0[xX]',''),16)).CopyTo($req, 24)
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81D)) -InBytes $req | Out-Null
                Write-Host 'mem-island: base discovered and validated'
                return
            }
            if ($v -eq 'read') {
                if ($null -eq $Arg2) { throw 'mem-island read: usage: mem-island read <hex_pa> [len]' }
                $pa = [Convert]::ToUInt64(("$Arg2" -replace '^0[xX]',''),16)
                $len = 8
                if ($null -ne $Arg3) { $len = [uint32]::Parse($Arg3) }
                $req = New-Object byte[] 16
                [BitConverter]::GetBytes([uint64]$pa).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint64]$len).CopyTo($req, 8)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81D)) -InBytes $req -OutputLength 64
                $ok = [BitConverter]::ToUInt64($out, 0)
                $n  = [BitConverter]::ToUInt64($out, 8)
                if (-not $ok) { Write-Host ("mem-island read: REFUSED pa=0x{0:X}" -f $pa); return }
                $hex = (16..(16+$n-1) | ForEach-Object { '{0:X2}' -f $out[$_] }) -join ' '
                Write-Host ("mem-island read: pa=0x{0:X} n={1} bytes={2}" -f $pa, $n, $hex)
                return
            }
            throw 'mem-island: usage: mem-island [init ...|read <pa> [len]]'
        }
        'mem-scan-rev' {
            # Phase 4b (2026-10-11): reverse scan - find the VAs mapping a frame.
            # Forward scan asks "what is at this VA"; this asks "who points at
            # this frame". Engine A cannot express the second question: it has
            # no physical-address interface to search with.
            # usage: mem-scan-rev <pid> <hex_pa> [max] [start] [end]
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'mem-scan-rev: usage: mem-scan-rev <pid> <hex_pa> [max] [start] [end]'
            }
            $tpid = [uint32]::Parse($Arg1)
            $tpa  = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]',''), 16)
            $maxR = 32
            if ($null -ne $Arg3) { $maxR = [uint32]::Parse($Arg3) }
            $rs = [uint64]0
            $re = [uint64]0
            if ($null -ne $Arg4 -and "$Arg4" -ne '') { $rs = [Convert]::ToUInt64(("$Arg4" -replace '^0[xX]',''),16) }
            if ($null -ne $Arg5 -and "$Arg5" -ne '') { $re = [Convert]::ToUInt64(("$Arg5" -replace '^0[xX]',''),16) }

            $req = New-Object byte[] 32
            [BitConverter]::GetBytes($tpid).CopyTo($req, 0)
            [BitConverter]::GetBytes([uint32]$maxR).CopyTo($req, 4)
            [BitConverter]::GetBytes([uint64]$tpa).CopyTo($req, 8)
            [BitConverter]::GetBytes([uint64]$rs).CopyTo($req, 16)
            [BitConverter]::GetBytes([uint64]$re).CopyTo($req, 24)

            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81C)) `
                                    -InBytes $req -OutputLength (24 + $maxR * 8)
            $ok   = [BitConverter]::ToUInt64($out, 0)
            $hits = [BitConverter]::ToUInt64($out, 8)
            $vis  = [BitConverter]::ToUInt64($out, 16)
            if (-not $ok) { Write-Host 'mem-scan-rev: FAILED'; return }
            Write-Host ("mem-scan-rev: pa=0x{0:X} hits={1} pages_visited={2}" -f $tpa, $hits, $vis)
            for ($i = 0; $i -lt $hits; $i++) {
                $va = [BitConverter]::ToUInt64($out, 24 + $i*8)
                Write-Host ("  va=0x{0:X}" -f $va)
            }
        }
        'mem-coop' {
            # Phase 7 (2026-10-11): guard cooperation diagnostics.
            # A write to a page the sync guard protects is normally undone by
            # its next poll (the poll compares against a snapshot and restores
            # on any difference). The coop path tells the guard the change is
            # deliberate and refreshes its baseline first, so our write
            # persists while protection stays armed. This reports how often
            # that happened.
            if ($null -eq $Arg1) {
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81B)) -OutputLength 40
                Write-Host ("mem-coop: notifies={0} guarded={1} unguarded={2} rollbacks_avoided={3}" -f `
                    [BitConverter]::ToUInt64($out,0), [BitConverter]::ToUInt64($out,8),
                    [BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24))
                return
            }
            if ("$Arg1" -eq 'reset') {
                Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x81B)) `
                                 -InBytes ([BitConverter]::GetBytes([uint32]2)) | Out-Null
                Write-Host 'mem-coop: stats reset'
                return
            }
            throw 'mem-coop: usage: mem-coop [reset]'
        }
        'scan-pid' {
            # 206-C5 pilot helper: enumerate a foreign process's committed
            # PRIVATE read-write pages (VirtualQueryEx; kernel-mediated read,
            # never hits the NPT write protection). Pure userland - the ctl
            # device handle is opened only because this tool always requires
            # the driver service to be present.
            if ($null -eq $Arg1) { throw 'scan-pid: usage: scan-pid <pid> [count]' }
            $pidVal = [uint32]::Parse($Arg1)
            $max = if ($null -ne $Arg2) { [int]$Arg2 } else { 16 }
            $h = [YghvMem]::OpenProcess(0x0438, 0, $pidVal)  # QUERY|VM_READ|VM_OP
            if ($h -eq [IntPtr]::Zero) {
                throw ("scan-pid: OpenProcess {0} failed, err {1}" -f
                    $pidVal, [Runtime.InteropServices.Marshal]::GetLastWin32Error())
            }
            try {
                $addr = [UInt64]0
                $found = 0
                $scanned = 0
                while ($found -lt $max -and $scanned -lt 100000) {
                    $scanned++
                    $mbi = [YghvMem]::VirtualQueryEx($h, [IntPtr][Int64]$addr)
                    $rsize = [UInt64]$mbi.RegionSize.ToInt64()
                    if ($rsize -eq 0) { break }
                    $state = $mbi.State
                    $prot = $mbi.Protect
                    $type = $mbi.Type
                    $base = [UInt64]$mbi.BaseAddress.ToInt64()
                    if ($state -eq 0x1000 -and $type -eq 0x20000 -and
                        ($prot -eq 0x04 -or $prot -eq 0x40) -and
                        $base -ge 0x10000) {
                        # MEM_COMMIT + MEM_PRIVATE + PAGE_READWRITE(4) or
                        # PAGE_READWRITE+GUARD-adjacent RWX(40); skip low VAs
                        Write-Host ("scan-pid: va=0x{0:X} size=0x{1:X}" -f
                            $base, $rsize)
                        $found++
                    }
                    $addr = $base + $rsize
                    if ($addr -ge 0x800000000000) { break }
                }
                Write-Host ("scan-pid: pid={0} regions={1}" -f $pidVal, $found)
            } finally {
                [YghvMem]::CloseHandle($h) | Out-Null
            }
        }
        'wpm-write' {
            # 206-C5 pilot: cross-process write via the kernel API
            # (WriteProcessMemory). Under the current verdict semantics this
            # is a cpl=0 write with the TARGET's CR3 attached (MmCopyVirtual
            # Memory), so it takes the cpl==0/own-CR3 ALLOW branch and LANDS
            # by design - run_c17 documents this as the known kernel-mediated
            # trust gap, not as a failure.
            if ($null -eq $Arg1 -or $null -eq $Arg2 -or $null -eq $Arg3) {
                throw 'wpm-write: usage: wpm-write <pid> <hex_va> <hex_val>'
            }
            $pidVal = [uint32]::Parse($Arg1)
            $va = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]', ''), 16)
            $val = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
            $h = [YghvMem]::OpenProcess(0x0438, 0, $pidVal)
            if ($h -eq [IntPtr]::Zero) {
                throw ("wpm-write: OpenProcess {0} failed, err {1}" -f
                    $pidVal, [Runtime.InteropServices.Marshal]::GetLastWin32Error())
            }
            try {
                $bytes = [BitConverter]::GetBytes([UInt64]$val)
                $written = [UInt32]0
                $ok = [YghvMem]::WriteProcessMemory($h, [IntPtr][Int64]$va,
                    $bytes, [UInt32]8, [ref]$written)
                if ($ok) {
                    Write-Host ("wpm-write: pid={0} va=0x{1:X} WROTE {2} bytes" -f
                        $pidVal, $va, $written)
                } else {
                    Write-Host ("wpm-write: pid={0} va=0x{1:X} FAILED err=0x{2:X}" -f
                        $pidVal, $va,
                        [Runtime.InteropServices.Marshal]::GetLastWin32Error())
                }
                $rb = New-Object byte[] 8
                $read = [UInt32]0
                if ([YghvMem]::ReadProcessMemory($h, [IntPtr][Int64]$va, $rb,
                        [UInt32]8, [ref]$read)) {
                    Write-Host ("wpm-write: readback=0x{0:X}" -f
                        [BitConverter]::ToUInt64($rb, 0))
                } else {
                    Write-Host ("wpm-write: readback FAILED err=0x{0:X}" -f
                        [Runtime.InteropServices.Marshal]::GetLastWin32Error())
                }
            } finally {
                [YghvMem]::CloseHandle($h) | Out-Null
            }
        }
        'wpm-read' {
            # 9.299 (C line): pure read of a target's 8 bytes - NO write.
            # Needed to verify the sync guard's rollback: a write-based probe
            # (wpm-write with value 0) perturbs the page it is trying to
            # measure, and reads back before the 50ms poll can act.
            if ($null -eq $Arg1 -or $null -eq $Arg2) {
                throw 'wpm-read: usage: wpm-read <pid> <hex_va>'
            }
            $pidVal = [uint32]::Parse($Arg1)
            $va = [Convert]::ToUInt64(($Arg2 -replace '^0[xX]', ''), 16)
            $h = [YghvMem]::OpenProcess(0x0410, 0, $pidVal)   # PROCESS_VM_READ
            if ($h -eq [IntPtr]::Zero) {
                throw ("wpm-read: OpenProcess {0} failed, err {1}" -f
                    $pidVal, [Runtime.InteropServices.Marshal]::GetLastWin32Error())
            }
            try {
                $rb = New-Object byte[] 8
                $read = [UInt32]0
                if ([YghvMem]::ReadProcessMemory($h, [IntPtr][Int64]$va, $rb,
                    [UInt32]8, [ref]$read)) {
                    Write-Host ("wpm-read: pid={0} va=0x{1:X} value=0x{2:X}" -f
                        $pidVal, $va, [BitConverter]::ToUInt64($rb, 0))
                } else {
                    Write-Host ("wpm-read: pid={0} va=0x{1:X} READ FAILED err=0x{2:X}" -f
                        $pidVal, $va, [Runtime.InteropServices.Marshal]::GetLastWin32Error())
                }
            } finally {
                [YghvMem]::CloseHandle($h) | Out-Null
            }
        }
        'proc' {
            # 9.591: process and thread control (IOCTL 0x838).
            #
            # One request struct carries every op, so the driver side is a single
            # switch:
            #   ULONG op; ULONG pid; ULONG_PTR arg0; ULONG arg1; ULONG flags;
            #   UCHAR name[32];
            #
            # Every call below asks for the FULL 4096-byte reply even when it only
            # reads the header. The handler gates its write on out_len, and
            # ioctl_buffer_size.ps1 refuses a call that reads past offset 0 while
            # asking for less than YGHV_PROC_OUT_QWORDS - for good reason: a short
            # ask that happens to work today is the defect that ships tomorrow.
            #
            # usage:
            #   proc                            process list (snapshot)
            #   proc <pid>                      one process by pid
            #   proc offsets                    where the offset table landed
            #   proc sig                        signature-scan counters
            #   proc threads <pid> [max] [system]  thread list of one process;
            #                                   'system' unlocks pid 0/4 (refused by
            #                                   default). YGHV_ALLOW_SYSTEM=1 does
            #                                   the same for EVERY proc command.
            #   proc prot <pid> <hex>           rewrite the protection byte
            #   proc suspend <pid>              freeze every thread
            #   proc resume <pid>               thaw
            #   proc term <pid> [clearp|force|first-fail] [code]   first-fail = test hook: fail attempt 1 on purpose so the FORCE retry can be proven on any safe process (refused on pid 0/4)
            #                                   terminate; clearp drops protection
            #                                   first, force clears AND retries once
            #   proc token <src_pid> [dst_pid]  read the primary token (hand-off
            #                                   refused since 9.618: it bugcheck 0x18)
            #   proc hide <pid> | proc unhide <pid>
            #                                   refused since 9.608, now with a reason
            #   proc notify [max]               recent process create/exit events
            #   proc disguise <pid> <name>      rename the process image (15 bytes max)

            # 9.608: 64-bit fields must be split with MODULO, not -band.
            #
            # The old formatter did  $e0 -band 0xFFFFFFFF , which promotes to a
            # SIGNED 64-bit value: a legitimate pid|ppid pair like 0x400000094
            # came out negative, and the [uint32] cast then threw "value too
            # large or too small for UInt32". The driver was returning correct
            # data; the formatter refused to print it -- and because the
            # exception is raised while building the -f arguments, the whole
            # proc command died on its FIRST entry: 120 processes reported,
            # zero shown.
            #
            # Arithmetic modulo 2^32 stays unsigned at every step.
            function Split-ProcQword([uint64]$v) {
                # 9.628 -- delegates to the file-level splitter. The modulo form
                # that used to live here is exact only while the value fits in a
                # double's 53 bits, which is "usually" for a pid and "never" for
                # a number somebody deliberately made large.
                return @((Get-QwordLo32 $v), (Get-QwordHi32 $v))
            }
            function Show-ProcEntry([byte[]]$buf, [int]$at) {
                $e0 = [BitConverter]::ToUInt64($buf, $at)
                $e1 = [BitConverter]::ToUInt64($buf, $at + 8)
                $e2 = [BitConverter]::ToUInt64($buf, $at + 16)
                $e3 = [BitConverter]::ToUInt64($buf, $at + 24)
                $a = Split-ProcQword $e0
                $b = Split-ProcQword $e1
                Write-Host ("  pid={0,-6} ppid={1,-6} prot=0x{2:X2} type={3} signer={4} exit=0x{5:X8} base=0x{6:X} flags=0x{7:X}" -f $a[0], $a[1], [uint32]($b[0] % 256), [uint32](($b[0] / 65536) % 8), [uint32](($b[0] / 256) % 16), $b[1], $e2, $e3)
            }

            if ($null -eq $Arg1) {
                $req = New-ProcReq 0 0 120 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                $count = [BitConverter]::ToUInt64($out, 8)
                Write-Host ("proc: {0} process(es), offset mask 0x{1:X}" -f  $count, [BitConverter]::ToUInt64($out, 16))
                for ($i = 0; $i -lt [int]$count; $i++) { Show-ProcEntry $out (32 + $i * 32) }
                return
            }

            $v = "$Arg1".ToLower()

            if ($v -eq 'offsets') {
                $req = New-ProcReq 5 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                Write-Host ("proc offsets: derived=0x{0:X} validated=0x{1:X} failures={2} build={3}" -f  [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16),  [BitConverter]::ToUInt64($out, 24), [BitConverter]::ToUInt64($out, 32))
                # 9.630 -- THIS LINE WAS MISLABELLED, and had been since 9.608e
                # added the real values to the driver.
                #
                # o[5], o[6] and o[7] are the LINKS-PROBE DIAGNOSTICS:
                #   o[5] = best good nodes walked
                #   o[6] = best closed (1 if the circle closed)
                #   o[7] = (reason << 16) | best_off
                # and the three labels printed over them were thread_list_head,
                # token and thread_list_entry. Measured on this machine before the
                # fix: "thread_list_head=0x89 token=0x0 thread_list_entry=0xA0350"
                # -- 0x89 is a node count, 0x0 is "the circle never closed", and
                # 0xA0350 is (10 << 16) | 0x350, i.e. reason 10 at offset 0x350.
                # A reader who trusted the labels would conclude the thread list
                # head sat at 0x89.
                #
                # The derived offsets are o[8]..o[13], and nothing printed them.
                # This is 9.626's shape again: the driver grew a field, the client
                # never learned to read it, and the old line kept producing
                # numbers that looked like answers.
                Write-Host ("proc offsets: unique_process_id=0x{0:X} active_process_links=0x{1:X} thread_list_head=0x{2:X}" -f [BitConverter]::ToUInt64($out, 64), [BitConverter]::ToUInt64($out, 72), [BitConverter]::ToUInt64($out, 80))
                Write-Host ("proc offsets: thread_list_entry=0x{0:X} thread_process=0x{1:X} token=0x{2:X}" -f [BitConverter]::ToUInt64($out, 88), [BitConverter]::ToUInt64($out, 96), [BitConverter]::ToUInt64($out, 104))
                Write-Host ("proc offsets probe: best_good={0} best_closed={1} reason={2} best_off=0x{3:X}" -f [BitConverter]::ToUInt64($out, 40), [BitConverter]::ToUInt64($out, 48), (([BitConverter]::ToUInt64($out, 56) -shr 16) -band 0xFFFF), ([BitConverter]::ToUInt64($out, 56) -band 0xFFFF))
                return
            }

            if ($v -eq 'sig') {
                $req = New-ProcReq 6 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                Write-Host ("proc sig: scans={0} bytes={1} hits={2} faults={3} bad_module={4} selftest_ok={5} selftest_fail={6}" -f  [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16),  [BitConverter]::ToUInt64($out, 24), [BitConverter]::ToUInt64($out, 32),  [BitConverter]::ToUInt64($out, 40), [BitConverter]::ToUInt64($out, 48),  [BitConverter]::ToUInt64($out, 56))
                return
            }

            if ($v -eq 'threads') {
                if ($null -eq $Arg2) { throw 'proc threads: usage: proc threads <pid> [max] [system]' }
                $tp = [uint32]::Parse($Arg2)
                $mx = [uint32]240
                # 9.627 -- 'system' is the client's first door to a flag the
                # driver has always had. YGHV_PROC_F_ALLOW_SYSTEM is the only
                # way to ask about pid 0/4, and until now the shipped
                # client had no syntax for it at all: op7 on the System process
                # always came back as Win32 0x5, which reads like a broken op
                # rather than a deliberate refusal. The refusal stays the
                # default -- typing 'system' is the operator saying which pid
                # they mean. The bit is 0x100, not 0x1 -- op 4 owns the low bits
                # (9.629).
                $fl = [uint32]0
                foreach ($a in @($Arg3, $Arg4)) {
                    if ($null -eq $a) { continue }
                    if ("$a".ToLower() -eq 'system') { $fl = $fl -bor 0x100 } else { $mx = [uint32]::Parse($a) }
                }
                $req = New-ProcReq 7 $tp $mx 0 $fl
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                $count = [BitConverter]::ToUInt64($out, 8)
                Write-Host ("proc threads: pid={0} {1} thread(s)" -f $tp, $count)
                # 9.627 -- the same 0xFFFFFFFF trap as 9.608, in the one place it
                # survived. 0xFFFFFFFF is Int32 -1 here, so "-band" promotes the
                # qword to SIGNED int64: a tid|pid pair came back as 41832981474520
                # and the [uint32] cast threw "value too large or too small for
                # UInt32". The header line had already printed, so the command
                # looked like it worked and only the entries were missing -- and
                # the driver was answering correctly the whole time.
                for ($i = 0; $i -lt [int]$count; $i++) {
                    $t0 = [BitConverter]::ToUInt64($out, 32 + $i * 16)
                    $t1 = [BitConverter]::ToUInt64($out, 32 + $i * 16 + 8)
                    Write-Host ("  tid={0,-6} pid={1,-6} freeze={2} state={3}" -f (Get-QwordLo32 $t0), (Get-QwordHi32 $t0), (Get-QwordLo32 $t1), (Get-QwordHi32 $t1))
                }
                return
            }

            if ($v -eq 'prot') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'proc prot: usage: proc prot <pid> <hex_level>' }
                $pp = [uint32]::Parse($Arg2)
                $lv = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $req = New-ProcReq 2 $pp $lv 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                $okp = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("proc prot: pid={0} old=0x{1:X2} verify=0x{2:X2} want=0x{3:X2} {4}" -f  $pp, [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16),  [BitConverter]::ToUInt64($out, 24), $(if ($okp -ne 0) { 'OK' } else { 'MISMATCH' }))
                return
            }

            if ($v -eq 'suspend' -or $v -eq 'resume') {
                if ($null -eq $Arg2) { throw ('proc {0}: usage: proc {0} <pid>' -f $v) }
                $sp = [uint32]::Parse($Arg2)
                $want = [uint32]1
                if ($v -eq 'resume') { $want = [uint32]0 }
                $req = New-ProcReq 3 $sp $want 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                Write-Host ("proc {0}: pid={1} status=0x{2:X8} {3}" -f  $v, $sp, [BitConverter]::ToUInt64($out, 8), $(if ([BitConverter]::ToUInt64($out, 0) -ne 0) { 'OK' } else { 'FAILED' }))
                return
            }

            if ($v -eq 'term') {
                if ($null -eq $Arg2) { throw 'proc term: usage: proc term <pid> [clearp|force|first-fail] [exit_code]' }
                $tp = [uint32]::Parse($Arg2)
                $fl = [uint32]0
                $ex = [uint32]0
                # 9.620 -- the flags were a single bit and the third word was
                # read as an exit code or ignored. Both switches are now
                # accepted in any order, and "force" implies the clear.
                $sawForce = $false
                foreach ($a in @($Arg3, $Arg4)) {
                    if ($null -eq $a) { continue }
                    switch ("$a".ToLower()) {
                        'clearp'     { $fl = $fl -bor 1 }
                        'force'      { $fl = $fl -bor 2; $sawForce = $true }
                        'first-fail' { $fl = $fl -bor 0x203; $sawForce = $true }
                        default      { $ex = [uint32]::Parse($a) }
                    }
                }
                if ($sawForce) { $fl = $fl -bor 1 }
                $req = New-ProcReq 4 $tp 0 $ex $fl
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                # 9.620 -- q2 is a bit field now, not a boolean: bit0 cleared,
                # bit1 a forced retry happened, bit2 the retry won.
                $tmFlags = [BitConverter]::ToUInt64($out, 16)
                $tmNote = @()
                if ($tmFlags -band 1) { $tmNote += 'prot cleared' }
                if ($tmFlags -band 2) { $tmNote += $(if ($tmFlags -band 4) { 'forced retry won' } else { 'forced retry failed' }) }
                if ($tmFlags -band 8) { $tmNote += 'attempt 1 simulated to fail' }
                if ($tmNote.Count -eq 0) { $tmNote += 'no retry' }
                Write-Host ("proc term: pid={0} status=0x{1:X8} flags=0x{2:X} old_prot=0x{3:X2} {4} [{5}]" -f  $tp, [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16),  [BitConverter]::ToUInt64($out, 24), $(if ([BitConverter]::ToUInt64($out, 0) -ne 0) { 'TERMINATED' } else { 'FAILED' }), ($tmNote -join ', '))
                return
            }

            if ($v -eq 'tokfields') {
                #
                # 9.733: LOCATE the three token fields, do not claim them.
                #
                # Measured history of this op, both shapes wrong:
                #   - three adjacent dwords with tiny ranges matched base=+0xC0 and
                #     reported Low(1)/8192 while Windows said High/session 1;
                #   - requiring all three to equal an oracle refused, proving the
                #     three fields are not adjacent dwords.
                # So the driver now reports WHERE each oracle value occurs and draws
                # no conclusion; this side prints the lists.
                #
                if ($null -eq $Arg2) { throw 'proc tokfields: usage: proc tokfields <pid>' }
                $tfpid = [uint32]::Parse($Arg2)
                if (-not ('YghvTokOracle' -as [type])) {
                    $null = Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class YghvTokOracle {
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool OpenProcessToken(IntPtr h, uint a, out IntPtr t);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool GetTokenInformation(IntPtr t, int c, IntPtr b, uint l, out uint r);
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint a, bool i, int p);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    public static string Read(int pid) {
        IntPtr hp = OpenProcess(0x1000, false, pid);
        if (hp == IntPtr.Zero) return "ERR|OpenProcess|" + Marshal.GetLastWin32Error();
        IntPtr ht = IntPtr.Zero;
        try {
            if (!OpenProcessToken(hp, 0x0008, out ht)) return "ERR|OpenProcessToken|" + Marshal.GetLastWin32Error();
            int integ = -1, sess = -1, ttype = -1;
            uint n1 = 0; GetTokenInformation(ht, 25, IntPtr.Zero, 0, out n1);
            if (n1 > 0) {
                IntPtr b = Marshal.AllocHGlobal((int)n1);
                try {
                    uint g = 0;
                    if (GetTokenInformation(ht, 25, b, n1, out g)) {
                        IntPtr sid = Marshal.ReadIntPtr(b);
                        if (sid != IntPtr.Zero) { int c = Marshal.ReadByte(sid, 1); if (c > 0) integ = Marshal.ReadInt32(sid, 8 + (c - 1) * 4); }
                    }
                } finally { Marshal.FreeHGlobal(b); }
            }
            uint n2 = 0; GetTokenInformation(ht, 12, IntPtr.Zero, 0, out n2);
            if (n2 >= 4) {
                IntPtr b2 = Marshal.AllocHGlobal((int)n2);
                try { uint g2 = 0; if (GetTokenInformation(ht, 12, b2, n2, out g2)) sess = Marshal.ReadInt32(b2); } finally { Marshal.FreeHGlobal(b2); }
            }
            uint n3 = 0; GetTokenInformation(ht, 8, IntPtr.Zero, 0, out n3);
            if (n3 >= 4) {
                IntPtr b3 = Marshal.AllocHGlobal((int)n3);
                try { uint g3 = 0; if (GetTokenInformation(ht, 8, b3, n3, out g3)) ttype = Marshal.ReadInt32(b3); } finally { Marshal.FreeHGlobal(b3); }
            }
            return "OK|" + integ + "|" + sess + "|" + ttype;
        } finally { if (ht != IntPtr.Zero) CloseHandle(ht); CloseHandle(hp); }
    }
}
'@
                }
                $oracle = [YghvTokOracle]::Read([int]$tfpid) -split '\|', 4
                if ($oracle[0] -ne 'OK') { throw ('proc tokfields: oracle unavailable for pid ' + $tfpid + ': ' + $oracle[1] + ' (Win32 ' + $oracle[2] + ')') }
                $integRid = [uint32]$oracle[1]
                $integIdx = [uint32](($integRid -shr 12) -band 0xF)
                $sessId   = [uint32]$oracle[2]
                $typeId   = [uint32]$oracle[3]
                $arg0 = ([uint64]$sessId -shl 32) -bor [uint64]$integIdx
                $req = New-ProcReq 16 $tfpid $arg0 $typeId 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 40) { throw "proc tokfields: short reply ($($out.Length) bytes)" }
                $tfOk = [BitConverter]::ToUInt64($out, 0)
                if ($tfOk -eq 0) {
                    Write-Host ('proc tokfields: pid={0} REFUSED -- reason {1} (2 = no oracle supplied)' -f $tfpid, [BitConverter]::ToUInt64($out, 16))
                    return
                }
                Write-Host ('proc tokfields: pid={0} oracle says integrity RID={1} (index {2}), session {3}, type {4}' -f $tfpid, $integRid, $integIdx, $sessId, $typeId)
                $lbl = @('IntegrityLevel', 'SessionId', 'TokenType')
                $cnt = @([BitConverter]::ToUInt64($out,16), [BitConverter]::ToUInt64($out,24), [BitConverter]::ToUInt64($out,32))
                $bas = @(40, 104, 168)
                for ($f = 0; $f -lt 3; $f++) {
                    if ($cnt[$f] -eq 0) { Write-Host ('  {0,-14} : not present in the window' -f $lbl[$f]); continue }
                    $at = @()
                    for ($k = 0; $k -lt [int]$cnt[$f] -and $k -lt 8; $k++) {
                        $enc = [BitConverter]::ToUInt64($out, $bas[$f] + $k * 8)
                        if ($enc -eq 0) { break }
                        $at += ('+0x{0:X}' -f ($enc - 1))
                    }
                    Write-Host ('  {0,-14} : {1} offset(s): {2}' -f $lbl[$f], $cnt[$f], ($at -join ', '))
                }
                return
            }

            if ($v -eq 'token') {
                if ($null -eq $Arg2) { throw 'proc token: usage: proc token <src_pid> [dst_pid]' }
                $src = [uint32]::Parse($Arg2)
                $dst = [uint32]0
                if ($null -ne $Arg3) {
                    $dst = [uint32]::Parse($Arg3)
                    Write-Host 'note: the token hand-off is refused on purpose since 9.618 (see docs); reading only'
                }
                # 9.617 -- the two arguments were swapped.
                #
                # The driver reads op 8 as: r.pid = SOURCE, r.arg1 = DESTINATION,
                # r.arg0 = do_steal. This line sent New-ProcReq 8 $src $dst 1 0,
                # i.e. arg0 = $dst and arg1 = 1 -- so every call asked to look up
                # pid 1 as the destination and used the real destination as the
                # steal flag. Measured through a raw IOCTL: correct order copies
                # (q3=1), the old order answered 0xC000000B STATUS_INVALID_ADDRESS.
                #
                # 9.618 -- THE HAND-OFF IS REFUSED BY DESIGN, SO SAY SO.
                #
                # Two host bugchecks 0x18 came out of this op: the dump shows
                # PspReaper -> SeDeassignPrimaryToken -> ObFastReplaceObject on a
                # Token object whose PointerCount was -9. EPROCESS.Token is an
                # EX_FAST_REF, and its nibble is a borrower count that the object
                # manager never accounted for -- adding to it by hand creates
                # references that are later released without ever being taken.
                # yghv_proc_token now reads and refuses; q3 explains which refusal.
                #
                # Reading is still worth having, so ask for the read only, and
                # tell the operator what a second pid means now.
                $steal = 0
                if ($dst -ne 0 -and $dst -ne $src) { $steal = 1 }
                $req = New-ProcReq 8 $src $steal $dst 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                # 9.617 -- "copied" was read from the wrong qword. o[3] is the
                # result code, and this line tested o[2] (the masked pointer), so
                # it printed copied=yes whenever the SOURCE read succeeded.
                $tokOk = [BitConverter]::ToUInt64($out, 0)
                $tokRaw = [BitConverter]::ToUInt64($out, 8)
                $tokCode = [BitConverter]::ToUInt64($out, 24)
                if ($tokOk -ne 0) {
                    Write-Host ("proc token: src={0} ok=1 raw=0x{1:X} masked=0x{2:X} (read only)" -f `
                        $src, $tokRaw, [BitConverter]::ToUInt64($out, 16))
                    return
                }
                $why = switch ($tokCode) {
                    1 { 'refused: destination slot has live fast-ref borrowers; writing it over-decrements the token and bugchecks 0x18 later' }
                    2 { 'refused: destination pid cannot be resolved' }
                    3 { 'refused: destination token slot is not canonical' }
                    default { ('refused, code ' + $tokCode) }
                }
                Write-Host ("proc token: src={0} dst={1} ok=0 status=0x{2:X8} {3}" -f `
                    $src, $dst, $tokRaw, $why)
                return
            }

            if ($v -eq 'hide' -or $v -eq 'unhide') {
                if ($null -eq $Arg2) { throw ('proc {0}: usage: proc {0} <pid>' -f $v) }
                $hp = [uint32]::Parse($Arg2)
                $want = [uint64]1
                if ($v -eq 'unhide') { $want = [uint64]0 }
                $req = New-ProcReq 9 $hp $want 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                # 9.620 -- the refusal used to be one word with no reason. q2 is
                # the reason, q3 says whether the prerequisite hook is live.
                $hdOk = [BitConverter]::ToUInt64($out, 0)
                if ($hdOk -ne 0) {
                    Write-Host ("proc {0}: pid={1} state={2}" -f $v, $hp, $(if ([BitConverter]::ToUInt64($out, 8) -ne 0) { 'hidden' } else { 'visible' }))
                    return
                }
                $hdWhy = switch ([BitConverter]::ToUInt64($out, 16)) {
                    1 { 'refused: the kernel offers no process-exit hook that runs before teardown, so an unlinked object cannot be restored in time (reason codes live in yghv_proc.c)' }
                    default { ('refused, reason ' + [BitConverter]::ToUInt64($out, 16)) }
                }
                Write-Host ("proc {0}: pid={1} state=visible status=0x{2:X8} {3}" -f $v, $hp, [BitConverter]::ToUInt64($out, 8), $hdWhy)
                return
            }

            if ($v -eq 'guard') {
                if ($null -eq $Arg2) { throw 'proc guard: usage: proc guard <pid>' }
                $gp = [uint32]::Parse($Arg2)
                $req = New-ProcReq 10 $gp 1 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                Write-Host ("proc guard: pid={0} enabled={1}" -f $gp, $(if ([BitConverter]::ToUInt64($out, 8) -ne 0) { 'yes' } else { 'no' }))
                return
            }
            if ($v -eq 'guard-stats') {
                $req = New-ProcReq 11 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                # 9.617 -- last_status (o[5]) was dropped, and it is the one field
                # that explains a failure: active=0 alone reads as "the feature is off"
                # when the truth is usually "the object manager refused to register"
                # (0xC0000022). Printed in hex so 0 and 0xC0000022 look different.
                Write-Host ("proc guard-stats: strips={0} active={1} target=0x{2:X} resolved={3} last_status=0x{4:X8}" -f `
                    [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16), `
                    [BitConverter]::ToUInt64($out, 24), [BitConverter]::ToUInt64($out, 32), `
                    [BitConverter]::ToUInt64($out, 40))
                # 9.620 -- the counters that do not fit in stats without moving
                # the eight qwords an older client already reads by index. Same
                # op, arg0 = 1. Printed second so the older fields stay first.
                $req2 = New-ProcReq 11 0 1 0 0
                $out2 = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req2 -OutputLength 4096
                # o[3] is which registration flavour is live, not a counter: the Ex
                # variant can veto a create and the basic one can only observe,
                # and the two mean different things about what this ring is worth.
                $gsMode = $(if ([BitConverter]::ToUInt64($out2, 24) -eq 1) { 'ex (can veto creates)' } else { 'basic (observe only)' })
                Write-Host ("proc guard-stats: events={0} forced_wins={1} registration={2} disguised={3}" -f `
                    [BitConverter]::ToUInt64($out2, 8), [BitConverter]::ToUInt64($out2, 16), $gsMode, `
                    [BitConverter]::ToUInt64($out2, 40))
                return
            }
            if ($v -eq 'notify') {
                # 9.620 -- op 15. The driver keeps a ring of the last 32
                # create/exit events; the kernel offers no 'last N' query, so
                # the ring is ours and its capacity is the answer's limit.
                $want = [uint64]0
                if ($null -ne $Arg2) { $want = [uint64]::Parse($Arg2) }
                $req = New-ProcReq 15 0 $want 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                $nvOk = [BitConverter]::ToUInt64($out, 0)
                $nvN = [BitConverter]::ToUInt64($out, 8)
                $nvEx = [BitConverter]::ToUInt64($out, 16)
                # 9.626 -- q3 is how many MORE the ring can still answer, not the
                # raw sequence countdown. The first version printed "#{left} older
                # event(s)" and said 313 on a 32-slot ring: every one of those was
                # already overwritten. Bounded by the ring, so a non-zero value is
                # always backed by records that still carry a stamp.
                $nvLeft = [BitConverter]::ToUInt64($out, 24)
                # q2 says WHICH registration flavour is live: the Ex variant can
                # veto a create, the basic one can only observe. A ring with 0
                # events and the basic flavour is normal on this machine.
                $nvMode = $(if ($nvEx -eq 1) { 'ex (can veto creates)' } else { 'basic (observe only)' })
                if ($nvOk -eq 0) { Write-Host 'proc notify: the driver reports no ring'; return }
                if ($nvN -eq 0) {
                    Write-Host ('proc notify: 0 events, registration={0}' -f $nvMode)
                    return
                }
                Write-Host ('proc notify: {0} event(s), newest first, registration={1}' -f $nvN, $nvMode)
                for ($i = 0; $i -lt $nvN; $i++) {
                    $off = 32 + $i * 32
                    $seq = [BitConverter]::ToUInt64($out, $off)
                    $pp = [BitConverter]::ToUInt64($out, $off + 8)
                    $kind = [BitConverter]::ToUInt64($out, $off + 16)
                    # 9.628: the same splitter as everywhere else. The subtract-
                    # then-divide form here happened to be exact (the low half is
                    # zeroed before dividing, so the dividend needs at most 32
                    # significant bits), but "happens to be exact" is how both
                    # previous versions of this split got shipped.
                    $np = Get-QwordLo32 $pp
                    $npp = Get-QwordHi32 $pp
                    $kn = $(if ($kind -ne 0) { 'create' } else { 'exit' })
                    Write-Host ('  #{0} {1} pid={2} ppid={3}' -f $seq, $kn, $np, $npp)
                }
                if ($nvLeft -ne 0) {
                    Write-Host ('proc notify: {0} more event(s) can still be asked for' -f $nvLeft)
                } else {
                    # 0 means "no more to ask for", which covers both "you have
                    # seen everything still stamped" and "the rest was overwritten
                    # while you were reading". The driver cannot tell them apart
                    # and does not pretend to.
                    Write-Host 'proc notify: ring exhausted - nothing more to ask for'
                }
                return
            }
            if ($v -eq 'disguise') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'proc disguise: usage: proc disguise <pid> <name>' }
                $dp = [uint32]::Parse($Arg2)
                $dn = "$Arg3"
                $req = New-ProcReq 12 $dp 0 0 0
                # Write the name into the name[32] field at offset 24
                $nb = [Text.Encoding]::ASCII.GetBytes($dn)
                $nl = [Math]::Min($nb.Length, 15)
                [Array]::Copy($nb, 0, $req, 24, $nl)
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                $err = [BitConverter]::ToUInt64($out, 8)
                if ($ok -ne 0) {
                    Write-Host ("proc disguise: pid={0} name='{1}' ok" -f $dp, $dn)
                } else {
                    Write-Host ("proc disguise: pid={0} name='{1}' FAILED error={2}" -f $dp, $dn, $err)
                }
                return
            }
            # Anything left is a bare pid: single-process query.
            $qp = [uint32]::Parse($v)
            $req = New-ProcReq 1 $qp 0 0 0
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
            Show-ProcEntry $out 32
            $nm = [Text.Encoding]::ASCII.GetString($out, 64, 16).TrimEnd([char]0)
            Write-Host ("proc: pid={0} image='{1}'" -f $qp, $nm)
        }
        # 9.608: escalate / hide-thread are TOP-LEVEL commands.
        #
        # 9.603/9.604 wrote their bodies with switch-case syntax ('escalate' { ... })
        # inside the `proc` case, which is a chain of ifs -- so the file did not
        # even PARSE ("unexpected token {"). Both commands were unreachable, and
        # the PowerShell client could not run ANY command, including sys-health.
        # The client README declares them at top level; the client now matches.
        'escalate' {
            if ($null -eq $Arg1) { throw 'escalate: usage: escalate <pid>' }
            $req = New-ProcReq 13 ([uint32]::Parse($Arg1)) 0 0 0
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
            #
            # 9.729: q3 IS THE REASON, AND WITHOUT IT 'enabled=0 total=0' SAYS NOTHING.
            #
            # The rewrite refuses instead of guessing (see yghv_proc.c: the offsets
            # are no longer hard-coded, the candidate block is validated against the
            # privilege-bitmap invariants, and a failure writes nothing). A refusal
            # therefore arrives as ok=1 with enabled=0 -- which on its own is
            # indistinguishable from 'the token had no privileges'. q3 separates the
            # two: 0 = ok, 1 = no privileges block found in the scanned range,
            # 2 = the block found does not satisfy the invariants or did not read back.
            # Printing it is the difference between a measurement and a shrug.
            $escOk = [BitConverter]::ToUInt64($out, 0)
            $escEnabled = [BitConverter]::ToUInt64($out, 8)
            $escTotal = [BitConverter]::ToUInt64($out, 16)
            $escWhy = [BitConverter]::ToUInt64($out, 24)
            if ($escOk -eq 1 -and $escWhy -eq 0) {
                Write-Output ('escalate: pid={0} privileges enabled={1} total={2}' -f $Arg1, $escEnabled, $escTotal)
            } elseif ($escOk -eq 1) {
                $whyText = switch ($escWhy) {
                    1 { 'no privileges block found in the scanned TOKEN range' }
                    2 { 'the candidate block failed the bitmap invariants, or the store did not read back' }
                    default { ('reason ' + $escWhy) }
                }
                Write-Output ('escalate: pid={0} REFUSED: {1} (total seen={2}) -- nothing was written' -f $Arg1, $whyText, $escTotal)
            } else {
                throw ('escalate failed: code={0}' -f $escEnabled)
            }
        }
        'hide-thread' {
            # 9.612: print what the driver actually said.
            #
            # 9.610 shipped this as "code=<q1>" on failure and a flat
            # "restored" on success, and the boundary run showed both halves
            # lying. 0xE002 means "the node is not in the ring" -- which is
            # correct for a second hide, and ALSO what an unhide of a thread
            # that was never hidden answers, yet the old text printed
            # "restored" for that too. The reason code was sitting in q3 the
            # whole time and nobody read it.
            #
            # q3 means a different thing per direction, so it is decoded per
            # direction:
            #   hide   q3 = refusal reason (1..7) on failure, else the count of
            #               slots the exit path has returned so far
            #   unhide q3 = 1 restored / 2 owner gone, lease released without a
            #               ring write / 0 this tid was never hidden by us
            if ($null -eq $Arg1) { throw 'hide-thread: usage: hide-thread <tid> [unhide]' }
            $hide = 1
            if ($Arg2 -eq 'unhide') { $hide = 0 }
            $req = New-ProcReq 14 ([uint32]::Parse($Arg1)) $hide 0 0
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x838)) -InBytes $req -OutputLength 4096
            $ok = [BitConverter]::ToUInt64($out, 0)
            $code = [BitConverter]::ToUInt64($out, 8)
            $tidOut = [BitConverter]::ToUInt64($out, 16)
            $q3 = [BitConverter]::ToUInt64($out, 24)
            if ($ok -eq 1) {
                if ($hide) {
                    Write-Output ('hide-thread: tid={0} hidden (released so far by the exit path: {1})' -f $tidOut, $q3)
                } elseif ($q3 -eq 1) {
                    Write-Output ('hide-thread: tid={0} restored' -f $tidOut)
                } elseif ($q3 -eq 2) {
                    # 9.613b: the owner is gone. The slot and the object
                    # reference are released, but the ring was deliberately not
                    # written -- there is no live process left to put the node
                    # back into. Saying "restored" here was the 9.612 lie in a
                    # second place.
                    Write-Output ('hide-thread: tid={0} owner is gone (lease released, ring not written)' -f $tidOut)
                } else {
                    # q3 was 0: the tid was not in the table, so nothing was
                    # put back -- the driver only reported what it knows.
                    Write-Output ('hide-thread: tid={0} was not hidden by us (nothing to restore)' -f $tidOut)
                }
            } else {
                $why = switch ($q3) {
                    1 { 'no exit hook registered' }
                    2 { 'process/thread offsets not derived' }
                    3 { 'thread is terminating' }
                    4 { 'owning process not readable' }
                    5 { 'hidden-thread table is full (16)' }
                    6 { 'node is not in the thread list ring' }
                    7 { 'system process (pid 4) is refused on purpose' }
                    default { 'no reason reported' }
                }
                $ecode = if ($code -eq 0xE002) { 'E_THREAD_GONE' } elseif ($code -eq 0xE001) { 'E_THREAD_HIDE_UNSAFE' } else { ('0x{0:X8}' -f $code) }
                throw ('hide-thread failed: {0} -- {1} (q3={2})' -f $ecode, $why, $q3)
            }
        }
        'inject' {
            # 9.592: the five injection primitives (IOCTL 0x839).
            #
            # There is deliberately no "inject-dll" command here. A DLL
            # injection is three calls to this command in a row, and hiding that
            # composition behind one verb would mean the kernel has to resolve
            # kernel32!LoadLibraryW itself - which needs three more structure
            # offsets, each of which fails silently when it is wrong. The client
            # already has GetProcAddress, so it passes the address.
            #
            #   inject                          driver counters
            #   inject alloc <pid> <size> [hex_protect]
            #   inject write <pid> <hex_va> <hex_bytes>
            #   inject free  <pid> <hex_va>
            #   inject thread <pid> <hex_start> [hex_arg] [suspended]
            #   inject apc   <pid> <tid> <hex_routine> [hex_arg]
            #   inject ctx    <pid> <tid> [hex_rip] [hex_rcx] [hex_rsp] [nofreeze] [api]
            #   inject hijack <pid> <tid> <hex_rip> [hex_rcx] [hex_rsp] [nofreeze] [api]
            #   inject early  <pid> <tid> <hex_routine> [hex_arg]
            #
            # 9.684: every one of these answers with ok in out[0] and the error
            # code in out[1], INCLUDING when it fails. The driver used to return
            # a failing NTSTATUS, which made the IOCTL layer drop the reply
            # altogether -- so a failed call and an unseen call looked the same
            # from here (both all zeros), and the code that says WHY was
            # unreachable. If a line below prints NO (code), that code is real.
            #
            # Request header is 40 bytes; for WRITE the payload follows it, which
            # is why the driver takes a separate payload pointer instead of
            # recomputing the offset on its side.
            function New-InjReq([uint32]$op, [uint32]$pidVal, [uint64]$va, [uint64]$a0, [uint64]$a1, [uint32]$fl) {
                $req = New-Object byte[] 40
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint32]$pidVal).CopyTo($req, 4)
                [BitConverter]::GetBytes([uint64]$va).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64]$a0).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64]$a1).CopyTo($req, 24)
                [BitConverter]::GetBytes([uint32]$fl).CopyTo($req, 32)
                return ,$req
            }
            function Get-InjErr([uint64]$c) {
                switch ($c) {
                    0  { 'OK' }
                    1  { 'no such process' }
                    2  { 'open refused (protected?)' }
                    3  { 'bad size' }
                    4  { 'allocate failed' }
                    5  { 'write failed' }
                    6  { 'create thread failed' }
                    7  { 'thread not in that process' }
                    8  { 'APC refused' }
                    9  { 'free failed' }
                    # 9.632 -- the injection-depth codes continue this table
                    # rather than getting one of their own: the client has one
                    # translator and one IOCTL, so two tables would be two
                    # places to say the same thing differently.
                    11 { 'path empty, too long, or not openable' }
                    12 { 'image section could not be created' }
                    13 { 'the view could not be mapped into the target' }
                    14 { 'the image is not a usable PE (or does not match the file)' }
                    15 { 'a relocation could not be applied' }
                    16 { 'an import could not be resolved (see first_missing in the driver log)' }
                    17 { 'the TLS directory could not be handled' }
                    18 { 'DllMain did not run or did not return' }
                    20 { 'file or image above the ceiling' }
                    21 { 'the target could not be opened with the rights needed' }
                    # 9.645 -- thread context primitives
                    22 { 'get/set thread context refused' }
                    23 { 'suspend/resume of the target process refused' }
                    24 { 'pid 0/4 or this very process: refusing to freeze it' }
                    25 { 'the context write did not stick (readback differs)' }
                    default { ('code {0}' -f $c) }
                }
            }

            if ($null -eq $Arg1) {
                $req = New-InjReq 5 0 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                Write-Host ("inject: allocs={0} writes={1} threads={2} apcs={3}" -f  [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8),  [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24))
                Write-Host ("inject: frees={0} fails={1} bytes={2} apc_live={3}" -f  [BitConverter]::ToUInt64($out, 32), [BitConverter]::ToUInt64($out, 40),  [BitConverter]::ToUInt64($out, 48), [BitConverter]::ToUInt64($out, 56))
                # 9.687: which source served ctx/hijack since load. 'rejected'
                # climbing while 'frame reads' stays at 0 is exactly what a
                # wrong KTHREAD::TrapFrame offset looks like -- the guard turns
                # a bad constant into a countable refusal instead of a crash.
                if ($out.Length -ge 96) {
                    Write-Host ("inject: frame reads={0} writes={1} rejected={2} api reads={3}" -f [BitConverter]::ToUInt64($out, 64), [BitConverter]::ToUInt64($out, 72), [BitConverter]::ToUInt64($out, 80), [BitConverter]::ToUInt64($out, 88))
                }
                return
            }

            $v = "$Arg1".ToLower()

            if ($v -eq 'alloc') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject alloc: usage: inject alloc <pid> <size> [hex_protect]' }
                $p = [uint32]::Parse($Arg2)
                # 9.683: the optional protect is documented as HEX and the probe
                # passes 0x40, but this parsed it as decimal -> FormatException
                # "Input string was not in a correct format", so the whole inject
                # leg of the evidence run died on its first command.
                $szTxt = ("$Arg3").Trim()
                $sz = if ($szTxt.StartsWith('0x') -or $szTxt.StartsWith('0X')) { [Convert]::ToUInt64($szTxt.Substring(2), 16) } else { [uint64]::Parse($szTxt) }
                $pr = [uint32]0
                if ($null -ne $Arg4) {
                    $prTxt = ("$Arg4").Trim()
                    if ($prTxt.StartsWith('0x') -or $prTxt.StartsWith('0X')) { $pr = [Convert]::ToUInt32($prTxt.Substring(2), 16) }
                    else { $pr = [uint32]::Parse($prTxt) }
                }
                $req = New-InjReq 0 $p 0 $sz 0 $pr
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                $rc = [BitConverter]::ToUInt64($out, 8)
                $va = [BitConverter]::ToUInt64($out, 16)
                if ($ok -ne 0) {
                    Write-Host ("inject alloc: pid={0} va=0x{1:X} size=0x{2:X}" -f $p, $va, $sz)
                } else {
                    Write-Host ("inject alloc: pid={0} FAILED: {1}" -f $p, (Get-InjErr $rc))
                }
                return
            }

            if ($v -eq 'write') {
                if ($null -eq $Arg2 -or $null -eq $Arg3 -or $null -eq $Arg4) {
                    throw 'inject write: usage: inject write <pid> <hex_va> <hex_bytes>'
                }
                $p = [uint32]::Parse($Arg2)
                $va = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $hex = ($Arg4 -replace '^0[xX]', '')
                if ($hex.Length % 2 -ne 0) { throw 'inject write: hex payload needs an even number of digits' }
                $n = $hex.Length / 2
                if ($n -gt 4000) { throw 'inject write: payload above 4000 bytes; chunk it' }
                $payload = New-Object byte[] $n
                for ($i = 0; $i -lt $n; $i++) { $payload[$i] = [Convert]::ToByte($hex.Substring($i * 2, 2), 16) }

                $req = New-Object byte[] (40 + $n)
                [BitConverter]::GetBytes([uint32]1).CopyTo($req, 0)
                [BitConverter]::GetBytes($p).CopyTo($req, 4)
                [BitConverter]::GetBytes([uint64]$va).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64]$n).CopyTo($req, 16)
                $payload.CopyTo($req, 40)

                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                $rc = [BitConverter]::ToUInt64($out, 8)
                $done = [BitConverter]::ToUInt64($out, 16)
                if ($ok -ne 0) {
                    Write-Host ("inject write: pid={0} va=0x{1:X} {2} byte(s)" -f $p, $va, $done)
                } else {
                    Write-Host ("inject write: pid={0} va=0x{1:X} FAILED after {2} byte(s): {3}" -f  $p, $va, $done, (Get-InjErr $rc))
                }
                return
            }

            if ($v -eq 'free') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject free: usage: inject free <pid> <hex_va>' }
                $p = [uint32]::Parse($Arg2)
                $va = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $req = New-InjReq 2 $p $va 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("inject free: pid={0} va=0x{1:X} {2}" -f $p, $va, $(if ($ok -ne 0) { 'OK' } else { (Get-InjErr ([BitConverter]::ToUInt64($out, 8))) }))
                return
            }

            if ($v -eq 'thread') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject thread: usage: inject thread <pid> <hex_start> [hex_arg] [suspended]' }
                $p = [uint32]::Parse($Arg2)
                $start = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $arg = [uint64]0
                if ($null -ne $Arg4) { $arg = [Convert]::ToUInt64(($Arg4 -replace '^0[xX]', ''), 16) }
                $fl = [uint32]0
                if ($null -ne $Arg5 -and "$Arg5".ToLower() -eq 'suspended') { $fl = [uint32]1 }
                $req = New-InjReq 3 $p 0 $start $arg $fl
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                $tid = [BitConverter]::ToUInt64($out, 16)
                if ($ok -ne 0) {
                    Write-Host ("inject thread: pid={0} tid={1} start=0x{2:X} {3}" -f $p, $tid, $start, $(if ($fl -ne 0) { '(created suspended)' } else { '(running)' }))
                } else {
                    Write-Host ("inject thread: pid={0} FAILED: {1}" -f $p, (Get-InjErr ([BitConverter]::ToUInt64($out, 8))))
                }
                return
            }

            if ($v -eq 'apc') {
                if ($null -eq $Arg2 -or $null -eq $Arg3 -or $null -eq $Arg4) {
                    throw 'inject apc: usage: inject apc <pid> <tid> <hex_routine> [hex_arg]'
                }
                $p = [uint32]::Parse($Arg2)
                $tid = [uint32]::Parse($Arg3)
                $rt = [Convert]::ToUInt64(($Arg4 -replace '^0[xX]', ''), 16)
                $arg = [uint64]0
                if ($null -ne $Arg5) { $arg = [Convert]::ToUInt64(($Arg5 -replace '^0[xX]', ''), 16) }
                $req = New-InjReq 4 $p 0 $rt $arg $tid
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                $ok = [BitConverter]::ToUInt64($out, 0)
                Write-Host ("inject apc: pid={0} tid={1} routine=0x{2:X} {3}" -f $p, $tid, $rt, $(if ($ok -ne 0) { 'QUEUED (fires at the next alertable wait)' } else { (Get-InjErr ([BitConverter]::ToUInt64($out, 8))) }))
                return
            }


            # ------------------------------------------------------------------
            # 9.645 -- the three thread-context ops (12 ctx / 13 hijack / 14 early).
            #
            # Same 40 bytes as every other op in this IOCTL, but the fields sit
            # where the driver's second view says they sit:
            #   off 0 op, 4 pid, 8 tid, 12 flags, 16 rip, 24 arg, 32 rsp
            #
            #   inject ctx    <pid> <tid> [hex_rip] [hex_rcx] [hex_rsp] [nofreeze] [api]
            #   inject hijack <pid> <tid> <hex_rip> [hex_rcx] [hex_rsp] [nofreeze] [api]
            #   inject early  <pid> <tid> <hex_routine> [hex_arg]
            #
            # ctx and hijack both read the context back and say whether the swap
            # stuck: "the set call returned success" is not a fact about what the
            # thread will execute next.
            #
            # 9.687: THE FRAME IS THE DEFAULT SOURCE. PsGetContextThread answered
            # STATUS_UNSUCCESSFUL (0xC0000001) on 19 of 19 threads of a live
            # notepad, because it captures KTHREAD::TrapFrame through a kernel APC
            # and refuses when no frame is populated. ctx/hijack now read and write
            # KTRAP_FRAME::Rip/Rsp/Rcx directly on the suspended thread, after
            # validating the pointer and that Rip is a user VA. 'api' forces the
            # old path so the two can be measured back to back on one thread; the
            # flag words may sit in any of the optional positions.
            function New-InjXReq([uint32]$op, [uint32]$pidVal, [uint32]$tid, [uint32]$fl, [uint64]$rip, [uint64]$arg, [uint64]$rsp) {
                $req = New-Object byte[] 40
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint32]$pidVal).CopyTo($req, 4)
                [BitConverter]::GetBytes([uint32]$tid).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint32]$fl).CopyTo($req, 12)
                [BitConverter]::GetBytes([uint64]$rip).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64]$arg).CopyTo($req, 24)
                [BitConverter]::GetBytes([uint64]$rsp).CopyTo($req, 32)
                return ,$req
            }
            function Get-InjXHex([object]$s) {
                # 9.687: flag words ('api', 'nofreeze', 'frame') can sit in any
                # optional position, and an empty placeholder is how PowerShell
                # spells "skip this one". Anything that is not hexadecimal is
                # therefore not an address.
                if ($null -eq $s -or "$s" -notmatch '^(0[xX])?[0-9a-fA-F]+$') { return [uint64]0 }
                return [Convert]::ToUInt64(("$s" -replace '^0[xX]', ''), 16)
            }
            function Show-InjX([string]$who, [byte[]]$o, [int]$mode) {
                $ok   = [BitConverter]::ToUInt64($o, 0)
                $rc   = [BitConverter]::ToUInt64($o, 8)
                $rip0 = [BitConverter]::ToUInt64($o, 16)
                $rsp0 = [BitConverter]::ToUInt64($o, 24)
                $rcx0 = [BitConverter]::ToUInt64($o, 32)
                $rip1 = [BitConverter]::ToUInt64($o, 40)
                $rsp1 = [BitConverter]::ToUInt64($o, 48)
                $bits = [BitConverter]::ToUInt64($o, 56)
                if ($ok -eq 0) {
                    Write-Host ("{0}: NO ({1})  rip=0x{2:X} rsp=0x{3:X} bits=0x{4:X}" -f $who, (Get-InjErr $rc), $rip0, $rsp0, $bits)
                    # 9.685: the driver fills four diagnostic qwords when the
                    # caller offers 96 bytes, which this branch always does.
                    # Without them 'E_CTX' is a sentence with no subject.
                    if ($o.Length -ge 96) {
                        $raw   = [BitConverter]::ToUInt64($o, 64)
                        $stage = [BitConverter]::ToUInt64($o, 72)
                        $want  = [BitConverter]::ToUInt64($o, 80)
                        $got   = [BitConverter]::ToUInt64($o, 88)
                        $stName = switch ($stage) {
                            1 { 'PsGetContextThread (read)' }
                            2 { 'PsSetContextThread (write)' }
                            3 { 'PsGetContextThread (readback)' }
                            4 { 'PsSuspendProcess' }
                            default { '(none -- the call never happened)' }
                        }
                        Write-Host ("{0}: last kernel status 0x{1:X8} from {2}" -f $who, $raw, $stName)
                        Write-Host ("{0}: CONTEXT flags asked 0x{1:X} / kernel left 0x{2:X}" -f $who, $want, $got)
                        # 9.687: when the frame path was tried first, out[11]
                        # carries its verdict: bits 32..39 the rejection reason,
                        # bit 40 "the frame served this call".
                        $fwhy = ($got -shr 32) -band 0xFF
                        if (($got -band ([uint64]1 -shl 40)) -ne 0) {
                            Write-Host ("{0}: the trap frame served the read/write (no kernel API was asked)" -f $who)
                        } elseif ($fwhy -gt 0) {
                            $fwhyName = switch ($fwhy) {
                                1 { 'KTHREAD::TrapFrame is zero or not a kernel pointer' }
                                2 { 'the frame pointer is not mapped (MmIsAddressValid)' }
                                3 { 'frame Rip is not a user-mode address -- the thread is not at a user boundary' }
                                default { ('reason ' + $fwhy) }
                            }
                            Write-Host ("{0}: the trap frame was unusable: {1}" -f $who, $fwhyName)
                            Write-Host ("{0}: a wrong KTHREAD::TrapFrame offset looks exactly like this -- compare 'inject stats' frame_bad against frame_reads" -f $who)
                        }
                        if ($raw -eq 0xC0000005) { Write-Host ("{0}: 0xC0000005 = the kernel probed the CONTEXT buffer as user memory; previous mode is wrong for a stack buffer" -f $who) }
                        elseif ($raw -eq 0xC000000D) { Write-Host ("{0}: 0xC000000D = bad parameter (ContextFlags or alignment), not a permission problem" -f $who) }
                        elseif ($raw -eq 0xC000010A) { Write-Host ("{0}: 0xC000010A = the thread is exiting; pick a thread that is still alive" -f $who) }
                    }
                    return
                }
                if ($mode -eq 1) {
                    Write-Host ("{0}: tid={1} rip 0x{2:X} -> 0x{3:X}  bits=0x{4:X}" -f $who, $rcx0, $rip0, $rip1, $bits)
                    Write-Host ("{0}: {1} / {2} / {3}" -f $who,
                        $(if (($bits -band 2) -ne 0) { 'APC inserted' } else { 'APC NOT inserted' }),
                        $(if (($bits -band 4) -ne 0) { 'process resumed' } else { 'process still frozen' }),
                        $(if (($bits -band 8) -ne 0) { 'RIP did not move before the resume (the thread had not run yet)' } else { 'RIP moved while frozen -- something else is steering that thread' }))
                    return
                }
                Write-Host ("{0}: rip 0x{1:X} -> 0x{2:X}  rsp 0x{3:X} -> 0x{4:X}  rcx(before)=0x{5:X}" -f $who, $rip0, $rip1, $rsp0, $rsp1, $rcx0)
                Write-Host ("{0}: source: {1}" -f $who,
                    $(if (($bits -band 16) -ne 0) { 'KTHREAD trap frame (direct load/store)' }
                      elseif (($bits -band 64) -ne 0) { 'PsGet/PsSetContextThread' }
                      else { 'none reported -- driver older than 9.687?' }))
                Write-Host ("{0}: {1} / {2} / {3}" -f $who,
                    $(if (($bits -band 1) -ne 0) { 'process frozen around the swap' } else { 'no freeze (the caller owned the race)' }),
                    $(if (($bits -band 2) -ne 0) { 'context written' } else { 'read-only' }),
                    $(if (($bits -band 4) -ne 0) { 'readback matched' } elseif (($bits -band 8) -ne 0) { 'READBACK MISMATCH -- the thread kept its own RIP' } else { 'no readback' }))
            }

            if ($v -eq 'ctx' -or $v -eq 'hijack' -or $v -eq 'early') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) {
                    throw ('inject ' + $v + ': usage: inject ' + $v + ' <pid> <tid> ...')
                }
                if ($v -eq 'hijack' -and ($null -eq $Arg4 -or "$Arg4" -eq '')) {
                    throw 'inject hijack: needs the new RIP: inject hijack <pid> <tid> <hex_rip> [hex_rcx] [hex_rsp] [nofreeze] [api]'
                }
                if ($v -eq 'early' -and ($null -eq $Arg4 -or "$Arg4" -eq '')) {
                    throw 'inject early: needs the APC routine: inject early <pid> <tid> <hex_routine> [hex_arg]'
                }
                $p   = [uint32]::Parse($Arg2)
                $tid = [uint32]::Parse($Arg3)
                $opc = 12
                if ($v -eq 'hijack') { $opc = 13 }
                if ($v -eq 'early')  { $opc = 14 }
                # 9.687: flag words may sit in ANY optional position, so they
                # are lifted out before the hex arguments are read. Without this
                # the caller had to count empty placeholders to reach the flag
                # slot, and 'inject ctx 628 7636 api' parsed 'api' as a RIP.
                $fl  = [uint32]0
                $pos = @()
                foreach ($w in @($Arg4, $Arg5, $Arg6, $Arg7)) {
                    if ($null -eq $w -or "$w" -eq '') { continue }
                    if ("$w" -match '^(0[xX])?[0-9a-fA-F]+$') { $pos += "$w"; continue }
                    foreach ($f in ("$w".ToLower() -split '[,+ ]')) {
                        if ($f -eq 'nofreeze') { $fl = $fl -bor 1 }
                        elseif ($f -eq 'api')  { $fl = $fl -bor 4 }
                        elseif ($f -eq 'frame') { }   # the default; accepted so a script can name it
                    }
                }
                if ($v -eq 'early') { $fl = $fl -bor 2 }
                $rip = Get-InjXHex ($pos | Select-Object -Index 0)
                $arg = Get-InjXHex ($pos | Select-Object -Index 1)
                $rsp = Get-InjXHex ($pos | Select-Object -Index 2)
                $req = New-InjXReq $opc $p $tid $fl $rip $arg $rsp
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096
                Show-InjX ('inject ' + $v + (' (pid ' + $p + ')')) $out $(if ($v -eq 'early') { 1 } else { 0 })
                if ([BitConverter]::ToUInt64($out, 0) -eq 0 -and [BitConverter]::ToUInt64($out, 8) -eq 25) {
                    Write-Host 'inject: a mismatch means the write reached the saved context but the readback disagreed -- with no freeze the thread was still running; retry without nofreeze.'
                }
                return
            }

            # ------------------------------------------------------------------
            # 9.632 -- the six injection-depth operations (op 6..11, same IOCTL).
            #
            # These do not use out[0] as an ok flag: out[0] is the mapped base,
            # so a failure and a success at base 0 would be the same value. The
            # status lives in slot 13 and every other slot is data, zero meaning
            # 'this operation did not fill it'. See common/yghv_map.h.
            #
            #   inject section <pid> <path>
            #   inject manual  <pid> <path> [hex_base] [tls] [entry]
            #   inject reloc   <pid> <hex_base> [hex_preferred]
            #   inject import  <pid> <hex_base>
            #   inject tls     <pid> <hex_base> [run]
            #   inject entry   <pid> <hex_base> [hex_entry_va]
            #
            # The path crosses as ASCII bytes after the 40-byte header, because
            # the driver turns it into a UNICODE_STRING with the ANSI conversion
            # it already has. A path with non-ASCII characters will not survive
            # that, so keep the file under an ASCII path.
            $MAPQ_BASE = 0
            $MAPQ_SIZE = 8
            $MAPQ_SECT = 16
            $MAPQ_ENTRY = 24
            $MAPQ_RELOK = 32
            $MAPQ_RELSKIP = 40
            $MAPQ_IMPOK = 48
            $MAPQ_IMPBAD = 56
            $MAPQ_TLSN = 64
            $MAPQ_TLSRUN = 72
            $MAPQ_ENTRET = 80
            $MAPQ_STAGE = 88
            $MAPQ_USED = 96
            $MAPQ_STATUS = 104
            $MAPQ_TLS0 = 128

            function Get-StageName([uint64]$s) {
                if ($s -eq 0) { return 'none' }
                $n = @()
                if ($s -band 0x001) { $n += 'headers' }
                if ($s -band 0x002) { $n += 'sections' }
                if ($s -band 0x004) { $n += 'relocs' }
                if ($s -band 0x008) { $n += 'imports' }
                if ($s -band 0x010) { $n += 'protect' }
                if ($s -band 0x020) { $n += 'tls' }
                if ($s -band 0x040) { $n += 'entry' }
                return ($n -join '+')
            }

            function Get-MapFlags([object[]]$words) {
                $f = [uint32]0
                foreach ($w in $words) {
                    if ($null -eq $w) { continue }
                    switch ("$w".ToLower()) {
                        'tls'   { $f = [uint32]($f -bor 0x1) }
                        'entry' { $f = [uint32]($f -bor 0x2) }
                        'both'  { $f = [uint32]($f -bor 0x3) }
                    }
                }
                return $f
            }

            function Test-MapOk([string]$Label, [byte[]]$out) {
                $st = [BitConverter]::ToUInt64($out, $MAPQ_STATUS)
                if ($st -eq 0) { return $true }
                $stage = Get-StageName ([BitConverter]::ToUInt64($out, $MAPQ_STAGE))
                Write-Host ("{0}: FAILED: {1} (reached: {2})" -f $Label, (Get-InjErr $st), $stage)
                return $false
            }

            function Send-MapOp([uint32]$op, [uint32]$pidVal, [uint64]$va, [uint64]$a0, [uint64]$a1, [uint32]$fl, [byte[]]$extra) {
                if ($null -eq $extra) {
                    $req = New-InjReq $op $pidVal $va $a0 $a1 $fl
                } else {
                    $req = New-Object byte[] (40 + $extra.Length)
                    [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                    [BitConverter]::GetBytes($pidVal).CopyTo($req, 4)
                    [BitConverter]::GetBytes([uint64]$va).CopyTo($req, 8)
                    [BitConverter]::GetBytes([uint64]$a0).CopyTo($req, 16)
                    [BitConverter]::GetBytes([uint64]$a1).CopyTo($req, 24)
                    [BitConverter]::GetBytes([uint32]$fl).CopyTo($req, 32)
                    if ($extra.Length -gt 0) { $extra.CopyTo($req, 40) }
                }
                return (Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x839)) -InBytes $req -OutputLength 4096)
            }

            function Get-PathPayload([string]$path) {
                $b = [Text.Encoding]::ASCII.GetBytes($path)
                if ($b.Length -eq 0) { throw 'inject: the path is empty' }
                if ($b.Length -gt 512) { throw 'inject: the path is longer than 512 bytes' }
                return ,$b
            }

            if ($v -eq 'section') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject section: usage: inject section <pid> <path>' }
                $p = [uint32]::Parse($Arg2)
                $out = Send-MapOp 6 $p 0 0 0 0 (Get-PathPayload $Arg3)
                if (Test-MapOk 'inject section' $out) {
                    Write-Host ("inject section: pid={0} base=0x{1:X} size=0x{2:X} sections={3} entry=0x{4:X}" -f
                        $p, [BitConverter]::ToUInt64($out, $MAPQ_BASE), [BitConverter]::ToUInt64($out, $MAPQ_SIZE),
                        [BitConverter]::ToUInt64($out, $MAPQ_SECT), [BitConverter]::ToUInt64($out, $MAPQ_ENTRY))
                    Write-Host 'inject section: the view is mapped but NOT runnable -- imports are still the file''s, TLS did not run, DllMain was not called.'
                }
                return
            }

            if ($v -eq 'manual') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject manual: usage: inject manual <pid> <path> [hex_base] [tls] [entry]' }
                $p = [uint32]::Parse($Arg2)
                $wbase = [uint64]0
                if ($null -ne $Arg4 -and "$Arg4".StartsWith('0x')) { $wbase = [Convert]::ToUInt64($Arg4.Substring(2), 16) }
                $fl = Get-MapFlags @($Arg4, $Arg5, $Arg6)
                $out = Send-MapOp 7 $p 0 $wbase 0 $fl (Get-PathPayload $Arg3)
                if (Test-MapOk 'inject manual' $out) {
                    Write-Host ("inject manual: pid={0} base=0x{1:X} size=0x{2:X} sections={3} entry=0x{4:X}" -f
                        $p, [BitConverter]::ToUInt64($out, $MAPQ_BASE), [BitConverter]::ToUInt64($out, $MAPQ_SIZE),
                        [BitConverter]::ToUInt64($out, $MAPQ_SECT), [BitConverter]::ToUInt64($out, $MAPQ_ENTRY))
                    Write-Host ("inject manual: relocs ok={0} skipped={1}  imports ok={2} failed={3}  tls={4} started={5}" -f
                        [BitConverter]::ToUInt64($out, $MAPQ_RELOK), [BitConverter]::ToUInt64($out, $MAPQ_RELSKIP),
                        [BitConverter]::ToUInt64($out, $MAPQ_IMPOK), [BitConverter]::ToUInt64($out, $MAPQ_IMPBAD),
                        [BitConverter]::ToUInt64($out, $MAPQ_TLSN), [BitConverter]::ToUInt64($out, $MAPQ_TLSRUN))
                    Write-Host ("inject manual: entry returned 0x{0:X}" -f [BitConverter]::ToUInt64($out, $MAPQ_ENTRET))
                    Write-Host "inject manual: that value is RAX as the callee left it. DllMain conventionally answers 1 for TRUE and 0 for FALSE, but nothing enforces it -- a nonzero value that is not 1 means the routine ran and chose another convention, not that the call failed."
                }
                return
            }

            if ($v -eq 'reloc') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject reloc: usage: inject reloc <pid> <hex_base> [hex_preferred]' }
                $p = [uint32]::Parse($Arg2)
                $bs = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $pref = [uint64]0
                if ($null -ne $Arg4) { $pref = [Convert]::ToUInt64(($Arg4 -replace '^0[xX]', ''), 16) }
                $out = Send-MapOp 8 $p $bs $pref 0 0 $null
                if (Test-MapOk 'inject reloc' $out) {
                    Write-Host ("inject reloc: pid={0} base=0x{1:X} applied={2} skipped={3}" -f $p, $bs,
                        [BitConverter]::ToUInt64($out, $MAPQ_RELOK), [BitConverter]::ToUInt64($out, $MAPQ_RELSKIP))
                    if ([BitConverter]::ToUInt64($out, $MAPQ_RELOK) -eq 0) {
                        Write-Host 'inject reloc: nothing was applied -- the image already sits at its preferred base, or it has no reloc directory.'
                    }
                }
                return
            }

            if ($v -eq 'import') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject import: usage: inject import <pid> <hex_base>' }
                $p = [uint32]::Parse($Arg2)
                $bs = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $out = Send-MapOp 9 $p $bs 0 0 0 $null
                if (Test-MapOk 'inject import' $out) {
                    Write-Host ("inject import: pid={0} base=0x{1:X} resolved={2} failed={3} modules_loaded={4}" -f $p, $bs,
                        [BitConverter]::ToUInt64($out, $MAPQ_IMPOK), [BitConverter]::ToUInt64($out, $MAPQ_IMPBAD),
                        [BitConverter]::ToUInt64($out, $MAPQ_TLSN))
                }
                return
            }

            if ($v -eq 'tls') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject tls: usage: inject tls <pid> <hex_base> [run]' }
                $p = [uint32]::Parse($Arg2)
                $bs = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $fl = [uint32]0
                if ($null -ne $Arg4 -and "$Arg4".ToLower() -eq 'run') { $fl = [uint32]1 }
                $out = Send-MapOp 10 $p $bs 0 0 $fl $null
                if (Test-MapOk 'inject tls' $out) {
                    $n = [int][BitConverter]::ToUInt64($out, $MAPQ_TLSN)
                    Write-Host ("inject tls: pid={0} base=0x{1:X} callbacks={2} started={3}" -f $p, $bs, $n,
                        [BitConverter]::ToUInt64($out, $MAPQ_TLSRUN))
                    for ($i = 0; $i -lt $n -and $i -lt 32; $i++) {
                        Write-Host ("  tls[{0}] = 0x{1:X}" -f $i, [BitConverter]::ToUInt64($out, ($MAPQ_TLS0 + $i * 8)))
                    }
                    if ($fl -eq 0 -and $n -gt 0) { Write-Host 'inject tls: enumerated only -- add "run" to execute them.' }
                }
                return
            }

            if ($v -eq 'entry') {
                if ($null -eq $Arg2 -or $null -eq $Arg3) { throw 'inject entry: usage: inject entry <pid> <hex_base> [hex_entry_va]' }
                $p = [uint32]::Parse($Arg2)
                $bs = [Convert]::ToUInt64(($Arg3 -replace '^0[xX]', ''), 16)
                $en = [uint64]0
                if ($null -ne $Arg4) { $en = [Convert]::ToUInt64(($Arg4 -replace '^0[xX]', ''), 16) }
                $out = Send-MapOp 11 $p $bs $en 0 0 $null
                if (Test-MapOk 'inject entry' $out) {
                    Write-Host ("inject entry: pid={0} base=0x{1:X} entry=0x{2:X} ret=0x{3:X}" -f $p, $bs,
                        [BitConverter]::ToUInt64($out, $MAPQ_ENTRY), [BitConverter]::ToUInt64($out, $MAPQ_ENTRET))
                }
                return
            }
            throw 'inject: usage: inject [alloc <pid> <size> [prot]|write <pid> <va> <hex>|free <pid> <va>|thread <pid> <start> [arg] [suspended]|apc <pid> <tid> <routine> [arg]|section <pid> <path>|manual <pid> <path> [base] [tls] [entry]|reloc <pid> <base> [preferred]|import <pid> <base>|tls <pid> <base> [run]|entry <pid> <base> [entry_va]]'
        }
        'etw' {
            #
            # 9.765: the kernel's own system-call tracing, as a switch.
            #
            # WHY THIS COMMAND EXISTS AT ALL: PLAN 37 and 38 were 'patch
            # EtwEventWrite' and 'patch NtTraceEvent', i.e. two code patches, and
            # this tree pays for code patches in bugchecks. The stream can be
            # stopped at its SOURCE instead -- the CKCL logger session records
            # system calls only while one flag is set -- and that is a field write.
            #
            #   etw              read the session's current flags
            #   etw off          clear the system-call flag (baseline kept)
            #   etw on           put the saved baseline back
            #   etw stats        how many updates/queries/restores this session
            #
            # The reading that matters is not 'ok': it is flags_before and
            # flags_after. A driver that 'cleared' a flag the session never had
            # would report success and change nothing, so both numbers print.
            #
            $req = New-Object byte[] 24
            $mode = "$Arg1".ToLower()
            $op = 0
            if ($mode -eq 'off' -or $mode -eq 'clear') { $op = 1 }
            elseif ($mode -eq 'on' -or $mode -eq 'restore') { $op = 2 }
            elseif ($mode -eq 'stats') { $op = 3 }
            elseif ($mode -ne '' -and $null -ne $Arg1) { throw 'etw: usage: etw [off|on|stats]' }

            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83C)) -InBytes $req -OutputLength 64

            if ($op -eq 0) {
                $flags = [BitConverter]::ToUInt64($out, 0)
                $why = [BitConverter]::ToUInt64($out, 8)
                $sc = 'off'
                if (($flags -band 0x10) -ne 0) { $sc = 'ON' }
                $stt = [BitConverter]::ToUInt64($out, 16)
                Write-Host ("etw: session flags=0x{0:X} systemcall={1} reason={2} status=0x{3:X8}" -f $flags, $sc, $why, $stt)
                return
            }
            if ($op -eq 3) {
                Write-Host ("etw stats: updates={0} queries={1} restores={2} last_reason={3}" -f [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24))
                return
            }

            $before = [BitConverter]::ToUInt64($out, 0)
            $after  = [BitConverter]::ToUInt64($out, 8)
            $changed = [BitConverter]::ToUInt64($out, 16)
            $reason = [BitConverter]::ToUInt64($out, 24)
            Write-Host ("etw: before=0x{0:X} after=0x{1:X} changed=0x{2:X} reason={3}" -f $before, $after, $changed, $reason)
            $was = 'off'
            if (($before -band 0x10) -ne 0) { $was = 'ON' }
            $now = 'off'
            if (($after -band 0x10) -ne 0) { $now = 'ON' }
            Write-Host ("     systemcall was {0}, now {1}" -f $was, $now)
            if ($reason -ne 0) {
                Write-Host '     reason codes: 1=irql 2=no entry 3=no session 4=query failed 5=update refused 6=verify failed 7=no baseline 8=bad arg'
            }
            return
        }
        'hidepage' {
            #
            # 9.765: make a physical page read as zeroes to EVERY view.
            #
            # Not the same thing as the existing view mechanism (9.666 proved:
            # same page, DECOY under one CR3 and REAL under another). A view
            # changes who sees what. This removes the data from every view: the
            # main NPT leaf AND the alt leaf both point at a private zero page,
            # and the original frame is recorded so it can be put back exactly.
            #
            #   hidepage hide <hex_gpa> [hex_decoy_spa]
            #   hidepage unhide <hex_gpa>
            #   hidepage stats
            #   hidepage count
            #
            # WHY SAFE: the page is split to 4K first (a write to a 2MB entry has
            # 2MB granularity), the replacement frame must be one we own and have
            # registered, and both tables are read back after programming. The
            # readback is the verdict, not the return code.
            #
            $req = New-Object byte[] 40
            $sub = "$Arg1".ToLower()
            $op = 0
            [uint64]$gpa = 0
            [uint64]$va = 0
            [uint64]$hint = 0
            [uint64]$hpid = 0

            if ($sub -eq 'stats') { $op = 2 }
            elseif ($sub -eq 'count') { $op = 3 }
            elseif ($sub -eq 'unhide') {
                if ($null -eq $Arg2) { throw 'hidepage: usage: hidepage unhide <hex_gpa>' }
                $op = 1
                $gpa = ConvertTo-HexVa $Arg2
            }
            elseif ($sub -eq 'hide') {
                #
                # hidepage hide <hex_gpa> <hex_va> <pid> [hex_decoy_spa]
                #
                # va and pid are REQUIRED, and not as ceremony: the executability
                # verdict cannot come from the NPT entry in this tree (every entry
                # is non-NX by construction), so the page has to be named in the
                # address space that owns it. Without them the driver answers
                # UNKNOWN and refuses.
                #
                if ($null -eq $Arg2 -or $null -eq $Arg3 -or $null -eq $Arg4) {
                    throw 'hidepage: usage: hidepage hide <hex_gpa> <hex_va> <pid> [hex_decoy_spa]'
                }
                $op = 0
                $gpa = ConvertTo-HexVa $Arg2
                $va = ConvertTo-HexVa $Arg3
                $hpid = [uint64]::Parse($Arg4)
                if ($null -ne $Arg5 -and "$Arg5" -ne '') { $hint = ConvertTo-HexVa $Arg5 }
            }
            else { throw 'hidepage: usage: hidepage [hide <hex_gpa> [decoy]|unhide <hex_gpa>|stats|count]' }

            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes($gpa).CopyTo($req, 8)
            [BitConverter]::GetBytes($va).CopyTo($req, 16)
            [BitConverter]::GetBytes($hint).CopyTo($req, 24)
            [BitConverter]::GetBytes($hpid).CopyTo($req, 32)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83D)) -InBytes $req -OutputLength 64

            if ($op -eq 2) {
                Write-Host ("hidepage stats: installs={0} restores={1} failures={2} live={3}" -f [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24))
                return
            }
            if ($op -eq 3) {
                Write-Host ("hidepage: live={0}" -f [BitConverter]::ToUInt64($out, 0))
                return
            }

            $ok = [BitConverter]::ToUInt64($out, 0)
            $why = [BitConverter]::ToUInt64($out, 8)
            $live = [BitConverter]::ToUInt64($out, 16)
            $grade = [BitConverter]::ToUInt64($out, 32)
            $gname = 'none'
            if ($grade -eq 0) { $gname = 'SAFE' }
            elseif ($grade -eq 1) { $gname = 'NEIGHBOUR executes' }
            elseif ($grade -eq 2) { $gname = 'THIS PAGE executes' }
            elseif ($grade -eq 3) { $gname = 'UNKNOWN (no verdict possible)' }
            elseif ($grade -eq 4) { $gname = 'OWNER GONE (the target process exited)' }
            elseif ($grade -eq 5) { $gname = 'SHARED (another address space maps this frame)' }
            $stage = [BitConverter]::ToUInt64($out, 40)
            $zero = [BitConverter]::ToUInt64($out, 24)
            Write-Host ("hidepage {0}: gpa=0x{1:X} ok={2} reason={3} live={4} grade={5}({6}) stage={7} zero_page=0x{8:X}" -f $sub, $gpa, $ok, $why, $live, $grade, $gname, $stage, $zero)
            if ($why -ne 0) {
                Write-Host '     reason codes: 1=irql 2=bad arg 3=record table full 4=not found 5=split failed 6=main table failed 7=alt table failed 8=verify failed 9=zero page 10=EXEC RISK (a core could fetch this page, or straddle into it from the page below) 11=module not ready (lock not initialised) 12=OWNER GONE (the process that owned this page has exited; nothing left to hide) 13=IMAGE PAGE (the VA is inside a loaded module -- the main image or any DLL; image pages are shared by every process that maps the same file) 14=SHARED PAGE (another address space maps the same physical frame -- section object or shared mapping)'
            }
            return
        }
        'threadrun' {
            #
            # 9.765: run at a chosen RIP by picking a thread that WILL take an APC.
            #
            # The tree could already queue an APC; 9.685 measured that queueing it
            # to all nineteen threads of an idle process succeeded and nothing ever
            # ran, because a thread parked in a wait does not reach the delivery
            # point. The missing piece was thread SELECTION, and the observable
            # property for it is ETHREAD.Win32Thread: non-NULL means the thread
            # owns a message loop, and a message loop blocks in an alertable wait
            # between messages by construction.
            #
            #   threadrun <pid> <hex_rip>    aim that process at a user RIP
            #   threadrun stats              counters
            #
            # The reply says HOW the choice was made: threads_seen, gui_threads and
            # frozen_skipped are the evidence, and rip_after is read back out of
            # the frame while the target is still frozen.
            #
            $req = New-Object byte[] 24
            $sub = "$Arg1".ToLower()
            $op = 0
            if ($sub -eq 'stats') { $op = 1 }
            elseif ($null -eq $Arg1) { throw 'threadrun: usage: threadrun <pid> <hex_rip> | threadrun stats' }

            [uint64]$pid64 = 0
            [uint64]$rip = 0
            if ($op -eq 0) {
                if ($null -eq $Arg2) { throw 'threadrun: usage: threadrun <pid> <hex_rip>' }
                $pid64 = [uint64]::Parse($Arg1)
                $rip = ConvertTo-HexVa $Arg2
            }

            [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
            [BitConverter]::GetBytes($pid64).CopyTo($req, 8)
            [BitConverter]::GetBytes($rip).CopyTo($req, 16)
            $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83E)) -InBytes $req -OutputLength 64

            if ($op -eq 1) {
                Write-Host ("threadrun stats: attempts={0} ok={1} no_gui_thread={2} frame_fail={3}" -f [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 16), [BitConverter]::ToUInt64($out, 24))
                return
            }

            $reason = [BitConverter]::ToUInt64($out, 0)
            $tid = [BitConverter]::ToUInt64($out, 8)
            $ripAfter = [BitConverter]::ToUInt64($out, 16)
            $seen = [BitConverter]::ToUInt64($out, 24)
            $gui = [BitConverter]::ToUInt64($out, 32)
            $frozen = [BitConverter]::ToUInt64($out, 40)
            Write-Host ("threadrun: pid={0} rip=0x{1:X} reason={2} tid={3} rip_after=0x{4:X}" -f $pid64, $rip, $reason, $tid, $ripAfter)
            Write-Host ("     threads_seen={0} gui_threads={1} frozen_skipped={2}" -f $seen, $gui, $frozen)
            if ($reason -ne 0) {
                Write-Host '     reason codes: 1=irql 2=bad arg 3=no w32 offset 4=no gui thread 5=all busy 6=frame failed 7=write failed 8=guard 9=process gone 10=suspend failed'
            }
            if ($reason -eq 0 -and $ripAfter -ne $rip) {
                Write-Host '     WARNING: the readback does not match the request -- treat this as a failure.'
            }
            return
        }
        'pt' {
            # 9.593: page-table analysis. Where 'proc' answers "who is this
            # process", this answers "how is its address space built".
            #
            #   pt                          driver counters
            #   pt <pid>                    decoded CR3 (raw / dtb / pcid)
            #   pt <pid> tree <hex_va>      every level's entry + its table PA
            #   pt <pid> map <hex_start> <hex_end>
            #   pt <pid> pages <hex_start> <hex_end> [max]
            #   pt rev <hex_pa> [max] [full] [pid]  who maps this frame (9.692)
            #   pt xgrade <pid> <hex_va> [hex_gpa]  grade a page WITHOUT
            #       hiding it, and say whether the VA is inside any loaded
            #       module (9.779) -- the two answers side by side, because
            #       the disagreement between them is the defect
            #
            # The CR3 decode is not cosmetic: a raw CR3 on a PCID machine
            # carries the PCID in its low 12 bits, so comparing two processes'
            # raw CR3s for equality is wrong whenever their PCIDs differ, and
            # printing the raw value as "the page table base" is off by up to
            # 4095. The walk masks it, so nothing breaks — it just answers the
            # wrong question.
            function New-PtReq([uint32]$op, [uint32]$pidVal, [uint64]$va, [uint64]$end, [uint32]$max) {
                $req = New-Object byte[] 32
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint32]$pidVal).CopyTo($req, 4)
                [BitConverter]::GetBytes([uint64]$va).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint64]$end).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint32]$max).CopyTo($req, 24)
                return ,$req
            }
            # 9.717: these three calls said ConvertTo-U64, which is defined nowhere in this
            # tree -- 'win set' and 'win get' threw CommandNotFoundException the moment they
            # were reached, and nothing exercised them, so it stayed invisible. ConvertTo-HexVa
            # three hundred lines up does exactly the same thing (strip 0x, parse base 16);
            # pointing at it beats adding a second function that does one job twice.
            function ConvertTo-HexVa([string]$s) {
                return [Convert]::ToUInt64(($s -replace '^0[xX]', ''), 16)
            }

            if ($null -eq $Arg1) {
                $req = New-PtReq 4 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                Write-Host ("pt: dispatches={0} walks={1} scans={2}" -f  [BitConverter]::ToUInt64($out, 0), [BitConverter]::ToUInt64($out, 8),  [BitConverter]::ToUInt64($out, 16))
                Write-Host ("pt: bytes={0} failures={1} cr3_lookups={2} truncated={3}" -f  [BitConverter]::ToUInt64($out, 24), [BitConverter]::ToUInt64($out, 32),  [BitConverter]::ToUInt64($out, 40), [BitConverter]::ToUInt64($out, 48))
                #
                # 9.745: the NPT PT registry (op 4's appended qwords 8..10).
                #
                # slots_used is the HIGH-WATER INDEX, not an occupancy count: slots
                # below it are invalidated holes that the next registration reuses.
                # dropped counts the registrations the driver refused because the
                # table was full -- the replacement for 9.739's silent drop, and the
                # reading that says a split was refused instead of half-completed.
                #
                # Length is checked before the reads, per the reply-extension rule.
                # NOTE: $out.Length is always the OutputLength that was asked for --
                # Invoke-YghvIoctl returns its own fixed-size buffer (core.ps1:121) --
                # so this is a LAYOUT guard, not a version test. An older driver
                # answers 64 bytes and these three read as zero, which is the honest
                # answer: that driver has no registry counter to report.
                #
                if ($out.Length -ge 88) {
                    Write-Host ("pt: pt_reg slots_used(high-water)={0} cap={1} dropped(full)={2}" -f [BitConverter]::ToUInt64($out, 64), [BitConverter]::ToUInt64($out, 72), [BitConverter]::ToUInt64($out, 80))
                }
                return
            }

            if ("$Arg1".ToLower() -eq 'rev') {
                #
                # 9.692 / 9.693 -- the other direction: given a physical frame,
                # which page-table leaves point at it, in whose address space,
                # and at which VA. Everything else in pt goes VA -> PA for one
                # pid; this walks EVERY process, because the interesting answer
                # is usually a process you did not name.
                #
                # It lives in the pt family because the op is YGHV_PT_OP_REV:
                # the first cut put it under mem-pte, which sends 0x815 (the
                # old PTE_PROBE) instead of 0x83A, and the probe happily answered
                # a different question -- pid 5's CR3 and the VA echoed back.
                #
                # The two numbers that decide how to read the result are hits
                # and tables: zero hits after 30000 tables is a finding, zero
                # hits after 40 tables because the budget ran out is not.
                #
                if ($null -eq $Arg2 -or "$Arg2" -eq '') {
                    throw 'pt: usage: pt rev <hex_pa> [max] [full] [pid]'
                }
                $tpa = ConvertTo-HexVa $Arg2
                $tmax = 64
                if ($null -ne $Arg3 -and "$Arg3" -ne '') { $tmax = [uint32]::Parse($Arg3) }
                $tflags = 0
                if ("$Arg4" -eq 'full' -or "$Arg4" -eq '1') { $tflags = 1 }

                # Arg5 names an address space to scan first (9.693): the caller
                # usually just translated a VA to this frame, and on a busy
                # machine the table budget runs out long before the scan
                # reaches that process.
                $hint = [uint32]0
                if ($null -ne $Arg5 -and "$Arg5" -ne '') { $hint = [uint32]::Parse($Arg5) }

                $req = New-PtReq 5 $hint $tpa 0 $tmax
                # New-PtReq stops at offset 27; flags is the 8th dword, so the
                # "full" switch needs its own store or it is silently ignored.
                [BitConverter]::GetBytes([uint32]$tflags).CopyTo($req, 28)

                # 4096, like every other pt op: the reply size constant lives
                # in the header (YGHV_PT_OUT_QWORDS) and tests/ioctl_buffer_size
                # holds the two sides together.
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 32) { throw "pt rev: short reply ($($out.Length) bytes)" }

                $rhits   = [BitConverter]::ToUInt64($out, 0)
                $rprocs  = [BitConverter]::ToUInt64($out, 8)
                $rtables = [BitConverter]::ToUInt64($out, 16)
                $rstat   = [BitConverter]::ToUInt64($out, 24)
                $hitFull = (($rstat -band 1) -ne 0)
                $tblFull = (($rstat -band 2) -ne 0)
                # 9.695: the kernel half runs last, so a budget that dies in the
                # user halves (or inside that pass) leaves it unseen -- a zero
                # then does not mean "nobody maps it" for kernel-half frames.
                $kernSkip = (($rstat -band 4) -ne 0)

                Write-Host ("pt rev: pa=0x{0:X} -> {1} hit(s) across {2} address space(s) entered, {3} table(s)" -f
                            $tpa, $rhits, $rprocs, $rtables)
                for ($i = 0; $i -lt [int]$rhits; $i++) {
                    $o2 = 32 + $i * 32
                    if ($o2 + 32 -gt $out.Length) { break }
                    $rpid = [BitConverter]::ToUInt64($out, $o2)
                    $rva  = [BitConverter]::ToUInt64($out, $o2 + 8)
                    $rpa  = [BitConverter]::ToUInt64($out, $o2 + 16)
                    $rlvl = [BitConverter]::ToUInt32($out, $o2 + 24)
                    $rw   = [BitConverter]::ToUInt32($out, $o2 + 28)
                    $lvlName = switch ($rlvl) { 1 { '4K' } 2 { '2M' } 3 { '1G' } default { '?' } }
                    Write-Host ("  pid={0,-6} va=0x{1:X16}  leaf={2} {3}  base=0x{4:X}" -f
                                $rpid, $rva, $lvlName, $(if ($rw) { 'W' } else { 'R' }), $rpa)
                }
                if ($kernSkip) {
                    Write-Host '  the kernel half (PML4 256..511) was not fully scanned: raise the budget or name a pid'
                }
                if ($rhits -eq 0 -and $tblFull) {
                    Write-Host '  VERDICT: NOT FOUND, AND NOT FINISHED - the table budget ran out; raise it or narrow the question'
                } elseif ($rhits -eq 0 -and $kernSkip) {
                    Write-Host ("  VERDICT: no leaf entry in {0} address space(s) maps this frame, BUT the kernel half was not finished ({1} tables read)" -f $rprocs, $rtables)
                } elseif ($rhits -eq 0) {
                    Write-Host ("  VERDICT: no leaf entry in {0} address space(s) maps this frame ({1} tables read)" -f $rprocs, $rtables)
                } elseif ($hitFull) {
                    Write-Host '  VERDICT: hit list truncated at max - there are more (writable leaves come first in no particular order)'
                }
                if ($tflags -eq 0) {
                    Write-Host '  note: kernel half scanned once (shared tables); add full to rescan it per process; name a pid to scan it first'
                }
                return
            }
            if ("$Arg1".ToLower() -eq 'xgrade') {
                #
                # 9.779: grade a page WITHOUT hiding it.
                #
                #   pt xgrade <pid> <hex_va> [hex_gpa]
                #
                # Two answers, side by side, and the point is when they
                # disagree:
                #
                #   image=INSIDE (the VA is in some loaded module's
                #   [DllBase,+SizeOfImage)) while grade=SAFE means the hide
                #   path would blank an image page -- the 9.777 failure, one
                #   class over. Before this op the only way to observe that
                #   was to blank a shared code page and watch the machine
                #   break, which is not a measurement worth repeating.
                #
                # gpa is optional: omit it and the driver translates the VA
                # through the target's own CR3, and reports that PA back.
                #
                if ($null -eq $Arg2 -or $null -eq $Arg3) {
                    throw 'pt xgrade: usage: pt xgrade <pid> <hex_va> [hex_gpa]'
                }
                $xpid = [uint32]::Parse($Arg2)
                $xva  = ConvertTo-HexVa $Arg3
                $xgpa = 0
                if ($null -ne $Arg4 -and "$Arg4" -ne '') { $xgpa = ConvertTo-HexVa $Arg4 }

                $req = New-PtReq 13 $xpid $xva $xgpa 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 32) { throw "pt xgrade: short reply ($($out.Length) bytes)" }

                $xstatus = [BitConverter]::ToUInt64($out, 0)
                if ($xstatus -eq 0 -or $out.Length -lt 80) {
                    Write-Host 'pt xgrade: the driver refused before grading (status=0) -- a driver older than 9.779 answers this way'
                    return
                }

                $xgrade = [BitConverter]::ToUInt64($out, 8)
                $xstage = [BitConverter]::ToUInt64($out, 16)
                $ximg   = [BitConverter]::ToInt64($out, 24)
                $xbase  = [BitConverter]::ToUInt64($out, 32)
                $xsize  = [BitConverter]::ToUInt64($out, 40)
                $xnameB = New-Object byte[] 16
                [Array]::Copy($out, 48, $xnameB, 0, 16)
                $xname = ([Text.Encoding]::ASCII.GetString($xnameB)).TrimEnd([char]0)
                $xgpaR  = [BitConverter]::ToUInt64($out, 64)
                $xpaR   = [BitConverter]::ToUInt64($out, 72)

                $xgn = switch ($xgrade) {
                    0 { 'SAFE' }
                    1 { 'NEIGHBOUR executes' }
                    2 { 'THIS PAGE executes' }
                    3 { 'UNKNOWN (no verdict possible)' }
                    4 { 'OWNER GONE (the target process exited)' }
                    5 { 'SHARED (another address space maps this frame)' }
                    default { "grade $xgrade" }
                }
                $ximgText = switch ($ximg) {
                    1 { 'INSIDE a loaded module' }
                    0 { 'outside every loaded module' }
                    default { 'could not tell (no process / no PEB / unreadable list)' }
                }

                Write-Host ("pt xgrade: pid={0} va=0x{1:X} gpa=0x{2:X} pa=0x{3:X}" -f $xpid, $xva, $xgpaR, $xpaR)
                Write-Host ("     grade={0}({1}) stage={2}" -f $xgrade, $xgn, $xstage)
                Write-Host ("     image={0}({1})" -f $ximg, $ximgText)
                if ($ximg -eq 1) {
                    Write-Host ("     module={0} base=0x{1:X} size=0x{2:X}" -f $xname, $xbase, $xsize)
                }
                if ($ximg -eq 1 -and $xgrade -eq 0) {
                    Write-Host '     VERDICT: DEFECT -- image-backed page, and the grader calls it SAFE. Hiding this would blank a frame every process loading that file shares.'
                } elseif ($ximg -eq 1 -and $xgrade -ne 0) {
                    Write-Host '     VERDICT: refused anyway (some other signal fired) -- the module test is not what stopped it.'
                } elseif ($ximg -eq 0 -and $xgrade -eq 0) {
                    Write-Host '     VERDICT: private page, SAFE -- the normal case hide is for.'
                } else {
                    Write-Host '     VERDICT: read both numbers together; see the op comment for what each means.'
                }
                return
            }
            if ($Arg1 -eq 'merge') {
                #
                # 9.742: collapse 512 leaves back into one 2MB entry (PLAN 49).
                #
                # The write half of canmerge. The primitive re-checks all four
                # conditions itself, so this cannot merge a region that would have
                # been refused a moment earlier by 'pt canmerge'.
                #
                # usage: pt merge <hex_gpa>
                #
                if ($null -eq $Arg2) { throw 'pt merge: usage: pt merge <hex_gpa>' }
                $mgGpa = ConvertTo-HexVa $Arg2
                $req = New-PtReq 12 0 $mgGpa 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 64) { throw "pt merge: short reply ($($out.Length) bytes)" }
                $mgGpa2 = [BitConverter]::ToUInt64($out, 8)
                $mgBase = [BitConverter]::ToUInt64($out, 16)
                $mgWas  = [BitConverter]::ToUInt64($out, 24)
                $mgOk   = [BitConverter]::ToUInt64($out, 0)
                $mgWhy  = [BitConverter]::ToUInt64($out, 32)
                $mgIdx  = [BitConverter]::ToUInt64($out, 40)
                $mgDet  = [BitConverter]::ToUInt64($out, 48)
                $mgFree = [BitConverter]::ToUInt64($out, 56)
                $mgWhyText = switch ($mgWhy) {
                    0 { 'merged' }
                    2 { ('leaf {0} is not present' -f $mgIdx) }
                    3 { ('leaf {0} is not the identity frame (detail=0x{1:X})' -f $mgIdx, $mgDet) }
                    4 { ('leaf {0} flags differ once A/D and address are cleared (xor=0x{1:X})' -f $mgIdx, $mgDet) }
                    6 { ('page table or its registry slot not found (leaf {0})' -f $mgIdx) }
                    7 { 'PASSIVE-only: refused in this context (the merge frees a page)' }
                    default { ('reason ' + $mgWhy) }
                }
                Write-Host ('pt merge: gpa=0x{0:X}  region base=0x{1:X}' -f $mgGpa2, $mgBase)
                Write-Host ('  result: {0}' -f $mgWhyText)
                if ($mgOk -eq 1 -and $mgWhy -eq 0) {
                    Write-Host ('  was_already_merged={0}  PT pages freed={1}' -f $mgWas, $mgFree)
                    Write-Host '  VERIFY IT YOURSELF: run  pt canmerge  on the same GPA now -- it should'
                    Write-Host '  answer reason 1 ("still a single 2MB entry"). A merge that cannot pass its'
                    Write-Host '  own precondition afterwards did not do what it reported.'
                    Write-Host '  NOTE: no TLB flush. This reports the TABLES.'
                }
                return
            }

            if ($Arg1 -eq 'canmerge') {
                #
                # 9.741: can this 2MB region be collapsed back into one entry?
                #
                # Read-only. Collapsing is NOT "write the PS bit": a single 2MB
                # entry can only express one flag set and one contiguous identity
                # frame, so every one of the 512 leaves has to agree first. And
                # anything holding a per-page decision (armed breakpoint, hidden
                # page, view registration) makes the collapse unsafe regardless --
                # it would turn a 4KB decision into a 2MB one.
                #
                # usage: pt canmerge <hex_gpa>
                #
                if ($null -eq $Arg2) { throw 'pt canmerge: usage: pt canmerge <hex_gpa>' }
                # 9.741: ConvertTo-HexVa, not Convert-HexVa -- I wrote the name wrong
                # and script_call_check caught it ("1 call(s) to commands nothing
                # defines"). Left as a note because the failure mode is instructive:
                # the command parsed fine, ran the whole build, and only the gate
                # noticed that the function does not exist.
                $cmGpa = ConvertTo-HexVa $Arg2
                $req = New-PtReq 11 0 $cmGpa 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 64) { throw "pt canmerge: short reply ($($out.Length) bytes)" }
                $cmGpa2 = [BitConverter]::ToUInt64($out, 8)
                $cmBase = [BitConverter]::ToUInt64($out, 16)
                $cmCan  = [BitConverter]::ToUInt64($out, 24)
                $cmWhy  = [BitConverter]::ToUInt64($out, 32)
                $cmIdx  = [BitConverter]::ToUInt64($out, 40)
                $cmDet  = [BitConverter]::ToUInt64($out, 48)
                $cmRef  = [BitConverter]::ToUInt64($out, 56)
                $cmWhyText = switch ($cmWhy) {
                    0 { 'all four conditions hold' }
                    1 { 'still a single 2MB entry (nothing to merge)' }
                    2 { ('leaf {0} is not present' -f $cmIdx) }
                    3 { ('leaf {0} is not the identity frame (detail=0x{1:X})' -f $cmIdx, $cmDet) }
                    4 { ('leaf {0} flags differ once A/D are cleared (xor=0x{1:X})' -f $cmIdx, $cmDet) }
                    5 { 'a page is referenced -- merging would widen a per-page decision to 2MB' }
                    6 { ('the page table could not be read at leaf {0}' -f $cmIdx) }
                    default { ('reason ' + $cmWhy) }
                }
                Write-Host ('pt canmerge: gpa=0x{0:X}  region base=0x{1:X}' -f $cmGpa2, $cmBase)
                Write-Host ('  can_merge = {0}' -f $(if ($cmCan -eq 1) { 'YES' } else { 'NO' }))
                Write-Host ('  reason    : {0}' -f $cmWhyText)
                if ($cmRef -ne 0) {
                    $refs = @()
                    if ($cmRef -band 1) { $refs += 'npf-armed' }
                    if ($cmRef -band 2) { $refs += 'int3-owned' }
                    if ($cmRef -band 4) { $refs += 'hidden' }
                    if ($cmRef -band 8) { $refs += 'view-owned' }
                    Write-Host ('  references: {0}' -f ($refs -join ', '))
                }
                if ($cmCan -eq 1) {
                    Write-Host '  NOTE: this is a probe. Nothing was merged -- the collapse itself is'
                    Write-Host '        not implemented, and when it is it must re-run these conditions.'
                }
                return
            }

            if ($Arg1 -eq 'split') {
                #
                # 9.740: ask for the 2MB -> 4KB split that already existed.
                #
                # Before this, the only way to observe granularity was to arm an
                # INT3 breakpoint, which also writes 0xCC into the target page and
                # allocates a shadow frame. Turning a read-only question into a
                # mutation is the wrong shape.
                #
                # usage: pt split <gpa>
                #
                # Refusal reasons are distinct on purpose -- "already 4KB" is not
                # "no page here", and neither is "the context was wrong".
                #
                if ($null -eq $Arg2) { throw 'pt split: usage: pt split <hex_gpa>' }
                $spGpa = ConvertTo-HexVa $Arg2
                $req = New-PtReq 10 0 $spGpa 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 64) { throw "pt split: short reply ($($out.Length) bytes)" }
                $spOk  = [BitConverter]::ToUInt64($out, 0)
                $spGpa2= [BitConverter]::ToUInt64($out, 8)
                $spWhy = [BitConverter]::ToUInt64($out, 16)
                $spWas = [BitConverter]::ToUInt64($out, 24)
                $spNow = [BitConverter]::ToUInt64($out, 32)
                $spSt  = [BitConverter]::ToUInt64($out, 40)
                $spAl  = [BitConverter]::ToUInt64($out, 48)
                # 9.745: o[7] carries the registry-refusal delta for reason 5.
                $spDrop = if ($out.Length -ge 64) { [BitConverter]::ToUInt64($out, 56) } else { 0 }
                $whyText = switch ($spWhy) {
                    0 { 'split performed' }
                    1 { 'no present page at this GPA' }
                    2 { 'already 4KB (idempotent no-op, not an error)' }
                    3 { 'PASSIVE-only: refused in this context (the split allocates)' }
                    4 { ('split failed, status=0x{0:X8}' -f $spSt) }
                    #
                    # 9.745: distinct from 4 on purpose. "The registry is full"
                    # and "the allocator failed" need different fixes, and before
                    # this they both answered reason 4. This reading is what makes
                    # 9.739's fix observable from outside the kernel, instead of
                    # something inferred from a leaked 4 KB page at unload.
                    5 { ('REFUSED: the NPT PT registry is full (cap reached, {0} registration(s) refused) -- no PT page was allocated and nothing leaked; merge or unload to free slots' -f $spDrop) }
                    default { ('reason ' + $spWhy) }
                }
                Write-Host ('pt split: gpa=0x{0:X}' -f $spGpa2)
                Write-Host ('  result: {0}' -f $whyText)
                Write-Host ('  was_large={0}  now_large={1}  PT pages allocated={2}' -f $spWas, $spNow, $spAl)
                if ($spOk -eq 1 -and $spWhy -eq 0) {
                    if ($spWas -eq 1 -and $spNow -eq 0 -and $spAl -eq 1) {
                        Write-Host '  VERDICT: the 2MB entry became 4KB leaves and exactly one PT page was'
                        Write-Host '           allocated -- the three readings agree.'
                    } else {
                        Write-Host '  VERDICT: INCONSISTENT -- a split should give was=1 now=0 alloc=1.'
                        Write-Host '           Read it as a finding, not as success.'
                    }
                    Write-Host '  NOTE: no TLB flush was performed. This reports the TABLES; whether the'
                    Write-Host '        guest already sees 4KB leaves is a separate question.'
                }
                return
            }

            if ($Arg1 -eq 'shadowdiff') {
                #
                # 9.736: did the INT3 shadow frame copy the page correctly?
                #
                # The mechanism promises: guest page keeps 0xCC, shadow holds the
                # page with the ORIGINAL byte, NPT leaf points at the shadow. So
                # the two differ at exactly one offset, and only in that byte.
                #
                # Nothing checked that until now. One wrong byte in the copy means
                # the guest runs on a page that is subtly not its own, and every
                # layer above reports that as "the target behaved unexpectedly" --
                # the hardest symptom to trace backwards.
                #
                # usage: pt shadowdiff <pid> <hex_va> [max]
                #
                if ($null -eq $Arg2 -or $null -eq $Arg3) {
                    throw 'pt shadowdiff: usage: pt shadowdiff <pid> <hex_va> [max]'
                }
                $sdPid = [uint32]::Parse($Arg2)
                $sdVa  = ConvertTo-HexVa $Arg3
                $sdMax = 8
                if ($null -ne $Arg4 -and "$Arg4" -ne '') { $sdMax = [uint32]::Parse($Arg4) }
                $req = New-PtReq 9 $sdPid $sdVa 0 $sdMax
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 64) { throw "pt shadowdiff: short reply ($($out.Length) bytes)" }
                $sdOk  = [BitConverter]::ToUInt64($out, 0)
                if ($sdOk -eq 0) {
                    $why = [BitConverter]::ToUInt64($out, 16)
                    $whyText = switch ($why) {
                        1 { 'the VA is not an armed INT3 slot' }
                        2 { 'allocation failed' }
                        3 { 'one of the two pages could not be read' }
                        default { ('reason ' + $why) }
                    }
                    Write-Host ('pt shadowdiff: pid={0} va=0x{1:X} -> cannot diff: {2}' -f $sdPid, $sdVa, $whyText)
                    return
                }
                $sdGpa  = [BitConverter]::ToUInt64($out, 8)
                $sdSha  = [BitConverter]::ToUInt64($out, 16)
                $sdOrig = [BitConverter]::ToUInt64($out, 24)
                $sdDiff = [BitConverter]::ToUInt64($out, 32)
                $sdRep  = [BitConverter]::ToUInt64($out, 40)
                Write-Host ('pt shadowdiff: pid={0} va=0x{1:X}' -f $sdPid, $sdVa)
                Write-Host ('  guest page gpa=0x{0:X}   shadow frame=0x{1:X}   orig byte=0x{2:X2}' -f $sdGpa, $sdSha, $sdOrig)
                Write-Host ('  differing bytes = {0}  (reported {1})' -f $sdDiff, $sdRep)
                if ($sdDiff -eq 0) {
                    Write-Host '  NO DIFFERENCES: the shadow is a byte-identical copy. For an armed INT3 this'
                    Write-Host '  is itself suspicious -- the breakpoint byte should differ.'
                }
                # 9.736: SPLIT THE QWORD THROUGH ITS BYTES -- the third time this exact
                # trap has been hit in this tree (9.732 was 'pt bits', and the same
                # '-band 0xFFFFFFFF' overflow appears here).
                #
                # PowerShell's -band converts its operands to Int32 when neither is a
                # small constant, so masking the low 32 bits of 0x4DCC00000000 threw
                # 'Cannot convert 85538568667136 to System.UInt32'. The value was
                # RIGHT -- offset 0, guest 0xCC, shadow 0x4D -- and the line that
                # printed it died. Again: the criterion breaks, the data is fine.
                #
                # GetBytes + explicit little-endian field extraction has no
                # conversion at all, so there is nothing to overflow.
                for ($k = 0; $k -lt [int]$sdRep; $k++) {
                    $packed = [BitConverter]::ToUInt64($out, 64 + $k * 8)
                    $pb = [BitConverter]::GetBytes($packed)
                    $off   = [uint32][BitConverter]::ToUInt32($pb, 0)   # bits 0..31
                    $gByte = [byte]$pb[4]                               # bits 32..39
                    $sByte = [byte]$pb[5]                               # bits 40..47
                    Write-Host ('  +0x{0:X4}  guest=0x{1:X2}  shadow=0x{2:X2}' -f $off, $gByte, $sByte)
                }
                if ($sdDiff -eq 1 -and $sdRep -ge 1) {
                    $p0 = [BitConverter]::ToUInt64($out, 64)
                    $p0b = [BitConverter]::GetBytes($p0)
                    $g0 = [byte]$p0b[4]
                    $s0 = [byte]$p0b[5]
                    if ($g0 -eq 0xCC -and $s0 -eq [byte]$sdOrig) {
                        Write-Host '  VERDICT: exactly one differing byte, guest=0xCC and shadow=the original'
                        Write-Host '           byte -- this is precisely what the mechanism promises.'
                    } else {
                        Write-Host ('  VERDICT: one differing byte but it is NOT the expected pair' +
                                    ' (guest=0x{0:X2} shadow=0x{1:X2} orig=0x{2:X2})' -f $g0, $s0, $sdOrig)
                    }
                }
                return
            }

            if ($Arg1 -eq 'tlbf') {
                #
                # 9.734: what our OWN TLB invalidations did.
                #
                # This is not about the guest's flushes -- INVLPG/INVLPGA are not
                # intercepted, so we never see those. It is about the two places
                # where WE invalidate, and both exist because a stale translation
                # would produce a wrong answer rather than a slow one.
                #
                # Read it when a mapping change does not take effect. Zero here
                # means the flush never ran; a rising count with the change still
                # not visible means the flush ran and did not work. Those are
                # different bugs and they look the same from outside.
                #
                $req = New-PtReq 8 0 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 64) { throw "pt tlbf: short reply ($($out.Length) bytes)" }
                $nInv  = [BitConverter]::ToUInt64($out, 0)
                $nInva = [BitConverter]::ToUInt64($out, 8)
                $lastI = [BitConverter]::ToUInt64($out, 16)
                $lastA = [BitConverter]::ToUInt64($out, 24)
                $lastAsid = [BitConverter]::ToUInt64($out, 32)
                $nDistinct = [BitConverter]::ToUInt64($out, 40)
                $bm = [BitConverter]::ToUInt64($out, 48)
                Write-Host ('pt tlbf: INVLPG={0}  INVLPGA={1}' -f $nInv, $nInva)
                if ($nInv -gt 0) { Write-Host ('  last INVLPG  va=0x{0:X}' -f $lastI) }
                if ($nInva -gt 0) { Write-Host ('  last INVLPGA va=0x{0:X}  asid={1}' -f $lastA, $lastAsid) }
                Write-Host ('  distinct asids seen = {0}  (bitmap 0x{1:X8})' -f $nDistinct, $bm)
                if ($nInv -eq 0 -and $nInva -eq 0) {
                    Write-Host '  both zero: no flush has been issued since this load'
                }
                return
            }

            if ($Arg1 -eq 'bits') {
                #
                # 9.732: decode EVERY flag of one leaf entry, and print the RAW
                # value next to the decoded ones.
                #
                # That pairing is the point, not a convenience: mem-pte already
                # prints attrs computed by the same kind of code this would use, so
                # decoding it here and comparing to itself proves nothing. Handing
                # the raw 64-bit entry to the reader lets an independent decode
                # (this line, or the AMD APM by hand) disagree with the driver.
                #
                # Two bits mem-pte does not decode are reported because they change
                # what the memory engine may safely do with the page:
                #   COW -- set means the first write copies instead of faulting, so
                #          arming it for write protection silently does nothing.
                #   PK  -- any of 59..62 means PKRU mediates access and no NPT remap
                #          accounts for it.
                #
                if ($null -eq $Arg2 -or $null -eq $Arg3) {
                    throw 'pt bits: usage: pt bits <pid> <hex_va>'
                }
                $bpid = [uint32]::Parse($Arg2)
                $bva  = ConvertTo-HexVa $Arg3
                $req  = New-PtReq 6 $bpid $bva 0 0
                $out  = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 48) { throw "pt bits: short reply ($($out.Length) bytes)" }
                $ok    = [BitConverter]::ToUInt64($out, 0)
                $entry = [BitConverter]::ToUInt64($out, 8)
                $ep    = [BitConverter]::ToUInt64($out, 16)
                $lvIdx = [BitConverter]::ToUInt64($out, 24)
                $pa    = [BitConverter]::ToUInt64($out, 32)
                $bits  = [BitConverter]::ToUInt64($out, 40)
                if ($ok -eq 0) {
                    # 9.732: o[5] high dword carries WHY. 'cannot resolve the address
                    # space' and 'the page is not mapped' are different answers.
                    $why = $bits -shr 32
                    $whyText = switch ($why) { 1 { 'the pid has no resolvable CR3' } default { 'the VA is not mapped (walk stopped at a non-present level)' } }
                    Write-Host ('pt bits: pid={0} va=0x{1:X} -> no entry: {2}' -f $bpid, $bva, $whyText)
                    return
                }
                # 9.732: DO THE ARITHMETIC IN [uint64] END TO END.
                #
                # Two PowerShell traps hit this line, in this order:
                #   1. -shr/-band work on Int32 unless an operand is wider, so
                #      ($lvIdx -shr 32) on 0x400000010 threw 'Cannot convert
                #      17179869200 to System.Int32' before [int] was even reached.
                #   2. Casting back with [int](...) then, on the self-map reply,
                #      threw 'Cannot convert -1 to System.UInt64' -- a value the
                #      driver is entitled to send (it uses (uint64_t)-1 for
                #      "none") met a narrowing cast on the way out.
                # Both failures landed on the criteria line, not on the data,
                # which is this round's recurring shape. Doing the whole
                # expression in [uint64] removes both without a special case.
                # 9.732: THE LOW HALF COMES FROM THE BYTES, NOT FROM -band.
                #
                # Measured on 0x400000010 (levels 4, index 16):
                #   [int]($lv -band 0xFFFFFFFF)              -> throws Int32 overflow
                #   [int](([uint64]$lv) -band 0xFFFFFFFF)    -> throws the same
                #   [int](([uint64]$lv) -band [uint64]0xFFFFFFFF) -> 'convert -1 to UInt64'
                # -band converts its operands to Int32 when neither is a small
                # constant, so "mask off the low 32 bits" is the one operation it
                # cannot do on this value. Splitting the qword into its two dwords
                # is exact and has no conversion at all.
                $lvBytes = [BitConverter]::GetBytes([uint64]$lvIdx)
                $levels  = [int][BitConverter]::ToUInt32($lvBytes, 4)
                $idx     = [int][BitConverter]::ToUInt32($lvBytes, 0)
                $leafName = switch ($levels) { 2 { '1G' } 3 { '2M' } 4 { '4K' } default { '?' } }
                # 9.732: EVERY BIT TEST IS DONE ON THE RAW $entry, IN [uint64].
                # 
                # $bits is a driver-side convenience packing; testing bits of it in
                # PowerShell hits the same 32-bit -band that broke the level decode
                # (0x400000010 -> 'Cannot convert 17179869200 to System.Int32'). The
                # raw entry is the number the whole op exists to hand over, so the
                # flag string can simply be computed from it -- and then the two
                # lines agree by construction, which is what a reader checks.
                $e = [uint64]$entry
                $flagText = @()
                if (($e -band 1) -ne 0) { $flagText += 'P' }
                if (($e -band 2) -ne 0) { $flagText += 'W' }
                if (($e -band 4) -ne 0) { $flagText += 'U' }
                if (($e -band 0x20) -ne 0) { $flagText += 'A' }
                if (($e -band 0x40) -ne 0) { $flagText += 'D' }
                if (($e -band 0x100) -ne 0) { $flagText += 'G' }
                if ($e -ge 0x8000000000000000) { $flagText += 'NX' }
                if (($e -band 0x200) -ne 0) { $flagText += 'COW' }
                if (($e -band 0x0800000000000000) -ne 0 -or ($e -band 0x4000000000000000) -ne 0) { $flagText += 'PK' }
                Write-Host ('pt bits: pid={0} va=0x{1:X} leaf={2} entry[0x{3:X}]={4}' -f $bpid, $bva, $leafName, $idx, ('0x' + $entry.ToString('X16')))
                Write-Host ('  entry_pa=0x{0:X}  pa=0x{1:X}' -f $ep, $pa)
                Write-Host ('  bits: {0}' -f ($(if ($flagText.Count) { $flagText -join ' ' } else { '(none)' })))
                # The per-bit table is the independent decode: a reader compares it
                # against the raw value above without trusting either side alone.
                Write-Host ('  raw decode of 0x{0:X16}: P={1} W={2} U={3} A={4} D={5} G={6} NX={7} COW={8} PK={9}' -f `
                    $e, [int](($e -band 1) -ne 0), [int](($e -band 2) -ne 0), [int](($e -band 4) -ne 0),
                    [int](($e -band 0x20) -ne 0), [int](($e -band 0x40) -ne 0), [int](($e -band 0x100) -ne 0),
                    [int]($e -ge 0x8000000000000000), [int](($e -band 0x200) -ne 0),
                    [int](($e -band 0x0800000000000000) -ne 0 -or ($e -band 0x4000000000000000) -ne 0))
                return
            }

            if ($Arg1 -eq 'selfmap') {
                #
                # 9.732: is this address space's PML4 mapped inside itself.
                #
                # Neither answer is a defect. What matters is WHICH frame the
                # self-map points at: a self-map to an unexpected frame is a way to
                # rewrite the whole address space through one write, and a page walk
                # that does not know about it can be walked into a loop.
                #
                if ($null -eq $Arg2 -or $null -eq $Arg3) {
                    throw 'pt selfmap: usage: pt selfmap <pid> <hex_va>'
                }
                $spid = [uint32]::Parse($Arg2)
                $sva  = ConvertTo-HexVa $Arg3
                $req  = New-PtReq 7 $spid $sva 0 0
                $out  = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ($out.Length -lt 48) { throw "pt selfmap: short reply ($($out.Length) bytes)" }
                $ok    = [BitConverter]::ToUInt64($out, 0)
                $frame = [BitConverter]::ToUInt64($out, 8)
                $sidx  = [BitConverter]::ToUInt64($out, 16)
                $sptr  = [BitConverter]::ToUInt64($out, 24)
                $scnt  = [BitConverter]::ToUInt64($out, 32)
                if ($ok -eq 0) {
                    Write-Host ('pt selfmap: pid={0} -> no CR3 to inspect' -f $spid)
                    return
                }
                Write-Host ('pt selfmap: pid={0} cr3_frame=0x{1:X}' -f $spid, $frame)
                # 9.732: compare the BITS, do not narrow the value. The driver
                # answers "no self-map" with (uint64_t)-1, and [int64]$sidx on
                # 0xFFFFFFFFFFFFFFFF throws 'Cannot convert -1 to System.UInt64'
                # instead of answering the question. -eq against the same bit
                # pattern has no such failure mode.
                if ($sidx -eq 0xFFFFFFFFFFFFFFFF) {
                    Write-Host '  no PML4 entry points at the CR3 frame itself: this address space has no self-map'
                } else {
                    Write-Host ('  self-map at PML4[{0}] -> frame 0x{1:X}   ({2} entr(ies) match)' -f $sidx, $sptr, $scnt)
                    Write-Host ('  0x1 EDGE: a write through PML4[{0}] rewrites the whole address space. Treat any' -f $sidx)
                    Write-Host '            page-table operation as needing to know about it.'
                }
                return
            }

            $p = [uint32]::Parse($Arg1)
            $sub = if ($null -ne $Arg2) { "$Arg2".ToLower() } else { 'cr3' }

            if ($sub -eq 'cr3') {
                $req = New-PtReq 0 $p 0 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ([BitConverter]::ToUInt64($out, 0) -eq 0) {
                    Write-Host ("pt: pid={0} CR3 lookup FAILED (offset wrong for this build, or no such process)" -f $p)
                    return
                }
                $raw = [BitConverter]::ToUInt64($out, 8)
                $dtb = [BitConverter]::ToUInt64($out, 16)
                $pc = [BitConverter]::ToUInt64($out, 24)
                Write-Host ("pt: pid={0} raw=0x{1:X16} dtb=0x{2:X12} pcid={3} noflush={4}" -f $p, $raw, $dtb, (Get-QwordLo32 $pc), (Get-QwordHi32 $pc))
                return
            }

            if ($sub -eq 'tree') {
                if ($null -eq $Arg3) { throw 'pt: usage: pt <pid> tree <hex_va>' }
                $va = ConvertTo-HexVa $Arg3
                $req = New-PtReq 1 $p $va 0 0
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ([BitConverter]::ToUInt64($out, 0) -eq 0) {
                    Write-Host ("pt: pid={0} tree FAILED (no CR3)" -f $p)
                    return
                }
                Write-Host ("pt: va=0x{0:X} dtb=0x{1:X12} pa=0x{2:X}" -f $va, [BitConverter]::ToUInt64($out, 8), [BitConverter]::ToUInt64($out, 24))
                Write-Host ("  PML4E  0x{0:X16} @ pa 0x{1:X}" -f [BitConverter]::ToUInt64($out, 32), [BitConverter]::ToUInt64($out, 40))
                Write-Host ("  PDPTE  0x{0:X16} @ pa 0x{1:X}" -f [BitConverter]::ToUInt64($out, 48), [BitConverter]::ToUInt64($out, 56))
                Write-Host ("  PDE    0x{0:X16} @ pa 0x{1:X}" -f [BitConverter]::ToUInt64($out, 64), [BitConverter]::ToUInt64($out, 72))
                Write-Host ("  PTE    0x{0:X16} @ pa 0x{1:X}" -f [BitConverter]::ToUInt64($out, 80), [BitConverter]::ToUInt64($out, 88))
                $lv = [BitConverter]::ToUInt64($out, 96)
                $leaf = [BitConverter]::ToUInt64($out, 104)
                $leafName = switch ($leaf) { 0 { 'none (absent)' } 1 { '4 KB' } 2 { '2 MB' } 3 { '1 GB' } default { "?$leaf" } }
                Write-Host ("  levels read={0} leaf={1}" -f $lv, $leafName)
                return
            }

            if ($sub -eq 'map' -or $sub -eq 'pages') {
                if ($null -eq $Arg3 -or $null -eq $Arg4) {
                    throw ("pt: usage: pt <pid> {0} <hex_start> <hex_end> [max]" -f $sub)
                }
                $start = ConvertTo-HexVa $Arg3
                $end = ConvertTo-HexVa $Arg4
                if ($end -le $start) { throw 'pt: end must be above start' }
                $maxv = 0
                if ($null -ne $Arg5) { $maxv = [uint32]::Parse($Arg5) }

                if ($sub -eq 'map') {
                    $req = New-PtReq 2 $p $start $end 0
                    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                    if ([BitConverter]::ToUInt64($out, 0) -eq 0) {
                        Write-Host 'pt map: FAILED (no CR3, or range above the 1 GB scan ceiling)'
                        return
                    }
                    $pages = [BitConverter]::ToUInt64($out, 8)
                    $bytes = [BitConverter]::ToUInt64($out, 16)
                    Write-Host ("pt map: 0x{0:X}-0x{1:X}  mapped {2} page(s) / {3} byte(s)" -f $start, $end, $pages, $bytes)
                    Write-Host ("  4K={0} 2M={1} 1G={2}" -f  [BitConverter]::ToUInt64($out, 24), [BitConverter]::ToUInt64($out, 32), [BitConverter]::ToUInt64($out, 40))
                    Write-Host ("  writable={0} executable={1} user={2}" -f  [BitConverter]::ToUInt64($out, 48), [BitConverter]::ToUInt64($out, 56), [BitConverter]::ToUInt64($out, 64))
                    $gap = [BitConverter]::ToUInt64($out, 72)
                    if ($gap -ne 0) { Write-Host ("  first gap at 0x{0:X}" -f $gap) }
                    $runVa = [BitConverter]::ToUInt64($out, 80)
                    $runSz = [BitConverter]::ToUInt64($out, 88)
                    if ($runSz -ne 0) { Write-Host ("  largest run 0x{0:X} ({1} byte(s))" -f $runVa, $runSz) }
                    if ([BitConverter]::ToUInt64($out, 96) -ne 0) { Write-Host '  TRUNCATED at the visit ceiling (65536 pages)' }
                    return
                }

                $req = New-PtReq 3 $p $start $end $maxv
                $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83A)) -InBytes $req -OutputLength 4096
                if ([BitConverter]::ToUInt64($out, 0) -eq 0) {
                    Write-Host 'pt pages: FAILED (no CR3, or range above the 1 GB scan ceiling)'
                    return
                }
                $n = [BitConverter]::ToUInt64($out, 8)
                $trunc = [BitConverter]::ToUInt64($out, 16)
                Write-Host ("pt pages: {0} row(s){1}" -f $n, $(if ($trunc -ne 0) { ' (TRUNCATED)' } else { '' }))
                for ($i = 0; $i -lt $n; $i++) {
                    $at = (4 + $i * 4) * 8
                    $va = [BitConverter]::ToUInt64($out, $at)
                    $pa = [BitConverter]::ToUInt64($out, $at + 8)
                    $sz = [BitConverter]::ToUInt64($out, $at + 16)
                    $fl = [BitConverter]::ToUInt64($out, $at + 24)
                    $szName = switch ($sz) { 0x1000 { '4K' } 0x200000 { '2M' } 0x40000000 { '1G' } default { "0x$($sz.ToString('X'))" } }
                    Write-Host ("  0x{0:X16} -> 0x{1:X12} {2} {3}{4}{5}" -f  $va, $pa, $szName, $(if (($fl -band 1) -ne 0) { 'W' } else { '-' }), $(if (($fl -band 2) -ne 0) { 'U' } else { '-' }), $(if (($fl -band 4) -ne 0) { 'N' } else { 'X' }))
                }
                return
            }


            throw 'pt: usage: pt [<pid> [cr3|tree <va>|map <start> <end>|pages <start> <end> [max]]] | pt rev <hex_pa> [max] [full] [pid] | pt bits <pid> <hex_va> | pt selfmap <pid> <hex_va>'
        }
        'win' {
            # 9.594: window capture suppression (IOCTL 0x83B).
            #
            # The driver calls NtUserSetWindowDisplayAffinity in win32kfull.sys.
            # That call reads the GUI state of the CALLING THREAD, so this
            # command has to be issued from the UI thread of the process that
            # owns the window -- a worker thread has no Win32Thread and the
            # driver reports code 3 instead of guessing.
            function New-WinReq([uint32]$op, [uint64]$hwnd, [uint32]$affinity, [uint32]$flags) {
                # 9.617 -- 40 bytes, not 24. The driver's win handler rejects
                # anything shorter with STATUS_BUFFER_TOO_SMALL, which surfaces
                # in user mode as Win32 error 0x7A (ERROR_INSUFFICIENT_BUFFER),
                # and every window command was dead: even the stats read with
                # no arguments takes this same path.
                #
                # The struct is yghv_ioctl_win_req_t (control_ioctl.h:1005):
                #   op(4) affinity(4) hwnd(8) flags(4) _pad(4) arg0(8) arg1(8)
                # The old builder stopped after flags, so the two ULONG_PTR
                # arguments had nowhere to go -- op POST could never have worked.
                $req = New-Object byte[] 40
                [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
                [BitConverter]::GetBytes([uint32]$affinity).CopyTo($req, 4)
                [BitConverter]::GetBytes([uint64]$hwnd).CopyTo($req, 8)
                [BitConverter]::GetBytes([uint32]$flags).CopyTo($req, 16)
                [BitConverter]::GetBytes([uint64]0).CopyTo($req, 24)
                [BitConverter]::GetBytes([uint64]0).CopyTo($req, 32)
                return ,$req
            }
            function Get-WinErr([uint64]$c) {
                if ($c -eq 1) { return 'win32kfull.sys not loaded (no interactive session?)' }
                if ($c -eq 2) { return 'display-affinity export not found in win32kfull' }
                if ($c -eq 3) { return 'calling thread has no GUI state - issue this from the UI thread' }
                if ($c -eq 4) { return 'bad argument (hwnd out of range)' }
                if ($c -eq 5) { return 'the win32k call refused this window' }
                if ($c -eq 6) { return 'written value did not read back' }
                return ('unknown code ' + $c)
            }
            if ($null -eq $Arg1) {
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83B)) -InBytes (New-WinReq 2 0 0 0) -OutputLength 4096
                # reply layout (yghv_win.c dispatch): [0]sets [1]gets [2]refused [3]verify_fail [4]no_gui [5]init_ok [6]posts [7]last_affinity
                Write-Host ('win: sets={0} gets={1} refused={2} verify_fail={3} no_gui={4} init_ok={5}' -f `
                    [BitConverter]::ToUInt64($r,0), [BitConverter]::ToUInt64($r,8), [BitConverter]::ToUInt64($r,16), `
                    [BitConverter]::ToUInt64($r,24), [BitConverter]::ToUInt64($r,32), [BitConverter]::ToUInt64($r,40))
                Write-Host ('win: posts={0} last_affinity=0x{1:X}' -f [BitConverter]::ToUInt64($r,48), [BitConverter]::ToUInt64($r,56))
                return
            }
            $v = "$Arg1".ToLower()
            if ($v -eq 'set') {
                if ($null -eq $Arg2) { throw 'win set: usage: win set <hwnd-hex> [affinity-hex]' }
                $h = ConvertTo-HexVa "$Arg2"
                $a = 0x11
                if ($null -ne $Arg3) { $a = ConvertTo-HexVa "$Arg3" }
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83B)) -InBytes (New-WinReq 0 $h $a 0) -OutputLength 4096
                if ([BitConverter]::ToUInt64($r,0) -eq 0) {
                    throw ('win set failed: ' + (Get-WinErr ([BitConverter]::ToUInt64($r,8))))
                }
                Write-Host ('win: hwnd=0x{0:X} affinity=0x{1:X} applied and verified' -f $h, [BitConverter]::ToUInt64($r,16))
                return
            }
            if ($v -eq 'get') {
                if ($null -eq $Arg2) { throw 'win get: usage: win get <hwnd-hex>' }
                $h = ConvertTo-HexVa "$Arg2"
                $r = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x83B)) -InBytes (New-WinReq 1 $h 0 0) -OutputLength 4096
                if ([BitConverter]::ToUInt64($r,0) -eq 0) {
                    throw ('win get failed: ' + (Get-WinErr ([BitConverter]::ToUInt64($r,8))))
                }
                Write-Host ('win: hwnd=0x{0:X} affinity=0x{1:X}' -f $h, [BitConverter]::ToUInt64($r,16))
                return
            }
            throw 'win: usage: win | win set <hwnd> [affinity] | win get <hwnd>'
        }
        default {
            throw ("unknown command: {0}" -f $Command)
        }
    }
} finally {
    if ($handle -ne [IntPtr]::Zero) {
        [YghvCtlNative]::CloseHandle($handle) | Out-Null
        $handle = [IntPtr]::Zero
    }
}
