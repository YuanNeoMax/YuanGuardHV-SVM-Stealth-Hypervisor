<#
.SYNOPSIS
  9.673: the last-resort heal must not be gated on a subsystem that does not
  own the page.

.DESCRIPTION
  When a guest writes a page whose NPT leaf lost WRITE and nobody claims it
  (mem_bp misses, the protection subsystem answers NONE), the #NPF handler has
  one correct move: open the leaf and let the store re-execute. The helper it
  used for that, yghv_protect_reopen_page_bare(), begins with
  "if (!g_protect.active) return;" - right for its own callers, wrong here:
  mem_bp write-protects pages without ever consulting g_protect.active, and
  the protection subsystem sets active=FALSE around batch mutations. In such a
  window the heal was a silent no-op, the guest retried the store, and the
  machine span in #NPF with GIF=0.

  Two properties this gate enforces:
    A. the exit path calls yghv_protect_heal_page_bare() and no longer calls
       yghv_protect_reopen_page_bare() as a statement;
    B. the body of yghv_protect_heal_page_bare() never mentions
       g_protect.active.
#>
[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-Body {
    param([string]$Text, [string]$Signature)
    $idx = $Text.IndexOf($Signature)
    if ($idx -lt 0) { return $null }
    $depth = 0
    $started = $false
    for ($i = $idx; $i -lt $Text.Length; $i++) {
        $ch = $Text[$i]
        if ($ch -eq '{') { $depth++; $started = $true }
        elseif ($ch -eq '}') {
            $depth--
            if ($started -and $depth -eq 0) {
                return $Text.Substring($idx, $i - $idx + 1)
            }
        }
    }
    return $null
}

function Get-Findings {
    param([object[]]$Sources)

    $findings = @()
    $healCalls = 0
    $healDefs = 0
    foreach ($s in $Sources) {
        $lines = $s.Text -split "\r?\n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            if ($line -match '^\s*(?:/|\*)') { continue }
            if ($line -match 'yghv_protect_reopen_page_bare\s*\(') {
                if ($line -match '^\s*(?:extern\s+)?(?:void|int|NTSTATUS)\b') { continue }
                $findings += [pscustomobject]@{
                    File = $s.Name
                    Line = $i + 1
                    Rule = 'A'
                    Text = $line.Trim()
                }
                continue
            }
            if ($line -match 'yghv_protect_heal_page_bare\s*\(') {
                if ($line -match '^\s*(?:extern\s+)?(?:void|int|NTSTATUS)\b') { continue }
                $healCalls++
            }
        }

        $body = Get-Body -Text $s.Text -Signature 'void yghv_protect_heal_page_bare(uint64_t gpa) {'
        if ($body) {
            $healDefs++
            if ($body -match 'g_protect\.active') {
                $findings += [pscustomobject]@{
                    File = $s.Name
                    Line = 0
                    Rule = 'B'
                    Text = 'yghv_protect_heal_page_bare() still consults g_protect.active'
                }
            }
        }
    }
    return [pscustomobject]@{ Findings = $findings; HealCalls = $healCalls; HealDefs = $healDefs }
}

function Get-SourceSet {
    param([string]$Base)
    $hv = Join-Path $Base 'hv'
    if (-not (Test-Path $hv)) { throw "heal_path_check: no hv directory under $Base" }
    $files = @(Get-ChildItem -Path $hv -Recurse -Filter '*.c' -File) +
             @(Get-ChildItem -Path $hv -Recurse -Filter '*.cpp' -File) +
             @(Get-ChildItem -Path (Join-Path $hv 'common') -Recurse -Filter '*.h' -File -ErrorAction SilentlyContinue)
    return @($files | ForEach-Object {
        [pscustomobject]@{ Name = $_.Name; Text = (Get-Content -Raw -LiteralPath $_.FullName) }
    })
}

if ($SelfTest) {
    # 9.675: a real newline. A literal @@N@@ made .Replace() a no-op, so every
    # case was ONE line and brace/line arithmetic was never exercised.
    $nl = [string][char]10
    $cases = @(
        @{ Name = 'reopen-statement';      Text = '                yghv_protect_reopen_page_bare(gpa);'; Want = 1 }
        @{ Name = 'heal-statement';        Text = '                yghv_protect_heal_page_bare(gpa);'; Want = 0 }
        @{ Name = 'reopen-declaration';    Text = 'extern void yghv_protect_reopen_page_bare(UINT64 gpa);'; Want = 0 }
        @{ Name = 'reopen-commented';      Text = '                // yghv_protect_reopen_page_bare(gpa);'; Want = 0 }
        @{ Name = 'heal-body-gated';       Text = "void yghv_protect_heal_page_bare(uint64_t gpa) {@@N@@    if (!g_protect.active)@@N@@        return;@@N@@}"; Want = 1 }
        @{ Name = 'heal-body-npt-only';    Text = "void yghv_protect_heal_page_bare(uint64_t gpa) {@@N@@    if (!g_npt.pml4_pa)@@N@@        return;@@N@@}"; Want = 0 }
    )
    $bad = 0
    foreach ($c in $cases) {
        $text = $c.Text.Replace('@@N@@', $nl)
        $r = Get-Findings -Sources @([pscustomobject]@{ Name = $c.Name; Text = $text })
        $got = $r.Findings.Count
        if ($got -ne $c.Want) {
            $bad++
            Write-Host ("[FAIL] self-test {0}: expected {1} finding(s), got {2}" -f $c.Name, $c.Want, $got)
            foreach ($f in $r.Findings) { Write-Host ("       rule {0}: {1}" -f $f.Rule, $f.Text) }
        }
    }
    if ($bad -gt 0) {
        Write-Host ("[FAIL] heal path: {0} of {1} self-test case(s) wrong" -f $bad, $cases.Count)
        exit 1
    }
    Write-Host ("[PASS] heal path: {0} self-test cases behave" -f $cases.Count)
    exit 0
}

$base = Split-Path -Parent $PSScriptRoot
$sources = Get-SourceSet -Base $base
$r = Get-Findings -Sources $sources
if ($r.Findings.Count -gt 0) {
    foreach ($f in $r.Findings) {
        Write-Host ("[FAIL] {0}:{1} rule {2}: {3}" -f $f.File, $f.Line, $f.Rule, $f.Text)
    }
    Write-Host ("[FAIL] heal path: {0} finding(s)" -f $r.Findings.Count)
    exit 1
}
if ($r.HealDefs -lt 1) {
    Write-Host "[FAIL] heal path: no definition of yghv_protect_heal_page_bare() in hv/"
    exit 1
}
if ($r.HealCalls -lt 1) {
    Write-Host "[FAIL] heal path: the exit path never calls yghv_protect_heal_page_bare()"
    exit 1
}
Write-Host ("[PASS] heal path: {0} heal call(s), body takes no subsystem precondition" -f $r.HealCalls)
exit 0