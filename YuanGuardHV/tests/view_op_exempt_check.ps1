$ErrorActionPreference = 'Stop'

# view_op_exempt_check.ps1 -- 9.648
#
# WHY THIS EXISTS
#
# The IOCTL_YGHV_VIEW dispatch has one line that decides whether a probe's answer
# survives: after the switch, every op that does not fill the reply itself gets
# out[0] = ok. Ops 6 and up fill the reply, so each of them must be named in that
# exemption list or its out[0] is replaced by the dispatcher's own ok flag.
#
# That list has been forgotten FOUR TIMES, once per generation of the view probe:
#   9.634  op 8 (pid resolve): answered "resolvable=0" on a successful lookup, and
#          a refusal is exactly what a successful hide looks like.
#   9.636  op 9 (vprobe):     the new probe's own verdict byte.
#   9.637  ops 10/11/12      (own-frame / observers / storm).
#   9.638  op 13             (storm-arm).
# Each time the [FAIL] was silent in the worst direction: a working feature read as
# absent. The list is a set that has to be kept in step with the case labels, and
# nothing compared the two -- so a new op returns a confident wrong answer until
# somebody notices by hand.
#
# THE RULE ENFORCED HERE
#   Let L = the case labels >= 6 inside this dispatch's switch, E = the numbers in
#   the 'if (op != ...)' exemption that follows it. Then L must equal E.
#     - a label missing from E is an op whose reply gets overwritten (9.634)
#     - a number in E without a label is a stale exemption, which quietly disables
#       the guard for a future op that reuses that number
#   Labels 0..5 are exempt from the rule themselves: those ops report through ok.
#
# WHAT THIS DOES NOT DO: it checks one dispatch, by text shape. A case label that
# is not 'case <digits>:' (a computed label, a macro) is not seen, and a nested
# switch inside a case would contribute its labels too -- there is none today, and
# the self-test would not catch one being added.

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'

$viewCase = 'case IOCTL_YGHV_VIEW:'
$firstReplyOp = 6

# Returns the case labels (>= 6) and the exempt numbers found in one source text.
function Get-Findings([string]$text) {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $lines = $text -split "\r?\n"

    # 9.700: the case body may now be a single call into yghv_ctl_op_view(), with the
    # switch living in that function instead of inside the case. Look for the case
    # first; if its body is empty of a switch, look in the handler it names.
    $iView = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match [regex]::Escape($viewCase)) { $iView = $i; break }
    }
    if ($iView -lt 0) {
        $found.Add('the IOCTL_YGHV_VIEW case was not found -- this check cannot see the dispatch it verifies')
        return @{ Findings = $found; Labels = @(); Exempt = @() }
    }

    # The block ends at the next IOCTL case, so a later dispatch cannot contribute.
    $iEnd = $lines.Count
    for ($i = $iView + 1; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*case IOCTL_') { $iEnd = $i; break }
    }

    # 9.700: no switch in the case body -> follow the handler call it names.
    $hasSwitchHere = $false
    for ($i = $iView; $i -lt $iEnd; $i++) {
        if ($lines[$i] -match 'switch\s*\(\s*op\s*\)') { $hasSwitchHere = $true; break }
    }
    if (-not $hasSwitchHere) {
        for ($i = $iView; $i -lt $iEnd; $i++) {
            if ($lines[$i] -match 'yghv_ctl_op_(\w+)\s*\(') {
                $fn = 'yghv_ctl_op_' + $Matches[1]
                for ($j = 0; $j -lt $lines.Count; $j++) {
                    if ($lines[$j] -match ('^\s*static\s+NTSTATUS\s+' + [regex]::Escape($fn) + '\s*\(')) { $iView = $j; }
                }
                if ($iView -ge 0 -and $lines[$iView] -match ('^\s*static\s+NTSTATUS\s+' + [regex]::Escape($fn))) {
                    $iEnd = $lines.Count
                    break
                }
            }
        }
    }

    $iSwitch = -1
    for ($i = $iView; $i -lt $iEnd; $i++) {
        if ($lines[$i] -match 'switch\s*\(\s*op\s*\)') { $iSwitch = $i; break }
    }
    if ($iSwitch -lt 0) {
        $found.Add('no "switch (op)" inside the IOCTL_YGHV_VIEW case -- the dispatch shape changed and this check no longer applies to it')
        return @{ Findings = $found; Labels = @(); Exempt = @() }
    }

    $labels = New-Object 'System.Collections.Generic.List[int]'
    for ($i = $iSwitch + 1; $i -lt $iEnd; $i++) {
        if ($lines[$i] -match '^\s*default\s*:') { break }
        if ($lines[$i] -match '^\s*case\s+(\d+)\s*:') {
            $n = [int]$Matches[1]
            if (-not $labels.Contains($n)) { $labels.Add($n) }
        }
    }
    if ($labels.Count -eq 0) {
        $found.Add('no numeric case labels were found in the view dispatch -- nothing to compare, so this check proves nothing')
        return @{ Findings = $found; Labels = @(); Exempt = @() }
    }

    # The exemption condition spans up to two lines (one '&&' per line here), so it
    # is collected until its parentheses balance.
    $iEx = -1
    for ($i = $iSwitch; $i -lt $iEnd; $i++) {
        if ($lines[$i] -match 'if\s*\(\s*op\s*!=') { $iEx = $i; break }
    }
    # An old-generation source with only ops 0..5 has nothing to guard: those report
    # through ok, so the absence of an exemption is correct there, not a finding.
    $replyOnly = @($labels | Where-Object { $_ -ge $firstReplyOp })
    if ($iEx -lt 0) {
        if ($replyOnly.Count -eq 0) { return @{ Findings = $found; Labels = @(); Exempt = @() } }
        $found.Add('no "if (op != ...)" exemption follows the view dispatch -- every reply-filling op would have its out[0] overwritten by the dispatcher ok flag')
        return @{ Findings = $found; Labels = @(); Exempt = @() }
    }

    $cond = ''
    $depth = 0
    $started = $false
    for ($i = $iEx; $i -lt $iEnd -and $i -lt $iEx + 12; $i++) {
        foreach ($ch in $lines[$i].ToCharArray()) {
            if ($ch -eq '(') { $depth++; $started = $true }
            elseif ($ch -eq ')') { $depth-- }
        }
        $cond += $lines[$i] + ' '
        if ($started -and $depth -le 0) { break }
    }

    $exempt = New-Object 'System.Collections.Generic.List[int]'
    foreach ($m in [regex]::Matches($cond, 'op\s*!=\s*(\d+)')) {
        $n = [int]$m.Groups[1].Value
        if (-not $exempt.Contains($n)) { $exempt.Add($n) }
    }
    if ($exempt.Count -eq 0 -and $replyOnly.Count -gt 0) {
        $found.Add('the exemption condition lists no op numbers -- the parse found "if (op !=" but no "op != <n>" inside it')
    }

    $replyOps = @($labels | Where-Object { $_ -ge $firstReplyOp } | Sort-Object)
    $exemptOps = @($exempt | Sort-Object)

    foreach ($n in $replyOps) {
        if ($exemptOps -notcontains $n) {
            $found.Add(('op {0} fills the reply itself but is missing from the exemption list -- the dispatcher will overwrite out[0] with its own ok flag (0), and a probe that answered correctly will report a refusal (9.634)' -f $n))
        }
    }
    foreach ($n in $exemptOps) {
        if ($replyOps -notcontains $n) {
            $found.Add(('op {0} is exempt from the out[0] overwrite but no case with that number exists -- a stale exemption silently disables the guard for a future op that reuses the number' -f $n))
        }
    }

    return @{ Findings = $found; Labels = $replyOps; Exempt = $exemptOps }
}

# A minimal source with the same shape as the real dispatch, for the self-test.
function New-Snippet([int[]]$cases, [int[]]$exempt, [switch]$NoExemption) {
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine('    case IOCTL_YGHV_VIEW: {')
    [void]$sb.AppendLine('        if (in_len >= sizeof(yghv_ioctl_view_t)) {')
    [void]$sb.AppendLine('            switch (op) {')
    foreach ($n in $cases) { [void]$sb.AppendLine(('            case {0}: ok = 1; break;' -f $n)) }
    [void]$sb.AppendLine('            default: ok = 0; break;')
    [void]$sb.AppendLine('            }')
    if (-not $NoExemption) {
        $parts = @()
        foreach ($n in $exempt) { $parts += ('op != {0}' -f $n) }
        if ($parts.Count -gt 0) {
            [void]$sb.AppendLine(('            if ({0})' -f ($parts -join ' && ')))
            [void]$sb.AppendLine('                out[0] = (UINT64)(ok ? 1 : 0);')
        }
    }
    [void]$sb.AppendLine('            info = 8 * sizeof(UINT64);')
    [void]$sb.AppendLine('            break;')
    [void]$sb.AppendLine('        }')
    [void]$sb.AppendLine('    }')
    [void]$sb.AppendLine('    case IOCTL_YGHV_LINK_HIDE: {')
    [void]$sb.AppendLine('        break;')
    [void]$sb.AppendLine('    }')
    return $sb.ToString()
}

# ------------------------------------------------------------ self-test
$selfCases = @(
    @{ Name = 'missing op 8 (the 9.634 shape)'; Text = (New-Snippet @(0, 5, 6, 7, 8) @(6, 7)); Expect = $true },
    @{ Name = 'every reply op listed';         Text = (New-Snippet @(0, 5, 6, 7, 8) @(6, 7, 8)); Expect = $false },
    @{ Name = 'stale exemption op 9';          Text = (New-Snippet @(6, 7) @(6, 7, 9)); Expect = $true },
    @{ Name = 'no exemption at all';           Text = (New-Snippet @(6, 7) @() -NoExemption); Expect = $true },
    @{ Name = 'only ops 0..5 (no reply op)';   Text = (New-Snippet @(0, 1, 2, 5) @() -NoExemption); Expect = $false }
)
$selfFailures = New-Object 'System.Collections.Generic.List[string]'
foreach ($c in $selfCases) {
    $r = Get-Findings $c.Text
    $hit = $r.Findings.Count -gt 0
    if ($c.Expect) {
        if ($hit) { Write-Host ('[PASS] self-test: {0} was caught ({1})' -f $c.Name, $r.Findings[0]) }
        else { $selfFailures.Add(('self-test: {0} was NOT caught' -f $c.Name)) }
    } else {
        if ($hit) { $selfFailures.Add(('self-test: {0} was reported as a problem: {1}' -f $c.Name, $r.Findings[0])) }
        else { Write-Host ('[PASS] self-test: {0} stays silent' -f $c.Name) }
    }
}
if ($selfFailures.Count -gt 0) {
    foreach ($s in $selfFailures) { Write-Host "[FAIL] $s" }
    throw 'view_op_exempt_check: self-test failed'
}

# ---------------------------------------------------------------- the tree
# 9.705: control_device.c moved out of hv/ -- look it up instead of assuming a depth.
$controldevicecPath = @(Get-ChildItem -Path $hv -Recurse -Filter "control_device.c" -File | Select-Object -First 1)
if ($controldevicecPath.Count -eq 0) { throw "control_device.c not found under hv/" }
$target = $controldevicecPath.FullName
if (-not (Test-Path -LiteralPath $target)) {
    throw ('view_op_exempt_check: {0} not found' -f $target)
}
$res = Get-Findings ([IO.File]::ReadAllText($target))
if ($res.Findings.Count -gt 0) {
    foreach ($p in $res.Findings) { Write-Host ('[FAIL] control_device.c: {0}' -f $p) }
    throw ('view op exemption: {0} problem(s) -- a reply-filling op missing from the exemption list answers "refused" when it succeeded' -f $res.Findings.Count)
}
Write-Host ('[PASS] view op exemption: {0} reply-filling op(s) ({1}) all listed in the exemption, none stale, none missing' -f $res.Labels.Count, (($res.Labels | ForEach-Object { 'op ' + $_ }) -join ', '))
