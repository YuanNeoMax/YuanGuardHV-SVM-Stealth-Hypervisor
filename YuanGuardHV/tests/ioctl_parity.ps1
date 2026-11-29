$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$header = Join-Path $root 'hv\common\control_ioctl.h'
# 9.716: the device type moved out of the .ps1 and into the C# it was always part of.
# yghv_ctl.ps1 no longer contains '(0x5947u << 16)' -- yghv_ctl_native.cs does, because
# the 601 lines of P/Invoke that carry it became their own file. The check follows the
# value rather than the filename: it reads whichever file now defines the constant.
$psClient = Join-Path $root 'tools\yghv_ctl_native.cs'
$psClientFallback = Join-Path $root 'tools\yghv_ctl.ps1'
$javaClient = Join-Path $root 'tools\yghv_client\YghvCtl.java'

function Get-CIoctlFunctions {
    param([string]$Path)
    $text = Get-Content -LiteralPath $Path -Raw
    $map = @{}
    foreach ($m in [regex]::Matches(
        $text,
        '#define\s+(IOCTL_YGHV_\w+)\s+\\?\s*YGHV_CTL_CODE\([^,]+,\s*(0x[0-9A-Fa-f]+)')) {
        $map[$m.Groups[1].Value] = [Convert]::ToInt64($m.Groups[2].Value, 16)
    }
    return $map
}

function Get-PSFunctions {
    # 9.700: the client is no longer ONE file. 9.699 moved the transport (and the
    # six reader helpers that name their own codes) into tools/core.ps1, and this
    # check kept reading only yghv_ctl.ps1 -- so it reported six C-side codes as
    # missing from the client while they were sitting in the new file. That is the
    # general shape of "the code moved, the checker's field of view did not".
    # 9.716: $psClient now points at yghv_ctl_native.cs (9.716 moved the device type
    # there with the C# it belongs to), so the script itself must be named explicitly.
    # Same shape as 9.700: the value moved, the checker's field of view did not.
    $set = @{}
    $files = @()
    foreach ($cand in @($psClient, $psClientFallback)) {
        if ($cand -and (Test-Path -LiteralPath $cand)) { $files += Get-Item -LiteralPath $cand }
    }
    $modDir = Join-Path (Split-Path -Parent $psClient) 'ctl'
    if (Test-Path -LiteralPath $modDir) {
        $files += @(Get-ChildItem -LiteralPath $modDir -Recurse -Filter '*.ps1' -File)
    }
    $core = Join-Path (Split-Path -Parent $psClient) 'core.ps1'
    if (Test-Path -LiteralPath $core) { $files += @(Get-Item -LiteralPath $core) }
    foreach ($f in $files) {
        $text = Get-Content -LiteralPath $f.FullName -Raw
        foreach ($m in [regex]::Matches($text, 'IoCtl\((0x[0-9A-Fa-f]+)\)')) {
            $set[[Convert]::ToInt64($m.Groups[1].Value, 16)] = $true
        }
    }
    return @($set.Keys | Sort-Object)
}

function Get-JavaFunctions {
    $text = Get-Content -LiteralPath $javaClient -Raw
    $set = @{}
    foreach ($m in [regex]::Matches($text, 'FN_\w+\s*=\s*(0x[0-9A-Fa-f]+)')) {
        $set[[Convert]::ToInt64($m.Groups[1].Value, 16)] = $true
    }
    return @($set.Keys | Sort-Object)
}

$c = Get-CIoctlFunctions -Path $header
$ps = Get-PSFunctions
$java = Get-JavaFunctions
$cValues = @($c.Values | Sort-Object)

if (Compare-Object $cValues $ps) {
    throw "IOCTL parity FAIL: C vs PowerShell mismatch`nC: $($cValues -join ',')`nPS: $($ps -join ',')"
}
if (Compare-Object $cValues $java) {
    throw "IOCTL parity FAIL: C vs Java mismatch`nC: $($cValues -join ',')`nJava: $($java -join ',')"
}

# REV-032: also verify the full CTL_CODE constants (device type / method /
# access) are identical across the header and all three client implementations,
# so a drift in the formula itself is caught, not just the function numbers.
$jniClient = Join-Path (Split-Path -Parent $javaClient) 'native\yghv_ctl_jni.c'

function Get-CConstant {
    param([string]$Pattern, [string]$Path)
    $text = Get-Content -LiteralPath $Path -Raw
    if ($text -match $Pattern) { return [Convert]::ToInt64($Matches[1], 16) }
    return -1
}

$cDevType  = Get-CConstant -Path $header    -Pattern '#define\s+YGHV_IOCTL_DEVICE_TYPE\s+(0x[0-9A-Fa-f]+)'
$cMethod   = Get-CConstant -Path $header    -Pattern '#define\s+YGHV_METHOD_BUFFERED\s+(\d+)'
$cAccess   = Get-CConstant -Path $header    -Pattern '#define\s+YGHV_FILE_ANY_ACCESS\s+(\d+)'
$psDevType = Get-CConstant -Path $psClient -Pattern '\(0x([0-9A-Fa-f]+)u?\s*<<\s*16\)'
if ($null -eq $psDevType -or $psDevType -eq 0xFFFFFFFF) {
    # the constant is not where we think it is -- read the script too before failing,
    # so a future move does not look like a parity violation
    $psDevType = Get-CConstant -Path $psClientFallback -Pattern '\(0x([0-9A-Fa-f]+)u?\s*<<\s*16\)'
}
$javaDev   = Get-CConstant -Path $javaClient -Pattern '\(0x([0-9A-Fa-f]+)\s*<<\s*16\)'
$jniDev    = Get-CConstant -Path $jniClient -Pattern '0x([0-9A-Fa-f]+)\s*<<\s*16'

if ($cDevType -ne 0x5947) { throw "IOCTL parity FAIL: header device type 0x$($cDevType.ToString('X')) != 0x5947" }
if ($cMethod -ne 0 -or $cAccess -ne 0) {
    throw "IOCTL parity FAIL: header METHOD=$cMethod ACCESS=$cAccess (expected 0/0)"
}
if ($psDevType -ne $cDevType -or $javaDev -ne $cDevType -or $jniDev -ne $cDevType) {
    throw "IOCTL parity FAIL: device-type drift C=0x$($cDevType.ToString('X')) PS=0x$($psDevType.ToString('X')) Java=0x$($javaDev.ToString('X')) JNI=0x$($jniDev.ToString('X'))"
}

Write-Host "[PASS] IOCTL parity: C=$($c.Count) PowerShell=$($ps.Count) Java=$($java.Count)"
Write-Host "[PASS] IOCTL constants: device type=0x5947 METHOD=0 ACCESS=0 across C/PS/Java/JNI"
