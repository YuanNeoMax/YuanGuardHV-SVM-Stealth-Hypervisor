$ErrorActionPreference = 'Stop'

# resource_ledger_check.ps1 -- ARCH-03 owner/phase ledger gate
#
# Reads YuanGuardHV/hv/main.c (and, since U-02, hv/arch/npt_core.c only to prove
# that the two NPT sub-resource rows name functions that still exist). Verifies
# the formal metadata table (g_res_desc, now 15 rows), its class/rollback
# ordering, the runtime phase calls at acquisition and rollback sites, and the
# compile-time _Static_asserts.
#
# U-02 (13->15) added the ARCH-01a reserve free stack and the ARCH-01c
# reader-epoch slots. They are SUB-RESOURCES: torn down inside their parent's
# guarded block, so they own no rollback step and no phase slot. The gate checks
# the linkage instead -- parent is a real step, phase_owner is that parent, the
# sub-resource id sits at or above YGHV_RES_STEP_COUNT (so yghv_res_set_phase()
# rejects it), no phase call names it, and every identifier the row cites is
# still defined in npt_core.c.
#
# All code/token checks run on a comment- and literal-masked copy of main.c
# (same length, comments and string/char literal contents blanked), so a
# COMMENTED-OUT or string-embedded phase call cannot satisfy the gate.
# The gate also computes the real normal-path rollback block positions inside
# yghv_entry_rollback and requires them to increase strictly in
# g_res_desc.rollback_order (ENTRANCE 1..5 before DATA 6..13). Deferred early
# exit blocks (trace_open/affinity_set) must stay before the first DATA block
# and must not touch any DATA phase.
#
# Self-tests (in memory, never the source tree) plant defects in three grouped
# checks: (1) deleted PROTECT RELEASED line AND a commented-out PROTECT RELEASED
# call; (2) descriptor order swap AND swapping the whole channel_up (ENTRANCE)
# guarded block with the decoy_inited (DATA) block; (3) U-02's three sub-resource
# drift shapes -- a phase call on a reader-epoch slot id, a sub-resource row
# whose parent is not a step, and a row naming a lifecycle function that
# npt_core.c does not define. Each group requires EVERY defect in it to be
# caught; the script emits exactly 9 [PASS] lines on success (5 structural +
# 3 self-test + 1 final), of which 3 contain "self-test".

$repoRoot = Split-Path -Parent $PSScriptRoot
$mainPath = Join-Path $repoRoot 'hv\main.c'

# U-02 (ARCH-03 13->15): the expectation table now has TWO KINDS of row.
#
#   step rows      -- a guarded branch in yghv_entry_rollback. They own a
#                     g_res_phase entry and carry ACQUIRED/QUIESCING/RELEASED
#                     calls whose real text this gate locates.
#   sub-resource   -- a resource torn down INSIDE another row's guarded block
#   rows              (parent/phase_owner name that row). They have no
#                     g_entry_ledger boolean and no phase of their own, ON
#                     PURPOSE: two extra phase bytes would move the image and
#                     two phase fields nothing writes look identical to two
#                     that are always right. What is checked instead is that
#                     the linkage is sound (parent is a real step, the phase
#                     owner is the parent or the row itself), that no phase
#                     call names a sub-resource id, and that every lifecycle
#                     name in the row really exists in npt_core.c -- so the
#                     metadata cannot say "npt_reserve_release" about a
#                     function that was renamed or deleted.
#
# `calls` are the npt_core.c definitions each row cites; `evidence` are tokens
# that must appear in npt_core.c for the row's phase story to be true (the
# epoch advance on merge, the RETIRING drain, the idempotent re-read).
$res = @(
    [pscustomobject]@{ name='hv_notify_reg';    id='YGHV_RES_HV_NOTIFY_REG'; field='hv_notify_reg';    owner='main.c'; parent='none'; tokens=@('(void)PsSetCreateProcessNotifyRoutine(yghv_hv_process_notify, TRUE);'); branches=1 },
    [pscustomobject]@{ name='regchan_started';  id='YGHV_RES_REGCHAN';      field='regchan_started';  owner='features/yghv_regchan.c'; parent='none'; tokens=@('yghv_regchan_stop();'); branches=1 },
    [pscustomobject]@{ name='dev_inited';       id='YGHV_RES_DEV';          field='dev_inited';       owner='control/control_device.c'; parent='none'; tokens=@('yghv_control_device_cleanup(d);'); branches=1 },
    [pscustomobject]@{ name='channel_up';       id='YGHV_RES_CHANNEL';      field='channel_up';       owner='features/yghv_channel.c'; parent='none'; tokens=@('yghv_channel_stop();'); branches=1 },
    [pscustomobject]@{ name='proc_inited';      id='YGHV_RES_PROC';         field='proc_inited';      owner='features/yghv_proc.c + main.c'; parent='none'; tokens=@('yghv_proc_cleanup();','yghv_proc_thread_notify_off();'); branches=1 },
    [pscustomobject]@{ name='protect_inited';   id='YGHV_RES_PROTECT';      field='protect_inited';   owner='protect.c'; parent='none'; tokens=@('yghv_protect_cleanup();','yghv_bp_unload(&bp_frames, &bp_slots);','yghv_protect_alt_cleanup();'); branches=1 },
    [pscustomobject]@{ name='decoy_inited';     id='YGHV_RES_DECOY';        field='decoy_inited';     owner='features/yghv_guard.c'; parent='none'; tokens=@('yghv_guard_decoy_free();'); branches=1 },
    [pscustomobject]@{ name='npt_inited';       id='YGHV_RES_NPT';          field='npt_inited';       owner='arch/npt_core.c'; parent='none'; tokens=@('npt_cleanup(&g_npt);'); branches=1 },
    [pscustomobject]@{ name='reserve_inited';   id='YGHV_RES_RESERVE';      field='reserve_inited';   owner='arch/npt_core.c'; parent='none'; tokens=@('npt_reserve_release();'); branches=1 },
    [pscustomobject]@{ name='svm_core_inited';  id='YGHV_RES_SVM_CORE';     field='svm_core_inited';  owner='arch/yghv_core.c'; parent='none'; tokens=@('svm_core_cleanup();'); branches=1 },
    [pscustomobject]@{ name='hide_inited';      id='YGHV_RES_HIDE';         field='hide_inited';      owner='features/yghv_hide.c + main.c'; parent='none'; tokens=@('yghv_hide_release_all();','yghv_hide_teardown();'); branches=1 },
    [pscustomobject]@{ name='trace_open';       id='YGHV_RES_TRACE';        field='trace_open';       owner='main.c'; parent='none'; tokens=@('yghv_trace_close();'); branches=2 },
    [pscustomobject]@{ name='affinity_set';     id='YGHV_RES_AFFINITY';     field='affinity_set';     owner='main.c'; parent='none'; tokens=@('KeRevertToUserAffinityThread();'); branches=2 },
    [pscustomobject]@{ name='npt_reserve_pool'; id='YGHV_RES_NPT_RESERVE_POOL'; field=''; owner='arch/npt_core.c'; parent='reserve_inited'; tokens=@(); branches=0;
                      lifecycle=@('npt_reserve_init','npt_reserve_topup','npt_reserve_reclaim_retired','npt_reserve_release');
                      evidence=@('void npt_reserve_init(void)','void npt_reserve_topup(void)','static void npt_reserve_reclaim_retired(void)','void npt_reserve_release(void)') },
    [pscustomobject]@{ name='npt_reader_slots'; id='YGHV_RES_NPT_READER_SLOTS'; field=''; owner='arch/npt_core.c'; parent='npt_inited'; tokens=@(); branches=0;
                      lifecycle=@('npt_reader_epoch_advance','npt_retire_reclaim','npt_rd_enter_impl','npt_rd_exit_impl');
                      evidence=@('static uint64_t npt_reader_epoch_advance(npt_mgr_t *m)','int npt_retire_reclaim(npt_mgr_t *m)','static int npt_rd_enter_impl(npt_mgr_t *m, YGHV_NPT_READER_COOKIE *out)','static void npt_rd_exit_impl(npt_mgr_t *m, const YGHV_NPT_READER_COOKIE *ck)') }
)
$stepRes = @($res | Where-Object { $_.parent -eq 'none' })
$subRes  = @($res | Where-Object { $_.parent -ne 'none' })

function Get-CodeMasked([string]$text) {
    # Same length as input. C comments and string/char literal contents are
    # replaced with spaces (newlines preserved); code tokens remain intact.
    $n = $text.Length
    $chars = $text.ToCharArray()
    $i = 0
    while ($i -lt $n) {
        $c = $chars[$i]; $d = [char]0
        if ($i + 1 -lt $n) { $d = $chars[$i + 1] }
        if ($c -eq [char]47 -and $d -eq [char]47) {
            $chars[$i] = [char]32; $chars[$i + 1] = [char]32; $i += 2
            while ($i -lt $n -and $chars[$i] -ne [char]10 -and $chars[$i] -ne [char]13) { $chars[$i] = [char]32; $i += 1 }
            continue
        }
        if ($c -eq [char]47 -and $d -eq [char]42) {
            $chars[$i] = [char]32; $chars[$i + 1] = [char]32; $i += 2
            while ($i -lt $n) {
                if ($i + 1 -lt $n -and $chars[$i] -eq [char]42 -and $chars[$i + 1] -eq [char]47) {
                    $chars[$i] = [char]32; $chars[$i + 1] = [char]32; $i += 2; break
                }
                if ($chars[$i] -ne [char]10 -and $chars[$i] -ne [char]13) { $chars[$i] = [char]32 }
                $i += 1
            }
            continue
        }
        if ($c -eq [char]34 -or $c -eq [char]39) {
            $quote = $c
            $chars[$i] = [char]32; $i += 1
            while ($i -lt $n) {
                if ($chars[$i] -eq [char]92) {
                    $chars[$i] = [char]32
                    if ($i + 1 -lt $n) { $chars[$i + 1] = [char]32 }
                    $i += 2; continue
                }
                if ($chars[$i] -eq $quote) { $chars[$i] = [char]32; $i += 1; break }
                if ($chars[$i] -ne [char]10 -and $chars[$i] -ne [char]13) { $chars[$i] = [char]32 }
                $i += 1
            }
            continue
        }
        $i += 1
    }
    return (-join $chars)
}

function Get-BraceBlock([string]$text, [int]$openIndex) {
    if ($openIndex -lt 0 -or $openIndex -ge $text.Length -or $text[$openIndex] -ne '{') { return $null }
    $depth = 0; $i = $openIndex; $n = $text.Length
    $inLine = $false; $inBlock = $false; $inStr = $false; $inChr = $false
    while ($i -lt $n) {
        $c = $text[$i]; $d = [char]0
        if ($i + 1 -lt $n) { $d = $text[$i + 1] }
        if ($inLine) { if ($c -eq [char]10) { $inLine = $false }; $i += 1; continue }
        if ($inBlock) { if ($c -eq [char]42 -and $d -eq [char]47) { $inBlock = $false; $i += 2; continue }; $i += 1; continue }
        if ($inStr) {
            if ($c -eq [char]92) { $i += 2; continue }
            if ($c -eq [char]34) { $inStr = $false }
            $i += 1; continue
        }
        if ($inChr) {
            if ($c -eq [char]92) { $i += 2; continue }
            if ($c -eq [char]39) { $inChr = $false }
            $i += 1; continue
        }
        if ($c -eq [char]47 -and $d -eq [char]47) { $inLine = $true; $i += 2; continue }
        if ($c -eq [char]47 -and $d -eq [char]42) { $inBlock = $true; $i += 2; continue }
        if ($c -eq [char]34) { $inStr = $true; $i += 1; continue }
        if ($c -eq [char]39) { $inChr = $true; $i += 1; continue }
        if ($c -eq [char]123) { $depth += 1 }
        elseif ($c -eq [char]125) {
            $depth -= 1
            if ($depth -eq 0) { return $text.Substring($openIndex, $i - $openIndex + 1) }
        }
        $i += 1
    }
    return $null
}

function Test-Ledger([string]$raw) {
    $passes = New-Object System.Collections.ArrayList
    $fails = New-Object System.Collections.ArrayList
    $masked = Get-CodeMasked $raw

    # --- enum ids (masked code) ---
    # U-02: the enum carries TWO counters now. STEP_COUNT is the number of guarded
    # rollback branches (and the length of g_res_phase); COUNT is the number of
    # described rows (steps + the NPT sub-resources). Both are checked, because a
    # ledger that silently stops describing a row is the failure mode that looks
    # like success: every remaining row still agrees with itself.
    $em = [regex]::Match($masked, '(?s)typedef enum _YGHV_RES_ID \{(.*?)\} YGHV_RES_ID;')
    $enumIds = @()
    $enumStep = $null
    $enumCount = $null
    if (-not $em.Success) { [void]$fails.Add('YGHV_RES_ID enum not found') }
    else {
        foreach ($mm in [regex]::Matches($em.Groups[1].Value, 'YGHV_RES_([A-Z0-9_]+)\s*=\s*(\d+)')) {
            $n = $mm.Groups[1].Value
            if ($n -eq 'COUNT') { $enumCount = [int]$mm.Groups[2].Value; continue }
            if ($n -eq 'STEP_COUNT') { $enumStep = [int]$mm.Groups[2].Value; continue }
            $enumIds += ('YGHV_RES_' + $n)
        }
        if ($enumIds.Count -ne 15) { [void]$fails.Add("resource enum id count is $($enumIds.Count), expected 15 (13 steps + 2 NPT sub-resources)") }
        if ($null -eq $enumStep) { [void]$fails.Add('YGHV_RES_STEP_COUNT missing from the enum') }
        elseif ($enumStep -ne 13) { [void]$fails.Add("YGHV_RES_STEP_COUNT is $enumStep, expected 13") }
        if ($null -eq $enumCount) { [void]$fails.Add('YGHV_RES_COUNT missing from the enum') }
        elseif ($enumCount -ne 15) { [void]$fails.Add("YGHV_RES_COUNT is $enumCount, expected 15") }
        # A sub-resource id BELOW STEP_COUNT would let yghv_res_set_phase() accept
        # a phase call for a resource that has no step -- the exact silent state
        # the split exists to make impossible.
        foreach ($sr in $subRes) {
            $mm2 = [regex]::Match($em.Groups[1].Value, [regex]::Escape($sr.id) + '\s*=\s*(\d+)')
            if (-not $mm2.Success) { [void]$fails.Add("sub-resource id missing from the enum: $($sr.id)"); continue }
            if ($null -ne $enumStep -and [int]$mm2.Groups[1].Value -lt $enumStep) {
                [void]$fails.Add("$($sr.id) is below YGHV_RES_STEP_COUNT ($enumStep): a phase call on a sub-resource would be accepted")
            }
        }
    }


    # --- descriptor table (raw text: rows are string literals) ---
    # U-02: 15 rows. The row regex now also captures the two link fields, so a row
    # that loses parent/phase_owner is "unparseable" rather than silently defaulting
    # to something plausible.
    $tm = [regex]::Match($raw, '(?s)static const YGHV_RES_DESC g_res_desc\[YGHV_RES_COUNT\] = \{(.*?)\r?\n\};')
    $rows = @()
    if (-not $tm.Success) { [void]$fails.Add('g_res_desc[YGHV_RES_COUNT] table not found') }
    else {
        $rowRe = '^\s*\{\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*(YGHV_RES_CLASS_[A-Z]+),\s*(\d+)\s*,\s*(YGHV_RES_PARENT_NONE|YGHV_RES_[A-Z0-9_]+),\s*(YGHV_RES_[A-Z0-9_]+)\s*\},?\s*$'
        # U-02: the table now carries a comment above each sub-resource row, so the
        # split must track /* */ state. Skipping the comment is not the same as
        # ignoring it: a COMMENTED-OUT row still disappears from the parse and
        # therefore still fails the row count, which is the property that matters.
        $inBlockComment = $false
        foreach ($line in ($tm.Groups[1].Value -split "\r?\n")) {
            if ($inBlockComment) { if ($line -match '\*/') { $inBlockComment = $false }; continue }
            if ($line.Trim() -eq '') { continue }
            if ($line.Trim().StartsWith('/*')) { if ($line -notmatch '\*/') { $inBlockComment = $true }; continue }
            if ($line.Trim().StartsWith('//')) { continue }
            $rm = [regex]::Match($line, $rowRe)
            if (-not $rm.Success) { [void]$fails.Add("unparseable g_res_desc row: $($line.Trim())") }
            else {
                $rows += [pscustomobject]@{
                    name=$rm.Groups[1].Value; owner=$rm.Groups[2].Value; init=$rm.Groups[3].Value;
                    quiesce=$rm.Groups[4].Value; fini=$rm.Groups[5].Value; idem=$rm.Groups[6].Value;
                    cls=$rm.Groups[7].Value; order=[int]$rm.Groups[8].Value;
                    parent=$rm.Groups[9].Value; phaseOwner=$rm.Groups[10].Value
                }
            }
        }
    }
    if ($rows.Count -ne 15) { [void]$fails.Add("g_res_desc row count is $($rows.Count), expected 15") }
    else {
        for ($i = 0; $i -lt 15; $i++) {
            $r = $rows[$i]
            if ($r.name -ne $res[$i].name) { [void]$fails.Add("g_res_desc row $i name '$($r.name)' != '$($res[$i].name)'") }
            if ($r.owner -ne $res[$i].owner) { [void]$fails.Add("g_res_desc '$($r.name)' owner '$($r.owner)' != expected '$($res[$i].owner)'") }
            if ($r.owner.Trim() -eq '' -or $r.init.Trim() -eq '' -or $r.quiesce.Trim() -eq '' -or $r.fini.Trim() -eq '' -or $r.idem.Trim() -eq '') { [void]$fails.Add("g_res_desc '$($r.name)' has an empty metadata field") }
            if ($r.cls -notin @('YGHV_RES_CLASS_ENTRANCE','YGHV_RES_CLASS_DATA')) { [void]$fails.Add("g_res_desc '$($r.name)' bad class $($r.cls)") }
        }
        $names = @($rows | ForEach-Object { $_.name })
        if (@($names | Select-Object -Unique).Count -ne 15) { [void]$fails.Add('g_res_desc names are not unique') }
        # Two rollback steps may share an order: a sub-resource is torn down inside
        # its parent's step, so it records the PARENT's order. What must hold is
        # that the 13 STEP rows are a permutation of 1..13 and that no sub-resource
        # invents an order of its own.
        $stepRows = @($rows | Where-Object { $_.parent -eq 'YGHV_RES_PARENT_NONE' })
        $subRows  = @($rows | Where-Object { $_.parent -ne 'YGHV_RES_PARENT_NONE' })
        if ($stepRows.Count -ne 13) { [void]$fails.Add("g_res_desc has $($stepRows.Count) top-level step row(s), expected 13") }
        if ($subRows.Count -ne 2) { [void]$fails.Add("g_res_desc has $($subRows.Count) sub-resource row(s), expected 2 (NPT reserve pool, reader slots)") }
        $stepOrders = @($stepRows | ForEach-Object { $_.order } | Sort-Object)
        if (($stepOrders -join ',') -ne '1,2,3,4,5,6,7,8,9,10,11,12,13') { [void]$fails.Add("step rollback_order is not a permutation 1..13: $($stepOrders -join ',')") }
        foreach ($r in $subRows) {
            $par = @($stepRows | Where-Object { $_.name -eq $res[@($res | ForEach-Object { $_.name }).IndexOf($r.name)].parent })
            if ($par.Count -ne 1) { [void]$fails.Add("sub-resource '$($r.name)' parent is not a top-level row: $($r.parent)") }
            elseif ($r.order -ne $par[0].order) {
                [void]$fails.Add("sub-resource '$($r.name)' order $($r.order) != its parent '$($par[0].name)' order $($par[0].order) (it is torn down inside that step)")
            }
            if ($r.cls -ne 'YGHV_RES_CLASS_DATA') { [void]$fails.Add("sub-resource '$($r.name)' must be DATA class, is $($r.cls)") }
        }
        # phase_owner: the row whose phase calls this one shares. A step owns its
        # own phases; a sub-resource must name its parent (never itself, or the
        # ledger would claim a phase that nothing writes).
        foreach ($i2 in 0..($rows.Count - 1)) {
            $r = $rows[$i2]
            if ($r.parent -eq 'YGHV_RES_PARENT_NONE') {
                if ($r.phaseOwner -ne $res[$i2].id) { [void]$fails.Add("g_res_desc '$($r.name)' phase_owner '$($r.phaseOwner)' != own id '$($res[$i2].id)' (a top-level row drives its own phases)") }
            } else {
                if ($r.phaseOwner -ne $r.parent) { [void]$fails.Add("g_res_desc '$($r.name)' phase_owner '$($r.phaseOwner)' != parent '$($r.parent)' (a sub-resource shares its parent's phases)") }
                if ($r.phaseOwner -eq $res[$i2].id) { [void]$fails.Add("g_res_desc '$($r.name)' claims its own phase ownership but has no rollback step") }
            }
        }
        $ent = @($stepRows | Where-Object { $_.cls -eq 'YGHV_RES_CLASS_ENTRANCE' })
        $dat = @($stepRows | Where-Object { $_.cls -eq 'YGHV_RES_CLASS_DATA' })
        if ($ent.Count -ne 5 -or $dat.Count -ne 8) { [void]$fails.Add("step class split is $($ent.Count) ENTRANCE / $($dat.Count) DATA, expected 5 / 8") }
        else {
            $minData = ($dat | ForEach-Object { $_.order } | Measure-Object -Minimum).Minimum
            $bad = @($ent | Where-Object { $_.order -ge $minData })
            if ($bad.Count -gt 0) { [void]$fails.Add("ENTRANCE resource(s) not before DATA: $((@($bad | ForEach-Object { $_.name + '=' + $_.order })) -join ', ') (min DATA order $minData)") }
        }
        for ($i = 0; $i -lt 15; $i++) { if ($enumIds -notcontains $res[$i].id) { [void]$fails.Add("enum id missing: $($res[$i].id)") } }
    }

    # --- compile-time assertions (masked code; string messages blanked) ---
    # U-02: 15 rows, 13 steps, and g_res_phase sized by STEP_COUNT. The last pair is
    # the load-bearing one: if the phase array silently grew to 15 the image would
    # change and the gate would still be green.
    foreach ($needle in @('_Static_assert(YGHV_RES_COUNT == 15', '_Static_assert(YGHV_RES_STEP_COUNT == 13', '_Static_assert(sizeof(g_res_desc) / sizeof(g_res_desc[0]) == YGHV_RES_COUNT', '_Static_assert(sizeof(g_res_phase) == YGHV_RES_STEP_COUNT', '_Static_assert(sizeof(YGHV_RES_DESC) == 56')) {
        if ($masked.IndexOf($needle, [StringComparison]::Ordinal) -lt 0) { [void]$fails.Add("missing static assert: $needle") }
    }
    if ($masked -notmatch '(?m)^static UINT8 g_res_phase\[YGHV_RES_STEP_COUNT\];') { [void]$fails.Add('g_res_phase definition missing or not sized by STEP_COUNT') }
    if ($masked -notmatch 'if \(id < YGHV_RES_STEP_COUNT\)') { [void]$fails.Add('yghv_res_set_phase() no longer bounds on STEP_COUNT: a sub-resource id could be written') }

    # --- rollback function body on masked text ---
    $rbStart = $masked.IndexOf('static void yghv_entry_rollback', [StringComparison]::Ordinal)
    $rb = ''
    $obAbs = -1
    if ($rbStart -lt 0) { [void]$fails.Add('yghv_entry_rollback definition not found') }
    else {
        $obRel = $masked.IndexOf('{', $rbStart)
        $blk = $null
        if ($obRel -ge 0) { $blk = Get-BraceBlock $masked $obRel }
        if ($null -eq $blk) { [void]$fails.Add('yghv_entry_rollback body braces do not match') } else { $rb = $blk; $obAbs = $obRel }
    }
    $lines = $masked -split "\r?\n"
    $guardedBranches = 0
    $normalStarts = @{}     # name -> relative start of normal-path if block
    $normalBlocks = @{}     # name -> masked block body
    $deferredStarts = @{}
    if ($rb -ne '') {
        # U-02: only STEP rows have a guarded branch; the two NPT sub-resources are
        # torn down inside their parent's block and are checked against npt_core.c
        # below instead of against a branch that must not exist.
        foreach ($r in $stepRes) {
            $id = $r.id
            $q = "yghv_res_set_phase($id, YGHV_RES_PHASE_QUIESCING);"
            $rel = "yghv_res_set_phase($id, YGHV_RES_PHASE_RELEASED);"
            $pat = 'if\s*\(\s*g_entry_ledger\.' + [regex]::Escape($r.field) + '\s*\)'
            $matches = [regex]::Matches($rb, $pat)
            if ($matches.Count -ne $r.branches) { [void]$fails.Add("ledger guard g_entry_ledger.$($r.field): found $($matches.Count) branches, expected $($r.branches)") }
            $seenStarts = @()
            foreach ($m in $matches) {
                $guardedBranches += 1
                $ob2 = $rb.IndexOf('{', $m.Index + $m.Length)
                $blk2 = $null
                if ($ob2 -ge 0) { $blk2 = Get-BraceBlock $rb $ob2 }
                if ($null -eq $blk2) { [void]$fails.Add("guard g_entry_ledger.$($r.field) has no parsable block"); continue }
                $seenStarts += $m.Index
                $pq = $blk2.IndexOf($q, [StringComparison]::Ordinal)
                $pr = $blk2.IndexOf($rel, [StringComparison]::Ordinal)
                if ($pq -lt 0) { [void]$fails.Add("guard g_entry_ledger.$($r.field) missing QUIESCING for $id (or it is commented/string)") }
                if ($pr -lt 0) { [void]$fails.Add("guard g_entry_ledger.$($r.field) missing RELEASED for $id (or it is commented/string)") }
                foreach ($tok in $r.tokens) {
                    $pt = $blk2.IndexOf($tok, [StringComparison]::Ordinal)
                    if ($pt -lt 0) { [void]$fails.Add("guard g_entry_ledger.$($r.field) missing fini $tok (or it is commented/string)") }
                    elseif ($pq -ge 0 -and $pr -ge 0 -and -not ($pq -lt $pt -and $pt -lt $pr)) { [void]$fails.Add("guard g_entry_ledger.$($r.field) phase/fini order wrong for $tok") }
                }
                # normal-path checks also at function level below
            }
            if ($seenStarts.Count -eq $r.branches -and $seenStarts.Count -gt 0) {
                $normalStarts[$r.name] = $seenStarts[$seenStarts.Count - 1]   # last occurrence = normal end path
                if ($seenStarts.Count -gt 1) { $deferredStarts[$r.name] = $seenStarts[0] }
            }
        }
        # every step's fini/quiesce token must be real code somewhere in the function body
        foreach ($r in $stepRes) {
            foreach ($tok in $r.tokens) {
                if ($rb.IndexOf($tok, [StringComparison]::Ordinal) -lt 0) { [void]$fails.Add("rollback missing real fini/quiesce call for $($r.name): $tok") }
            }
        }
        # ---- actual normal-path guarded block order must follow rollback_order ----
        if ($normalStarts.Count -eq $stepRes.Count) {
            $byOrder = @($res | Sort-Object { @($rows | Where-Object { $_.name -eq $PSItem.name })[0].order })
            # Sort-Object on computed order; build explicitly from rows to be safe
            $orderedNames = @($stepRows | Sort-Object order | ForEach-Object { $_.name })
            $posSeq = @()
            foreach ($nm in $orderedNames) { $posSeq += [pscustomobject]@{ name=$nm; pos=$normalStarts[$nm] } }
            $mono = $true
            for ($k = 1; $k -lt $posSeq.Count; $k++) {
                if (-not ($posSeq[$k - 1].pos -lt $posSeq[$k].pos)) { $mono = $false }
            }
            if (-not $mono) {
                [void]$fails.Add("actual normal-path rollback blocks are not in rollback_order: $(($posSeq | ForEach-Object { $_.name + '@' + $_.pos }) -join ', ')")
            }
            $entPos = @($posSeq | Where-Object { $_.name -in @('hv_notify_reg','regchan_started','dev_inited','channel_up','proc_inited') } | ForEach-Object { $_.pos })
            $datPos = @($posSeq | Where-Object { $_.name -notin @('hv_notify_reg','regchan_started','dev_inited','channel_up','proc_inited') } | ForEach-Object { $_.pos })
            if (@($entPos | Measure-Object -Maximum).Maximum -ge @($datPos | Measure-Object -Minimum).Minimum) {
                [void]$fails.Add('actual rollback blocks: some ENTRANCE block is not before all DATA blocks')
            }
            # deferred early-exit blocks (trace/affinity first occurrence) before first DATA normal block and no DATA phases
            $firstDataPos = @($datPos | Measure-Object -Minimum).Minimum
            foreach ($dn in @('trace_open','affinity_set')) {
                if ($deferredStarts.ContainsKey($dn)) {
                    if ($deferredStarts[$dn] -ge $firstDataPos) { [void]$fails.Add("deferred early-exit block for $dn is not before the first DATA block") }
                }
            }
            # first occurrence of trace/affinity must stay in the liveNow-deferred region: before protect (first DATA)
            $decoyPat = 'if\s*\(\s*g_entry_ledger\.(protect_inited|decoy_inited|npt_inited|reserve_inited|svm_core_inited|hide_inited)\s*\)'
            $firstDataBlock = [regex]::Match($rb, $decoyPat)
            if ($firstDataBlock.Success) {
                foreach ($dn in @('trace_open','affinity_set')) {
                    if ($deferredStarts.ContainsKey($dn) -and $deferredStarts[$dn] -ge $firstDataBlock.Index) {
                        [void]$fails.Add("deferred early-exit block for $dn appears after a DATA rollback block")
                    }
                }
            }
        }
        else {
            [void]$fails.Add("normal-path rollback block positions resolved for $($normalStarts.Count) of $($stepRes.Count) step resources")
        }
    }
    # NOTE: block 'if' start offsets are relative to $rb (the function body starting at '{').

    # --- acquisition sites on masked lines: every TRUE has ACQUIRED within 4 lines ---
    $acqSites = 0
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $am = [regex]::Match($lines[$i], 'g_entry_ledger\.([a-z_]+)\s*=\s*TRUE;')
        if (-not $am.Success) { continue }
        $acqSites += 1
        $fld = $am.Groups[1].Value
        $r = @($res | Where-Object { $_.field -eq $fld })
        if ($r.Count -eq 0) { [void]$fails.Add("unknown ledger field TRUE at line $($i+1): $fld"); continue }
        $needle = "yghv_res_set_phase($($r[0].id), YGHV_RES_PHASE_ACQUIRED);"
        $found = $false
        for ($j = $i + 1; $j -le [Math]::Min($lines.Count - 1, $i + 4); $j++) {
            if ($lines[$j].IndexOf($needle, [StringComparison]::Ordinal) -ge 0) { $found = $true; break }
        }
        if (-not $found) { [void]$fails.Add("ledger TRUE at line $($i+1) ($fld) lacks nearby real $needle") }
    }
    if ($acqSites -ne 15) { [void]$fails.Add("g_entry_ledger.X = TRUE site count is $acqSites, expected 15 (13 resources; dev_inited x3, trace/affinity deferred+end)") }

    # --- each id uses ACQUIRED/QUIESCING/RELEASED as real code; no unknown setter ids ---
    $allCalls = [regex]::Matches($masked, 'yghv_res_set_phase\(\s*(YGHV_RES_[A-Z0-9_]+)\s*,\s*YGHV_RES_PHASE_(ACQUIRED|QUIESCING|RELEASED)\s*\);')
    $seenIds = @{}
    $phaseMap = @{}
    foreach ($cm in $allCalls) {
        $sid = $cm.Groups[1].Value; $ph = $cm.Groups[2].Value
        $seenIds[$sid] = $true
        if (-not $phaseMap.ContainsKey($sid)) { $phaseMap[$sid] = @{} }
        $phaseMap[$sid][$ph] = $true
    }
    foreach ($r in $stepRes) {
        if (-not $seenIds.ContainsKey($r.id)) { [void]$fails.Add("no real yghv_res_set_phase calls for $($r.id)"); continue }
        foreach ($ph in @('ACQUIRED','QUIESCING','RELEASED')) {
            if (-not $phaseMap[$r.id].ContainsKey($ph)) { [void]$fails.Add("$($r.id) never set to $ph as real code") }
        }
    }
    foreach ($k in $seenIds.Keys) { if (@($res | Where-Object { $_.id -eq $k }).Count -eq 0) { [void]$fails.Add("unknown resource id in set_phase calls: $k") } }
    # U-02: a sub-resource MUST NOT be named by any phase call. It has no rollback
    # step, so such a call would be writing a phase for a branch that does not
    # exist -- invisible at run time (g_res_phase is never read) and a lie in the
    # metadata. yghv_res_set_phase() also bounds on STEP_COUNT, which is what turns
    # 'nobody does this' into 'the id cannot be expressed'.
    foreach ($sr in $subRes) {
        if ($seenIds.ContainsKey($sr.id)) { [void]$fails.Add("$($sr.id) is a sub-resource but has yghv_res_set_phase calls; it owns no phase") }
    }
    if ($allCalls.Count -ne 45) { [void]$fails.Add("real yghv_res_set_phase call count is $($allCalls.Count), expected 45 (13 steps x 3 phases + 6 extra: dev_inited x3, trace/affinity deferred+end)") }

    # ---- U-02: the sub-resource rows must describe code that still exists ----
    #
    # A metadata row naming a function that was renamed or deleted is the exact
    # drift this ledger exists to prevent, and nothing about the C would look
    # wrong: the strings are inert. So every lifecycle name in those rows is
    # resolved against npt_core.c, and the phase story (epoch advance on merge,
    # RETIRING drain, idempotent release re-read) must be visible in its body.
    if ($null -eq $nptRaw) { [void]$fails.Add('hv/arch/npt_core.c not readable: NPT sub-resource rows cannot be verified') }
    else {
        # The row's OWN init/quiesce/fini text is what a reader trusts, and it is the
        # part that silently rots when a function is renamed: the string is inert,
        # so nothing but a gate can notice. Every C-identifier-shaped token in those
        # three fields must still exist in npt_core.c. The prefix filter is what
        # keeps the prose out ("stop", "drain", "passive" are English, not API).
        foreach ($sr in @($subRows)) {
            foreach ($field in @($sr.init, $sr.quiesce, $sr.fini)) {
                foreach ($tk in [regex]::Matches($field, '\b(?:npt_|g_npt_|Rtl|Mm|Interlocked|Ke)[A-Za-z0-9_]*')) {
                    $nm2 = $tk.Value
                    if ($nptMasked.IndexOf($nm2, [StringComparison]::Ordinal) -lt 0) {
                        [void]$fails.Add("sub-resource '$($sr.name)' row text cites ${nm2}, which is not in npt_core.c")
                    }
                }
            }
        }
        foreach ($sr in $subRes) {
            foreach ($nm in $sr.lifecycle) {
                if ($nptRaw.IndexOf($nm, [StringComparison]::Ordinal) -lt 0) {
                    [void]$fails.Add("sub-resource '$($sr.name)' names ${nm}, which does not appear in npt_core.c")
                }
            }
            foreach ($ev in $sr.evidence) {
                if ($nptMasked.IndexOf($ev, [StringComparison]::Ordinal) -lt 0) {
                    [void]$fails.Add("sub-resource '$($sr.name)' lifecycle evidence missing from npt_core.c: $ev")
                }
            }
        }
    }

    if ($fails.Count -eq 0) {
        [void]$passes.Add('resource ledger: 15 unique rows = 13 rollback steps (orders 1..13, 5 ENTRANCE before 8 DATA) + 2 NPT sub-resources')
        [void]$passes.Add("resource ledger: rollback phases QUIESCING->RELEASED cover $guardedBranches guarded branches; real normal-path block order matches rollback_order")
        [void]$passes.Add("resource ledger: $acqSites acquisition sites carry ACQUIRED within 4 lines")
        [void]$passes.Add('resource ledger: 13 step ids use ACQUIRED/QUIESCING/RELEASED (45 calls), no sub-resource id does; 5 static asserts present (incl. sizeof==56)')
    }
    if ($fails.Count -eq 0) { $passes.Add('resource ledger: NPT reserve pool + reader-epoch rows are linked to their parent step and their npt_core.c lifecycles exist') }
    return [pscustomobject]@{ passed = ($fails.Count -eq 0); passes = $passes; fails = $fails; bodyAbs = $obAbs; bodyMasked = $rb }
}

$text = [IO.File]::ReadAllText($mainPath)
# U-02: the two NPT sub-resource rows name real functions in hv/arch/npt_core.c,
# so that file is read too (raw for name presence, masked so a commented-out
# definition cannot satisfy the row).
$nptPath = Join-Path $repoRoot 'hv\arch\npt_core.c'
if (Test-Path -LiteralPath $nptPath) {
    $nptRaw = [IO.File]::ReadAllText($nptPath)
    $nptMasked = Get-CodeMasked $nptRaw
} else { $nptRaw = $null; $nptMasked = '' }
$result = Test-Ledger $text
foreach ($p in $result.passes) { Write-Host "[PASS] $p" }
foreach ($f in $result.fails) { Write-Host "[FAIL] $f" }

# --- planted-defect self-tests (in memory only; source tree never modified) ---
$selfOk = $true
$crlf = [string][char]13 + [string][char]10
$lf = [string][char]10

# Defect group 1: deleted RELEASED line (must FAIL) AND commented-out RELEASED call (must FAIL).
$line1 = '            yghv_res_set_phase(YGHV_RES_PROTECT, YGHV_RES_PHASE_RELEASED);'
$def1 = $text.Replace($line1 + $crlf, '').Replace($line1 + $lf, '')
$caught1a = $false
if ($def1 -eq $text) { Write-Host '[FAIL] self-test setup: could not remove PROTECT RELEASED line' }
else { $caught1a = -not (Test-Ledger $def1).passed }
$commented1 = '            /* yghv_res_set_phase(YGHV_RES_PROTECT, YGHV_RES_PHASE_RELEASED); */'
$def1b = $text.Replace($line1 + $crlf, $commented1 + $crlf).Replace($line1 + $lf, $commented1 + $lf)
$caught1b = $false
if ($def1b -eq $text) { Write-Host '[FAIL] self-test setup: could not comment out PROTECT RELEASED call' }
else { $caught1b = -not (Test-Ledger $def1b).passed }
if ($caught1a -and $caught1b) { Write-Host '[PASS] self-test: deleted RELEASED line and commented-out RELEASED call were both caught' }
else { Write-Host '[FAIL] self-test: missing/commented RELEASED was NOT caught (deleted=' + $caught1a + ', commented=' + $caught1b + ')'; $selfOk = $false }

# Defect group 2: descriptor order swap (must FAIL) AND swapping the whole channel_up (ENTRANCE)
# guarded block with the decoy_inited (DATA) guarded block (must FAIL).
# U-02: rows carry two link fields now, so the swap targets the order column of
# the channel_up (ENTRANCE 5) and protect_inited (DATA 6) rows by their name.
$def2 = $text.Replace('"channel_up", "features/yghv_channel.c", "yghv_channel_init", "yghv_channel_stop", "yghv_channel_stop", "channel_up bit; module g_ch_up", YGHV_RES_CLASS_ENTRANCE, 5, YGHV_RES_PARENT_NONE', '"channel_up", "features/yghv_channel.c", "yghv_channel_init", "yghv_channel_stop", "yghv_channel_stop", "channel_up bit; module g_ch_up", YGHV_RES_CLASS_ENTRANCE, 6, YGHV_RES_PARENT_NONE').Replace('"protect_inited", "protect.c", "yghv_protect_init", "yghv_protect_cleanup + yghv_bp_unload + yghv_protect_alt_cleanup", "yghv_protect_cleanup + yghv_bp_unload + yghv_protect_alt_cleanup", "protect_inited bit; alt g_npt_alt_ready", YGHV_RES_CLASS_DATA, 6, YGHV_RES_PARENT_NONE', '"protect_inited", "protect.c", "yghv_protect_init", "yghv_protect_cleanup + yghv_bp_unload + yghv_protect_alt_cleanup", "yghv_protect_cleanup + yghv_bp_unload + yghv_protect_alt_cleanup", "protect_inited bit; alt g_npt_alt_ready", YGHV_RES_CLASS_DATA, 5, YGHV_RES_PARENT_NONE')
$caught2a = $false
if ($def2 -eq $text) { Write-Host '[FAIL] self-test setup: could not swap ENTRANCE/DATA table orders' }
else { $caught2a = -not (Test-Ledger $def2).passed }
$caught2b = $false
# Locate both guarded blocks on the masked function body, map to raw offsets, swap whole if-block text.
$resCh = Test-Ledger $text
$maskedNow = Get-CodeMasked $text
$rbStart = $maskedNow.IndexOf('static void yghv_entry_rollback', [StringComparison]::Ordinal)
$ob = $maskedNow.IndexOf('{', $rbStart)
$rbMasked = Get-BraceBlock $maskedNow $ob
$rangeOf = {
    param([string]$field)
    $mm = [regex]::Match($rbMasked, 'if\s*\(\s*g_entry_ledger\.' + $field + '\s*\)')
    if (-not $mm.Success) { return $null }
    $ob2 = $rbMasked.IndexOf('{', $mm.Index + $mm.Length)
    $blk = Get-BraceBlock $rbMasked $ob2
    if ($null -eq $blk) { return $null }
    return [pscustomobject]@{ start = $ob + $mm.Index; end = $ob + $ob2 + $blk.Length - 1 }
}
$rCh = & $rangeOf 'channel_up'
$rDe = & $rangeOf 'decoy_inited'
if ($null -eq $rCh -or $null -eq $rDe -or $rCh.start -lt 0 -or $rDe.start -lt $rCh.end) { Write-Host '[FAIL] self-test setup: could not locate channel_up/decoy_inited blocks for swap' }
else {
    $blkCh = $text.Substring($rCh.start, $rCh.end - $rCh.start + 1)
    $blkDe = $text.Substring($rDe.start, $rDe.end - $rDe.start + 1)
    $def2b = $text.Substring(0, $rCh.start) + $blkDe + $text.Substring($rCh.end + 1, $rDe.start - $rCh.end - 1) + $blkCh + $text.Substring($rDe.end + 1)
    $resSwap = Test-Ledger $def2b
    $caught2b = -not $resSwap.passed
    if (-not $caught2b) { Write-Host ('[FAIL] self-test: swapped channel_up/decoy_inited blocks were NOT caught') }
}
if ($caught2a -and $caught2b) { Write-Host '[PASS] self-test: table order swap and channel_up<->decoy_inited rollback block swap were both caught' }
else { Write-Host '[FAIL] self-test: order/block swap was NOT caught (table=' + $caught2a + ', blocks=' + $caught2b + ')'; $selfOk = $false }

# Defect group 3 (U-02): the two new sub-resource rows must be able to FAIL.
# Planting a defect only in the checker and never in the data is how a gate ends
# up green for years: these three mutations are the exact drift the rows exist to
# catch, and each must be caught by a DIFFERENT rule.
$caught3a = $false; $caught3b = $false; $caught3c = $false

# 3a: a phase call on a sub-resource id (the state the STEP_COUNT split forbids).
$anchor3a = "yghv_res_set_phase(YGHV_RES_NPT, YGHV_RES_PHASE_ACQUIRED);"
$plant3a  = "yghv_res_set_phase(YGHV_RES_NPT_READER_SLOTS, YGHV_RES_PHASE_ACQUIRED);"
$def3a = $text.Replace($anchor3a, $plant3a)
if ($def3a -eq $text) { Write-Host '[FAIL] self-test setup: could not plant a phase call on YGHV_RES_NPT_READER_SLOTS' }
else { $caught3a = -not (Test-Ledger $def3a).passed }

# 3b: a sub-resource row pointed at a parent step that does not exist.
$def3b = $text.Replace('YGHV_RES_CLASS_DATA, 9, YGHV_RES_RESERVE, YGHV_RES_RESERVE },', 'YGHV_RES_CLASS_DATA, 9, YGHV_RES_TRACE, YGHV_RES_RESERVE },')
if ($def3b -eq $text) { Write-Host '[FAIL] self-test setup: could not break the reserve pool parent link' }
else { $caught3b = -not (Test-Ledger $def3b).passed }

# 3c: a sub-resource row claiming a lifecycle name npt_core.c does not contain.
$def3c = $text.Replace('"npt_reserve_init", "npt_reserve_topup stop', '"npt_reserve_init_v2", "npt_reserve_topup stop')
if ($def3c -eq $text) { Write-Host '[FAIL] self-test setup: could not rename the reserve pool init' }
else { $caught3c = -not (Test-Ledger $def3c).passed }

if ($caught3a -and $caught3b -and $caught3c) { Write-Host '[PASS] self-test: sub-resource phase call, broken parent link and a lifecycle name absent from npt_core.c were all caught' }
else { Write-Host '[FAIL] self-test: sub-resource linkage defects were NOT caught (phase=' + $caught3a + ', parent=' + $caught3b + ', lifecycle=' + $caught3c + ')'; $selfOk = $false }

if (-not $result.passed -or -not $selfOk) { exit 1 }
Write-Host '[PASS] resource ledger: owner/phase metadata ledger is consistent'
exit 0
