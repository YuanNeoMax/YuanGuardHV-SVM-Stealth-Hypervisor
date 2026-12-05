<#
  evidence_script_check.ps1 -- the one-shot evidence runner must stay runnable
  and must stay unable to change machine state.

  WHAT IT CHECKS (tools/yghv_evidence.ps1)
    1. every script it names in an Invoke-Step line exists on disk
    2. it queries the service and never starts, stops or creates it
    3. the mem-bp step is the LAST step -- that leg is where the box has
       rebooted four times, so everything else must be read before it
    4. it calls Save-Progress at least once per step plus the two ends, so a
       crash cannot take the driver's own progress log with it
    5. it writes a journey line BEFORE and AFTER every step (9.682: START then
       END, so a crash leaves the name of the step it happened in on disk), and
       it ships a -Report mode that says which step never reported END

  WHY 3 IS A RULE AND NOT A TASTE
    2026-11-22 11:34: the probe output lived in C:\Windows\Temp and the next
    boot cleaned it; the driver log went with it. Reading the cheap legs first
    is the difference between one reboot costing one criterion and costing all
    of them.
#>
param([switch]$SelfTest)

$ErrorActionPreference = 'Stop'
$nl = [string][char]10

function Get-Findings([string]$text) {
    $problems = New-Object System.Collections.Generic.List[string]
    $steps = New-Object System.Collections.Generic.List[object]

    $stepRe = "Invoke-Step\s+'([A-Za-z0-9_-]+)'\s+\(Join-Path\s+\`$here\s+'([^']+)'\)"
    foreach ($m in [regex]::Matches($text, $stepRe)) {
        $steps.Add([pscustomobject]@{ Name = $m.Groups[1].Value; File = $m.Groups[2].Value })
    }

    if ($steps.Count -lt 2) {
        $problems.Add('found ' + $steps.Count + ' Invoke-Step call(s) -- the runner is supposed to drive several probes')
    }

    foreach ($s in $steps) {
        $path = Join-Path $script:ToolsDir $s.File
        if (-not (Test-Path -LiteralPath $path)) {
            $problems.Add('step ''' + $s.Name + ''' names ' + $s.File + ', which is not in tools/')
        }
    }

    foreach ($verb in @('start', 'stop', 'create', 'delete', 'config')) {
        $bad = 'sc.exe ' + $verb
        if ($text.ToLowerInvariant().Contains($bad)) {
            $problems.Add('the runner calls ''' + $bad + ''' -- it must never change service state, an operator does that')
        }
    }
    if (-not $text.Contains('sc.exe query')) {
        $problems.Add('the runner never queries the service state, so it cannot refuse to run on a stopped driver')
    }

    if ($steps.Count -ge 2 -and $steps[$steps.Count - 1].Name -ne 'membp') {
        $problems.Add('the last step is ''' + $steps[$steps.Count - 1].Name + '''; the mem-bp leg must be last (it is the one that reboots)')
    }

    $start = $text.IndexOf("Add-Journey ('START")
    $call  = $text.IndexOf('& $script @scriptArgs')
    $end   = $text.IndexOf("Add-Journey ('END")
    if ($start -lt 0 -or $end -lt 0) {
        $problems.Add('no journey marker around the steps -- a crash would leave no record of which step it happened in (9.682)')
    } elseif ($call -lt 0 -or -not ($start -lt $call -and $call -lt $end)) {
        $problems.Add('the journey START/END markers do not bracket the step call -- they must be written before and after it')
    }

    if (-not $text.Contains('if ($Report)')) {
        $problems.Add('no -Report mode: after a reboot nobody can say which step the machine went down in')
    } elseif (-not ($text.Contains('never reported END') -and $text.Contains('exit 2'))) {
        $problems.Add('the -Report mode does not name the unfinished step and exit non-zero')
    }
    $saves = ([regex]::Matches($text, 'Save-Progress')).Count
    if ($steps.Count -ge 1 -and $saves -lt ($steps.Count + 1)) {
        $problems.Add('Save-Progress appears ' + $saves + ' time(s) for ' + $steps.Count + ' step(s); every step needs a copy of the progress log')
    }

    # 9.727: A STEP MAY NOT BE HANDED A NAMED PARAMETER THROUGH AN ARRAY SPLAT.
    #
    # Measured on a real run: '@('-Stage','both')' splatted into a [string[]]
    # parameter reaches the child as $Stage = '-Stage' and $args = 'both',
    # because an ARRAY splat passes POSITIONAL arguments only -- PowerShell does
    # not re-read '-Stage' as a parameter name there. The child's stage guards
    # ('$Stage -eq both -or 1') were then all false, all three stages were
    # skipped, and the step exited 0 with a single 'final:' line in its log. The
    # view leg reported success having measured nothing, and 'ok=True' in the
    # journey made it look healthy.
    #
    # The reading that would have caught it is the step's own log, and the rule
    # is therefore about the call shape, not about that one script: named
    # splatting needs '@{' not '@('. A step that needs a non-default parameter
    # passes it positionally, or the runner builds a hashtable.
    foreach ($m in [regex]::Matches($text, '@\(\s*''-[A-Za-z]')) {
        $problems.Add("a step argument is splatted as @('-Name', ...) -- an array splat passes it POSITIONALLY, so the child sees the dash as a value and silently takes its default path")
    }

    return [pscustomobject]@{ Problems = $problems; Steps = $steps.Count }
}

$script:ToolsDir = Join-Path (Split-Path -Parent (Split-Path -Parent $PSCommandPath)) 'tools'
$target = Join-Path $script:ToolsDir 'yghv_evidence.ps1'

if ($SelfTest) {
    $script:fail = 0
    function Check([string]$name, [string]$text, [int]$wantProblems) {
        $r = Get-Findings $text
        $got = $r.Problems.Count
        if ($got -ne $wantProblems) {
            Write-Host ('[FAIL] self-test ' + $name + ': Want = ' + $wantProblems + ', got ' + $got)
            foreach ($p in $r.Problems) { Write-Host ('         ' + $p) }
            $script:fail++
        } else {
            Write-Host ('[PASS] self-test ' + $name + ': Want = ' + $wantProblems + ', got ' + $got)
        }
    }

    $good = @'
$r += Invoke-Step 'view' (Join-Path $here 'yghv_hide_check.ps1') @('both')
$r += Invoke-Step 'membp' (Join-Path $here 'yghv_probe_membp.ps1') @()
$s = & sc.exe query yghvpa
Save-Progress 'before'
Save-Progress 'after_view'
Save-Progress 'after_membp'
if ($Report) { Write-Host 'that step started and never reported END'; exit 2 }
function Invoke-Step {
    Add-Journey ('START ' + $name)
    & $script @scriptArgs *>&1 | ForEach-Object { $_ }
    Add-Journey ('END ' + $name)
}
'@
    Check 'complete runner' $good 0

    $noJourney = $good -replace 'Add-Journey \(''START[^\r\n]*', ''
    Check 'no journey marker' $noJourney 1

    $noReport = $good -replace 'if \(\$Report\)', 'if ($false)'
    Check 'no report mode' $noReport 1

    $missing = $good.Replace('yghv_probe_membp.ps1', 'yghv_probe_gone.ps1')
    Check 'step names a file that is not there' $missing 1

    $starts = $good + [char]10 + '& sc.exe start yghvpa'
    Check 'runner starts the service' $starts 1

    $wrongOrder = $good.Replace("Invoke-Step 'view'", "Invoke-Step 'late'").Replace("Invoke-Step 'membp'", "Invoke-Step 'view'").Replace("Invoke-Step 'late'", "Invoke-Step 'membp'")
    Check 'risky leg is not last' $wrongOrder 1

    $noSave = $good -replace 'Save-Progress [^\r\n]*', ''
    Check 'no progress-log copies' $noSave 1

    # 9.727: the shape that made a whole leg measure nothing. The fixture above is
    # the CORRECTED spelling (positional), so planting the old one must be caught
    # and planting it must cost exactly one finding -- the same rule, both ways.
    $splatNamed = $good.Replace("@('both')", "@('-Stage','both')")
    Check 'a step argument is splatted as a named flag' $splatNamed 1

    if ($script:fail -gt 0) { exit 1 }
    Write-Host '[PASS] self-test: all evidence-runner cases behaved'
    exit 0
}
if (-not (Test-Path -LiteralPath $target)) {
    Write-Host ('[FAIL] evidence runner: ' + $target + ' does not exist')
    exit 1
}

$text = Get-Content -LiteralPath $target -Raw
$r = Get-Findings $text
if ($r.Problems.Count -gt 0) {
    foreach ($p in $r.Problems) { Write-Host ('[FAIL] evidence runner: ' + $p) }
    exit 1
}
Write-Host ('[PASS] evidence runner: ' + $r.Steps + ' step(s) name existing scripts, service state is only queried, the mem-bp leg is last, and every step copies the progress log')
exit 0