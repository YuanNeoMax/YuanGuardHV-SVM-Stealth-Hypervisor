# gate_hygiene_check.ps1 - 9.675: the checkers check the code; this one checks the checkers.
#
# Two shapes have already produced a green gate that could not fail:
#   1. a self-test that builds multiline cases with a placeholder that replaces with
#      ITSELF, so every case is one line and the window arithmetic is never run
#      (9.674 shadow/rearm and 9.675 heal gates had $nl = "@@N@@", which makes
#      .Replace() a no-op; 9.642 had a regex whose \s had rotted into s);
#   2. a self-test block with no 'exit 1', so a wrong case prints a FAIL line and the
#      script still exits 0 - the runner counts it as PASS.
#
# Exit 0 = every checker that has a self-test can actually fail, and no checker
# replaces a placeholder with itself.
param([switch]$SelfTest)

function Get-GateFindings {
    param([object[]]$Sources)

    # single-quoted on purpose: '$nl' must reach the regex engine, not expand here.
    $placeRe = '\$nl\s*=\s*[\x22\x27](@[^\x22\x27]*)[\x22\x27]'
    $findings = @()
    $scanned = 0
    foreach ($s in $Sources) {
        $scanned++
        $text = $s.Text
        $lines = $text -split "\r?\n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $m = [regex]::Match($lines[$i], $placeRe)
            if (-not $m.Success) { continue }
            $lit = $m.Groups[1].Value
            $needle = ".Replace(" + [string][char]39 + $lit + [string][char]39
            if ($text.Contains($needle)) {
                $findings += [pscustomobject]@{
                    File  = $s.Name
                    Line  = $i + 1
                    Rule  = 'placeholder-replaces-itself'
                    Text  = ('placeholder ' + [string][char]39 + $lit + [string][char]39 + ' is both the needle and the value - every case collapses to one line')
                }
            }
        }
        # Only the -SelfTest convention this project uses for new gates: it has to be
        # able to fail. Older gates signal failure with 'throw', which already exits
        # non-zero, so they are out of this rule's scope by construction.
        if ($text -match '\[switch\]\s*\$SelfTest') {
            if ($text -notmatch '(?m)^\s*exit\s+1\s*$') {
                $findings += [pscustomobject]@{ File = $s.Name; Line = 0; Rule = 'self-test-cannot-fail'; Text = 'has a -SelfTest block but never exits 1, so a wrong case still counts as PASS' }
            }
            if ($text -notmatch 'Want\s*=') {
                $findings += [pscustomobject]@{ File = $s.Name; Line = 0; Rule = 'self-test-has-no-case'; Text = 'has a -SelfTest block but no Want= case, so it asserts nothing' }
            }
        }
    }
    return @{ Findings = $findings; Scanned = $scanned }
}

function Get-GateSources {
    param([string]$Base)
    $dir = Join-Path $Base 'tests'
    $files = @(Get-ChildItem -Path $dir -Recurse -Filter '*.ps1' -File -ErrorAction SilentlyContinue)
    return @($files | ForEach-Object {
        [pscustomobject]@{ Name = $_.Name; Text = (Get-Content -Raw -LiteralPath $_.FullName) }
    })
}

if ($SelfTest) {
    $nl = [string][char]10
    $q  = [string][char]34
    $a  = [string][char]39
    $noop   = '$nl = ' + $q + '@@N@@' + $q + $nl + '$t = $t.Replace(' + $a + '@@N@@' + $a + ', $nl)'
    $real   = '$nl = [string][char]10' + $nl + '$t = $t.Replace(' + $a + '@@N@@' + $a + ', $nl)'
    $noExit = 'param([switch]$SelfTest)' + $nl + 'if ($SelfTest) {' + $nl + '    Want = 0' + $nl + '    Write-Host ' + $a + '[FAIL] nope' + $a + $nl + '}'
    $canFail= 'param([switch]$SelfTest)' + $nl + 'if ($SelfTest) {' + $nl + '    Want = 0' + $nl + '    exit 1' + $nl + '}'
    $cases = @(
        @{ Name = 'placeholder-noop';  Text = $noop;    Want = 1 }
        @{ Name = 'placeholder-real';  Text = $real;    Want = 0 }
        @{ Name = 'selftest-no-exit';  Text = $noExit;  Want = 1 }
        @{ Name = 'selftest-can-fail'; Text = $canFail; Want = 0 }
    )
    $bad = 0
    foreach ($c in $cases) {
        $r = Get-GateFindings -Sources @([pscustomobject]@{ Name = $c.Name; Text = $c.Text })
        $got = @($r.Findings).Count
        if ($got -ne $c.Want) {
            $bad++
            Write-Host ('[FAIL] self-test {0}: expected {1} finding(s), got {2}' -f $c.Name, $c.Want, $got)
            foreach ($f in $r.Findings) { Write-Host ('       rule {0}: {1}' -f $f.Rule, $f.Text) }
        }
    }
    if ($bad -gt 0) {
        Write-Host ('[FAIL] gate hygiene: {0} of {1} self-test case(s) wrong' -f $bad, $cases.Count)
        exit 1
    }
    Write-Host ('[PASS] gate hygiene: {0} self-test cases behave' -f $cases.Count)
    exit 0
}

$base = Split-Path -Parent $PSScriptRoot
$sources = Get-GateSources -Base $base
$r = Get-GateFindings -Sources $sources
# A checker that walks nothing is not a pass - it is a blind gate.
if ($r.Scanned -lt 5) {
    Write-Host ('[FAIL] gate hygiene: only {0} checker(s) found under tests - blind gate' -f $r.Scanned)
    exit 1
}
if (@($r.Findings).Count -gt 0) {
    foreach ($f in $r.Findings) {
        Write-Host ('[FAIL] {0}:{1} {2} ({3})' -f $f.File, $f.Line, $f.Rule, $f.Text)
    }
    Write-Host ('[FAIL] gate hygiene: {0} problem(s) across {1} checker(s)' -f @($r.Findings).Count, $r.Scanned)
    exit 1
}
Write-Host ('[PASS] gate hygiene: {0} checker(s), no self-test that cannot fail, no placeholder that replaces itself' -f $r.Scanned)
exit 0
