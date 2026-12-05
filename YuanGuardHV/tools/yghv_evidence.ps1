<#
  yghv_evidence.ps1 -- one deployment, every criterion, none of it lost.

  WHY THIS EXISTS
    A deployment costs a reboot risk and an operator's consent. The three probe
    scripts each take their own reading, and the readings only matter together:
    9.680's fix is only proved when the mem-bp INT3 leg runs to the end, and the
    injection legs are only meaningful on the same loaded image. This script runs
    them in a fixed order, keeps every line on disk as it happens, and writes one
    summary that says which criteria came back and which did not.

    Order is deliberate: the cheapest and least dangerous first, the mem-bp INT3
    leg LAST -- that leg is where the machine has rebooted four times, so anything
    that can be read is read before it.

  THE LOG PROBLEM
    2026-11-22 11:34: the probe output went to C:\Windows\Temp and the next boot
    cleaned it, the driver's own progress log went with it, and the crash had to
    be reconstructed from a memory dump. So: every line is appended to a file on
    D: as it appears, and C:\Windows\yghv_progress.log is copied before anything
    runs and again after every step.

  WHAT IT REFUSES TO DO
    It never starts or stops yghvpa, never copies an image, never writes docs.
    The service must already be Running -- an operator already consented to that
    load. -NoStart prints the plan and the current state and touches nothing.

  USAGE
    powershell -NoProfile -ExecutionPolicy Bypass -File yghv_evidence.ps1 -NoStart
    powershell -NoProfile -ExecutionPolicy Bypass -File yghv_evidence.ps1
    ... -Only view,inject      run a subset (names: view, inject, exec, membp)
#>
param(
    [string]$Only = 'view,inject,exec,membp',
    [switch]$NoStart,
    [string]$Report = ''
)

$ErrorActionPreference = 'Stop'

# ---------------------------------------------------------------- report mode
# Reads a finished (or crashed) run and says which step the machine went down
# inside. Touches nothing, needs no driver: this is what you run after a reboot.
if ($Report) {
    $j = Join-Path $Report 'journey.txt'
    if (-not (Test-Path -LiteralPath $j)) {
        Write-Host ('no journey.txt in ' + $Report + ' -- the run never started a step')
        exit 1
    }
    $pending = ''
    $order = New-Object System.Collections.Generic.List[string]
    foreach ($line in @(Get-Content -LiteralPath $j)) {
        if ($line -match '\bSTART\s+([A-Za-z0-9_-]+)') { $pending = $Matches[1]; $order.Add(('ran      ' + $Matches[1] + '  | ' + $line)) }
        elseif ($line -match '\bEND\s+([A-Za-z0-9_-]+)') { if ($pending -eq $Matches[1]) { $pending = '' } ; $order.Add(('finished ' + $Matches[1] + '  | ' + $line)) }
    }
    foreach ($o in $order) { Write-Host $o }
    if ($pending) {
        Write-Host ''
        Write-Host ('WENT DOWN DURING: ' + $pending + '  (that step started and never reported END)')
        $log = Join-Path $Report ($pending + '.log')
        if (Test-Path -LiteralPath $log) {
            Write-Host ('its log has ' + (Get-Item -LiteralPath $log).Length + ' bytes -- the tail is what the probe said last:')
            $tail = @(Get-Content -LiteralPath $log | Select-Object -Last 8)
            foreach ($l in $tail) { Write-Host ('  ' + $l) }
        } else { Write-Host ('its log ' + $log + ' does not exist (0 bytes were written)') }
        exit 2
    }
    Write-Host ''
    Write-Host 'every started step reported END -- the machine survived this run'
    exit 0
}
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$root   = Split-Path -Parent (Split-Path -Parent $here)
$prog   = 'C:\Windows\yghv_progress.log'
$stamp  = Get-Date -Format 'yyyyMMdd_HHmmss'
$outDir = Join-Path (Join-Path $root 'logs') ('evidence_' + $stamp)
$bin    = Join-Path $root 'YuanGuardHV\bin\yuanguard_hv.sys'
$target = 'C:\yghv_pa.sys'

function Get-FileLine([string]$path) {
    if (-not (Test-Path $path)) { return 'MISSING' }
    $i = Get-Item -LiteralPath $path
    $h = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    return ('{0:N0} bytes sha256 {1}' -f $i.Length, $h)
}

function Get-Device([string]$logPath) {
    if (-not (Test-Path $logPath)) { return '' }
    $all = @(Get-Content -LiteralPath $logPath)
    for ($i = $all.Count - 1; $i -ge 0; $i--) {
        if ($all[$i] -match 'dev: link name') {
            for ($j = $i; $j -lt $all.Count -and $j -lt ($i + 4); $j++) {
                if ($all[$j] -match '(YuanGuardHV_[0-9a-f]{8})') { return $Matches[1] }
            }
        }
    }
    return ''
}

function Save-Progress([string]$tag) {
    if (-not (Test-Path $prog)) { return 'progress log MISSING at ' + $tag }
    $dst = Join-Path $outDir ('progress_' + $tag + '.log')
    Copy-Item -LiteralPath $prog -Destination $dst -Force
    return ('progress_' + $tag + '.log  ' + (Get-Item -LiteralPath $dst).Length + ' bytes')
}

function Get-ServiceState {
    $o = & sc.exe query yghvpa 2>&1 | Out-String
    if ($o -match 'STATE\s*:\s*(\d+)\s+([A-Z_]+)') { return ($Matches[1] + ' ' + $Matches[2]) }
    return 'unknown'
}

function Get-DumpFingerprint {
    $parts = @()
    $md = 'C:\Windows\Minidump'
    if (Test-Path $md) {
        $newest = Get-ChildItem -LiteralPath $md -Filter *.dmp -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($newest) { $parts += ('minidump=' + $newest.Name + '@' + $newest.LastWriteTime.ToString('HH:mm:ss')) }
        else { $parts += 'minidump=(none)' }
    } else { $parts += 'minidump=(no dir)' }
    $mem = 'C:\Windows\MEMORY.DMP'
    if (Test-Path $mem) {
        $mi = Get-Item -LiteralPath $mem
        $parts += ('memory.dmp=' + $mi.Length + '@' + $mi.LastWriteTime.ToString('HH:mm:ss'))
    } else { $parts += 'memory.dmp=(none)' }
    return ($parts -join ' ')
}

function Add-Journey([string]$line) {
    if (-not $script:JourneyPath) { return }
    Out-File -LiteralPath $script:JourneyPath -Append -Encoding utf8 -InputObject ((Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + '  ' + $line)
}
function Invoke-Step([string]$name, [string]$script, [string[]]$scriptArgs) {
    $log = Join-Path $outDir ($name + '.log')
    New-Item -ItemType File -Path $log -Force | Out-Null
    Write-Host ''
    Write-Host ('=== ' + $name + '  (' + (Split-Path -Leaf $script) + ')')
    # written BEFORE the step runs: if the machine goes down inside this step, this
    # line is the only thing on disk that says which step that was.
    Add-Journey ('START ' + $name + '  service=' + (Get-ServiceState) + '  ' + (Get-DumpFingerprint))
    $ok = $true
    try {
        & $script @scriptArgs *>&1 | ForEach-Object {
            $line = [string]$_
            Out-File -LiteralPath $log -Append -Encoding utf8 -InputObject $line
            Write-Host $line
        }
    } catch {
        $ok = $false
        $msg = 'STEP FAILED: ' + $_.Exception.Message
        Out-File -LiteralPath $log -Append -Encoding utf8 -InputObject $msg
        Write-Host $msg
    }
    $state = Get-ServiceState
    Write-Host ('    service after step: ' + $state)
    Out-File -LiteralPath $log -Append -Encoding utf8 -InputObject ('service after step: ' + $state)
    Add-Journey ('END   ' + $name + '  ok=' + $ok + '  service=' + $state + '  ' + (Get-DumpFingerprint))
    return [pscustomobject]@{ Name = $name; Ok = $ok; Log = $log; State = $state }
}

# ---------------------------------------------------------------- preflight
$state = Get-ServiceState
$dev   = Get-Device $prog

Write-Host ('evidence dir : ' + $outDir)
Write-Host ('service      : yghvpa ' + $state)
Write-Host ('bin          : ' + (Get-FileLine $bin))
Write-Host ('deployed     : ' + $target + ' ' + (Get-FileLine $target))
Write-Host ('progress log : ' + $prog)
Write-Host ('device       : ' + $(if ($dev) { '\\.\' + $dev } else { '(no link name found)' }))

if ($NoStart) {
    Write-Host ''
    Write-Host 'PLAN (-NoStart, nothing below was run):'
    Write-Host '  1. view    yghv_hide_check.ps1 -Stage both     271-274 mechanism premise, from the guest'
    Write-Host '  2. inject  yghv_probe9645.ps1                  write / ctx / hijack / early'
    Write-Host '  3. exec    yghv_probe_exec.ps1                  op3 thread + op4 APC: did the bytes RUN'
    Write-Host '  4. membp   yghv_probe_membp.ps1                NPF then INT3 -- the leg that has rebooted'
    Write-Host ('  files would land in ' + $outDir)
    Write-Host ('  selected: ' + $Only)
    exit 0
}

if ($state -notmatch 'RUNNING') {
    throw ('yghvpa is ' + $state + ' -- this script never starts it. Start it under operator consent, then run again.')
}
if (-not $dev) { throw ('service is Running but no link name in ' + $prog) }

New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$script:JourneyPath = Join-Path $outDir 'journey.txt'
Out-File -LiteralPath $script:JourneyPath -Encoding utf8 -InputObject ('RUN ' + $stamp + ' service=' + $state + ' selected=' + $Only)

$env:YGHV_DEVICE_PATH = '\\.\' + $dev
$env:YGHV_DEV_SUFFIX  = ($dev -replace '^YuanGuardHV_', '')
Write-Host ('env          : YGHV_DEVICE_PATH=' + $env:YGHV_DEVICE_PATH + '  YGHV_DEV_SUFFIX=' + $env:YGHV_DEV_SUFFIX)

$before = Save-Progress 'before'
Write-Host ('saved        : ' + $before)

$wanted = @($Only.Split(',') | ForEach-Object { $_.Trim().ToLowerInvariant() } | Where-Object { $_ })
$results = @()

# ---------------------------------------------------------------- step 1: view
if ($wanted -contains 'view') {
    # 9.727: THE ARGUMENT IS POSITIONAL ON PURPOSE, and this comment spells the
    # bad shape with a placeholder so the checker below can keep scanning this
    # file for it. The old call splatted an array whose first element was the
    # string '-Stage', and AN ARRAY SPLAT PASSES POSITIONAL ARGUMENTS ONLY --
    # PowerShell does not re-read a dash inside an array element as a parameter
    # name. Measured on a real run: the child saw its Stage parameter equal to
    # the literal '-Stage' and 'both' sitting in $args, so every stage guard in
    # that script was false, all three stages were skipped, and the step still
    # exited 0 with a single 'final:' line in its log. An entire evidence leg
    # reported success having measured nothing, and the journey's 'ok=True'
    # made it look healthy. Stage is that script's FIRST parameter, so the value
    # alone binds it. Named splatting needs a hashtable, never an array.
    $results += Invoke-Step 'view' (Join-Path $here 'yghv_hide_check.ps1') @('both')
    Write-Host ('    ' + (Save-Progress 'after_view'))
}

# ---------------------------------------------------------------- step 2: inject
if ($wanted -contains 'inject') {
    $results += Invoke-Step 'inject' (Join-Path $here 'yghv_probe9645.ps1') @()
    Write-Host ('    ' + (Save-Progress 'after_inject'))
}

# --------------------------------------------------------------- step 3: exec
# 9.726: op3/op4 execution proof. It sits AFTER inject (which reads what the
# driver wrote) and BEFORE membp, because membp is the leg that has rebooted
# four times -- everything that can be read gets read first. ISSUES P1-5 kept
# "no evidence the code ever executed" open for two years of records; this is
# the reading that closes it, and it belongs on the same loaded image as the
# mem-bp verdict or the two prove different things.
if ($wanted -contains 'exec') {
    $results += Invoke-Step 'exec' (Join-Path $here 'yghv_probe_exec.ps1') @()
    Write-Host ('    ' + (Save-Progress 'after_exec'))
}

# ---------------------------------------------------------------- step 4: membp
if ($wanted -contains 'membp') {
    $results += Invoke-Step 'membp' (Join-Path $here 'yghv_probe_membp.ps1') @()
    Write-Host ('    ' + (Save-Progress 'after_membp'))
}

# ---------------------------------------------------------------- summary
$sum = Join-Path $outDir 'SUMMARY.md'
$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('# Evidence run ' + $stamp)
$lines.Add('')
$lines.Add('| what | value |')
$lines.Add('|---|---|')
$lines.Add('| service | ' + $state + ' |')
$lines.Add('| device | \\.\' + $dev + ' |')
$lines.Add('| bin | ' + (Get-FileLine $bin) + ' |')
$lines.Add('| deployed | ' + (Get-FileLine $target) + ' |')
$lines.Add('')
$lines.Add('| step | log | service after | PASS | FAIL |')
$lines.Add('|---|---|---|---|---|')
foreach ($r in $results) {
    $body = @(Get-Content -LiteralPath $r.Log -ErrorAction SilentlyContinue)
    # 9.727: '-match' is CASE-INSENSITIVE by default, so 'fail=0' counted as a
    # FAILURE. The view log's own status line ("... fail=0") therefore made the
    # summary claim 1 FAIL for a step that had failed nothing. Count the verdict
    # tokens this tree actually prints -- '[FAIL]', or a FAIL verdict word in
    # caps -- with -cmatch, and keep the reading honest in both directions.
    $p = @($body | Where-Object { $_ -cmatch '\[PASS\]|\bPASS\b' }).Count
    $f = @($body | Where-Object { $_ -cmatch '\[FAIL\]|\bFAIL\b' }).Count
    $lines.Add('| ' + $r.Name + ' | ' + (Split-Path -Leaf $r.Log) + ' | ' + $r.State + ' | ' + $p + ' | ' + $f + ' |')
}
$lines.Add('')
$lines.Add('## Verdict lines')
$lines.Add('')
foreach ($r in $results) {
    $lines.Add('### ' + $r.Name)
    $lines.Add('')
    $body = @(Get-Content -LiteralPath $r.Log -ErrorAction SilentlyContinue)
    $hit = @($body | Where-Object { $_ -match 'VERDICT|^\[(npf|int3|write|ctx|hijack|early)\]|^(stage|S[0-9])|PASS|FAIL|MISS|DECOY' })
    if ($hit.Count -eq 0) { $lines.Add('(no verdict-shaped line in the log -- read the file)') }
    foreach ($h in $hit) { $lines.Add($h.Trim()) }
    $lines.Add('')
}
$lines.Add('## Journey (written before each step, so a crash leaves the name behind)')
$lines.Add('')
$lines.Add('```')
foreach ($jl in @(Get-Content -LiteralPath $script:JourneyPath -ErrorAction SilentlyContinue)) { $lines.Add($jl) }
$lines.Add('```')
$lines.Add('')
$lines.Add('- a PASS in a probe log proves that probe ran that far; it does not prove the next boot survives.')
$lines.Add('- the mem-bp INT3 leg only counts when the shadow leaf flips: hits without flips is the 9.373 shape.')
$lines.Add('- the view leg proves the mechanism, not the product: 271 as a user-visible hide was disproved in 9.668.')
Set-Content -LiteralPath $sum -Value $lines -Encoding utf8

Write-Host ''
Write-Host ('summary      : ' + $sum)
Write-Host ('journey      : ' + $script:JourneyPath + '  (powershell -File yghv_evidence.ps1 -Report ' + $outDir + ' after a crash)')
foreach ($r in $results) { Write-Host ('  ' + $r.Name.PadRight(8) + ' ' + $r.Log) }
Write-Host ('progress     : ' + (Save-Progress 'after_all'))

$bad = @($results | Where-Object { -not $_.Ok -or $_.State -notmatch 'RUNNING' })
if ($bad.Count -gt 0) {
    Write-Host ('INCOMPLETE: ' + $bad.Count + ' step(s) did not finish on a running service -- see the logs above.')
    exit 1
}
Write-Host 'ALL STEPS RAN'
exit 0