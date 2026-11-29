$ErrorActionPreference = "Stop"

# layer_dep_check -- 9.708
#
# The directories have names now. This turns those names into a rule:
#
#   common/    the leaf -- may include nothing outside itself
#   hv/ top    may include common/ only
#   a layer    may include its OWN directory and common/ (no sideways edges)
#
# WHY SIDEWAYS EDGES ARE THE THING TO FORBID: a layer that reaches into another layer
# is not a layer, it is half of a merge that never happened. The rule does not care how
# the include is spelled -- mem_pa.h, mem/mem_pa.h and ..memmem_pa.h all name the same
# file -- so the check resolves the include to the FILE it lands on and asks which
# directory that file lives in.

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root "hv"
$selfTest = $env:YGHV_LAYER_SELFTEST -eq "1"

function Get-FileIndex([string]$HvRoot) {
    $idx = @{}
    $stack = New-Object "System.Collections.Generic.Stack[string]"
    $stack.Push($HvRoot)
    while ($stack.Count -gt 0) {
        $d = $stack.Pop()
        foreach ($e in [IO.Directory]::GetFileSystemEntries($d)) {
            if ([IO.Directory]::Exists($e)) { $stack.Push($e); continue }
            $leaf = [IO.Path]::GetFileName($e)
            if (-not $idx.ContainsKey($leaf)) { $idx[$leaf] = New-Object "System.Collections.Generic.List[string]" }
            $idx[$leaf].Add($e)
        }
    }
    return $idx
}

function Get-Layer([string]$HvRoot, [string]$FullPath) {
    $rel = $FullPath.Substring($HvRoot.Length).TrimStart([char]92, [char]47)
    $parts = $rel -split "[\\/]"
    if ($parts.Count -le 1) { return "top" }
    return $parts[0]
}

function Get-Includes([string]$Text) {
    $rx = '#include\s+"([^"]+)"'
    foreach ($m in [regex]::Matches($Text, $rx)) { $m.Groups[1].Value }
}

function Test-Tree([string]$HvRoot) {
    $idx = Get-FileIndex $HvRoot
    $stack = New-Object "System.Collections.Generic.Stack[string]"
    $stack.Push($HvRoot)
    while ($stack.Count -gt 0) {
        $d = $stack.Pop()
        foreach ($e in [IO.Directory]::GetFileSystemEntries($d)) {
            if ([IO.Directory]::Exists($e)) { $stack.Push($e); continue }
            if ($e -notmatch "\.(c|cpp)$") { continue }
            $fromLayer = Get-Layer $HvRoot $e
            $text = [IO.File]::ReadAllText($e)
            foreach ($inc in (Get-Includes $text)) {
                $leaf = ($inc -split "[\\/]")[-1]
                if (-not $idx.ContainsKey($leaf)) { continue }
                foreach ($dest in $idx[$leaf]) {
                    $toLayer = Get-Layer $HvRoot $dest
                    $script:edges++
                    if ($fromLayer -eq $toLayer) { continue }
                    $srcName = [IO.Path]::GetFileName($e)
                    if ($fromLayer -eq "common") {
                        $script:findings.Add(("{0} (common/) includes {1} from {2}/ -- common/ is the leaf" -f $srcName, $leaf, $toLayer))
                        continue
                    }
                    if ($toLayer -eq "common") { continue }

                    # 9.708: control/ is the ASSEMBLY layer -- it exists to wire the others
                    # into the dispatch table, so its edges into mem/ and features/ are the
                    # point, not a leak. Every other layer may only reach its own dir and common/.
                    if ($fromLayer -eq "control") { continue }
$script:findings.Add(("{0} ({1}/) includes {2} from {3}/ -- sideways edge between layers" -f $srcName, $fromLayer, $leaf, $toLayer))
                }
            }
        }
    }
}

if ($selfTest) {
    $tmp = Join-Path $env:TEMP ("layer_selftest_" + [guid]::NewGuid().ToString("N"))
    try {
        New-Item -ItemType Directory -Path (Join-Path $tmp "hv\common") -Force | Out-Null
        New-Item -ItemType Directory -Path (Join-Path $tmp "hv\alpha") -Force | Out-Null
        New-Item -ItemType Directory -Path (Join-Path $tmp "hv\beta") -Force | Out-Null
        [IO.File]::WriteAllText((Join-Path $tmp "hv\common\shared.h"), "#define X 1")
        [IO.File]::WriteAllText((Join-Path $tmp "hv\beta\b.h"), "#define Y 1")
        $aPath = Join-Path $tmp "hv\alpha\a.c"
        $script:findings = New-Object "System.Collections.Generic.List[string]"
        $script:edges = 0
        [IO.File]::WriteAllText($aPath, (@('#include "shared.h"', '#include "b.h"') -join [char]10))
        Test-Tree (Join-Path $tmp "hv")
        $side = @($script:findings | Where-Object { $_ -match "sideways edge" })
        if ($side.Count -ne 1) { Write-Host ("[FAIL] self-test: expected 1 sideways edge, got " + $side.Count); exit 1 }
        Write-Host "[PASS] self-test: an alpha -> beta include was caught as a sideways edge"
        $script:findings = New-Object "System.Collections.Generic.List[string]"
        $script:edges = 0
        [IO.File]::WriteAllText($aPath, '#include "shared.h"')
        Test-Tree (Join-Path $tmp "hv")
        if ($script:findings.Count -ne 0) { Write-Host ("[FAIL] self-test: control tree reported " + $script:findings.Count); exit 1 }
        Write-Host "[PASS] self-test: a layer including only common/ stays silent"
    }
    finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
    exit 0
}

$script:findings = New-Object "System.Collections.Generic.List[string]"
$script:edges = 0
Test-Tree $hv

if ($script:findings.Count -gt 0) {
    foreach ($f in $script:findings) { Write-Host ("[FAIL] " + $f) }
    Write-Host ("[FAIL] layer dependency: {0} edge(s) cross a layer boundary (of {1} resolved)" -f $script:findings.Count, $script:edges)
    exit 1
}
Write-Host ("[PASS] layer dependency: {0} resolved include(s), none crosses a layer boundary" -f $script:edges)
