$ErrorActionPreference = 'Stop'

# trapframe_guard_check.ps1 -- 9.687
#
# WHY THIS EXISTS
#
# The thread-context primitives used to ask the kernel: PsGetContextThread. On
# 9.685 that call answered STATUS_UNSUCCESSFUL (0xC0000001) on 19 of 19 threads
# of a live notepad -- it captures KTHREAD::TrapFrame through a kernel APC and
# refuses when no frame is populated. So 9.687 reads and writes the frame
# directly, which needs one hardcoded offset: KTHREAD::TrapFrame at 0x090.
#
# A wrong offset there does not fail loudly. It yields some other pointer, and a
# write through it corrupts whatever lives at that address. The whole reason a
# constant like this is defensible is the guard around it:
#
#   (a) the pointer must be a kernel address,
#   (b) MmIsAddressValid must accept it,
#   (c) its Rip must be a USER address -- a thread worth hijacking is about to
#       return to user mode, and nothing else looks like that.
#
# and the write side must happen while the target is frozen, because a live
# thread overwrites its own frame on the way back out.
#
# THE RULES ENFORCED HERE
#   1. Any function that mentions YGHV_KTHREAD_TRAPFRAME must also contain
#      MmIsAddressValid and YGHV_USER_VA_MAX, or carry the marker
#      YGHV-TRAPFRAME-OK on one of its lines.
#   2. Any function that writes a trap-frame word (frame->Rip / ->Rsp / ->Rcx)
#      must also contain PsSuspendProcess, or carry the same marker.

$marker = 'YGHV-TRAPFRAME-OK'

function Get-CodeMasked([string]$text) {
    # Comments become spaces: a comment that NAMES the offset is documentation,
    # not an access. Same masking as context_mode_check.ps1, deliberately.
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
                [void]$sb.Append(' ' * ($line.Length - $i))
                $i = $line.Length
                continue
            }
            [void]$sb.Append($line[$i])
            $i++
        }
        [void]$out.Append($sb.ToString()).Append([char]10)
    }
    return $out.ToString()
}

# Split one masked file into top-level function blocks: name, start line, body.
function Get-Blocks([string]$code) {
    $blocks = New-Object 'System.Collections.Generic.List[object]'
    $depth = 0
    $start = -1
    $sig = ''
    $sigLine = 1
    $lineStart = 0
    $lineNo = 1
    $lastText = ''
    $lastLine = 1
    for ($i = 0; $i -lt $code.Length; $i++) {
        $ch = $code[$i]
        if ($ch -ceq [char]10) {
            $done = $code.Substring($lineStart, $i - $lineStart).Trim()
            if ($done.Length -gt 0) { $lastText = $done; $lastLine = $lineNo }
            $lineStart = $i + 1
            $lineNo++
            continue
        }
        if ($ch -ceq '{') {
            if ($depth -eq 0) {
                # The signature is on the same line when this tree writes
                # 'void F(void) {' and on the line above when it writes
                # 'void F(void)' and '{' separately -- both shapes are in it.
                $cur = $code.Substring($lineStart, $i - $lineStart).Trim()
                if ($cur.Length -gt 0) { $sig = $cur; $sigLine = $lineNo }
                else { $sig = $lastText; $sigLine = $lastLine }
                $start = $i
            }
            $depth++
        } elseif ($ch -ceq '}') {
            $depth--
            if ($depth -eq 0 -and $start -ge 0) {
                $body = $code.Substring($start, $i - $start + 1)
                # Masking preserves length, so the same char range in the RAW
                # text is this block -- and the marker lives in a comment, which
                # the mask has blanked out by design.
                $blocks.Add([pscustomobject]@{ Sig = $sig; Line = $sigLine; Body = $body; Start = $start; End = $i })
                $start = -1
            }
        }
    }
    return $blocks
}

function Get-Findings([object[]]$sources) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $guarded = 0
    $writes = 0
    foreach ($src in $sources) {
        $code = Get-CodeMasked $src.Text
        foreach ($b in (Get-Blocks $code)) {
            $name = $b.Sig
            if ($name.Length -gt 90) { $name = $name.Substring(0, 90) + '...' }
            $exempt = ($src.Text.Substring($b.Start, $b.End - $b.Start + 1)).Contains($marker)
            # The type is usually in the signature, so both are judged together.
            $whole = $b.Sig + ' ' + $b.Body
            if ($whole.Contains('YGHV_KTHREAD_TRAPFRAME')) {
                $guarded++
                $hasMap = $whole.Contains('MmIsAddressValid')
                $hasVa  = $whole.Contains('YGHV_USER_VA_MAX')
                if (-not $exempt -and (-not $hasMap -or -not $hasVa)) {
                    $missing = @()
                    if (-not $hasMap) { $missing += 'MmIsAddressValid' }
                    if (-not $hasVa)  { $missing += 'YGHV_USER_VA_MAX' }
                    $found.Add(('{0}:{1}: reads KTHREAD::TrapFrame without {2} -- a wrong offset must fail closed, not write' -f $src.Name, $b.Line, ($missing -join ' / ')))
                }
            }
            # Only trap-frame writes: GUEST_REGS->Rcx and VpRegs->Rcx are the
            # guest's registers inside the VMEXIT island, not a saved frame.
            if ($whole.Contains('KTRAP_FRAME') -and [regex]::IsMatch($b.Body, '->\s*(?:Rip|Rsp|Rcx)\s*=[^=]')) {
                $writes++
                if (-not $exempt -and -not $whole.Contains('PsSuspendProcess')) {
                    $found.Add(('{0}:{1}: writes a trap frame without freezing the target first -- a live thread overwrites its own frame on the way out' -f $src.Name, $b.Line))
                }
            }
        }
    }
    return [pscustomobject]@{ Findings = $found; Guarded = $guarded; Writes = $writes }
}

function New-Src([string]$name, [string]$text) {
    return @([pscustomobject]@{ Name = $name; Text = $text })
}
function Join-Lines([string[]]$a) { return ($a -join [string][char]10) }

# ------------------------------------------------------------- self-tests
$selfFailures = New-Object 'System.Collections.Generic.List[string]'

$bare = Join-Lines @(
    'PKTRAP_FRAME Get(PETHREAD t)',
    '{',
    '    UINT64 a = 0;',
    '    RtlCopyMemory(&a, (PUCHAR)t + YGHV_KTHREAD_TRAPFRAME, 8);',
    '    return (PKTRAP_FRAME)a;',
    '}'
)
$good = Join-Lines @(
    'PKTRAP_FRAME Get(PETHREAD t)',
    '{',
    '    UINT64 a = 0;',
    '    RtlCopyMemory(&a, (PUCHAR)t + YGHV_KTHREAD_TRAPFRAME, 8);',
    '    if (!MmIsAddressValid((PVOID)a)) return NULL;',
    '    if (((PKTRAP_FRAME)a)->Rip > YGHV_USER_VA_MAX) return NULL;',
    '    return (PKTRAP_FRAME)a;',
    '}'
)
$writeNoFreeze = Join-Lines @(
    'void Set(PKTRAP_FRAME f, UINT64 rip)',
    '{',
    '    f->Rip = rip;',
    '}'
)
$writeFrozen = Join-Lines @(
    'void Set(PEPROCESS p, PKTRAP_FRAME f, UINT64 rip)',
    '{',
    '    (void)PsSuspendProcess(p);',
    '    f->Rip = rip;',
    '}'
)
$commentOnly = Join-Lines @(
    '/* KTHREAD::TrapFrame 0x090, YGHV_KTHREAD_TRAPFRAME, MmIsAddressValid, YGHV_USER_VA_MAX */',
    'void Nothing(void)',
    '{',
    '    return;',
    '}'
)
$marked = Join-Lines @(
    'void Raw(PKTRAP_FRAME f)',
    '{',
    '    /* YGHV-TRAPFRAME-OK: caller validated the frame */',
    '    f->Rip = 0;',
    '}'
)

$cases = @(
    @{ Name = 'bare-offset.c';      Text = $bare;          Want = 'caught' },
    @{ Name = 'guarded.c';          Text = $good;          Want = 'silent' },
    @{ Name = 'write-no-freeze.c';  Text = $writeNoFreeze; Want = 'caught' },
    @{ Name = 'write-frozen.c';     Text = $writeFrozen;   Want = 'silent' },
    @{ Name = 'comment-only.c';     Text = $commentOnly;   Want = 'silent' },
    @{ Name = 'marked.c';           Text = $marked;        Want = 'silent' }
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
    Write-Host ("[FAIL] trapframe guard: {0} is missing" -f $hv)
    exit 1
}
$files = @(Get-ChildItem -LiteralPath $hv -Recurse -File -Include *.c, *.cpp)
if ($files.Count -lt 10) {
    Write-Host ("[FAIL] trapframe guard: only {0} source file(s) under hv/ -- refusing to pass a tree it cannot see" -f $files.Count)
    exit 1
}
$sources = @()
foreach ($f in $files) {
    $sources += [pscustomobject]@{ Name = $f.Name; Text = ([IO.File]::ReadAllText($f.FullName)) }
}
$res = Get-Findings $sources
if ($res.Guarded -lt 1 -or $res.Writes -lt 1) {
    Write-Host ("[FAIL] trapframe guard: found {0} frame access(es) and {1} frame write(s) -- the patterns stopped matching, not the defect" -f $res.Guarded, $res.Writes)
    exit 1
}
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host "[FAIL] $p" }
    Write-Host ("[FAIL] trapframe guard: {0} problem(s)" -f $res.Findings.Count)
    exit 1
}
Write-Host ("[PASS] trapframe guard: {0} frame access block(s) and {1} frame write block(s) are guarded (pointer, mapping, user VA, frozen writer)" -f $res.Guarded, $res.Writes)
