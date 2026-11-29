$ErrorActionPreference = 'Stop'

# payload_after_clear_check.ps1 -- 9.643
#
# WHY THIS EXISTS
#
# A METHOD_BUFFERED request and its reply share ONE buffer. In the inject IOCTL the
# request header is 40 bytes, so the payload of a WRITE starts at byte 40 -- and the
# reply header the dispatcher clears is 64 bytes. Clearing the reply therefore
# erases payload bytes 0..23, and the write that follows delivers up to 24 zero
# bytes in front of the caller's data.
#
# That is not hypothetical: op 1 shipped that way. It was invisible because a short
# write whose first 24 bytes are already 0x00 looks correct, and because the map
# ops 6..11 had already been fixed by the same reasoning -- one caller was missed.
# The bug was found by comparing the client's '40 + n' byte layout against the
# dispatcher's clear, not by a failed injection.
#
# THE RULE ENFORCED HERE
#   Inside any function that takes a 'payload' parameter, a use of that parameter
#   must not appear AFTER the first write to 'out' (RtlZeroMemory(out ...) or
#   out[...] = ...), unless the function carries the marker YGHV-PAYLOAD-SAFE and
#   says why. If the bytes were still needed, by then they are gone.

$marker = 'YGHV-PAYLOAD-SAFE'

function Get-Findings([object[]]$sources) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $checked = 0
    foreach ($src in $sources) {
        $lines = $src.Text -split "`n"
        # Split the file into top-level blocks by brace depth. A block that opens
        # with "TYPE name(" is treated as a function; only functions take a payload.
        $depth = 0
        $fnStart = -1
        $fnName = ''
        $opened = $false
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            if ($fnStart -lt 0 -and $depth -eq 0) {
                if ($line -match '^[A-Za-z_][A-Za-z0-9_ \*]*\(' -and $line -notmatch ';\s*$') {
                    $fnStart = $i
                    $fnName = (($line -split '\(')[0]).Trim()
                    $opened = $false
                }
            }
            $open = ([regex]::Matches($line, '\{')).Count
            $close = ([regex]::Matches($line, '\}')).Count
            $depth += $open - $close
            if ($open -gt 0) { $opened = $true }
            if ($fnStart -ge 0 -and $opened -and $depth -le 0) {
                $body = $lines[$fnStart..$i]
                $header = ($body -join "`n")
                if ($header -match '\bpayload\b') {
                    $checked++
                    $clearAt = -1
                    for ($k = 0; $k -lt $body.Count; $k++) {
                        if ($body[$k] -match 'RtlZeroMemory\(out\b' -or $body[$k] -match '^\s*out\[[0-9]+\]\s*=') {
                            $clearAt = $k
                            break
                        }
                    }
                    if ($clearAt -ge 0 -and -not $header.Contains($marker)) {
                        for ($k = $clearAt + 1; $k -lt $body.Count; $k++) {
                            $l = $body[$k]
                            if ($l -match '^\s*(\*|/\*|//)') { continue }
                            if ($l -match '\bpayload\b') {
                                $found.Add(('{0}: {1} writes the reply at line {2} and then still reads payload at line {3}' -f $src.Name, $fnName, ($fnStart + $clearAt + 1), ($fnStart + $k + 1)))
                                break
                            }
                        }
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
function Join-Lines([string[]]$parts) { return ($parts -join [char]10) }

$oldShape = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, const UCHAR *payload, ULONG payload_len, uint64_t *out)',
    '{',
    '    RtlCopyMemory(&req, in, sizeof(req));',
    '    RtlZeroMemory(out, 64);',
    '    Copy(payload, payload_len);',
    '    return STATUS_SUCCESS;',
    '}'
)
$fixedShape = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, const UCHAR *payload, ULONG payload_len, uint64_t *out)',
    '{',
    '    void *staged = Stage(payload, payload_len);',
    '    RtlZeroMemory(out, 64);',
    '    Use(staged);',
    '    return STATUS_SUCCESS;',
    '}'
)
$marked = Join-Lines @(
    'NTSTATUS Dispatch(const UCHAR *payload, uint64_t *out)',
    '{',
    '    /* YGHV-PAYLOAD-SAFE: the reply buffer is a separate allocation here */',
    '    RtlZeroMemory(out, 64);',
    '    Use(payload);',
    '    return STATUS_SUCCESS;',
    '}'
)
$noPayload = Join-Lines @(
    'NTSTATUS Dispatch(const void *in, uint64_t *out)',
    '{',
    '    RtlZeroMemory(out, 64);',
    '    Use(in);',
    '    return STATUS_SUCCESS;',
    '}'
)

$cases = @(
    @{ Name = 'old-shape.c';   Text = $oldShape;    Expect = 'caught' },
    @{ Name = 'fixed-shape.c'; Text = $fixedShape;  Expect = 'silent' },
    @{ Name = 'marked.c';      Text = $marked;      Expect = 'silent' },
    @{ Name = 'no-payload.c';  Text = $noPayload;   Expect = 'silent' }
)

foreach ($c in $cases) {
    $r = Get-Findings (New-Src $c.Name $c.Text)
    $hit = ($r.Findings.Count -gt 0)
    if ($c.Expect -eq 'caught') {
        if (-not $hit) { $selfFailures.Add(('self-test: the planted defect in {0} was NOT caught' -f $c.Name)) }
        else { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}

if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'payload_after_clear_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
$sources = @()
foreach ($f in @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.c' -File) + @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.cpp' -File)) {
    $sources += [pscustomobject]@{ Name = $f.Name; Text = ([IO.File]::ReadAllText($f.FullName)) }
}

$res = Get-Findings $sources
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host "[FAIL] $p" }
    throw ('payload_after_clear: {0} problem(s) -- the reply clear runs over the request payload' -f $res.Findings.Count)
}

Write-Host ('[PASS] payload after clear: {0} payload-taking function(s) inspected, none reads the payload after clearing the reply' -f $res.Checked)