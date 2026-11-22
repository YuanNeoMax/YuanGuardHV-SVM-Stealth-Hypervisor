<#
  yghv_hide_check.ps1 -- 9.666: the per-CR3 split view, measured from the GUEST.

  WHY THIS SCRIPT EXISTS

  Every split-view experiment up to 9.665 ran INSIDE the driver (vprobe abtest:
  register an observer, execute CPUID, read the watched page). That cannot work,
  and the reason is not subtle once stated: the driver is the hypervisor. Its own
  code runs in HOST mode, where
    - a CPUID is answered by the hardware and never exits (no VMEXIT, so the pick
      site in svm_simplevm206.cpp never runs during the window),
    - a page read is translated by the guest's page tables only, never by the NPT,
  so s2 could read REAL no matter how correct the mechanism was. 9.636, 9.639 and
  9.665 all measured that null.

  The guest is Windows (CPUID leaf 0x40000000 answers "SimpleSvm   " with the
  hypervisor bit set from any user process, which is our own SvHandleCpuid). So
  the observation has to be made from a USER-MODE process reading its own page.

  WHAT IT PROVES

  stage 1 (one process): the process reads its own watched page REAL without an
  observer and DECOY with one registered for its own CR3 -- including a page whose
  translation was already cached, so the table switch is visible, not just
  selectable.
  stage 2 (two processes, ONE shared physical page): with only the parent's CR3
  registered, the parent reads DECOY and a child with a different CR3 reads REAL.
  That is the 271-274 mechanism premise, on hardware.

  USAGE
    $env:YGHV_DEV_SUFFIX = '0ecb29f4'      # tail of \\.\YuanGuardHV_xxxxxxxx
    powershell -NoProfile -ExecutionPolicy Bypass -File yghv_hide_check.ps1 [-Stage 1|2|3|both]

  The script tears everything down in finally: unobserver, unsplit, allow off.
  It never initializes the view subsystem (VIEW op 0 is init, not stats -- see the
  trap note in the 9.666 record).
#>
param([string]$Stage = 'both')  # 1 | 2 | 3 | both

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class YghvHide {
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
  public static extern IntPtr CreateFileW(string n, uint acc, uint share, IntPtr sec, uint disp, uint flags, IntPtr tmpl);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool DeviceIoControl(IntPtr h, uint code, byte[] inb, uint inl, byte[] outb, uint outl, out uint ret, IntPtr ov);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern IntPtr VirtualAlloc(IntPtr addr, UIntPtr size, uint type, uint prot);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool VirtualLock(IntPtr addr, UIntPtr size);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern IntPtr MapViewOfFile(IntPtr hMap, uint access, uint offHigh, uint offLow, UIntPtr bytes);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool UnmapViewOfFile(IntPtr p);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
}
'@

$MAGIC_REAL  = [int64]0x1111222233334444
$MAGIC_DECOY = [int64]0x777788889999AAAA
$SZ = [UIntPtr]::new(4096)
$DEV = '\\.\YuanGuardHV_' + $env:YGHV_DEV_SUFFIX
$h = [YghvHide]::CreateFileW($DEV, 3221225472, 3, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero)
if ($h -eq [IntPtr]::new(-1)) {
    throw "yghv_hide_check: cannot open $DEV (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
}

function Get-Code([uint32]$function) { return (([uint32]0x5947 -shl 16) -bor ($function -shl 2)) }
$CODE_VIEW = Get-Code 0x81F
$CODE_PTE  = Get-Code 0x815

function Invoke-Ioctl([uint32]$code, [byte[]]$inb, [uint32]$outl) {
    $o = New-Object byte[] $outl
    $ret = [uint32]0
    $len = [uint32]$(if ($inb) { $inb.Length } else { 0 })
    $ok = [YghvHide]::DeviceIoControl($h, $code, $inb, $len, $o, $outl, [ref]$ret, [IntPtr]::Zero)
    if (-not $ok) { throw ("ioctl 0x{0:X} failed {1}" -f $code, [Runtime.InteropServices.Marshal]::GetLastWin32Error()) }
    return ,$o
}

# VIEW request: [0] u32 op, then a/b/c as u64 at 8/16/24. Reply: 8 qwords.
function Invoke-View([uint32]$op, [uint64]$a, [uint64]$b, [uint64]$c) {
    $req = New-Object byte[] 32
    [BitConverter]::GetBytes($op).CopyTo($req, 0)
    [BitConverter]::GetBytes($a).CopyTo($req, 8)
    [BitConverter]::GetBytes($b).CopyTo($req, 16)
    [BitConverter]::GetBytes($c).CopyTo($req, 24)
    $o = Invoke-Ioctl $CODE_VIEW $req 64
    $q = @(); for ($i = 0; $i -lt 8; $i++) { $q += [BitConverter]::ToUInt64($o, $i * 8) }
    return ,$q
}

function Get-Stats {
    $o = Invoke-Ioctl $CODE_VIEW $null 64
    return [pscustomobject]@{
        ready = [BitConverter]::ToUInt64($o, 0)
        pages = [BitConverter]::ToUInt64($o, 24)
        observers = [BitConverter]::ToUInt64($o, 32)
        to_alt = [BitConverter]::ToUInt64($o, 40)
        to_main = [BitConverter]::ToUInt64($o, 48)
        fail = [BitConverter]::ToUInt64($o, 56)
    }
}

# Walk OUR OWN page tables through the driver's mem-pte op (0x815): pid, va -> ok, cr3, pa.
function Resolve-Pa([uint64]$va) {
    $req = New-Object byte[] 16
    [BitConverter]::GetBytes([uint32]$PID).CopyTo($req, 0)
    [BitConverter]::GetBytes($va).CopyTo($req, 8)
    $o = Invoke-Ioctl $CODE_PTE $req 128
    return @([BitConverter]::ToUInt64($o, 0), [BitConverter]::ToUInt64($o, 8), [BitConverter]::ToUInt64($o, 24))
}

function Format-Magic([int64]$v) {
    if ($v -eq $MAGIC_DECOY) { return 'DECOY' }
    if ($v -eq $MAGIC_REAL)  { return 'REAL' }
    return 'other'
}

$results = @()

# ---------------------------------------------------------------- stage 1
if ($Stage -eq 'both' -or $Stage -eq '1') {
    $pA1 = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    $pA2 = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    $pD  = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    [void][YghvHide]::VirtualLock($pA1, $SZ); [void][YghvHide]::VirtualLock($pA2, $SZ)
    [void][YghvHide]::VirtualLock($pD, $SZ)
    [Runtime.InteropServices.Marshal]::WriteInt64($pA1, $MAGIC_REAL)
    [Runtime.InteropServices.Marshal]::WriteInt64($pD,  $MAGIC_DECOY)
    $r1 = Resolve-Pa ([uint64]$pA1.ToInt64())
    $r2 = Resolve-Pa ([uint64]$pA2.ToInt64())
    $r3 = Resolve-Pa ([uint64]$pD.ToInt64())
    if (-not $r1[0] -or -not $r2[0] -or -not $r3[0]) { throw 'stage 1: page walk failed' }
    $paA1 = $r1[2]; $paA2 = $r2[2]; $paD = $r3[2]; $cr3 = $r1[1]
    Write-Host ("stage1: pid={0} cr3=0x{1:X} paA1=0x{2:X} paA2=0x{3:X} paDecoy=0x{4:X}" -f $PID, $cr3, $paA1, $paA2, $paD)
    $split1 = $false; $split2 = $false; $obs = $false
    try {
        [void](Invoke-View 10 2 1 0)                       # allow foreign decoy frames
        # 9.683: a refusal now names itself. out[1] is the driver's reason code
        # and out[2] says whether the view was up at all -- the two facts whose
        # absence turned "split refused" into a hunt across four sessions. The
        # view is brought up by the split itself on a 9.683+ driver, so reason 1
        # no longer means "send op 0 first", it means the ALT table is missing.
        $o = Invoke-View 2 $paA1 $paA1 $paD; $split1 = [bool]$o[0]
        if (-not $split1) {
            Write-Host ("stage 1: split REFUSED  reason={0} view_ready={1} alt=0x{2:X}" -f $o[1], $o[2], $o[3])
            throw ("stage 1: split refused (reason {0})" -f $o[1])
        }
        $o = Invoke-View 2 $paA2 $paA2 $paD; $split2 = [bool]$o[0]
        if (-not $split2) {
            Write-Host ("stage 1: second split REFUSED  reason={0} view_ready={1} alt=0x{2:X}" -f $o[1], $o[2], $o[3])
            throw ("stage 1: split refused (reason {0})" -f $o[1])
        }
        $v0 = [Runtime.InteropServices.Marshal]::ReadInt64($pA1)
        $v0n = Format-Magic $v0
        Write-Host ("stage1 S0 no observer, A1 read: 0x{0:X16} {1}" -f $v0, $v0n)
        $o = Invoke-View 4 $cr3 0 0; $obs = [bool]$o[0]
        if (-not $obs) { throw 'stage 1: observer refused' }
        Start-Sleep -Milliseconds 200
        $v1 = [Runtime.InteropServices.Marshal]::ReadInt64($pA2)
        $v1n = Format-Magic $v1
        Write-Host ("stage1 S1 observer on, A2 first touch: 0x{0:X16} {1}" -f $v1, $v1n)
        $v2 = [Runtime.InteropServices.Marshal]::ReadInt64($pA1)
        $v2n = Format-Magic $v2
        Write-Host ("stage1 S2 observer on, A1 re-read (translation was cached): 0x{0:X16} {1}" -f $v2, $v2n)
        $st = Get-Stats
        Write-Host ("stage1 stats: pages={0} observers={1} to_alt={2} to_main={3} fail={4}" -f $st.pages, $st.observers, $st.to_alt, $st.to_main, $st.fail)
        $ok = ($v0n -eq 'REAL') -and ($v1n -eq 'DECOY') -and ($v2n -eq 'DECOY')
        $results += "stage1 single-process: S0=$v0n S1=$v1n S2=$v2n -> " + $(if ($ok) { 'HIDING WORKS' } else { 'FAILED' })
    } finally {
        if ($obs)     { [void](Invoke-View 5 $cr3 0 0) }
        if ($split2)  { [void](Invoke-View 3 $paA2 0 0) }
        if ($split1)  { [void](Invoke-View 3 $paA1 0 0) }
        [void](Invoke-View 10 2 0 0)
    }
}

# ---------------------------------------------------------------- stage 2
if ($Stage -eq 'both' -or $Stage -eq '2') {
    $child = Join-Path $env:TEMP 'yghv_hide_child.ps1'
    $childBody = @'
$mm = [System.IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting('Local\yghv_hide_test')
$acc = $mm.CreateViewAccessor(0, 4096)
'child: read 0x{0:X16}' -f $acc.ReadInt64(0)
$acc.Dispose(); $mm.Dispose()
'@
    Set-Content -Path $child -Value $childBody -Encoding ASCII
    $mm = [System.IO.MemoryMappedFiles.MemoryMappedFile]::CreateNew('Local\yghv_hide_test', 4096)
    $mappedPtr = [YghvHide]::MapViewOfFile($mm.SafeMemoryMappedFileHandle.DangerousGetHandle(), 6, 0, 0, $SZ)
    if ($mappedPtr -eq [IntPtr]::Zero) { throw 'stage 2: MapViewOfFile failed' }
    [Runtime.InteropServices.Marshal]::WriteInt64($mappedPtr, $MAGIC_REAL)
    $pD = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    [void][YghvHide]::VirtualLock($pD, $SZ)
    [Runtime.InteropServices.Marshal]::WriteInt64($pD, $MAGIC_DECOY)
    $rs = Resolve-Pa ([uint64]$mappedPtr.ToInt64())
    $rd = Resolve-Pa ([uint64]$pD.ToInt64())
    if (-not $rs[0] -or -not $rd[0]) { throw 'stage 2: page walk failed' }
    $paShared = $rs[2]; $paDecoy = $rd[2]; $cr3 = $rs[1]
    Write-Host ("stage2: pid={0} cr3=0x{1:X} shared pa=0x{2:X} decoy pa=0x{3:X}" -f $PID, $cr3, $paShared, $paDecoy)
    $split = $false; $obs = $false
    try {
        [void](Invoke-View 10 2 1 0)
        $o = Invoke-View 2 $paShared $paShared $paDecoy; $split = [bool]$o[0]
        if (-not $split) {
            Write-Host ("stage 2: split REFUSED  reason={0} view_ready={1} alt=0x{2:X}" -f $o[1], $o[2], $o[3])
            throw ("stage 2: split refused (reason {0})" -f $o[1])
        }
        $p0 = Format-Magic ([Runtime.InteropServices.Marshal]::ReadInt64($mappedPtr))
        $c0out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $child
        $c0 = if ("$c0out" -match '0x([0-9A-F]{16})') { Format-Magic ([int64][Convert]::ToUInt64($Matches[1], 16)) } else { '?' }
        Write-Host ("stage2 P0 no observer: parent=$p0 child=$c0")
        $o = Invoke-View 4 $cr3 0 0; $obs = [bool]$o[0]
        if (-not $obs) { throw 'stage 2: observer refused' }
        Start-Sleep -Milliseconds 200
        $p1 = Format-Magic ([Runtime.InteropServices.Marshal]::ReadInt64($mappedPtr))
        $c1out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $child
        $c1 = if ("$c1out" -match '0x([0-9A-F]{16})') { Format-Magic ([int64][Convert]::ToUInt64($Matches[1], 16)) } else { '?' }
        Write-Host ("stage2 P1 observer on parent only: parent=$p1 child=$c1")
        $st = Get-Stats
        Write-Host ("stage2 stats: pages={0} observers={1} to_alt={2} to_main={3} fail={4}" -f $st.pages, $st.observers, $st.to_alt, $st.to_main, $st.fail)
        $ok = ($p0 -eq 'REAL') -and ($c0 -eq 'REAL') -and ($p1 -eq 'DECOY') -and ($c1 -eq 'REAL')
        $results += "stage2 cross-process: P0=$p0 C0=$c0 P1=$p1 C1=$c1 -> " + $(if ($ok) { 'PER-CR3 HIDING WORKS' } else { 'FAILED' })
    } finally {
        if ($obs)    { [void](Invoke-View 5 $cr3 0 0) }
        if ($split)  { [void](Invoke-View 3 $paShared 0 0) }
        [void](Invoke-View 10 2 0 0)
        [void][YghvHide]::UnmapViewOfFile($mappedPtr)
        $mm.Dispose()
        Remove-Item -Path $child -ErrorAction SilentlyContinue
    }
}

# ---------------------------------------------------------------- stage 3
# can the SAME process be fooled through its own buffer? (it cannot: write and
# read share one translation, so whatever the writer stores the reader sees)
if ($Stage -eq 'both' -or $Stage -eq '3') {
    $pB = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    $pE = [YghvHide]::VirtualAlloc([IntPtr]::Zero, $SZ, 0x3000, 4)
    [void][YghvHide]::VirtualLock($pB, $SZ); [void][YghvHide]::VirtualLock($pE, $SZ)
    [Runtime.InteropServices.Marshal]::WriteInt64($pB, $MAGIC_REAL)
    [Runtime.InteropServices.Marshal]::WriteInt64($pE, $MAGIC_DECOY)
    $rb = Resolve-Pa ([uint64]$pB.ToInt64())
    $re = Resolve-Pa ([uint64]$pE.ToInt64())
    if (-not $rb[0] -or -not $re[0]) { throw 'stage 3: page walk failed' }
    $paB = $rb[2]; $paE = $re[2]; $cr3 = $rb[1]
    Write-Host ("stage3: pid={0} cr3=0x{1:X} buffer pa=0x{2:X} decoy pa=0x{3:X}" -f $PID, $cr3, $paB, $paE)
    $split = $false; $obs = $false
    try {
        [void](Invoke-View 10 2 1 0)
        $o = Invoke-View 2 $paB $paB $paE; $split = [bool]$o[0]
        if (-not $split) {
            Write-Host ("stage 3: split REFUSED  reason={0} view_ready={1} alt=0x{2:X}" -f $o[1], $o[2], $o[3])
            throw ("stage 3: split refused (reason {0})" -f $o[1])
        }
        $o = Invoke-View 4 $cr3 0 0; $obs = [bool]$o[0]
        if (-not $obs) { throw 'stage 3: observer refused' }
        Start-Sleep -Milliseconds 150
        $before = [Runtime.InteropServices.Marshal]::ReadInt64($pB)
        [Runtime.InteropServices.Marshal]::WriteInt64($pB, 0x2222333344445555)
        $after = [Runtime.InteropServices.Marshal]::ReadInt64($pB)
        Write-Host ("stage3 same-process write+read: before=0x{0:X16} after=0x{1:X16}" -f $before, $after)
        $probeOk = ($before -eq $MAGIC_DECOY) -and ($after -eq [int64]0x2222333344445555)
        $results += "stage3 same-CR3 buffer: before=" + (Format-Magic $before) + " write=VISIBLE -> " +
            $(if ($probeOk) { 'REDIRECTING THE ENUMERATOR BUFFER CANNOT HIDE (writer and reader share the translation)' } else { 'UNEXPECTED - inspect the numbers' })
    } finally {
        if ($obs)   { [void](Invoke-View 5 $cr3 0 0) }
        if ($split) { [void](Invoke-View 3 $paB 0 0) }
        [void](Invoke-View 10 2 0 0)
    }
}

Write-Host ''
foreach ($r in $results) { Write-Host "VERDICT: $r" }
$st = Get-Stats
Write-Host ("final: pages={0} observers={1} to_alt={2} to_main={3} fail={4}" -f $st.pages, $st.observers, $st.to_alt, $st.to_main, $st.fail)
[void][YghvHide]::CloseHandle($h)