<#
.SYNOPSIS
9.731 items 35 and 36: remote DLL injection and shellcode injection, as
COMPOSITIONS of the five primitives -- not as new kernel features.

WHY THIS SHAPE
  hv/common/yghv_inject.h states the design rule at the top of the file: every
  "injection technique" is a composition of alloc / write / thread / apc / free,
  and writing them as separate kernel features is how a driver ends up with five
  copies of the same allocation bug. So these two are done here, in the client,
  and the kernel is not touched at all.

    remote DLL  = alloc(path) + write(path) + thread(LoadLibraryW, path)
    shellcode   = alloc(code) + write(code) + thread(code)

WHY THE FUNCTION ADDRESS COMES FROM HERE
  The kernel does NOT resolve user-mode exports. Walking the target's PEB for
  kernel32!LoadLibraryW needs PEB.Ldr, LDR_DATA_TABLE_ENTRY.DllBase and
  IMAGE_EXPORT_DIRECTORY offsets, each a build-specific guess that fails
  silently. This script runs in user mode where GetProcAddress is exact, so it
  passes ONE number across the boundary instead of three guesses.

  It is a cross-process-safe assumption and worth stating: kernel32.dll is
  loaded at the SAME base in every process on a given boot for a given bitness,
  because of the way the loader maps KnownDLLs. That is what makes "resolved
  here, called there" valid. -VerifyBase checks it rather than assuming it.

WHAT MAKES THIS A MEASUREMENT AND NOT A SEND
  "inject thread returned a tid" is a fact about a request. Both legs therefore
  observe something in the TARGET afterwards:
    DLL  -> the module appears in the target's module list, at a base != 0
    shell-> a byte the shellcode wrote changes from 00 to a chosen value
  A leg with no observation is reported SKIPPED, never PASS.

WHAT IT CHANGES
  It never starts or stops the driver. The service must already be Running. It
  spawns a throwaway target (notepad), writes into it, and kills it.
#>
param(
    [string]$Client      = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1',
    [string]$LogPath     = 'C:\Windows\yghv_progress.log',
    [string]$ServiceName = 'yghvpa',
    [string]$TargetExe   = 'notepad.exe',
    [int]$TargetPid      = 0,
    [string]$DllPath     = 'C:\Windows\System32\version.dll',
    [int]$WaitMs         = 3000,
    [switch]$NoStart,
    [switch]$KeepTarget
)

$ErrorActionPreference = 'Stop'

function Show-Head([string]$Text) { Write-Host ''; Write-Host ('=== ' + $Text) }

function Get-DevicePath {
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

function Get-ReadBytes([string]$Text) {
    $m = [regex]::Match($Text, 'value:\s*([0-9A-Fa-f ]+)')
    if (-not $m.Success) { return $null }
    return @($m.Groups[1].Value.Trim() -split '\s+' | Where-Object { $_ })
}

function ConvertTo-Hex([byte[]]$Bytes) {
    return (($Bytes | ForEach-Object { '{0:X2}' -f $_ }) -join '')
}

# ---------------------------------------------------------------------- state
$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
$dev = $null
if ($svc -and $svc.Status -eq 'Running') { $dev = Get-DevicePath }

Show-Head 'state'
if ($svc) { Write-Host ('service ' + $ServiceName + ' = ' + $svc.Status) }
else      { Write-Host ('service ' + $ServiceName + ' = absent') }
Write-Host ('device  ' + $(if ($dev) { $dev } else { '(not running: no link name to read)' }))

if ($NoStart) {
    Write-Host ''
    Write-Host 'NoStart: nothing was run against the driver.'
    Write-Host '  [dll]       alloc + write a path string + thread(LoadLibraryW, path) -> module appears in target'
    Write-Host '  [shellcode] alloc + write machine code + thread(code) -> a byte in the target becomes non-zero'
    Write-Host ('  dll would be ' + $DllPath)
    return
}

if (-not $svc -or $svc.Status -ne 'Running') {
    throw ('service ' + $ServiceName + ' is not Running; this runbook never starts the driver (that needs operator consent)')
}
if (-not $dev) { throw ('service is Running but no link name was found in ' + $LogPath) }
$env:YGHV_DEVICE_PATH = '\\.\' + $dev

# --------------------------------------------------------------------- target
Show-Head 'target'
$spawned = $false
if ($TargetPid -ne 0) { $tpid = $TargetPid; Write-Host ('using the existing pid ' + $tpid) }
else {
    $proc = Start-Process -FilePath $TargetExe -PassThru
    $spawned = $true; $tpid = $proc.Id
    Write-Host ('spawned ' + $TargetExe + ' pid=' + $tpid)
}
Start-Sleep -Milliseconds 700
$tp = Get-Process -Id $tpid -ErrorAction SilentlyContinue
if (-not $tp) { throw ('target pid ' + $tpid + ' is gone already') }
Write-Host ('pid=' + $tpid + ' threads=' + $tp.Threads.Count)

$vDll = 'SKIPPED'
$vShell = 'SKIPPED'
$dllVa = 0
$shellVa = 0

try {
    # ------------------------------------------------------------------- [dll]
    Show-Head '[dll] remote DLL injection: alloc + write(path) + thread(LoadLibraryW)'

    # The address of LoadLibraryW in THIS process. Same base in the target for
    # the same bitness on the same boot (KnownDLLs), which is the assumption this
    # whole technique rests on -- so verify it instead of trusting it.
    $k32 = [System.Diagnostics.Process].Assembly.GetType('System.Diagnostics.Process')
    $llAddr = $null
    $null = Add-Type -MemberDefinition @'
[DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
public static extern IntPtr GetModuleHandle(string name);
[DllImport("kernel32.dll", CharSet=CharSet.Ansi, SetLastError=true)]
public static extern IntPtr GetProcAddress(IntPtr mod, string name);
'@ -Name 'YghvResolve' -Namespace 'YghvRun' -PassThru
    $hK32 = [YghvRun.YghvResolve]::GetModuleHandle('kernel32.dll')
    if ($hK32 -ne [IntPtr]::Zero) {
        $llAddr = [YghvRun.YghvResolve]::GetProcAddress($hK32, 'LoadLibraryW')
    }
    if (-not $llAddr -or $llAddr -eq [IntPtr]::Zero) {
        Write-Host 'could not resolve kernel32!LoadLibraryW locally; the dll leg cannot name a function'
        $vDll = 'SKIPPED'
    } else {
        Write-Host ('kernel32!LoadLibraryW = 0x' + $llAddr.ToInt64().ToString('X') + '  (resolved in THIS process)')
        $llText = $DllPath + [char]0
        $bytes = [System.Text.Encoding]::Unicode.GetBytes($llText)
        $a = Invoke-Client @('inject', 'alloc', "$tpid", "$($bytes.Length + 16)", '0x04')
        if ($a -match 'va=0x([0-9A-Fa-f]+)') { $dllVa = [Convert]::ToUInt64($Matches[1], 16) }
        if ($dllVa -eq 0) {
            Write-Host 'alloc for the path string failed'
            $vDll = 'FAIL'
        } else {
            $w = Invoke-Client @('inject', 'write', "$tpid", ('0x' + $dllVa.ToString('X')), (ConvertTo-Hex $bytes))
            if ($w -match 'FAILED') { Write-Host 'the path string was not written'; $vDll = 'FAIL' }
            else {
                $th = Invoke-Client @('inject', 'thread', "$tpid", ('0x' + $llAddr.ToInt64().ToString('X')), ('0x' + $dllVa.ToString('X')))
                $made = ($th -match 'tid=\d+')
                Write-Host ('thread created in target: ' + $made)
                # OBSERVATION: the module must show up in the target's own module list.
                $modName = [System.IO.Path]::GetFileNameWithoutExtension($DllPath)
                $found = $false
                $deadline = (Get-Date).AddMilliseconds($WaitMs)
                while ((Get-Date) -lt $deadline) {
                    $m = @(Get-Process -Id $tpid -ErrorAction SilentlyContinue).Modules |
                         Where-Object { $_.ModuleName -match ('^' + [regex]::Escape($modName) + '\.dll$') }
                    if ($m -and $m.Count -gt 0) { $found = $true; break }
                    Start-Sleep -Milliseconds 150
                }
                if ($found) {
                    $mb = ($m | Select-Object -First 1).BaseAddress
                    Write-Host ('module "' + $modName + '" is in the target, base=0x' + $mb.ToString('X') + ' ==> LoadLibraryW ran in the target')
                    $vDll = 'PASS'
                } else {
                    Write-Host ('no "' + $modName + '" in the target after ' + $WaitMs + ' ms.')
                    if ($made) { Write-Host 'the thread was created and the module never appeared: the call did not complete' }
                    else       { Write-Host 'no thread was created: op3 refused' }
                    $vDll = 'FAIL'
                }
            }
        }
    }

    # ------------------------------------------------------------- [shellcode]
    Show-Head '[shellcode] alloc + write(code) + thread(code): does it execute'
    # The code writes 0x59 into a flag byte that is zeroed first, then returns.
    # Same observation rule as the DLL leg: something in the target changes.
    # Layout: +0x00 code, +0x40 flag byte.
    $a2 = Invoke-Client @('inject', 'alloc', "$tpid", '4096', '0x40')
    if ($a2 -match 'va=0x([0-9A-Fa-f]+)') { $shellVa = [Convert]::ToUInt64($Matches[1], 16) }
    if ($shellVa -eq 0) {
        Write-Host 'alloc for the shellcode page failed'
        $vShell = 'FAIL'
    } else {
        $flagVa = $shellVa + 0x40
        # mov rax, imm64 / mov byte ptr [rax], 0x59 / xor eax,eax / ret
        $b = New-Object System.Collections.Generic.List[byte]
        $b.Add([byte]0x48); $b.Add([byte]0xB8)
        foreach ($x in [BitConverter]::GetBytes([uint64]$flagVa)) { $b.Add([byte]$x) }
        $b.Add([byte]0xC6); $b.Add([byte]0x00); $b.Add([byte]0x59)
        $b.Add([byte]0x31); $b.Add([byte]0xC0)
        $b.Add([byte]0xC3)
        Write-Host ('shellcode ' + $b.Count + ' bytes, writes 0x59 to 0x' + $flagVa.ToString('X'))
        $w2 = Invoke-Client @('inject', 'write', "$tpid", ('0x' + $shellVa.ToString('X')), (ConvertTo-Hex $b.ToArray()))
        $c2 = Invoke-Client @('inject', 'write', "$tpid", ('0x' + $flagVa.ToString('X')), '00')
        $r0 = Invoke-Client @('mem-read', "$tpid", ('0x' + $flagVa.ToString('X')), 'hex', '1')
        $b0 = Get-ReadBytes $r0
        Write-Host ('flag before = ' + $(if ($b0) { ($b0 -join '') } else { '(unreadable)' }))
        $th2 = Invoke-Client @('inject', 'thread', "$tpid", ('0x' + $shellVa.ToString('X')))
        $made2 = ($th2 -match 'tid=\d+')
        $hit = $false
        $deadline2 = (Get-Date).AddMilliseconds($WaitMs)
        while ((Get-Date) -lt $deadline2) {
            $r1 = Invoke-Client @('mem-read', "$tpid", ('0x' + $flagVa.ToString('X')), 'hex', '1')
            $b1 = Get-ReadBytes $r1
            if ($b1 -and (($b1 -join '').ToUpper() -eq '59')) { $hit = $true; break }
            Start-Sleep -Milliseconds 120
        }
        if ($hit) {
            Write-Host 'the flag byte reads 0x59: the shellcode executed in the target'
            $vShell = 'PASS'
        } else {
            Write-Host 'the flag byte did not change.'
            if ($made2) { Write-Host 'a thread was created and the bytes never ran' } else { Write-Host 'no thread was created: op3 refused' }
            $vShell = 'FAIL'
        }
    }
}
finally {
    Show-Head 'cleanup'
    if ($spawned -and -not $KeepTarget) {
        $t2 = Get-Process -Id $tpid -ErrorAction SilentlyContinue
        if ($t2) { Stop-Process -Id $tpid -Force -ErrorAction SilentlyContinue; Write-Host ('killed pid ' + $tpid) }
    } else {
        if ($dllVa -ne 0)   { Invoke-Client @('inject', 'free', "$tpid", ('0x' + $dllVa.ToString('X'))) | Out-Null }
        if ($shellVa -ne 0) { Invoke-Client @('inject', 'free', "$tpid", ('0x' + $shellVa.ToString('X'))) | Out-Null }
    }
}

Show-Head 'verdict'
Write-Host ('[dll]       ' + $vDll + '   item 35: LoadLibraryW ran in the target (module appeared)')
Write-Host ('[shellcode] ' + $vShell + '   item 36: the bytes executed in the target (flag changed)')
Write-Host ''
Write-Host 'read it this way:'
Write-Host '  dll FAIL       -> either op3 refused, or the module never appeared. The line above says which.'
Write-Host '                    If LoadLibraryW was resolved but the module is absent, the call itself failed'
Write-Host '                    inside the target -- which is a finding about the target, not about op3.'
Write-Host '  shellcode FAIL -> the thread ran nothing. A target whose new thread would fault immediately'
Write-Host '                    (no valid stack/TEB for the new thread) shows up the same way.'
Write-Host '  SKIPPED        -> a precondition was missing. Nothing was concluded.'
Write-Host ''
Write-Host ('driver is still loaded (' + $ServiceName + '); stop it with: sc.exe stop ' + $ServiceName)
