[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

# npt_gen_reclaim_check.ps1 -- U-02 (ARCH-01a / ARCH-01c / ARCH-03)
#
# WHY THIS EXISTS
#
# U-02 proved three things offline and then wired them into the tree: ARCH-01a's
# generation-tagged free stack (a handle {page,idx,gen} whose gen is the ownership
# condition), ARCH-01c's reader-epoch reclaimer (a RETIRING slot may only be freed
# once no active reader can still hold the old PT VA), and ARCH-03's ledger rows
# for both. Every one of those is a CONTRACT THAT LIVES IN PROSE AND SIGNATURES:
# the gen check is a handful of comparisons and a comment, the reclaimer's safety
# is a comparison against retire_epoch, and the ledger is a table of strings.
#
# All three rot silently. Delete the sentence that says give_back keys on the
# generation and the C still compiles, still passes every other gate, and the next
# reader has no idea gen was ever load-bearing. Relax the reclaimer's quiescence
# test to a constant and it frees a PT page while a reader is walking it -- a UAF
# with no error code, no counter and no crash until the VA is reused. Delete one
# row from g_res_desc and the ledger describes 14 resources while the table is
# sized by a constant that still says 15, which _Static_assert does NOT catch
# because the constant is what the table is sized BY.
#
# u02a's model proved the protocol, u02b audited the published code line by line,
# u02c put both resources in the ledger. None of them can keep the next edit
# honest. That is this file's only job.
#
# WHAT IT CHECKS (four groups, all static; nothing here loads the driver)
#
#   1. hv/common/npt.h  -- the ARCH-01a/01c contract is still DECLARED, and the
#      comments that say what the declaration MEANS are still there. Both halves
#      matter: a header that keeps "uint64_t gen;" but loses the sentence about
#      validation has the field and not the rule.
#   2. hv/arch/npt_core.c -- npt_retire_reclaim still decides with reader epochs:
#      a pre-claim sample, a post-claim recheck, an atomic rollback of the claim
#      when the recheck fails, and NO release before either test.
#   3. hv/main.c -- g_res_desc still carries both NPT sub-resource rows, each
#      parented to a real step and to that step's phase_owner, both ids at or
#      above YGHV_RES_STEP_COUNT (which is what makes yghv_res_set_phase() reject
#      them), both parent steps still reach ACQUIRED/QUIESCING/RELEASED, and the
#      table's row count still equals YGHV_RES_COUNT.
#   4. plans/architecture-improvement/m2/npt_reserve_gen_model.py -- the offline
#      proof behind groups 1 and 2 still exists and still has its --self-test
#      entry and a RESULT= verdict. Existence and entry only: this gate does not
#      run Python and does not redo the proof. A missing model is a missing
#      ARGUMENT, not a missing test.
#
# WHAT IT DELIBERATELY DOES NOT DO
#
#   - It does not re-verify the gen CAS logic; u02a's model does that exhaustively.
#   - It does not re-verify the ledger's rollback ordering or phase wiring; that is
#     resource_ledger_check.ps1, which owns main.c's rollback structure. This gate
#     only requires the two NPT rows to still be THERE and still be linked right,
#     because that is the part U-02 added and the part nothing else watches.
#   - It does not check line numbers. Every anchor is a token, a signature or a
#     sentence, so a reformat moves nothing.
#
# SELF-TEST -- THE PART THAT MATTERS
#
# A gate that has only ever run on a correct tree has not been tested; it has been
# observed. So three defects are planted in memory against the REAL sources, each
# must be caught BY ITS OWN RULE (not merely "something failed"), and a control
# requires the unmutated sources to produce nothing -- without the control, a gate
# that fails on everything would "catch" all three and mean nothing.

# -- masking --------------------------------------------------------------
#
# Code checks run on a comment-blanked copy (same length, newlines preserved) so a
# COMMENTED-OUT call cannot satisfy a rule. npt.h's group-1 prose checks run on the
# RAW text on purpose: there the comment IS the contract.
#
# -KeepStrings exists because main.c's ledger rows are string literals: blanking
# them would erase the very row names group 3 looks for. So for main.c the comments
# are blanked and the literals survive -- still enough to make a commented-out
# phase call invisible.
function Get-Masked {
    param([string]$Text, [switch]$KeepStrings)
    if ($null -eq $Text) { return '' }
    $n = $Text.Length
    $ch = $Text.ToCharArray()
    $i = 0
    while ($i -lt $n) {
        $c = $ch[$i]
        $d = [char]0
        if ($i + 1 -lt $n) { $d = $ch[$i + 1] }
        if ($c -eq [char]47 -and $d -eq [char]47) {
            $ch[$i] = [char]32; $ch[$i + 1] = [char]32; $i += 2
            while ($i -lt $n -and $ch[$i] -ne [char]10 -and $ch[$i] -ne [char]13) { $ch[$i] = [char]32; $i += 1 }
            continue
        }
        if ($c -eq [char]47 -and $d -eq [char]42) {
            $ch[$i] = [char]32; $ch[$i + 1] = [char]32; $i += 2
            while ($i -lt $n) {
                if ($i + 1 -lt $n -and $ch[$i] -eq [char]42 -and $ch[$i + 1] -eq [char]47) {
                    $ch[$i] = [char]32; $ch[$i + 1] = [char]32; $i += 2; break
                }
                if ($ch[$i] -ne [char]10 -and $ch[$i] -ne [char]13) { $ch[$i] = [char]32 }
                $i += 1
            }
            continue
        }
        if ($c -eq [char]34 -or $c -eq [char]39) {
            $q = $c
            if ($KeepStrings) {
                $i += 1
                while ($i -lt $n) {
                    if ($ch[$i] -eq [char]92) { $i += 2; continue }
                    if ($ch[$i] -eq $q) { $i += 1; break }
                    $i += 1
                }
                continue
            }
            $ch[$i] = [char]32; $i += 1
            while ($i -lt $n) {
                if ($ch[$i] -eq [char]92) { $ch[$i] = [char]32; if ($i + 1 -lt $n) { $ch[$i + 1] = [char]32 }; $i += 2; continue }
                if ($ch[$i] -eq $q) { $ch[$i] = [char]32; $i += 1; break }
                $ch[$i] = [char]32; $i += 1
            }
            continue
        }
        $i += 1
    }
    return -join $ch
}

# Balanced brace block starting at $Open; $null when it never closes.
function Get-BraceBlock {
    param([string]$Text, [int]$Open)
    if ($Open -lt 0 -or $Open -ge $Text.Length) { return $null }
    if ($Text[$Open] -ne [char]123) { return $null }
    $depth = 0
    for ($i = $Open; $i -lt $Text.Length; $i++) {
        if ($Text[$i] -eq [char]123) { $depth += 1 }
        elseif ($Text[$i] -eq [char]125) {
            $depth -= 1
            if ($depth -eq 0) { return $Text.Substring($Open, $i - $Open + 1) }
        }
    }
    return $null
}

# Body of a top-level C function, located by its definition head.
function Get-FunctionBody {
    param([string]$Masked, [string]$Head)
    $i = $Masked.IndexOf($Head, [StringComparison]::Ordinal)
    if ($i -lt 0) { return $null }
    $ob = $Masked.IndexOf('{', $i)
    if ($ob -lt 0) { return $null }
    return Get-BraceBlock $Masked $ob
}

# -- the contract ---------------------------------------------------------
#
# $S carries the four inputs, so the self-test can hand in one mutated copy without
# touching the source tree. Returns a list of findings; empty list = green.
function Test-Contract {
    param([hashtable]$S)

    $fails = New-Object 'System.Collections.Generic.List[string]'
    $hm = Get-Masked $S.NptHeader
    $cm = Get-Masked $S.NptCore
    $mc = Get-Masked -Text $S.Main -KeepStrings

    # ---- group 1: hv/common/npt.h -- ARCH-01a/01c declarations AND their prose
    if ($hm -notmatch 'typedef\s+struct\s+_YGHV_NPT_RES_HANDLE\s*\{[^}]*uint64_t\s+gen\s*;') {
        $fails.Add('npt.h: the ARCH-01a handle struct no longer carries a uint64_t gen, so a stale or foreign handle is indistinguishable from a live one')
    }
    if ($hm -notmatch '#define\s+YGHV_NPT_READER_SLOTS\s+256u') {
        $fails.Add('npt.h: YGHV_NPT_READER_SLOTS is gone; the ARCH-01c reader slots have no fixed cap')
    }
    if ($hm -notmatch 'volatile\s+long\s+long\s+reader_slots\s*\[\s*YGHV_NPT_READER_SLOTS\s*\]\s*;') {
        $fails.Add('npt.h: npt_mgr_t no longer holds the fixed reader_slots array')
    }
    if ($hm -notmatch 'volatile\s+long\s+long\s+reader_epoch\s*;') {
        $fails.Add('npt.h: npt_mgr_t no longer holds reader_epoch, the monotone generation the reclaimer compares against')
    }
    if ($hm -notmatch 'volatile\s+unsigned\s+long\s+long\s+retire_epoch\s*;') {
        $fails.Add('npt.h: npt_pt_reg_t no longer records retire_epoch, so a RETIRING slot cannot say which reader generation it must outlive')
    }
    if ($hm -notmatch 'int\s+npt_retire_reclaim\s*\(\s*npt_mgr_t\s*\*\s*m\s*\)\s*;') {
        $fails.Add('npt.h: the npt_retire_reclaim(npt_mgr_t *m) declaration is gone')
    }
    if ($hm -notmatch 'int\s+npt_split_4k_safe\s*\(\s*npt_mgr_t\s*\*\s*m\s*,\s*uint64_t\s+g\s*\)\s*;') {
        $fails.Add('npt.h: the npt_split_4k_safe(npt_mgr_t *m, uint64_t g) declaration is gone; it is the only island-reachable split')
    }
    if ($S.NptHeader -notmatch 'ARCH-01a') {
        $fails.Add('npt.h: no ARCH-01a tag left; the reserve handle cannot be traced to the contract it belongs to')
    }
    if ($S.NptHeader -notmatch 'ARCH-01c') {
        $fails.Add('npt.h: no ARCH-01c tag left; the reader-epoch contract cannot be traced')
    }
    if ($S.NptHeader -notmatch 'idx/page/gen') {
        $fails.Add('npt.h: the sentence saying give_back keys on idx/page/gen is gone -- the gen is now an undocumented field instead of a stated rule')
    }
    if ($S.NptHeader -notmatch 'PASSIVE-only') {
        $fails.Add('npt.h: the PASSIVE-only marker on the retirement reclaimer is gone; the IRQL contract rests on nothing a reader can see')
    }
    if ($S.NptHeader -notmatch 'Never call from island/VMEXIT') {
        $fails.Add('npt.h: the explicit island/VMEXIT prohibition on npt_retire_reclaim is gone')
    }

    # ---- group 2: hv/arch/npt_core.c -- the reclaimer still decides with epochs
    $body = Get-FunctionBody $cm 'int npt_retire_reclaim(npt_mgr_t *m)'
    if ($null -eq $body) {
        $fails.Add('npt_core.c: npt_retire_reclaim(npt_mgr_t *m) has no readable body')
    }
    else {
        $decisions = @([regex]::Matches($body, '->retire_epoch')).Count
        $scans = @([regex]::Matches($body, 'YGHV_NPT_READER_SLOTS')).Count
        $preIdx = $body.IndexOf('min_active <= s->retire_epoch', [StringComparison]::Ordinal)
        $recheckIdx = $body.IndexOf('recheck <= s->retire_epoch', [StringComparison]::Ordinal)
        $gbIdx = $body.IndexOf('npt_reserve_give_back(', [StringComparison]::Ordinal)
        $freeIdx = $body.IndexOf('MmFreeContiguousMemory(', [StringComparison]::Ordinal)
        $rollbacks = @([regex]::Matches($body, 'InterlockedExchange64\s*\(\s*&s->ctl\s*,\s*c\s*\)')).Count

        if ($decisions -lt 2) {
            $fails.Add('npt_core.c: npt_retire_reclaim decides against retire_epoch ' + $decisions + ' time(s); one decision is the pre-claim SAMPLE, and without the post-claim recheck the free rests on a caller invariant nothing here states')
        }
        if ($scans -lt 2) {
            $fails.Add('npt_core.c: npt_retire_reclaim scans the reader slots ' + $scans + ' time(s); sampling once before the registry sweep is the exact window U-02 F-1 closed')
        }
        if ($preIdx -lt 0) {
            $fails.Add('npt_core.c: the pre-claim quiescence test (min_active <= s->retire_epoch) is gone; RETIRING slots would be claimed with active readers present')
        }
        if ($recheckIdx -lt 0) {
            $fails.Add('npt_core.c: the post-claim recheck (recheck <= s->retire_epoch) is gone; the claim-to-free window is unguarded again')
        }
        if ($rollbacks -lt 1) {
            $fails.Add('npt_core.c: no atomic rollback of a failed claim (InterlockedExchange64(&s->ctl, c)); a slot would be stranded in RECLAIMING')
        }
        if ($preIdx -ge 0 -and $recheckIdx -ge 0 -and $recheckIdx -lt $preIdx) {
            $fails.Add('npt_core.c: the recheck now precedes the pre-claim sample in npt_retire_reclaim; the order is part of the argument')
        }
        if ($body -notmatch 'YGHV_NPT_REG_RETIRING') {
            $fails.Add('npt_core.c: npt_retire_reclaim no longer tests the RETIRING state; it would consider slots that were never retired')
        }
        if ($body -notmatch 'YGHV_NPT_ACCESS_GATE') {
            $fails.Add('npt_core.c: npt_retire_reclaim no longer requires the merge GATE on the slot it frees')
        }
        # NO RELEASE MAY PRECEDE THE QUIESCENCE TEST -- this is what turns "the test
        # exists" into "the test governs the free".
        $guardAt = $preIdx
        if ($recheckIdx -ge 0 -and ($guardAt -lt 0 -or $recheckIdx -gt $guardAt)) { $guardAt = $recheckIdx }
        if ($guardAt -ge 0) {
            if ($gbIdx -ge 0 -and $gbIdx -lt $guardAt) {
                $fails.Add('npt_core.c: npt_retire_reclaim calls npt_reserve_give_back BEFORE the reader-epoch test')
            }
            if ($freeIdx -ge 0 -and $freeIdx -lt $guardAt) {
                $fails.Add('npt_core.c: npt_retire_reclaim calls MmFreeContiguousMemory BEFORE the reader-epoch test')
            }
        }
    }

    # ---- group 3: hv/main.c -- both NPT ledger rows, linked, unphased
    $stepCount = -1
    $rowCount = -1
    $mStep = [regex]::Match($mc, 'YGHV_RES_STEP_COUNT\s*=\s*([0-9]+)')
    $mRow = [regex]::Match($mc, 'YGHV_RES_COUNT\s*=\s*([0-9]+)')
    if ($mStep.Success) { $stepCount = [int]$mStep.Groups[1].Value }
    else { $fails.Add('main.c: YGHV_RES_STEP_COUNT is not defined; the step/row split is what keeps the phase array one byte per STEP') }
    if ($mRow.Success) { $rowCount = [int]$mRow.Groups[1].Value }
    else { $fails.Add('main.c: YGHV_RES_COUNT is not defined') }

    $poolId = -1
    $readerId = -1
    $mPool = [regex]::Match($mc, 'YGHV_RES_NPT_RESERVE_POOL\s*=\s*([0-9]+)')
    $mReader = [regex]::Match($mc, 'YGHV_RES_NPT_READER_SLOTS\s*=\s*([0-9]+)')
    if ($mPool.Success) { $poolId = [int]$mPool.Groups[1].Value }
    else { $fails.Add('main.c: the YGHV_RES_NPT_RESERVE_POOL id is gone; the ARCH-01a pool is no longer in the ledger') }
    if ($mReader.Success) { $readerId = [int]$mReader.Groups[1].Value }
    else { $fails.Add('main.c: the YGHV_RES_NPT_READER_SLOTS id is gone; the ARCH-01c slot array is no longer in the ledger') }

    if ($stepCount -ge 0 -and $poolId -ge 0 -and $poolId -lt $stepCount) {
        $fails.Add('main.c: YGHV_RES_NPT_RESERVE_POOL (' + $poolId + ') sits below YGHV_RES_STEP_COUNT (' + $stepCount + '), so yghv_res_set_phase() would accept it and claim a rollback step that does not exist')
    }
    if ($stepCount -ge 0 -and $readerId -ge 0 -and $readerId -lt $stepCount) {
        $fails.Add('main.c: YGHV_RES_NPT_READER_SLOTS (' + $readerId + ') sits below YGHV_RES_STEP_COUNT (' + $stepCount + ')')
    }

    $table = $null
    $tableOpen = $mc.IndexOf('g_res_desc[YGHV_RES_COUNT] = {', [StringComparison]::Ordinal)
    if ($tableOpen -lt 0) { $fails.Add('main.c: no g_res_desc[YGHV_RES_COUNT] initialiser found') }
    else {
        $ob2 = $mc.IndexOf('{', $tableOpen)
        $table = Get-BraceBlock $mc $ob2
        if ($null -eq $table) { $fails.Add('main.c: the g_res_desc initialiser does not close') }
    }
    if ($null -ne $table) {
        $rows = @([regex]::Matches($table, '(?m)^[ \t]*\{[ \t]*"')).Count
        if ($rowCount -ge 0 -and $rows -ne $rowCount) {
            $fails.Add('main.c: g_res_desc holds ' + $rows + ' row(s) but YGHV_RES_COUNT says ' + $rowCount + '; the table is sized by that constant, so a deleted row compiles and lies')
        }
        if ($table -notmatch '\{[ \t]*"npt_reserve_pool"[^}]*YGHV_RES_RESERVE[ \t]*,[ \t]*YGHV_RES_RESERVE[ \t]*\}') {
            $fails.Add('main.c: g_res_desc carries no npt_reserve_pool row parented to YGHV_RES_RESERVE with phase_owner YGHV_RES_RESERVE')
        }
        if ($table -notmatch '\{[ \t]*"npt_reader_slots"[^}]*YGHV_RES_NPT[ \t]*,[ \t]*YGHV_RES_NPT[ \t]*\}') {
            $fails.Add('main.c: g_res_desc carries no npt_reader_slots row parented to YGHV_RES_NPT with phase_owner YGHV_RES_NPT')
        }
    }

    # A sub-resource owns no phase: such a call would describe a rollback branch
    # that does not exist, in a byte nothing ever reads.
    if ($mc -match 'yghv_res_set_phase\(\s*YGHV_RES_NPT_RESERVE_POOL\s*,') {
        $fails.Add('main.c: a yghv_res_set_phase() call names YGHV_RES_NPT_RESERVE_POOL; the reserve pool is a sub-resource and owns no phase')
    }
    if ($mc -match 'yghv_res_set_phase\(\s*YGHV_RES_NPT_READER_SLOTS\s*,') {
        $fails.Add('main.c: a yghv_res_set_phase() call names YGHV_RES_NPT_READER_SLOTS; the reader slots are a sub-resource and own no phase')
    }
    # ...and the PARENT steps must still reach all three phases, or the rows hang
    # off a step whose lifecycle the tree no longer performs.
    foreach ($parent in @('YGHV_RES_RESERVE', 'YGHV_RES_NPT')) {
        foreach ($ph in @('ACQUIRED', 'QUIESCING', 'RELEASED')) {
            $needle = 'yghv_res_set_phase(' + $parent + ', YGHV_RES_PHASE_' + $ph + ');'
            if ($mc.IndexOf($needle, [StringComparison]::Ordinal) -lt 0) {
                $fails.Add('main.c: the parent step ' + $parent + ' never reaches ' + $ph + ' as real code')
            }
        }
    }
    if ($mc.IndexOf('_Static_assert(YGHV_RES_COUNT == 15', [StringComparison]::Ordinal) -lt 0) {
        $fails.Add('main.c: the compile-time assert pinning YGHV_RES_COUNT to 15 is gone; the row count is free to drift')
    }
    if ($mc.IndexOf('_Static_assert(YGHV_RES_STEP_COUNT == 13', [StringComparison]::Ordinal) -lt 0) {
        $fails.Add('main.c: the compile-time assert pinning YGHV_RES_STEP_COUNT to 13 is gone')
    }
    if ($mc -notmatch 'g_res_phase\s*\[\s*YGHV_RES_STEP_COUNT\s*\]') {
        $fails.Add('main.c: g_res_phase is no longer sized by YGHV_RES_STEP_COUNT; a phase byte per ROW would move the image and add fields nothing writes')
    }

    # ---- group 4: the offline proof is still there
    if (-not $S.ModelExists) {
        $fails.Add('m2/npt_reserve_gen_model.py is missing; groups 1 and 2 would then have no offline argument behind them')
    }
    else {
        if ($S.ModelText -notmatch '--self-test') {
            $fails.Add('m2/npt_reserve_gen_model.py no longer exposes --self-test; the proof cannot be re-run as documented')
        }
        if ($S.ModelText -notmatch 'RESULT=') {
            $fails.Add('m2/npt_reserve_gen_model.py no longer prints a RESULT= verdict; a model that reports nothing cannot fail')
        }
    }

    return $fails
}

# -- inputs ---------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$nptHeaderPath = Join-Path $repoRoot 'YuanGuardHV\hv\common\npt.h'
$nptCorePath = Join-Path $repoRoot 'YuanGuardHV\hv\arch\npt_core.c'
$mainPath = Join-Path $repoRoot 'YuanGuardHV\hv\main.c'
$modelPath = Join-Path $repoRoot 'plans\architecture-improvement\m2\npt_reserve_gen_model.py'

foreach ($p in @($nptHeaderPath, $nptCorePath, $mainPath)) {
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Host ('[FAIL] npt gen/reclaim: required source not readable: ' + $p)
        exit 1
    }
}
$modelExists = Test-Path -LiteralPath $modelPath
$modelText = ''
if ($modelExists) { $modelText = [IO.File]::ReadAllText($modelPath) }

$base = @{
    NptHeader   = [IO.File]::ReadAllText($nptHeaderPath)
    NptCore     = [IO.File]::ReadAllText($nptCorePath)
    Main        = [IO.File]::ReadAllText($mainPath)
    ModelText   = $modelText
    ModelExists = [bool]$modelExists
}

# -- self-test: the gate must be able to fail ------------------------------
$selfOk = $true

# Control: the tree as it stands must be clean. A gate that fails on everything
# would "catch" all three plants below and prove nothing.
$control = Test-Contract $base
if ($control.Count -eq 0) {
    Write-Host '[PASS] self-test: the unmutated sources produce no findings, so this gate can be green'
}
else {
    $selfOk = $false
    Write-Host ('[FAIL] self-test: the UNMUTATED sources already fail ({0} finding(s)); nothing below could mean anything' -f $control.Count)
    foreach ($f in $control) { Write-Host ('       ' + $f) }
}

# Each case names the RULE that must fire, not merely "something failed".
$cases = @(
    @{ Name = 'gen-contract-comment-deleted'; Want = 1; Rule = 'idx/page/gen'; Field = 'NptHeader'; From = 'idx/page/gen'; To = 'the slot metadata' },
    @{ Name = 'reclaim-criterion-removed';   Want = 1; Rule = 'min_active <= s->retire_epoch'; Field = 'NptCore'; From = 'if (min_active <= s->retire_epoch) {'; To = 'if (0) {' },
    @{ Name = 'ledger-row-deleted';           Want = 1; Rule = 'npt_reader_slots'; Field = 'Main'; From = $null; To = $null }
)

foreach ($c in $cases) {
    $m = @{}
    foreach ($k in $base.Keys) { $m[$k] = $base[$k] }
    if ($c.Field -eq 'Main' -and $null -eq $c.From) {
        $m.Main = [regex]::Replace($base.Main, '(?m)^[ \t]*\{[ \t]*"npt_reader_slots".*(\r?\n)', '')
    }
    else {
        $m[$c.Field] = $base[$c.Field].Replace($c.From, $c.To)
    }
    $changed = $false
    foreach ($k in $base.Keys) { if ("$($m[$k])" -ne "$($base[$k])") { $changed = $true } }
    if (-not $changed) {
        $selfOk = $false
        Write-Host ('[FAIL] self-test setup: could not plant {0} (the source changed shape; update this case)' -f $c.Name)
        continue
    }
    $r = Test-Contract $m
    $hit = @($r | Where-Object { $_.Contains($c.Rule) }).Count
    if ($hit -ge $c.Want) {
        Write-Host ('[PASS] self-test: planted {0} was caught by its own rule ({1} finding(s) total)' -f $c.Name, $r.Count)
    }
    else {
        $selfOk = $false
        Write-Host ('[FAIL] self-test {0}: expected at least {1} finding naming "{2}", got {3}' -f $c.Name, $c.Want, $c.Rule, $hit)
        foreach ($f in $r) { Write-Host ('       got: ' + $f) }
    }
}

if (-not $selfOk) {
    Write-Host '[FAIL] npt gen/reclaim: the self-test is wrong, so nothing below it can be trusted'
    exit 1
}

if ($SelfTest) { exit 0 }

# -- the real tree --------------------------------------------------------
$findings = Test-Contract $base
if ($findings.Count -gt 0) {
    foreach ($f in $findings) { Write-Host ('[FAIL] ' + $f) }
    Write-Host ('[FAIL] npt gen/reclaim: {0} contract violation(s)' -f $findings.Count)
    exit 1
}

Write-Host '[PASS] npt gen/reclaim: npt.h still declares the ARCH-01a handle gen, the ARCH-01c reader slots and retire_epoch, the PASSIVE-only reclaimer signature, and the prose that says what each one is for'
Write-Host '[PASS] npt gen/reclaim: npt_retire_reclaim still decides with reader epochs -- pre-claim sample, post-claim recheck, atomic rollback of a failed claim, and no release before either test'
Write-Host '[PASS] npt gen/reclaim: g_res_desc carries both NPT sub-resource rows linked to their parent steps and phase owners, both ids above YGHV_RES_STEP_COUNT, both parents at ACQUIRED/QUIESCING/RELEASED'
Write-Host '[PASS] npt gen/reclaim: the U02-a offline model exists and still exposes its --self-test entry and RESULT= verdict (existence and entry only; the model is not re-run here)'
Write-Host '[PASS] npt gen/reclaim: all four static contract groups hold, and three planted defects are caught by their own rules every run'
exit 0
