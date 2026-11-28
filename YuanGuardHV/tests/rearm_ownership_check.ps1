<#
.SYNOPSIS
  9.672: a re-arm must be guarded by an ownership question.

.DESCRIPTION
  The #DB path re-arms a page by calling yghv_bp_rearm_bare(), which revokes
  WRITE on whatever page it is handed - it has no table of its own. The marker
  that names the page (ControlArea.GuestPaOfGhcb) is cleared by the #DB that
  CONSUMES it, not by the teardown, so it can outlive a mem-bp clear by one
  single-step. An unguarded call therefore write-protects a page nobody owns,
  and the guest faults on a page it believes writable.

  Measured 2026-11-22 08:52: 0x139 at nt!KiFastFailDispatch on the first
  mem-bp clear 1 after 13 recorded NPF hits on the target page.

  The rule this gate enforces: every call to yghv_bp_rearm_bare() in the VMEXIT
  handler must sit inside a condition that also asks yghv_bp_owns_page().
#>
[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-Findings {
    param([object[]]$Sources)

    $findings = @()
    $calls = 0
    foreach ($s in $Sources) {
        $lines = $s.Text -split "\r?\n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            if ($line -match '^\s*(//|\*)') { continue }
            if ($line -notmatch 'yghv_bp_rearm_bare\s*\(') { continue }
            # A declaration or the definition itself is not a call: it has a
            # return type in front of the name.
            if ($line -match '^\s*(?:extern\s+)?(?:int|void|NTSTATUS|UINT64|UINT32|LONG|ULONG)\b') { continue }
            $calls++
            # The guard may be on this line or in the four lines above it (a
            # wrapped condition), never further: a guard far away is not a
            # guard, it is a coincidence.
            $from = [Math]::Max(0, $i - 4)
            $window = ($lines[$from..$i] -join ' ')
            if ($window -match 'yghv_bp_owns_page\s*\(') { continue }
            $findings += [pscustomobject]@{
                File = $s.Name
                Line = $i + 1
                Text = $line.Trim()
            }
        }
    }
    return [pscustomobject]@{ Findings = $findings; Calls = $calls }
}

function Get-SourceSet {
    param([string]$Base)
    $hv = Join-Path $Base 'hv'
    if (-not (Test-Path $hv)) { throw "rearm_ownership_check: no hv directory under $Base" }
    $files = @(Get-ChildItem -Path $hv -Recurse -Filter '*.c' -File) +
             @(Get-ChildItem -Path $hv -Recurse -Filter '*.cpp' -File) +
             @(Get-ChildItem -Path (Join-Path $hv 'common') -Recurse -Filter '*.h' -File -ErrorAction SilentlyContinue)
    return @($files | ForEach-Object {
        [pscustomobject]@{ Name = $_.Name; Text = (Get-Content -Raw -LiteralPath $_.FullName) }
    })
}

if ($SelfTest) {
    # 9.674: a real newline. A literal @@N@@ left every case on ONE line, so the
    # window arithmetic below was never exercised by the self-test.
    $nl = [string][char]10
    $cases = @(
        @{ Name = 'unguarded-rearm'; Text = "if (x) {@@N@@    yghv_bp_rearm_bare(page);@@N@@}"; Want = 1 },
        @{ Name = 'guarded-same-line'; Text = 'if (own(page) && yghv_bp_owns_page(page)) yghv_bp_rearm_bare(page);'; Want = 0 },
        @{ Name = 'guarded-wrapped'; Text = "if (yghv_protect_find_page_bare(page) == NULL &&@@N@@    yghv_bp_owns_page(page))@@N@@    yghv_bp_rearm_bare(page);"; Want = 0 },
        @{ Name = 'commented-out'; Text = '// yghv_bp_rearm_bare(page);'; Want = 0 },
        @{ Name = 'declaration'; Text = 'int yghv_bp_rearm_bare(uint64_t gpa) {'; Want = 0 }
        @{ Name = 'guard-too-far'; Text = "if (own(page))@@N@@    a;@@N@@    b;@@N@@    c;@@N@@    d;@@N@@    e;@@N@@    yghv_bp_rearm_bare(page);"; Want = 1 }
    )
    $bad = 0
    foreach ($c in $cases) {
        $text = $c.Text.Replace('@@N@@', $nl)
        $r = Get-Findings -Sources @([pscustomobject]@{ Name = $c.Name; Text = $text })
        $got = $r.Findings.Count
        if ($got -ne $c.Want) {
            $bad++
            Write-Host "[FAIL] self-test '$($c.Name)': expected $($c.Want) finding(s), got $got"
        }
    }
    if ($bad -gt 0) {
        Write-Host "[FAIL] rearm ownership: $bad self-test case(s) failed"
        exit 1
    }
    Write-Host "[PASS] rearm ownership: $($cases.Count) self-test cases behave"
    exit 0
}

$root = Split-Path -Parent $PSScriptRoot
$sources = Get-SourceSet -Base $root
$res = Get-Findings -Sources $sources
if ($res.Findings.Count -gt 0) {
    foreach ($f in $res.Findings) {
        Write-Host "[FAIL] $($f.File):$($f.Line) re-arms a page without asking who owns it: $($f.Text)"
    }
    Write-Host "[FAIL] rearm ownership: $($res.Findings.Count) unguarded call(s) of $($res.Calls)"
    exit 1
}
Write-Host "[PASS] rearm ownership: $($res.Calls) re-arm call(s), every one guarded by yghv_bp_owns_page"
exit 0