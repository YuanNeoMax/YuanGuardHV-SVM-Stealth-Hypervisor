# build_default_check.ps1 -- U-01 (U01-d)
#
# WHY THIS EXISTS
#
# The image this tree ships is 206 + 206B coexist + GNPT. Until U-01 those three
# values lived ONLY in the environment of whoever typed the build command, and an
# unset variable did not fail anything: the build compiled a different image (step 0,
# no 206 entry vehicle, no GNPT) and still printed Build SUCCESS. The only trace was
# a hash nobody compared. A default that must be remembered is not a default, and a
# legacy target that builds silently is worse than one that refuses out loud.
#
# So U-01 moved the shipped configuration into build.bat itself, and isolated every
# other step as a LEGACY experiment that must be asked for by name. Both halves are
# only worth something if they are enforced, which is what this checker is for: a
# default nothing asserts is a comment, and an opt-in that can skip the other gates
# is a back door with a friendly name.
#
# WHAT IT CHECKS (read-only: no compiler, no linker, no driver, no machine state)
#
#   A. defaults      206 / 206B_COEXIST=1 / 206B_GNPT=1 are filled in when UNSET,
#                    the fill happens BEFORE CFLAGS is assembled (a default applied
#                    after the flag list is a default that never reaches a compiler),
#                    and the log prints which of the two happened for each flag.
#   B. fail-closed   a non-206 step is REFUSED before tests\run_source_checks.ps1
#                    runs, with an [ERROR] explanation that names
#                    YGHV_LEGACY_OPT_IN and an exit /b 1 -- not the old silent walk
#                    into a link that dies with 62 unresolved yghv_hv_* symbols.
#                    The refusal must sit AFTER the 206 test (or a default build
#                    would be refused too) and BEFORE the source gate.
#   C. no bypass     the fault-injection STEP and COEXIST gates must still be
#                    reached after the preflight: every jump the preflight performs
#                    lands BEFORE the FI block, the FI block does not mention
#                    YGHV_LEGACY_OPT_IN at all, and each FI gate still exits /b 1.
#                    Without this, opting into legacy would quietly opt out of FI.
#   D. audit         every conditional-compilation point under hv/ (a line starting
#                    with #if / #ifdef / #ifndef / #elif that mentions
#                    YGHV_BAREMETAL_STEP or YGHV_206B) is named in the U-01 audit
#                    table as basename:line, and no table row leads with a
#                    basename:line that is not one of those points. A table can only
#                    be trusted while it is known to be COMPLETE, and a conditional
#                    point nobody wrote down is the one that grows a 207 branch six
#                    months from now.
#
# SELF-TEST (-SelfTest): builds a throwaway tree from the REAL files, requires the
# unmutated copy to PASS (a checker that fails on valid input proves nothing), then
# plants three defects one at a time -- a deleted default line, a deleted refusal
# exit, a deleted audit row -- and requires each to be caught FOR ITS OWN REASON.
#
# ASCII ONLY, like every other checker in this tree: powershell.exe decodes a
# BOM-less non-ASCII script in the ANSI codepage and then reports a parser error
# hundreds of lines away from the real cause.
param(
    [switch] $SelfTest,
    [string] $BatPath,
    [string] $AuditPath,
    [string] $RunnerPath,
    [string] $HvRoot
)

$ErrorActionPreference = 'Stop'

$testsRoot = $PSScriptRoot
$hvDir = Split-Path -Parent $testsRoot
$repoRoot = Split-Path -Parent $hvDir
if (-not $BatPath) { $BatPath = Join-Path $hvDir 'build.bat' }
if (-not $HvRoot) { $HvRoot = Join-Path $hvDir 'hv' }
if (-not $RunnerPath) { $RunnerPath = Join-Path $testsRoot 'run_source_checks.ps1' }
if (-not $AuditPath) { $AuditPath = Join-Path $repoRoot 'plans/architecture-improvement/reports/U-01-conditionals-audit.md' }

$q = [string][char]34
$dq = [string][char]34 + [string][char]34
$exitRx = '^\s*exit\s+/b\s+1\s*$'
$condRx = '^\s*#\s*(if|ifdef|ifndef|elif)\b'
$macroRx = 'YGHV_BAREMETAL_STEP|YGHV_206B'
# basename:line. The look-behind lets a path prefix through (hv/main.c:32) and the
# look-ahead refuses a range tail (main.c:3240 must not be read as main.c:32).
$tokenRx = '(?<![A-Za-z0-9_.])([A-Za-z0-9_]+\.(?:c|cpp|h|hpp)):([0-9]+)(?![0-9])'

# ---------------------------------------------------------------------------
# the conditional-compilation points, enumerated from the tree itself
# ---------------------------------------------------------------------------
function Get-ConditionPoints {
    param([string] $Root)
    $out = New-Object 'System.Collections.Generic.List[object]'
    if (-not (Test-Path -LiteralPath $Root)) { return $out }
    $files = @(Get-ChildItem -LiteralPath $Root -Recurse -File -ErrorAction SilentlyContinue |
               Where-Object { $_.Extension -in '.c', '.cpp', '.h', '.hpp' })
    foreach ($f in $files) {
        $lines = [IO.File]::ReadAllLines($f.FullName)
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            if ($line -notmatch $condRx) { continue }
            if ($line -notmatch $macroRx) { continue }
            $rel = $f.FullName.Substring($Root.Length).TrimStart([char]92, [char]47)
            $out.Add([pscustomobject]@{
                File = $f.Name
                Line = $i + 1
                Rel  = $rel.Replace([char]92, [char]47)
                Text = $line.Trim()
            })
        }
    }
    return $out
}

function Find-Line {
    param([string[]] $Lines, [string] $Needle, [int] $From = 0)
    for ($i = $From; $i -lt $Lines.Count; $i++) {
        if ($Lines[$i].Contains($Needle)) { return $i }
    }
    return -1
}

function Find-Label {
    param([string[]] $Lines, [string] $Label)
    for ($i = 0; $i -lt $Lines.Count; $i++) {
        if ($Lines[$i].Trim() -eq $Label) { return $i }
    }
    return -1
}

# ---------------------------------------------------------------------------
# D. the audit table, checked against the enumerated points
# ---------------------------------------------------------------------------
function Test-AuditTable {
    param([object[]] $Points, [string] $AuditText)

    $findings = New-Object 'System.Collections.Generic.List[string]'
    $known = @{}
    foreach ($p in $Points) {
        if (-not $known.ContainsKey($p.File)) { $known[$p.File] = @{} }
        $known[$p.File][$p.Line] = $true
    }

    $covered = @{}
    $rows = 0
    $stale = New-Object 'System.Collections.Generic.List[string]'
    foreach ($line in ($AuditText -split '\r?\n')) {
        if ($line -notmatch '^\s*\|') { continue }
        $rows++
        foreach ($m in [regex]::Matches($line, $tokenRx)) {
            $covered[$m.Groups[1].Value + ':' + $m.Groups[2].Value] = $true
        }
        # The FIRST basename:line in the row is what the row is ABOUT. Later columns
        # legitimately cite neighbouring lines (the line above a conditional is its
        # context), so only the first token is held to "must be a real conditional
        # point". Matching the first TOKEN rather than the first CELL keeps the rule
        # independent of whether the table leads with an index column - the audit
        # table in this tree does, and a rule that assumed otherwise would have been
        # silently blind to every row in it.
        $first = [regex]::Match($line, $tokenRx)
        if (-not $first.Success) { continue }
        $name = $first.Groups[1].Value
        $num = [int]$first.Groups[2].Value
        if (-not ($known.ContainsKey($name) -and $known[$name].ContainsKey($num))) {
            $stale.Add($name + ':' + [string]$num)
        }
    }

    if ($rows -eq 0) {
        $findings.Add('the audit table has no table rows at all, so it covers nothing')
    }
    foreach ($p in $Points) {
        $k = $p.File + ':' + [string]$p.Line
        if (-not $covered.ContainsKey($k)) {
            $findings.Add(('the audit table has no row naming {0} ({1})' -f $k, $p.Text))
        }
    }
    foreach ($s in $stale) {
        $findings.Add(('the audit table leads a row with {0}, which is not a conditional point in the tree - a stale or mistyped row' -f $s))
    }
    return [pscustomobject]@{ Findings = @($findings); Rows = $rows; Stale = @($stale).Count }
}

# ---------------------------------------------------------------------------
# A + B + C + D over the four texts this gate reads
# ---------------------------------------------------------------------------
function Get-ContractResult {
    param(
        [string] $BatText,
        [string] $AuditText,
        [string] $RegText,
        [object[]] $Points
    )

    $findings = New-Object 'System.Collections.Generic.List[string]'
    $passes = New-Object 'System.Collections.Generic.List[string]'
    $b = @($BatText -split '\r?\n')

    # ---------------------------------------------------------------- A. defaults
    $defaults = @(
        @{ Var = 'YGHV_BAREMETAL_STEP'; Value = '206' },
        @{ Var = 'YGHV_206B_COEXIST';   Value = '1'   },
        @{ Var = 'YGHV_206B_GNPT';      Value = '1'   }
    )
    $defaultLines = New-Object 'System.Collections.Generic.List[int]'
    foreach ($d in $defaults) {
        $unsetTest = '%' + $d.Var + '%' + $q + '==' + $dq
        $assign = $q + $d.Var + '=' + $d.Value + $q
        $found = -1
        for ($i = 0; $i -lt $b.Count; $i++) {
            if ($b[$i].Contains($unsetTest) -and $b[$i].Contains($assign)) { $found = $i; break }
        }
        if ($found -lt 0) {
            $findings.Add(('the default for {0} is not filled in: no line both tests {1} for empty and sets it to {2}' -f $d.Var, $d.Var, $d.Value))
        }
        else { $defaultLines.Add($found) }
    }

    $cflagsLine = -1
    $cflagsAnchor = 'set ' + $q + 'CFLAGS='
    for ($i = 0; $i -lt $b.Count; $i++) {
        if ($b[$i].TrimStart().StartsWith($cflagsAnchor)) { $cflagsLine = $i; break }
    }
    if ($cflagsLine -lt 0) {
        $findings.Add('build.bat has no CFLAGS assembly line, so this gate cannot tell whether the defaults reach the compiler')
    }
    foreach ($dl in $defaultLines) {
        if ($cflagsLine -ge 0 -and $dl -ge $cflagsLine) {
            $findings.Add(('the default assignment at build.bat:{0} runs AFTER CFLAGS is assembled at build.bat:{1} - the flag would never reach the compiler' -f ($dl + 1), ($cflagsLine + 1)))
        }
    }
    $cfgEcho = -1
    for ($i = 0; $i -lt $b.Count; $i++) {
        if ($b[$i].TrimStart().StartsWith('echo [YuanGuardHV] config:')) { $cfgEcho = $i; break }
    }
    if ($cfgEcho -lt 0) {
        $findings.Add('build.bat no longer prints a config: line, so a defaulted flag cannot be told apart from an inherited one in the log')
    }

    # ------------------------------------------------------------ B. fail-closed
    $runnerLine = -1
    for ($i = 0; $i -lt $b.Count; $i++) {
        if ($b[$i].Contains('run_source_checks.ps1') -and $b[$i].Contains(' -File ')) { $runnerLine = $i; break }
    }
    if ($runnerLine -lt 0) {
        $findings.Add('build.bat no longer invokes tests\run_source_checks.ps1, so the ordering this gate asserts has no anchor')
    }

    $guardLine = -1
    $stepIs206 = '%YGHV_BAREMETAL_STEP%' + $q + '==' + $q + '206' + $q
    for ($i = 0; $i -lt $b.Count; $i++) {
        if ($b[$i].Contains($stepIs206) -and $b[$i].Contains('goto')) { $guardLine = $i; break }
    }
    if ($guardLine -lt 0) {
        $findings.Add('no line compares YGHV_BAREMETAL_STEP with 206 and jumps on equality - the 206 fast path is gone or the variable was renamed')
    }

    $exitBefore = -1
    if ($runnerLine -ge 0) {
        for ($i = 0; $i -lt $runnerLine; $i++) {
            if ($b[$i] -match $exitRx) { $exitBefore = $i }
        }
    }
    if ($runnerLine -ge 0 -and $exitBefore -lt 0) {
        $findings.Add('nothing refuses a non-206 build before tests\run_source_checks.ps1 runs: a legacy step would walk into the source gate and then the link, which is the six-minute failure this preflight replaced')
    }
    if ($exitBefore -ge 0) {
        if ($guardLine -ge 0 -and $exitBefore -lt $guardLine) {
            $findings.Add(('the refusal at build.bat:{0} comes before the 206 test at build.bat:{1}, so a default build would be refused as well' -f ($exitBefore + 1), ($guardLine + 1)))
        }
        $hasErrorEcho = $false
        for ($k = [Math]::Max(0, $exitBefore - 12); $k -lt $exitBefore; $k++) {
            if ($b[$k] -match '^\s*echo\s+\[ERROR\]') { $hasErrorEcho = $true }
        }
        if (-not $hasErrorEcho) {
            $findings.Add(('the refusal at build.bat:{0} prints no [ERROR] line, so a stopped build reads as a crash instead of a decision' -f ($exitBefore + 1)))
        }
        $hint = -1
        for ($k = 0; $k -le $exitBefore; $k++) {
            if ($b[$k].Contains('YGHV_LEGACY_OPT_IN') -and $b[$k] -match '^\s*echo\s') { $hint = $k; break }
        }
        if ($hint -lt 0) {
            $findings.Add('the refusal never names YGHV_LEGACY_OPT_IN, so the legacy target is not reachable by instruction - it is simply gone')
        }
    }

    # The legacy path must remain a path: the preflight has to offer at least a
    # 206 pass-through and a legacy acceptance, and no path it enters may exit
    # before the gates and the compiler.
    $targets = New-Object 'System.Collections.Generic.List[object]'
    if ($runnerLine -ge 0) {
        for ($i = 0; $i -lt $runnerLine; $i++) {
            $m = [regex]::Match($b[$i], 'goto\s+:([A-Za-z0-9_]+)')
            if (-not $m.Success) { continue }
            $label = ':' + $m.Groups[1].Value
            $at = Find-Label $b $label
            if ($at -lt 0) {
                $findings.Add(('build.bat jumps to {0} from line {1} and no such label exists' -f $label, ($i + 1)))
                continue
            }
            $dup = $false
            foreach ($t in $targets) { if ($t.Label -eq $label) { $dup = $true } }
            if (-not $dup) { $targets.Add([pscustomobject]@{ Label = $label; At = $at; From = $i }) }
        }
    }
    if ($runnerLine -ge 0 -and $targets.Count -lt 2) {
        $findings.Add(('the preflight offers {0} jump target(s); a 206 pass-through and a legacy acceptance are both required' -f $targets.Count))
    }
    if ($runnerLine -ge 0) {
        foreach ($t in $targets) {
            for ($k = $t.At + 1; $k -lt $runnerLine; $k++) {
                if ($b[$k] -match $exitRx) {
                    $findings.Add(('the path entered at {0} (line {1}) exits at build.bat:{2}, before the gates and the compiler - that path cannot build anything' -f $t.Label, ($t.At + 1), ($k + 1)))
                    break
                }
            }
        }
    }

    # ------------------------------------- C. the preflight must not bypass FI
    $fiStart = Find-Line $b ('set ' + $q + 'YGHV_FI_DEFS=')
    $fiEnd = Find-Label $b ':fi_defs_done'
    $fiStep = -1
    $fiCoexist = -1
    $stepNot = 'if not ' + $q + '%YGHV_BAREMETAL_STEP%' + $q + '==' + $q + '206' + $q
    $coexNot = 'if not ' + $q + '%YGHV_206B_COEXIST%' + $q + '==' + $q + '1' + $q
    for ($i = 0; $i -lt $b.Count; $i++) {
        if ($fiStep -lt 0 -and $b[$i].Contains($stepNot)) { $fiStep = $i }
        if ($fiCoexist -lt 0 -and $b[$i].Contains($coexNot)) { $fiCoexist = $i }
    }
    $gates = @(
        @{ Name = 'BAREMETAL_STEP'; At = $fiStep },
        @{ Name = '206B_COEXIST';   At = $fiCoexist }
    )
    foreach ($g in $gates) {
        if ($g.At -lt 0) {
            $findings.Add(('the fault-injection {0} gate is gone: an FI build could be produced on a configuration whose hooks are compiled out' -f $g.Name))
            continue
        }
        if ($fiStart -lt 0 -or $fiEnd -lt 0 -or $g.At -lt $fiStart -or $g.At -gt $fiEnd) {
            $findings.Add(('the fault-injection {0} gate at build.bat:{1} is outside the FI block, so it is no longer the FI gate' -f $g.Name, ($g.At + 1)))
        }
        $refused = $false
        for ($k = $g.At + 1; $k -le [Math]::Min($b.Count - 1, $g.At + 4); $k++) {
            if ($b[$k] -match $exitRx) { $refused = $true; break }
        }
        if (-not $refused) {
            $findings.Add(('the fault-injection {0} gate at build.bat:{1} no longer exits with /b 1, so it reports and continues' -f $g.Name, ($g.At + 1)))
        }
    }
    if ($fiStart -ge 0) {
        foreach ($t in $targets) {
            if ($t.At -ge $fiStart) {
                $findings.Add(('the preflight jumps to {0} (line {1}), which is at or past the fault-injection block at build.bat:{2} - the legacy opt-in would skip the FI gates' -f $t.Label, ($t.At + 1), ($fiStart + 1)))
            }
        }
    }
    if ($fiStart -ge 0 -and $fiEnd -ge 0) {
        for ($i = $fiStart; $i -le $fiEnd; $i++) {
            if ($b[$i].Contains('YGHV_LEGACY_OPT_IN')) {
                $findings.Add(('the fault-injection block at build.bat:{0} mentions YGHV_LEGACY_OPT_IN: the opt-in must not be able to switch the FI gates off' -f ($i + 1)))
                break
            }
        }
    }

    # ------------------------------------------------------------- D. audit table
    $auditRows = 0
    if ($Points.Count -eq 0) {
        $findings.Add('the conditional-point scan found nothing under hv/ - the walker is stale, not the tree')
    }
    else {
        $audit = Test-AuditTable -Points $Points -AuditText $AuditText
        $auditRows = $audit.Rows
        foreach ($f in $audit.Findings) { $findings.Add($f) }
    }

    # ---------------------------------------------------- the gate is registered
    $regLines = @($RegText -split '\r?\n')
    $arrStart = Find-Line $regLines '$scripts = @('
    $arrEnd = -1
    if ($arrStart -ge 0) {
        for ($i = $arrStart + 1; $i -lt $regLines.Count; $i++) {
            if ($regLines[$i].Trim() -eq ')') { $arrEnd = $i; break }
        }
    }
    $regAt = Find-Line $regLines 'build_default_check.ps1'
    if ($arrStart -lt 0) {
        $findings.Add('run_source_checks.ps1 no longer carries a script list, so registration cannot be verified')
    }
    elseif ($regAt -lt 0 -or $arrEnd -lt 0 -or $regAt -lt $arrStart -or $regAt -gt $arrEnd) {
        $findings.Add('build_default_check.ps1 is not registered inside the script list of run_source_checks.ps1, so this gate never runs where it matters')
    }

    if ($findings.Count -eq 0) {
        $firstDefault = 0
        if ($defaultLines.Count -gt 0) { $firstDefault = ($defaultLines | Sort-Object | Select-Object -First 1) }
        $passes.Add(('[PASS] build default: 206 / 206B_COEXIST=1 / 206B_GNPT=1 are filled in when unset, before CFLAGS is assembled (build.bat:{0})' -f ($firstDefault + 1)))
        $passes.Add(('[PASS] build default: a non-206 step is refused at build.bat:{0}, before tests\run_source_checks.ps1, with a YGHV_LEGACY_OPT_IN hint' -f ($exitBefore + 1)))
        $passes.Add(('[PASS] build default: the fault-injection gates are still reached (build.bat:{0}, {1}) and the legacy opt-in cannot switch them off' -f ($fiStep + 1), ($fiCoexist + 1)))
        $passes.Add(('[PASS] build default: the audit table covers all {0} conditional point(s) under hv/ and leads no row with a point that does not exist ({1} table row(s))' -f $Points.Count, $auditRows))
    }
    return [pscustomobject]@{ Findings = @($findings); Passes = @($passes) }
}
# ---------------------------------------------------------------------------
# THE REAL TREE. Runs FIRST, so a mutated tree stops the gate here instead of
# being reported by the self-test block below as "the control was rejected".
# ---------------------------------------------------------------------------
$realPasses = 0
if (-not $SelfTest) {
    # the real tree
    # ---------------------------------------------------------------------------
    $missing = New-Object 'System.Collections.Generic.List[string]'
    foreach ($pair in @(@{ Path = $BatPath; What = 'build.bat' }, @{ Path = $RunnerPath; What = 'run_source_checks.ps1' })) {
        if (-not (Test-Path -LiteralPath $pair.Path)) { $missing.Add(('{0} is missing at {1}' -f $pair.What, $pair.Path)) }
    }
    if (-not (Test-Path -LiteralPath $AuditPath)) {
        $missing.Add(('the U-01 audit table is missing at {0} - conditional points cannot be covered by a document that does not exist' -f $AuditPath))
    }
    if ($missing.Count -gt 0) {
        foreach ($m in $missing) { Write-Host ('[FAIL] build default: ' + $m) }
        exit 1
    }
    
    # The instrument checks itself first: zero conditional points has two causes and
    # they are not the same finding - the tree really has none, or the matcher rotted
    # and is now silent about everything. A pattern that cannot match its own example
    # makes every coverage result below vacuous.
    $probeCond = '#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)'
    $probePlain = 'int YGHV_BAREMETAL_STEP_note = 0;'
    if (($probeCond -notmatch $condRx) -or ($probeCond -notmatch $macroRx) -or ($probePlain -match $condRx)) {
        Write-Host '[FAIL] build default: the conditional-point matcher no longer discriminates, so every coverage result would be vacuous'
        exit 1
    }
    $probeTok = 'see hv/main.c:32 and mem_bp.c:51 for context'
    $probeNo = 'see main.c and the number 32'
    $probeHits = @([regex]::Matches($probeTok, $tokenRx))
    $probeMiss = @([regex]::Matches($probeNo, $tokenRx))
    if ($probeHits.Count -ne 2 -or $probeHits[0].Groups[1].Value -ne 'main.c' -or $probeHits[0].Groups[2].Value -ne '32' -or $probeHits[1].Groups[2].Value -ne '51' -or $probeMiss.Count -ne 0) {
        Write-Host '[FAIL] build default: the basename:line matcher no longer matches exactly its own example, so the audit coverage would be vacuous'
        exit 1
    }
    
    $batText = [IO.File]::ReadAllText($BatPath)
    $auditText = [IO.File]::ReadAllText($AuditPath)
    $regText = [IO.File]::ReadAllText($RunnerPath)
    $points = @(Get-ConditionPoints $HvRoot)
    
    $result = Get-ContractResult -BatText $batText -AuditText $auditText -RegText $regText -Points $points
    if ($result.Findings.Count -gt 0) {
        foreach ($f in $result.Findings) { Write-Host ('[FAIL] build default: ' + $f) }
        Write-Host ('[FAIL] build default: {0} finding(s) over {1} conditional point(s)' -f $result.Findings.Count, $points.Count)
        exit 1
    }
    foreach ($p in $result.Passes) { Write-Host $p }
    $realPasses = $result.Passes.Count
}

# ---------------------------------------------------------------------------
# SELF-TEST: three planted defects, each required to be caught for its own reason
#
# RUN ON EVERY INVOCATION, not only under -SelfTest. A gate whose self-test only
# runs when someone remembers a switch is a gate whose proof of being able to fail
# has expired without anybody noticing - the same shape as a checker that reports
# has expired without anybody noticing. -SelfTest still runs this block, but skips
# the real-tree pass above - which is what lets an external mutation matrix aim
# defects at the contract without the unmutated control check firing first.
# ---------------------------------------------------------------------------
$bad = 0
$cases = 0
$work = $null
$stPass = 0   # self-test [PASS] lines emitted; feeds the canonical tally below
$nl = [string][char]10
try {
    if (-not (Test-Path -LiteralPath $BatPath)) { throw ('no build.bat at ' + $BatPath) }
    if (-not (Test-Path -LiteralPath $AuditPath)) { throw ('no audit table at ' + $AuditPath) }
    if (-not (Test-Path -LiteralPath $RunnerPath)) { throw ('no runner at ' + $RunnerPath) }
    $baseBat = [IO.File]::ReadAllText($BatPath)
    $baseAudit = [IO.File]::ReadAllText($AuditPath)
    $baseReg = [IO.File]::ReadAllText($RunnerPath)

    # A faithful fixture tree: exactly the files that really carry a conditional
    # point, at their real relative paths. Copying all of hv/ would work and prove
    # nothing extra, while making this the slowest gate in the suite.
    $realPoints = @(Get-ConditionPoints $HvRoot)
    if ($realPoints.Count -eq 0) { throw 'the real tree yields no conditional point, nothing to mutate' }
    $work = Join-Path ([IO.Path]::GetTempPath()) ('yghv_builddef_' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    $fixHv = Join-Path $work 'hv'
    $rels = @($realPoints | ForEach-Object { $_.Rel } | Sort-Object -Unique)
    foreach ($rel in $rels) {
        $src = Join-Path $HvRoot ($rel.Replace([char]47, [char]92))
        $dst = Join-Path $fixHv ($rel.Replace([char]47, [char]92))
        $dstDir = Split-Path -Parent $dst
        if (-not (Test-Path -LiteralPath $dstDir)) { New-Item -ItemType Directory -Path $dstDir -Force | Out-Null }
        Copy-Item -LiteralPath $src -Destination $dst -Force
    }
    $fixPoints = @(Get-ConditionPoints $fixHv)
    if ($fixPoints.Count -ne $realPoints.Count) {
        throw ('the fixture tree yields {0} conditional point(s) and the real tree {1} - the copy is not faithful' -f $fixPoints.Count, $realPoints.Count)
    }

    $batLines = @($baseBat -split '\r?\n')
    $auditLines = @($baseAudit -split '\r?\n')

    # plant 1: delete the GNPT default assignment
    $needle1 = '%YGHV_206B_GNPT%' + $q + '==' + $dq
    $plant1 = New-Object 'System.Collections.Generic.List[string]'
    $planted1 = 0
    foreach ($l in $batLines) {
        if ($l.Contains($needle1)) { $planted1++; continue }
        $plant1.Add($l)
    }
    if ($planted1 -ne 1) { throw ('expected exactly one GNPT default line to delete, found {0}' -f $planted1) }

    # plant 2: delete the exit that follows the Build refused message, so the
    # refusal prints its explanation and then walks on into the gates and the
    # link - which is the behaviour the preflight exists to end.
    $anchor2 = -1
    for ($i = 0; $i -lt $batLines.Count; $i++) {
        if ($batLines[$i].Contains('[ERROR] Build refused')) { $anchor2 = $i }
    }
    if ($anchor2 -lt 0) { throw 'cannot find the Build refused message, cannot plant a missing refusal' }
    $exitAt = -1
    for ($k = $anchor2 + 1; $k -lt $batLines.Count; $k++) {
        if ($batLines[$k] -match $exitRx) { $exitAt = $k; break }
        if ($batLines[$k].Trim() -ne '' -and $batLines[$k] -notmatch '^\s*echo\s') { break }
    }
    if ($exitAt -lt 0) { throw 'cannot find the exit /b 1 that refuses a legacy build' }
    $plant2 = New-Object 'System.Collections.Generic.List[string]'
    for ($i = 0; $i -lt $batLines.Count; $i++) { if ($i -ne $exitAt) { $plant2.Add($batLines[$i]) } }

    # plant 3: remove EVERY audit row that names one conditional point.
    #
    # Deleting a single row is not a planting here: this audit table names each point
    # TWICE (the main table and a per-class summary table), so removing one reference
    # leaves the point covered and the mutation sleeps. Measured on the first draft -
    # it reported "planted defect was NOT caught", and it was right. A mutation has to
    # make the document actually incomplete, so drop every row that carries the token.
    $dropped = $realPoints[0].File + ':' + [string]$realPoints[0].Line
    $plant3 = New-Object 'System.Collections.Generic.List[string]'
    $droppedRows = 0
    foreach ($l in $auditLines) {
        $isTableRow = ($l -match '^\s*\|')
        if ($isTableRow) {
            $names = $false
            foreach ($m in [regex]::Matches($l, $tokenRx)) {
                if (($m.Groups[1].Value + ':' + $m.Groups[2].Value) -eq $dropped) { $names = $true; break }
            }
            if ($names) { $droppedRows++; continue }
        }
        $plant3.Add($l)
    }
    if ($droppedRows -lt 1) { throw ('no audit table row names {0}, cannot plant a missing row' -f $dropped) }

    $cases = 4
    $table = @(
        @{ Name = 'control';     Bat = $baseBat;            Audit = $baseAudit;         Want = 0; Why = '' },
        @{ Name = 'no-default';  Bat = ($plant1 -join $nl); Audit = $baseAudit;         Want = 1; Why = 'default' },
        @{ Name = 'no-refusal';  Bat = ($plant2 -join $nl); Audit = $baseAudit;         Want = 1; Why = 'refuse' },
        @{ Name = 'missing-row'; Bat = $baseBat;            Audit = ($plant3 -join $nl); Want = 1; Why = $dropped }
    )
    foreach ($c in $table) {
        $r = Get-ContractResult -BatText $c.Bat -AuditText $c.Audit -RegText $baseReg -Points $fixPoints
        $got = @($r.Findings).Count
        if ($c.Want -eq 0) {
            if ($got -ne 0) {
                $bad++
                Write-Host ('[FAIL] self-test {0}: the unmutated tree was rejected ({1} finding(s))' -f $c.Name, $got)
                foreach ($f in $r.Findings) { Write-Host ('       ' + $f) }
            }
            else { $stPass++; Write-Host '[PASS] self-test: the unmutated tree passes, so this gate can pass' }
        }
        else {
            if ($got -eq 0) {
                $bad++
                Write-Host ('[FAIL] self-test {0}: the planted defect was NOT caught' -f $c.Name)
                continue
            }
            $reasoned = $false
            foreach ($f in $r.Findings) { if ($f.Contains($c.Why)) { $reasoned = $true } }
            if (-not $reasoned) {
                $bad++
                Write-Host ('[FAIL] self-test {0}: caught, but not for {1}' -f $c.Name, $c.Why)
                foreach ($f in $r.Findings) { Write-Host ('       ' + $f) }
            }
            else { $stPass++; Write-Host ('[PASS] self-test: planted {0} was caught ({1})' -f $c.Name, $c.Why) }
        }
    }
}
catch {
    $bad++
    Write-Host ('[FAIL] self-test harness: ' + $_.Exception.Message)
}
finally {
    if ($work -and (Test-Path -LiteralPath $work)) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($bad -gt 0) {
    Write-Host ('[FAIL] build default self-test: {0} of {1} case(s) wrong' -f $bad, $cases)
    exit 1
}
$stPass++
Write-Host ('[PASS] self-test: build default gate can fail - {0} case(s), one control and three planted defects' -f $cases)

if ($SelfTest) { exit 0 }

# CANONCOUNT is the full-run tally: the self-test lines just emitted PLUS the four
# real-tree lines. A cache-hit replay reports the same numbers, so check_stats.txt
# does not flap between generations (M6 cachefix F-02).
Write-Host ('[CANONCOUNT] pass={0} selftest={1}' -f ($stPass + $realPasses), $stPass)
exit 0
