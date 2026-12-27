$ErrorActionPreference = 'Stop'

# obj_freshness.ps1 -- M6 buildfix prescan for build.bat's incremental compile.
#
# DEFECT 1 (.h does not trigger a rebuild): build.bat's :compile compared only
# the module's .c against its .obj, so editing any .h and no .c left every .obj
# looking newer than its source and a STALE object was linked into the new image.
#
# DEFECT 2 (locale-string comparison is not a time comparison): the freshness
# test was a string compare over the For-variable timestamp output, and that
# output is LOCALIZED - on this machine day/month/year plus a 12-hour clock plus
# AM/PM markers. String order is not chronological order. Decisive counter-
# examples, measured in m6-buildfix-report.md (T1):
#   same day : obj 00:10, src 11:50 -> obj is STALE, but the obj string sorts
#              ABOVE the src string (12:10 vs 11:50 in 12-hour form) and the
#              old logic kept the stale obj;
#   across   : obj 05-12, src 26-12 -> obj is STALE, but the unpadded day makes
#              the obj string sort ABOVE the src string (5/... vs 26/...) and
#              the old logic kept the stale obj again.
# Readings true of the string, false of the order - the exact shape this tree
# keeps paying for. So this script compares DateTime VALUES (LastWriteTimeUtc),
# never strings.
#
# METHOD: one pass, run once before the compile loop. For every module the loop
# will visit, delete its .obj when the .obj is missing, older than its .c, or
# older than ANY .h under hv\ (conservative full-header dependency: headers
# change rarely, and one spurious rebuild is cheap next to linking a stale
# object). After this pass build.bat's :compile only needs its existence fast
# path: obj present -> (cached), obj absent -> compile. That keeps the output
# style and the error propagation of the loop unchanged.
#
# INPUTS (optional; build.bat exports them): HV_MODULES (the compile loop's own
# space-separated module list), HV_DIR, BIN_DIR. Without HV_MODULES the list is
# derived from hv\**\*.c; without HV_DIR / BIN_DIR they are derived from this
# script's own location. Plain cmdlets only, no Add-Type; CRLF line endings
# (eol_check.ps1).

$toolsDir = $PSScriptRoot
$projectDir = Split-Path -Parent $toolsDir

if ($env:HV_DIR) {
    $hvDir = $env:HV_DIR
} else {
    $hvDir = Join-Path $projectDir 'hv'
}
if ($env:BIN_DIR) {
    $binDir = $env:BIN_DIR
} else {
    $binDir = Join-Path $projectDir 'bin'
}

# One work-list entry per module the compile loop will visit: label, source, obj.
$work = @()
if ($env:HV_MODULES) {
    $modules = @($env:HV_MODULES -split '\s+' | Where-Object { $_ -ne '' })
    foreach ($m in $modules) {
        $srcPath = Join-Path $hvDir (($m.Replace('/', '\')) + '.c')
        $objName = (Split-Path $m -Leaf) + '.obj'
        $work += [pscustomobject]@{ Label = $m + '.c'; Src = $srcPath; Obj = (Join-Path $binDir $objName) }
    }
} else {
    $cFiles = @(Get-ChildItem -Path $hvDir -Recurse -Filter '*.c')
    foreach ($c in $cFiles) {
        $objName = [IO.Path]::GetFileNameWithoutExtension($c.Name) + '.obj'
        $work += [pscustomobject]@{ Label = $c.Name; Src = $c.FullName; Obj = (Join-Path $binDir $objName) }
    }
}
if ($work.Count -eq 0) {
    Write-Host '[ERROR] obj_freshness: no modules found (HV_MODULES empty and no .c under hv)'
    exit 1
}

# Newest header timestamp under hv\: every obj older than this is stale. The
# .h tree is walked once - 64 headers on this tree - not per module.
$newestHeaderUtc = [datetime]::MinValue
$headerCount = 0
foreach ($h in @(Get-ChildItem -Path $hvDir -Recurse -Filter '*.h')) {
    $headerCount += 1
    if ($h.LastWriteTimeUtc -gt $newestHeaderUtc) {
        $newestHeaderUtc = $h.LastWriteTimeUtc
    }
}

$removed = @()
$missing = 0
foreach ($w in $work) {
    if (-not (Test-Path -LiteralPath $w.Obj)) {
        # Missing obj: :compile compiles it. Nothing to delete.
        $missing += 1
        continue
    }
    $objItem = Get-Item -LiteralPath $w.Obj
    $why = ''
    if (-not (Test-Path -LiteralPath $w.Src)) {
        $why = 'source missing'
    } elseif ($objItem.LastWriteTimeUtc -lt (Get-Item -LiteralPath $w.Src).LastWriteTimeUtc) {
        $why = 'source newer than obj'
    } elseif (($headerCount -gt 0) -and ($objItem.LastWriteTimeUtc -lt $newestHeaderUtc)) {
        $why = 'header newer than obj'
    }
    if ($why -ne '') {
        Remove-Item -LiteralPath $w.Obj -Force
        $removed += ('{0} [{1}; {2}]' -f (Split-Path $w.Obj -Leaf), $why, $w.Label)
    }
}

foreach ($r in $removed) {
    Write-Host ('  stale obj removed: {0}' -f $r)
}
$kept = $work.Count - $removed.Count - $missing
Write-Host ('[YuanGuardHV] obj prescan: {0} kept, {1} stale removed, {2} missing ({3} module obj(s), {4} header(s) considered)' -f $kept, $removed.Count, $missing, $work.Count, $headerCount)
exit 0
