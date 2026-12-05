$ErrorActionPreference = 'Stop'

# kernel_offset_check.ps1 -- 9.729
#
# WHY THIS EXISTS
#   hv/features/yghv_proc.c's ESCALATE case was, until 9.729, the only place in
#   the whole tree that WROTE kernel memory through a hard-coded struct offset:
#
#       privCount = *(ULONG *)(tokbase + 0x38);
#       privArray = tokbase + 0x40;
#       for (i = 0; i < privCount; i++)
#           *(ULONG *)(privArray + i*16 + 8) |= 0x2;
#
#   Every other object offset in this tree is derived from a running kernel and
#   cross-checked against a second export -- that is what hv/features/
#   yghv_offsets.c exists for, and its header states the reason: a hard-coded
#   offset is "correct on the build it was written for, and afterwards it reads a
#   neighbouring field, which is a plausible value of the right width, so nothing
#   complains."
#
#   The escalate one also WROTE. A wrong read gives a plausible number; a wrong
#   write corrupts. It survived only because nobody had run it.
#
# WHAT IS BANNED, AND WHAT IS NOT
#   Banned: a DEREFERENCE or STORE through a literal constant offset on a pointer
#   that is not being validated first. Text shapes:
#
#       *(ULONG *)(x + 0x38)        *(uint64_t*)(base + 0x40) = ...
#       x->field where the struct has no definition in the tree
#
#   Not banned: literal offsets in READS that are part of probing (the offset
#   derivation itself scans bytes), and literal offsets on documented fixed
#   layouts such as instruction decodings or the 8-byte LIST_ENTRY links, which
#   are not build-dependent structures.
#
#   The rule is therefore narrow on purpose: it looks for a STORE whose target
#   address expression contains a hex literal, outside of files that are
#   explicitly probing. A narrow rule that never fires beats a broad one that
#   gets exempted away within a week.

$repoRoot = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $repoRoot 'hv'
if (-not (Test-Path -LiteralPath $hv)) { throw "kernel_offset_check: no hv/ under $repoRoot" }

# Files whose whole purpose is to read arbitrary offsets to DERIVE them.
$probeFiles = @('yghv_offsets.c', 'yghv_sig.c', 'yghv_pe.c', 'yghv_integrity.c')

$findings = New-Object System.Collections.Generic.List[string]
$literalStores = New-Object System.Collections.Generic.List[string]
$scanned = 0

foreach ($f in (Get-ChildItem -LiteralPath $hv -Recurse -Filter *.c -File)) {
    if ($probeFiles -contains $f.Name) { continue }
    $text = Get-Content -LiteralPath $f.FullName -Raw
    if (-not $text) { continue }
    $scanned++

    # Mask comments: a comment that NAMES the defect must not be a finding.
    $masked = New-Object System.Text.StringBuilder
    $inBlock = $false
    foreach ($line in ($text -split [string][char]10)) {
        $sb = New-Object System.Text.StringBuilder
        $i = 0
        $keep = $true
        if ($inBlock) { $keep = $false }
        while ($i -lt $line.Length) {
            if ($inBlock) {
                $e = $line.IndexOf('*/', $i)
                if ($e -lt 0) { [void]$sb.Append(' ' * ($line.Length - $i)); $i = $line.Length }
                else { [void]$sb.Append(' ' * ($e + 2 - $i)); $i = $e + 2; $inBlock = $false }
                continue
            }
            if ($line.Substring($i) -match '^/\*') { $inBlock = $true; [void]$sb.Append('  '); $i += 2; continue }
            if ($line.Substring($i) -match '^//') { [void]$sb.Append(' ' * ($line.Length - $i)); $i = $line.Length; continue }
            [void]$sb.Append($line[$i]); $i++
        }
        if ($keep) { [void]$masked.Append($sb.ToString()) } else { [void]$masked.Append(' ' * $line.Length) }
        [void]$masked.Append([char]10)
    }
    $body = $masked.ToString()

    # RULE 1 (hard): a store whose address multiplies a VARIABLE by a literal
    # STRIDE. That is the claim "this opaque block is an array of N-byte
    # elements", which is exactly what the escalate defect asserted -- and the
    # shape that walks off the end of a structure nobody measured. Indexing a
    # 24-byte SEP_TOKEN_PRIVILEGES with a 16-byte stride is that shape.
    foreach ($m in [regex]::Matches($body, '\*\s*\(\s*[A-Za-z_][A-Za-z0-9_ ]*\*\s*\)\s*\([^;)]*\b[A-Za-z_][A-Za-z0-9_]*\s*\*\s*[0-9]+\s*\+[^;)]*\)\s*(=|\|=|&=|\+=)')) {
        $ln = ($body.Substring(0, $m.Index) -split [string][char]10).Count
        $snippet = ($m.Value -replace '\s+', ' ').Trim()
        if ($snippet.Length -gt 90) { $snippet = $snippet.Substring(0, 90) + '...' }
        $findings.Add(("{0}:{1} : indexes a block by a literal stride and STORES -- {2}" -f $f.Name, $ln, $snippet))
    }

    # RULE 2 (budget): a plain store through a literal offset. Not all of these
    # are wrong -- they are how this tree builds documented WDK structures in a
    # stack buffer -- so they are counted rather than banned. The escalate one is
    # gone; a NEW one moves the count and fails the build.
    foreach ($m in [regex]::Matches($body, '\*\s*\(\s*[A-Za-z_][A-Za-z0-9_ ]*\*\s*\)\s*\([^;)]*\+[^;)]*0x[0-9A-Fa-f]+[^;)]*\)\s*(=|\|=|&=|\+=)')) {
        $ln = ($body.Substring(0, $m.Index) -split [string][char]10).Count
        $snippet = ($m.Value -replace '\s+', ' ').Trim()
        if ($snippet.Length -gt 80) { $snippet = $snippet.Substring(0, 80) + '...' }
        $literalStores.Add(("{0}:{1} : {2}" -f $f.Name, $ln, $snippet))
    }
}

# The budget: seven as of 9.729, all in yghv_obguard.c, writing the
# OB_OPERATION_REGISTRATION / OB_CALLBACK_REGISTRATION layout into a stack buffer
# field by field. They are not the defect this gate is about, but they are the
# same SHAPE, so they are counted -- and driving the number down is the only edit
# that should ever accompany a fix.
$literalStoreBudget = 7
if ($literalStores.Count -gt $literalStoreBudget) {
    foreach ($x in $literalStores) { Write-Host "[FAIL] $x" }
    throw ("kernel_offset_check: {0} store(s) through a literal struct offset, budget is {1}. A NEW one means a kernel object field is being written without deriving its offset: derive it and cross-check it, or validate the block first and refuse with a reason." -f $literalStores.Count, $literalStoreBudget)
}
if ($literalStores.Count -lt $literalStoreBudget) {
    Write-Host ("  NOTE: only {0} literal-offset store(s) remain (budget {1}) -- lower the budget to lock the gain in" -f $literalStores.Count, $literalStoreBudget)
}

if ($scanned -eq 0) { throw 'kernel_offset_check: matched no source file - the scan is wrong, not the tree' }

if ($findings.Count -gt 0) {
    foreach ($x in $findings) { Write-Host "[FAIL] $x" }
    throw ("kernel_offset_check: {0} kernel store(s) go through a hard-coded offset. Derive the offset and cross-check it, or validate the block before writing and refuse with a reason." -f $findings.Count)
}

Write-Host ("[PASS] kernel offsets: {0} source file(s); no store indexes a block by a literal stride; {1} plain literal-offset store(s) (budget {2})" -f $scanned, $literalStores.Count, $literalStoreBudget)
exit 0
