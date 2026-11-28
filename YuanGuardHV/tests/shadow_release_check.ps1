<#
.SYNOPSIS
  9.674: a slot that dies must release its shadow frame, and every path that
  kills a slot must do it the same way.

.DESCRIPTION
  9.373 gave INT3 mode one contiguous 4 KB shadow frame per slot; 9.637 taught
  the release path to point the NPT leaf back at the real page before freeing
  (a freed frame with a live leaf naming it is the 0x1C7 mechanism) and to
  disown the frame from the view registry. That release lived inside
  yghv_bp_remove(), and remove is not the only way a slot dies:
  yghv_bp_clear_mode() zeroed the slot in place and the arm failure path
  returned early, so both leaked the frame AND its registry entry. With the
  registry capped at YGHV_VIEW_MAX_OWNED, repeated INT3 arm/clear cycles end
  by refusing every later arm with -10.

  The rule: in hv/mem_bp.c, every "RtlZeroMemory(&g_bp[...])" of a finished
  slot must have a call to yghv_bp_release_shadow() within the four lines
  above it. Self-test plants an unreleased site and a released one.
#>
[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-Findings {
    param([object[]]$Sources)

    $findings = @()
    $sites = 0
    foreach ($s in $Sources) {
        $lines = $s.Text -split "\r?\n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            if ($line -notmatch 'RtlZeroMemory\s*\(\s*&g_bp\[') { continue }
            $sites++
            $from = [Math]::Max(0, $i - 4)
            $window = ($lines[$from..$i] -join " ")
            if ($window -match 'yghv_bp_release_shadow\s*\(') { continue }
            if ($window -match 'YGHV-SHADOW-FREE') { continue }
            $findings += [pscustomobject]@{
                File = $s.Name
                Line = $i + 1
                Text = $line.Trim()
            }
        }
    }
    return [pscustomobject]@{ Findings = $findings; Sites = $sites }
}

function Get-SourceSet {
    param([string]$Base)
    $hv = Join-Path $Base 'hv'
    if (-not (Test-Path $hv)) { throw "shadow_release_check: no hv directory under $Base" }
    $files = @(Get-ChildItem -Path $hv -Recurse -Filter '*.c' -File) +
             @(Get-ChildItem -Path $hv -Recurse -Filter '*.cpp' -File)
    return @($files | ForEach-Object {
        [pscustomobject]@{ Name = $_.Name; Text = (Get-Content -Raw -LiteralPath $_.FullName) }
    })
}

if ($SelfTest) {
    # 9.674: a real newline (a literal @@N@@ would make every case one line and
    # quietly stop testing the window arithmetic below).
    $nl = [string][char]10
    $cases = @(
        @{ Name = 'no-release';      Text = "        InterlockedExchange(&g_bp[slot].active, 0);@@N@@        RtlZeroMemory(&g_bp[slot], sizeof(g_bp[slot]));"; Want = 1 }
        @{ Name = 'released';        Text = "        yghv_bp_release_shadow(slot);@@N@@        RtlZeroMemory(&g_bp[slot], sizeof(g_bp[slot]));"; Want = 0 }
        @{ Name = 'released-wrapped';Text = "        yghv_bp_release_shadow(i);@@N@@        n++;@@N@@        RtlZeroMemory(&g_bp[i], sizeof(g_bp[i]));"; Want = 0 }
        @{ Name = 'far-away-call';   Text = "        yghv_bp_release_shadow(i);@@N@@        a;@@N@@        b;@@N@@        c;@@N@@        d;@@N@@        e;@@N@@        f;@@N@@        RtlZeroMemory(&g_bp[i], sizeof(g_bp[i]));"; Want = 1 }
    )
    $bad = 0
    foreach ($c in $cases) {
        $text = $c.Text.Replace('@@N@@', $nl)
        $r = Get-Findings -Sources @([pscustomobject]@{ Name = $c.Name; Text = $text })
        $got = $r.Findings.Count
        if ($got -ne $c.Want) {
            $bad++
            Write-Host ("[FAIL] self-test {0}: expected {1} finding(s), got {2}" -f $c.Name, $c.Want, $got)
        }
    }
    if ($bad -gt 0) {
        Write-Host ("[FAIL] shadow release: {0} of {1} self-test case(s) wrong" -f $bad, $cases.Count)
        exit 1
    }
    Write-Host ("[PASS] shadow release: {0} self-test cases behave" -f $cases.Count)
    exit 0
}

$base = Split-Path -Parent $PSScriptRoot
$r = Get-Findings -Sources (Get-SourceSet -Base $base)
if ($r.Findings.Count -gt 0) {
    foreach ($f in $r.Findings) {
        Write-Host ("[FAIL] {0}:{1} zeroes a slot without releasing its shadow frame: {2}" -f $f.File, $f.Line, $f.Text)
    }
    Write-Host ("[FAIL] shadow release: {0} unreleased site(s) of {1}" -f $r.Findings.Count, $r.Sites)
    exit 1
}
if ($r.Sites -lt 1) {
    Write-Host "[FAIL] shadow release: no slot-zeroing site found at all - the pattern changed, this gate is now blind"
    exit 1
}
Write-Host ("[PASS] shadow release: {0} slot-zeroing site(s), every one releases its shadow frame" -f $r.Sites)
exit 0