$ErrorActionPreference = 'Stop'

# inject_status_check.ps1 -- 9.684
#
# WHY THIS EXISTS
#
# For a METHOD_BUFFERED IOCTL the request and the reply share one buffer. When the
# handler returns a FAILING NTSTATUS the IOCTL layer sets Information to 0, and a
# reply of length 0 copies nothing back to the caller. So a failing status does not
# just mark the call as failed -- it DELETES the reply, including the error code the
# operation just wrote into out[1].
#
# Measured: "inject ctx" answered STATUS_UNSUCCESSFUL four times, and every raw
# probe read out[0..7] as zeros. That reads exactly like "the driver never saw the
# request", and the real code (E_CTX 22 / E_SUSPEND 23 / E_VERIFY 25) was not
# recoverable from user mode at all -- it lived only in the kernel stack.
#
# THE RULE ENFORCED HERE
#   In hv/yghv_inject.c the answer travels as DATA: the operation returns
#   STATUS_SUCCESS and puts ok in out[0], the error code in out[1]. Therefore
#     (a) STATUS_UNSUCCESSFUL must not appear at all, and
#     (b) once the reply has been written (RtlZeroMemory(out ...)), a failing
#         status may only be returned from a line carrying the marker
#         YGHV-STATUS-IS-DATA-EXEMPT, which says the request itself was broken.

$marker = 'YGHV-STATUS-IS-DATA-EXEMPT'
$target = 'yghv_inject.c'

function Get-CodeMasked([string]$text) {
    # Comments become spaces so a doc line that NAMES the defect is not a finding.
    # Newlines are preserved, so line numbers still mean what the reader thinks.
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
    $checked = 0
    foreach ($src in $sources) {
        $code = Get-CodeMasked $src.Text
        $lines = $code -split [string][char]10
        # The exemption marker lives in a COMMENT, and Get-CodeMasked blanks
        # comments out -- so the marker window is read from the raw text.
        $raw = $src.Text -split [string][char]10
        $checked++
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -cmatch '\bSTATUS_UNSUCCESSFUL\b') {
                $found.Add(('{0}:{1} returns STATUS_UNSUCCESSFUL -- the reply is discarded with the status, so out[0]/out[1] never reach the caller' -f $src.Name, ($i + 1)))
            }
        }
        # Rule (b) is per FUNCTION, not per file: a guard that runs before the
        # reply is written is a legitimately failing request, and the reply it
        # would have erased does not exist yet.
        $fnStart = -1
        $depth = 0
        $opened = $false
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            $o = ([regex]::Matches($line, '\{')).Count
            $c = ([regex]::Matches($line, '\}')).Count
            if ($fnStart -lt 0 -and $depth -eq 0 -and $o -gt 0 -and $i -gt 0) { $fnStart = $i - 1; $opened = $true }
            $depth += $o - $c
            if ($fnStart -ge 0 -and $opened -and $depth -le 0) {
                $body = @()
                if ($i -ge $fnStart) { $body = $lines[$fnStart..$i] }
                $clearAt = -1
                for ($k = 0; $k -lt $body.Count; $k++) {
                    if ($body[$k] -match 'RtlZeroMemory\s*\(\s*out\b') { $clearAt = $k; break }
                }
                if ($clearAt -ge 0) {
                    for ($k = $clearAt; $k -lt $body.Count; $k++) {
                        $l = $body[$k]
                        if ($l -notmatch 'STATUS_INVALID_PARAMETER|STATUS_BUFFER_TOO_SMALL|STATUS_ACCESS_DENIED|STATUS_UNSUCCESSFUL|\breturn\s+st\s*;|\bst\s*=\s*STATUS_') { continue }
                        $abs = $fnStart + $k
                        $lo = [Math]::Max(0, $abs - 6)
                        $hi = [Math]::Min($raw.Count - 1, $abs)
                        $window = if ($lo -le $hi) { ($raw[$lo..$hi] -join [string][char]10) } else { '' }
                        if ($window.Contains($marker)) { continue }
                        $found.Add(('{0}:{1} fails AFTER the reply was written and carries no {2} -- the caller will read zeros' -f $src.Name, ($abs + 1), $marker))
                    }
                }
                $fnStart = -1
                $depth = 0
                $opened = $false
            }
        }
    }
    return @{ Findings = $found; Checked = $checked }
}

# ---------------------------------------------------------------- self-test

$selfFailures = New-Object 'System.Collections.Generic.List[string]'
function New-Src([string]$name, [string]$text) {
    return @([pscustomobject]@{ Name = $name; Text = $text })
}
function Join-Lines([string[]]$parts) { return ($parts -join [string][char]10) }

$oldShape = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, uint64_t *out)',
    '{',
    '    RtlZeroMemory(out, 64);',
    '    out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;',
    '    return (rc == YGHV_INJ_OK) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;',
    '}'
)
$fixedShape = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, uint64_t *out)',
    '{',
    '    RtlZeroMemory(out, 64);',
    '    out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;',
    '    out[1] = (UINT64)rc;',
    '    return STATUS_SUCCESS;',
    '}'
)
$exemptShape = Join-Lines @(
    'NTSTATUS Dispatch(uint32_t op, uint64_t *out)',
    '{',
    '    RtlZeroMemory(out, 64);',
    '    out[0] = 0;',
    '    /* YGHV-STATUS-IS-DATA-EXEMPT: an unknown op has no error code worth reading */',
    '    st = STATUS_INVALID_PARAMETER;',
    '    return st;',
    '}'
)
$postClearShape = Join-Lines @(
    'NTSTATUS Dispatch(uint32_t op, uint64_t *out)',
    '    {',
    '    RtlZeroMemory(out, 64);',
    '    out[0] = 0;',
    '    return STATUS_INVALID_PARAMETER;',
    '}'
)
$commentShape = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, uint64_t *out)',
    '{',
    '    /* returning STATUS_UNSUCCESSFUL here would erase the reply */',
    '    RtlZeroMemory(out, 64);',
    '    out[0] = 1;',
    '    return STATUS_SUCCESS;',
    '}'
)

$cases = @(
    @{ Name = 'old-shape.c';      Text = $oldShape;      Want = 'caught' },
    @{ Name = 'fixed-shape.c';    Text = $fixedShape;    Want = 'silent' },
    @{ Name = 'exempt.c';         Text = $exemptShape;    Want = 'silent' },
    @{ Name = 'post-clear.c';     Text = $postClearShape; Want = 'caught' },
    @{ Name = 'comment-only.c';  Text = $commentShape;  Want = 'silent' }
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

# ---------------------------------------------------------------- the file
$root = Split-Path -Parent $PSScriptRoot
# 9.707: yghv_inject.c moved into hv/features/ -- resolve by name, not by depth.
$file = @(Get-ChildItem -Path (Join-Path $root 'hv') -Recurse -Filter $target -File | Select-Object -First 1)
if ($file.Count -eq 0) { throw ($target + ' not found under hv/') }
$file = $file[0].FullName
if (-not (Test-Path -LiteralPath $file)) {
    Write-Host ("[FAIL] inject status: {0} is missing -- this gate has nothing to read" -f $file)
    exit 1
}
$src = @([pscustomobject]@{ Name = $target; Text = ([IO.File]::ReadAllText($file)) })
$res = Get-Findings $src
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host "[FAIL] $p" }
    Write-Host ("[FAIL] inject status: {0} problem(s) -- a failing status deletes the reply" -f $res.Findings.Count)
    exit 1
}
Write-Host ("[PASS] inject status: {0} replies as data -- every operation answers through out[], none of them returns a status that would discard it" -f $target)
