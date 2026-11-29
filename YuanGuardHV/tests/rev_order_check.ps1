$ErrorActionPreference = 'Stop'

# rev_order_check.ps1 -- 9.695
#
# WHY THIS EXISTS
#
# The reverse lookup (pt rev) walks every process's user half of the PML4 and then
# the kernel half. 9.692 put the kernel half INSIDE the first process's turn -- and
# 9.694 measured what that costs on the machine:
#
#     pt rev 0x104C84E50 64          -> 0 hit(s) across 1 address space(s) entered, 32768 table(s)
#     pt rev 0x104C84E50 64 0 19332  -> 1 hit(s) across 1 address space(s) entered, 32768 table(s)
#
# The kernel half alone asks for more than the whole default budget, so the first
# process used it all up and the second address space was never entered. The scan
# was still CORRECT -- it read 32768 real tables -- but '0 hits across 1 address
# space' is shaped exactly like 'nobody maps this frame', and the caller had no way
# to tell those apart. That is the defect this gate exists for: a budget that ran
# out is not the same fact as a frame that is not mapped, and neither of those is
# the same fact as 'we never looked'.
#
# THE RULES ENFORCED HERE
#
#   R1  ORDER. Inside yghv_pt_reverse(), every user-half call
#       (yghv_pt_rev_pml4(..., 0, 255, ...)) must appear BEFORE the first kernel-half
#       call (..., 256, 511, ...). Putting the kernel half back inside the first
#       process silences every later address space, and the client reports that
#       silence as a zero.
#
#   R2  THE THIRD STATE EXISTS. YGHV_PT_REV_S_KERNEL_SKIPPED is declared by
#       hv/common/yghv_pt.h (a value distinct from HIT_FULL/TABLE_FULL), produced by
#       the driver on both exits (the budget died inside that pass, or the pass was
#       never entered), and READ by tools/yghv_ctl.ps1 -- a status bit nobody reads
#       is a comment.
#
#   R3  IT CANNOT CLAIM A PASS IT DID NOT TRY. Every assignment of KERNEL_SKIPPED
#       must sit AFTER the kernel-half call site.
#
# WHY A GATE AND NOT A NOTE: this is the third generation of one shape (9.693
# answered the wrong question, 9.694 answered a different question than it was
# asked), and both were found by staring at a number that could have meant two
# different things. The order is one regex away from being wrong again.

$root = Split-Path -Parent $PSScriptRoot
$headerPath = Join-Path (Join-Path $root 'hv') (Join-Path 'common' 'yghv_pt.h')
# 9.707: yghv_pt.c moved into hv/features/ -- resolve it by name.
$driverPath = @(Get-ChildItem -Path (Join-Path $root 'hv') -Recurse -Filter 'yghv_pt.c' -File | Select-Object -First 1)
if ($driverPath.Count -eq 0) { throw 'yghv_pt.c not found under hv/' }
$driverPath = $driverPath[0].FullName
$clientPath = Join-Path (Join-Path $root 'tools') 'yghv_ctl.ps1'
$fnName = 'yghv_pt_reverse'

function Get-FnBody([string]$text, [string]$name) {
    $start = $text.IndexOf('int ' + $name + '(')
    if ($start -lt 0) { return '' }
    $depth = 0
    $opened = $false
    $i = $start
    while ($i -lt $text.Length) {
        $ch = $text[$i]
        if ($ch -eq '{') { $depth++; $opened = $true }
        elseif ($ch -eq '}') { $depth--; if ($opened -and $depth -eq 0) { break } }
        $i++
    }
    return $text.Substring($start, $i - $start)
}

function Get-Findings([string]$headerText, [string]$driverText, [string]$clientText) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $body = Get-FnBody $driverText $fnName
    $checked = 0

    if ($body.Length -eq 0) {
        $found.Add(('{0}() was not found in hv/yghv_pt.c -- the scan order has no subject' -f $fnName))
        return @{ Findings = $found; Codes = 0 }
    }

    # ---- R2a: the header declares the bit, with a value of its own.
    $mDef = [regex]::Match($headerText, '#define\s+YGHV_PT_REV_S_KERNEL_SKIPPED\s+([0-9]+)u?\b')
    if (-not $mDef.Success) {
        $found.Add('hv/common/yghv_pt.h does not define YGHV_PT_REV_S_KERNEL_SKIPPED -- the never-looked state has no name')
    }
    else {
        $val = [int]$mDef.Groups[1].Value
        $checked++
        foreach ($m in [regex]::Matches($headerText, '#define\s+YGHV_PT_REV_S_([A-Z_]+)\s+([0-9]+)u?\b')) {
            $other = $m.Groups[1].Value
            if ($other -eq 'KERNEL_SKIPPED') { continue }
            if ([int]$m.Groups[2].Value -eq $val) {
                $found.Add(('YGHV_PT_REV_S_KERNEL_SKIPPED shares the value {0} with YGHV_PT_REV_S_{1} -- two facts, one bit' -f $val, $other))
            }
        }
    }

    # ---- R1: user halves first, kernel half last.
    $userIdx = @()
    foreach ($m in [regex]::Matches($body, 'yghv_pt_rev_pml4\([^;]*?\b0\s*,\s*255\b')) { $userIdx += $m.Index }
    $kernIdx = @()
    foreach ($m in [regex]::Matches($body, 'yghv_pt_rev_pml4\([^;]*?\b256\s*,\s*511\b')) { $kernIdx += $m.Index }

    if ($userIdx.Count -eq 0) {
        $found.Add(('{0}() makes no user-half call (yghv_pt_rev_pml4(..., 0, 255, ...)) -- the scan has no first pass' -f $fnName))
    }
    if ($kernIdx.Count -eq 0) {
        $found.Add(('{0}() makes no kernel-half call (yghv_pt_rev_pml4(..., 256, 511, ...)) -- the kernel half is not scanned' -f $fnName))
    }
    if ($userIdx.Count -gt 0 -and $kernIdx.Count -gt 0) {
        $checked++
        $firstKernel = ($kernIdx | Measure-Object -Minimum).Minimum
        $lastUser = ($userIdx | Measure-Object -Maximum).Maximum
        if ($firstKernel -lt $lastUser) {
            $found.Add('the kernel half is called before the user halves finished -- the first process spends the whole budget and later address spaces are never entered')
        }
        foreach ($u in $userIdx) {
            if ($u -gt $firstKernel) {
                $found.Add(('a user-half call sits after the kernel half (offset {0} > {1}) -- the order is only a property when it holds for every call' -f $u, $firstKernel))
                break
            }
        }
    }

    # ---- R2b/R3: the driver produces the bit, after the pass it describes.
    $assigns = @()
    foreach ($m in [regex]::Matches($body, 'status\s*\|=\s*YGHV_PT_REV_S_KERNEL_SKIPPED')) { $assigns += $m.Index }
    if ($assigns.Count -lt 2) {
        $found.Add(('{0}() assigns YGHV_PT_REV_S_KERNEL_SKIPPED {1} time(s); both exits are needed -- the budget dying inside that pass, and the pass never being entered' -f $fnName, $assigns.Count))
    }
    if ($assigns.Count -gt 0 -and $kernIdx.Count -gt 0) {
        $checked++
        $firstKernel = ($kernIdx | Measure-Object -Minimum).Minimum
        foreach ($a in $assigns) {
            if ($a -lt $firstKernel) {
                $found.Add(('YGHV_PT_REV_S_KERNEL_SKIPPED is set before the kernel pass is attempted (offset {0} < {1}) -- it would claim a pass that had not run' -f $a, $firstKernel))
                break
            }
        }
    }

    # ---- R2c: the client reads the bit; a status nobody reads is a comment.
    if ($clientText -match '\$rstat\s*-band\s*4\b') {
        $checked++
        if ($clientText -notmatch 'kernel half') {
            $found.Add('tools/yghv_ctl.ps1 reads bit 4 but never prints a sentence about the kernel half -- the reader still cannot tell what the bit means')
        }
        # A zero that might not be a zero must not print the plain verdict. The
        # client writes both in one format string that STARTS with the same
        # words, so position cannot carry this rule: what matters is that one of
        # the no-leaf-entry verdicts names the unfinished kernel half and that a
        # plain one still exists for the ordinary case.
        $zeroHits = @()
        foreach ($m in [regex]::Matches($clientText, 'VERDICT: no leaf entry in')) { $zeroHits += $m.Index }
        if ($zeroHits.Count -lt 2) {
            $found.Add(('tools/yghv_ctl.ps1 prints the no-leaf-entry verdict {0} time(s); the unfinished-kernel case needs its own sentence next to the ordinary one' -f $zeroHits.Count))
        }
        else {
            $withBut = 0
            $plain = 0
            foreach ($z in $zeroHits) {
                $win = $clientText.Substring($z, [Math]::Min(400, $clientText.Length - $z))
                if ($win.Contains('BUT the kernel half')) { $withBut++ } else { $plain++ }
            }
            if ($withBut -eq 0) {
                $found.Add('no no-leaf-entry verdict names the unfinished kernel half -- an unfinished scan prints as a plain zero')
            }
            if ($plain -eq 0) {
                $found.Add('every no-leaf-entry verdict hedges about the kernel half -- the ordinary zero now reads as a maybe')
            }
            if ($clientText -notmatch '(?m)^.*\$rhits\s*-eq\s*0\b.*\$kernSkip\b.*$') {
                $found.Add('the kernSkip branch is not guarded by $rhits -eq 0 -and $kernSkip -- it would fire on hits that exist')
            }
        }
    }
    else {
        $checked++
        $found.Add('tools/yghv_ctl.ps1 never tests status bit 4 ($rstat -band 4) -- KERNEL_SKIPPED reaches the caller as decoration')
    }

    return @{ Findings = $found; Codes = $checked }
}

# ---------------------------------------------------------------- self-test
$nl = [string][char]10
$headerOk = @(
    '#define YGHV_PT_REV_S_HIT_FULL   1u',
    '#define YGHV_PT_REV_S_TABLE_FULL 2u',
    '#define YGHV_PT_REV_S_KERNEL_SKIPPED 4u'
) -join $nl

$driverOk = @(
    'int yghv_pt_reverse(uint64_t target_pa) {',
    '    for (k = 0; k < procs && n < max; k++) {',
    '        n += yghv_pt_rev_pml4(pids[k], pml4_pa, 0, 255, want, pool, hits + n, max - n, &tables, &status);',
    '    }',
    '    if (n < max && have_last) {',
    '        n += yghv_pt_rev_pml4(last_pid, last_pml4, 256, 511, want, pool, hits + n, max - n, &tables, &status);',
    '        if (status & YGHV_PT_REV_S_TABLE_FULL)',
    '            status |= YGHV_PT_REV_S_KERNEL_SKIPPED;',
    '    } else {',
    '        status |= YGHV_PT_REV_S_KERNEL_SKIPPED;',
    '    }',
    '    return (int)n;',
    '}'
) -join $nl

$clientOk = @(
    '$rstat = [BitConverter]::ToUInt64($out, 24)',
    ('$kernSkip = (($rstat -band 4) -ne 0)' ),
    ('if (' + [string][char]96 + '$kernSkip) { Write-Host ''  the kernel half (PML4 256..511) was not fully scanned'' }'),
    ('if (' + [string][char]96 + '$rhits -eq 0 -and ' + [string][char]96 + '$kernSkip) {'),
    ('    Write-Host ''  VERDICT: no leaf entry in N address space(s) maps this frame, BUT the kernel half was not finished'''),
    ('} elseif (' + [string][char]96 + '$rhits -eq 0) {'),
    '    Write-Host ''  VERDICT: no leaf entry in N address space(s) maps this frame''',
    '}'
) -join $nl

# The planted defects are REAL TEXT EDITS, never identity replacements.
$kLine = [regex]::Match($driverOk, 'n \+= yghv_pt_rev_pml4\(last_pid[^\n]*').Value
$kernelFirst = $driverOk.Replace($kLine, '')
$kernelFirst = $kernelFirst.Replace('    for (k = 0; k < procs && n < max; k++) {', ('    ' + $kLine.Trim() + $nl + '    for (k = 0; k < procs && n < max; k++) {'))
$clientBlind = $clientOk.Replace('$kernSkip = (($rstat -band 4) -ne 0)', '$kernSkip = $false')
$clientPlain = $clientOk.Replace(', BUT the kernel half was not finished', '')
$headerSilent = $headerOk.Replace('#define YGHV_PT_REV_S_KERNEL_SKIPPED 4u', '')
$headerClash = $headerOk.Replace('YGHV_PT_REV_S_KERNEL_SKIPPED 4u', 'YGHV_PT_REV_S_KERNEL_SKIPPED 2u')
$driverSilent = $driverOk.Replace('status |= YGHV_PT_REV_S_KERNEL_SKIPPED;', 'status |= 0;')
$driverEarly = $driverOk.Replace('    for (k = 0; k < procs && n < max; k++) {', ('    status |= YGHV_PT_REV_S_KERNEL_SKIPPED;' + $nl + '    for (k = 0; k < procs && n < max; k++) {'))

$cases = @(
    @{ Name = 'full';          Header = $headerOk;     Driver = $driverOk;     Client = $clientOk;    Expect = 'silent' },
    @{ Name = 'kernel-first';  Header = $headerOk;     Driver = $kernelFirst;  Client = $clientOk;    Expect = 'caught' },
    @{ Name = 'client-blind';  Header = $headerOk;     Driver = $driverOk;     Client = $clientBlind; Expect = 'caught' },
    @{ Name = 'client-plain';  Header = $headerOk;     Driver = $driverOk;     Client = $clientPlain; Expect = 'caught' },
    @{ Name = 'header-silent'; Header = $headerSilent; Driver = $driverOk;     Client = $clientOk;    Expect = 'caught' },
    @{ Name = 'header-clash';  Header = $headerClash;  Driver = $driverOk;     Client = $clientOk;    Expect = 'caught' },
    @{ Name = 'driver-silent'; Header = $headerOk;     Driver = $driverSilent; Client = $clientOk;    Expect = 'caught' },
    @{ Name = 'driver-early';  Header = $headerOk;     Driver = $driverEarly;  Client = $clientOk;    Expect = 'caught' }
)

$selfFailures = New-Object 'System.Collections.Generic.List[string]'
$baseText = $headerOk + $driverOk + $clientOk
foreach ($c in $cases) {
    $mutant = $c.Header + $c.Driver + $c.Client
    if ($c.Expect -eq 'caught' -and $mutant -eq $baseText) {
        $selfFailures.Add(('self-test: the mutation for {0} changed nothing -- a green self-test that cannot fail' -f $c.Name))
        continue
    }
    $r = Get-Findings $c.Header $c.Driver $c.Client
    $hit = ($r.Findings.Count -gt 0)
    if ($c.Expect -eq 'caught') {
        if (-not $hit) { $selfFailures.Add(('self-test: the planted defect in {0} was NOT caught' -f $c.Name)) }
        else { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
    }
    else {
        if ($hit) { $selfFailures.Add(('self-test: the clean fixture was reported as a problem: {0}' -f $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent ({1} rule(s) exercised)' -f $c.Name, $r.Codes) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'rev_order_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$headerText = [IO.File]::ReadAllText($headerPath)
$driverText = [IO.File]::ReadAllText($driverPath)
$clientText = [IO.File]::ReadAllText($clientPath)

$tree = Get-Findings $headerText $driverText $clientText
if ($tree.Findings.Count -gt 0) {
    foreach ($f in $tree.Findings) { Write-Host "[FAIL] rev order: $f" }
    Write-Host ('[FAIL] rev order: {0} problem(s)' -f $tree.Findings.Count)
    exit 1
}
Write-Host ('[PASS] rev order: user halves run before the kernel half, and KERNEL_SKIPPED is declared, produced after the pass, and read back with its own verdict ({0} rule(s))' -f $tree.Codes)
exit 0
