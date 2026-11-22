$ErrorActionPreference = 'Stop'

# context_mode_check.ps1 -- 9.685
#
# WHY THIS EXISTS
#
# PsGetContextThread / PsSetContextThread take a third argument that is NOT a
# permission: it is the PREVIOUS MODE, and what it really describes is where the
# CONTEXT buffer lives. This driver builds its CONTEXT on the kernel stack, so
# the mode must be KernelMode. With UserMode the kernel treats a kernel address
# as user memory, probes and captures it, and the whole call fails.
#
# Measured (2026-11-22, first run of op 12 against a live process):
#   inject ctx 628 7636 0 -> NO (22 = E_CTX)  rip=0x0 rsp=0x0 bits=0x1
# bits=1 is the freeze bit, so PsSuspendProcess had already succeeded -- the
# failure was inside the context call, and the reply could not say which one.
# The two calls passed UserMode while handing it a stack buffer.
#
# THE RULE ENFORCED HERE
#   Every PsGetContextThread / PsSetContextThread call under hv/ passes
#   KernelMode as its third argument. A call that genuinely operates on a user
#   buffer carries the marker YGHV-CONTEXT-MODE-OK on the call line or within
#   the three lines above it, so the exception is stated instead of implied.

$marker = 'YGHV-CONTEXT-MODE-OK'

function Get-CodeMasked([string]$text) {
    # Comments become spaces so a doc line that NAMES the defect is not a finding.
    $out = New-Object System.Text.StringBuilder
    $inBlock = $false
    foreach ($line in ($text -split [string][char]10)) {
        $sb = New-Object System.Text.StringBuilder
        $i = 0
        while ($i -lt $line.Length) {
            if ($inBlock) {
                $end = $line.IndexOf('*/', $i)
                if ($end -lt 0) { [void]$sb.Append(' ' * ($line.Length - $i)); $i = $line.Length }
                else { [void]$sb.Append(' ' * ($end + 2 - $i)); $i = $end + 2; $inBlock = $false }
                continue
            }
            if ($i + 1 -lt $line.Length -and $line.Substring($i, 2) -eq '/*') {
                $end = $line.IndexOf('*/', $i + 2)
                if ($end -lt 0) { [void]$sb.Append(' ' * ($line.Length - $i)); $i = $line.Length; $inBlock = $true }
                else { [void]$sb.Append(' ' * ($end + 2 - $i)); $i = $end + 2 }
                continue
            }
            if ($i + 1 -lt $line.Length -and $line.Substring($i, 2) -eq '//') {
                [void]$sb.Append(' ' * ($line.Length - $i));
                $i = $line.Length
                continue
            }
            [void]$sb.Append($line[$i]);
            $i++
        }
        [void]$out.Append($sb.ToString()).Append([char]10)
    }
    return $out.ToString()
}

function Get-Findings([object[]]$sources) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $sites = 0
    foreach ($src in $sources) {
        $code  = Get-CodeMasked $src.Text
        $raw   = $src.Text -split [string][char]10
        $clines = $code -split [string][char]10
        $re = [regex]'Ps(?:Get|Set)ContextThread\b'
        for ($i = 0; $i -lt $clines.Count; $i++) {
            if (-not $re.IsMatch($clines[$i])) { continue }
            # A prototype names the parameter's TYPE (KPROCESSOR_MODE PreviousMode);
            # a call names a VALUE (KernelMode / UserMode). Only calls are judged.
            $protoWin = ($clines[$i..([Math]::Min($i + 6, $clines.Count - 1))] -join ' ')
            if ([regex]::IsMatch($protoWin, ',\s*KPROCESSOR_MODE')) { continue }
            $sites++
            # The call may span lines; join a window of the masked text and look
            # for the third argument at the end of that window.
            $win = ($clines[$i..([Math]::Min($i + 6, $clines.Count - 1))] -join ' ')
            $mode = ''
            $m = [regex]::Match($win, ',\s*(KernelMode|UserMode|CurrentMode)\s*\)')
            if ($m.Success) { $mode = $m.Groups[1].Value }
            if ($mode -eq 'KernelMode') { continue }
            $exempt = $false
            for ($k = [Math]::Max(0, $i - 3); $k -le $i; $k++) {
                if ($raw[$k] -and $raw[$k].Contains($marker)) { $exempt = $true }
            }
            if ($exempt) { continue }
            if ($mode -eq '') {
                $found.Add(('{0}:{1}: cannot find the previous-mode argument of a context call -- it must be KernelMode' -f $src.Name, ($i + 1)))
            } else {
                $found.Add(('{0}:{1}: context call passes {2} while the CONTEXT lives on the kernel stack' -f $src.Name, ($i + 1), $mode))
            }
        }
    }
    return [pscustomobject]@{ Findings = $found; Sites = $sites }
}

function New-Src([string]$name, [string]$text) {
    return @([pscustomobject]@{ Name = $name; Text = $text })
}

function Join-Lines([string[]]$a) { return ($a -join [string][char]10) }

# ------------------------------------------------------------- self-tests
$selfFailures = New-Object 'System.Collections.Generic.List[string]'

$oldShape = Join-Lines @(
    'NTSTATUS Read(PETHREAD t, PCONTEXT c)',
    '{',
    '    return PsGetContextThread(t, c, UserMode);',
    '}'
)
$fixedShape = Join-Lines @(
    'NTSTATUS Read(PETHREAD t, PCONTEXT c)',
    '{',
    '    return PsGetContextThread(t, c, KernelMode);',
    '}'
)
$multiShape = Join-Lines @(
    'st = PsSetContextThread(thread,',
    '                        &ctx,',
    '                        KernelMode);'
)
$markedShape = Join-Lines @(
    '/* YGHV-CONTEXT-MODE-OK: this buffer really is user memory */',
    'st = PsGetContextThread(t, c, UserMode);'
)
$commentShape = Join-Lines @(
    '/* the old shape was PsGetContextThread(t, c, UserMode); */',
    'return STATUS_SUCCESS;'
)

$protoShape = Join-Lines @(
    'NTKERNELAPI NTSTATUS PsGetContextThread(PETHREAD Thread, PCONTEXT ThreadContext,',
    '                                        KPROCESSOR_MODE PreviousMode);'
)
$cases = @(
    @{ Name = 'prototype.c';    Text = $protoShape;   Want = 'silent' },
    @{ Name = 'old-shape.c';    Text = $oldShape;     Want = 'caught' },
    @{ Name = 'fixed-shape.c';  Text = $fixedShape;   Want = 'silent' },
    @{ Name = 'multi-line.c';   Text = $multiShape;   Want = 'silent' },
    @{ Name = 'marked.c';       Text = $markedShape;  Want = 'silent' },
    @{ Name = 'comment-only.c'; Text = $commentShape; Want = 'silent' }
)

foreach ($c in $cases) {
    $r = Get-Findings (New-Src $c.Name $c.Text)
    $hit = ($r.Findings.Count -gt 0)
    if ($c.Want -eq 'caught') {
        if (-not $hit) { $selfFailures.Add(('self-test: the planted defect in {0} was NOT caught' -f $c.Name)) }
        else { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}

if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    exit 1
}

# ------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
if (-not (Test-Path -LiteralPath $hv)) {
    Write-Host ("[FAIL] context mode: {0} is missing" -f $hv)
    exit 1
}
$files = @(Get-ChildItem -LiteralPath $hv -Recurse -File -Include *.c, *.cpp)
if ($files.Count -lt 10) {
    Write-Host ("[FAIL] context mode: only {0} source file(s) under hv/ -- refusing to report a pass on a tree it cannot see" -f $files.Count)
    exit 1
}
$sources = @()
foreach ($f in $files) {
    $sources += [pscustomobject]@{ Name = $f.Name; Text = ([IO.File]::ReadAllText($f.FullName)) }
}
$res = Get-Findings $sources
if ($res.Sites -lt 1) {
    Write-Host "[FAIL] context mode: found no context call at all -- the pattern stopped matching, not the defect"
    exit 1
}
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host "[FAIL] $p" }
    Write-Host ("[FAIL] context mode: {0} problem(s) -- a user-mode previous mode cannot carry a kernel CONTEXT" -f $res.Findings.Count)
    exit 1
}
Write-Host ("[PASS] context mode: {0} context call site(s) under hv/ all pass KernelMode, which is where their CONTEXT lives" -f $res.Sites)
