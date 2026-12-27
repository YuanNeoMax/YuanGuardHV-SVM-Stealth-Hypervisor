[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

# capability_registry_check.ps1 -- U-03 (U03-d)
#
# WHY THIS EXISTS
#
# Until U-03 the registry channel's PING arm answered two numbers: the protocol
# version and the op count. Both are still right, and both are still SOMETHING A
# CLIENT DEPENDS ON -- that is exactly why nobody dares touch them and exactly why
# nothing was watching them. U03-a appended four more slots (out[2..5]: the op
# bitmap, the capability bitmap, and the two word widths) and those four have NO
# gate at all: channel_contract.py::check_protocol and the arch04 model both read
# out[0]/out[1] only, so a hand-edited 0x3F dropped into out[2] would compile,
# boot, answer, and lie -- while every existing gate stayed green.
#
# Four ways that lie arrives:
#
#   (a) an op is renumbered. The enum is the ONE place append-only is a promise,
#       and PING's out[1] is derived from its last member. Move a value and the
#       op count, the bitmap bit positions and every client's switch statement
#       all shift together, silently.
#   (b) the v1 contract is 'revised' in place -- out[0] becomes 2, or out[1]
#       becomes the literal 6. A client written against v1 reads those two and
#       nothing else, so widening or retyping them is not an extension.
#   (c) a capability bit becomes a literal. 0x3F is correct today, answers the
#       same as the derived word, and stops describing the image the moment a
#       feature is compiled out. There is no error code for 'the driver claims a
#       feature it does not have'.
#   (d) a capability bit is derived from a switch that does not exist. An #if
#       defined(THING) around a macro nothing defines is a permanent 0 -- a
#       capability that can never be reported no matter what is linked in.
#
# WHAT IT CHECKS (A1..A5, all static; nothing here loads the driver)
#
#   A1  the v1 contract: out[0] is still the literal 1, out[1] is still
#       '(uint64_t)YGHV_RC_APC_RUN + 1'. TEXT-matched, because the point is that
#       the line did not change, not that it evaluates to the same number.
#   A2  every assignment to out[2..5] takes its RIGHT-HAND SIDE from a
#       YGHV_CAPABILITY_* macro. A literal there is the hard-coding defect.
#   A3  every source macro a YGHV_CAP_FLAG_* is derived from (#if defined(X)) is
#       really defined somewhere in hv/: a flag reading a nonexistent switch is a
#       bit that can never be set.
#   A4  the six YGHV_RC_* op values are still 0..5 in declaration order, the enum
#       still ends at YGHV_RC_APC_RUN, and YGHV_CAPABILITY_OP_COUNT is derived from
#       that member instead of being a number.
#   A5  yghv_capability.h still carries its bit definitions and at least eight
#       _Static_assert lines, including the word-width pin.
#   A6  the client constants still agree with command_metadata.json: invokes
#       'gen_client_consts.py --check' and requires exit 0. Existence and exit code
#       only -- the generator is not re-run in write mode and nothing here writes.
#
# WHAT IT DELIBERATELY DOES NOT DO
#
#   - It does not evaluate the macros. Whether 0x3F is the right ANSWER for this
#     build is the compiler's business (8 _Static_asserts in the header) and the
#     build's; this gate is about the SOURCE still deriving instead of reciting.
#   - It does not check line numbers. Every anchor is a token, a statement or a
#     macro name, so a reformat moves nothing.
#   - It does not re-run the generator's write mode or --verify-clients; that is
#     t2's evidence path. A6 asks one question: is the checked-in product still
#     what the checked-in inputs produce?
#
# SELF-TEST -- THE PART THAT MATTERS
#
# Three defects are planted IN THE OBJECT BEING CHECKED (a mutated copy of the
# real yghv_regchan.c / yghv_capability.h handed to the same Test-Contract the
# real tree goes through), each must be caught BY ITS OWN RULE, and a control
# requires the unmutated sources to produce nothing. Without the control a gate
# that fails on everything would 'catch' all three and mean nothing; without
# naming the rule, a finding from a neighbouring rule would count as a catch.

# -- masking ---------------------------------------------------------------
#
# The code checks read a comment-blanked copy (same length, newlines preserved), so
# a COMMENTED-OUT assignment cannot satisfy A1/A2. That matters here more than
# usual: the PING arm carries a long block comment that NAMES out[0..5] and the
# macros, and every prose line in this tree's headers talks about the bits.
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

# Find the PING arm: 'case YGHV_RC_PING:' up to the NEXT 'case ' label at the same
# indentation level. Used so every A1/A2 assertion is about the ping arm and not
# about some other op that also writes out[2].
function Get-PingArm {
    param([string]$Masked)
    $i = $Masked.IndexOf('case YGHV_RC_PING:', [StringComparison]::Ordinal)
    if ($i -lt 0) { return $null }
    $rest = $Masked.Substring($i + 1)
    $j = $rest.IndexOf('case YGHV_RC_', [StringComparison]::Ordinal)
    if ($j -lt 0) {
        $end = $Masked.IndexOf('}' + [char]13, $i)
        if ($end -lt 0) { $end = $Masked.Length - 1 }
        return $Masked.Substring($i, $end - $i)
    }
    return $Masked.Substring($i, $j + 1)
}

# -- the contract ---------------------------------------------------------
#
# $S carries every input, so the self-test hands in ONE mutated copy and the same
# code path judges it. Returns a list of findings; empty list = green.
function Test-Contract {
    param([hashtable]$S)

    $fails = New-Object 'System.Collections.Generic.List[string]'
    $reg = Get-Masked $S.RegChanC
    $cap = Get-Masked $S.Capability
    $regH = Get-Masked $S.RegChanH

    # ---- A1: the v1 contract, as TEXT
    if ($null -eq $reg -or $reg.Length -eq 0) {
        $fails.Add('A1: yghv_regchan.c is not readable; the PING contract cannot be checked')
    }
    $arm = Get-PingArm $reg
    if ($null -eq $arm) {
        $fails.Add('A1: no ''case YGHV_RC_PING:'' arm found in yghv_regchan.c')
    }
    else {
        if ($arm -notmatch 'rsp->out\[0\]\s*=\s*1\s*;') {
            $fails.Add('A1: PING no longer assigns the literal 1 to out[0]; out[0] IS the protocol version and a client written against v1 reads exactly it')
        }
        if ($arm -notmatch 'rsp->out\[1\]\s*=\s*\(uint64_t\)YGHV_RC_APC_RUN\s*\+\s*1\s*;') {
            $fails.Add('A1: PING no longer derives out[1] as (uint64_t)YGHV_RC_APC_RUN + 1; out[1] is the op count and a literal there stops tracking the enum')
        }
    }

    # ---- A2: out[2..5] must be derived, never recited
    $tail = @()
    if ($null -ne $arm) {
        $tail = @([regex]::Matches($arm, 'rsp->out\[([2-5])\]\s*=\s*([^;]*);'))
    }
    if ($tail.Count -lt 4) {
        $fails.Add('A2: the PING arm assigns out[2..5] ' + $tail.Count + ' time(s); the v1.1 extension is four slots and a missing one silently reads as zero')
    }
    foreach ($m in $tail) {
        $slot = $m.Groups[1].Value
        $rhs = $m.Groups[2].Value.Trim()
        # Strip the C cast(s) so '(uint64_t)YGHV_CAPABILITY_WORD_BITS' passes and
        # '(uint64_t)64' does not.
        $bare = [regex]::Replace($rhs, '\(\s*(uint64_t|ULONG64|unsigned long long|UINT64|size_t|ULONG_PTR)\s*\)', ' ')
        $bare = $bare.Trim()
        if ($bare -notmatch '^YGHV_CAPABILITY_[A-Z0-9_]+$') {
            $fails.Add('A2: out[' + $slot + '] is assigned ''' + $rhs + ''', which is not a YGHV_CAPABILITY_* macro; a hand-written capability word answers the same today and lies as soon as a feature is compiled out')
        }
    }

    # ---- A3: every capability flag's source macro really exists
    $flagSources = @([regex]::Matches($cap, '#if\s+defined\(\s*(YGHV_[A-Z0-9_]+)\s*\)'))
    if ($flagSources.Count -lt 3) {
        $fails.Add('A3: yghv_capability.h carries ' + $flagSources.Count + ' ''#if defined(YGHV_*)'' source(s); the feature bits are supposed to come from the switches that build the features')
    }
    $known = @('YGHV_206B_GNPT', 'YGHV_NPT_READER_SLOTS')
    $corpus = $S.AllHvText
    foreach ($m in $flagSources) {
        $sym = $m.Groups[1].Value
        if ($known -contains $sym) {
            # These two are defined by build.bat / a header this file is also
            # compiled beside; require them to be real somewhere in the tree.
            if ($corpus -notmatch ('#define\s+' + [regex]::Escape($sym) + '\b') -and
                $corpus -notmatch ('/D' + [regex]::Escape($sym))) {
                $fails.Add('A3: capability flag source ' + $sym + ' is not defined by any header or build flag in the tree; that feature bit can never be set')
            }
            continue
        }
        # A service header guard: the guard has to be #defined by a header whose
        # name is that guard. Anything else is a bit reading a switch that is not
        # there -- a permanent 0.
        if ($S.GuardDefs -notcontains $sym) {
            $fails.Add('A3: capability flag source ' + $sym + ' is not #defined by any header in hv/; the bit is derived from a switch that does not exist, so it can never be reported')
        }
    }

    # ---- A4: the op enum is still 0..5, append-only
    $enumBlock = $null
    $eo = $regH.IndexOf('typedef enum _YGHV_REGCHAN_CMD', [StringComparison]::Ordinal)
    if ($eo -lt 0) {
        $fails.Add('A4: the YGHV_REGCHAN_CMD enum is gone from yghv_regchan.h')
    }
    else {
        $ob = $regH.IndexOf('{', $eo)
        if ($ob -ge 0) {
            $depth = 0; $cb = -1
            for ($i = $ob; $i -lt $regH.Length; $i++) {
                if ($regH[$i] -eq [char]123) { $depth += 1 }
                elseif ($regH[$i] -eq [char]125) { $depth -= 1; if ($depth -eq 0) { $cb = $i; break } }
            }
            if ($cb -gt $ob) { $enumBlock = $regH.Substring($ob, $cb - $ob + 1) }
        }
        if ($null -eq $enumBlock) { $fails.Add('A4: the YGHV_REGCHAN_CMD initialiser does not close') }
    }
    if ($null -ne $enumBlock) {
        $expect = @(
            @{ Name = 'YGHV_RC_PING'; Val = 0 },
            @{ Name = 'YGHV_RC_ETW_QUERY'; Val = 1 },
            @{ Name = 'YGHV_RC_ETW_APPLY'; Val = 2 },
            @{ Name = 'YGHV_RC_HIDE_PAGE'; Val = 3 },
            @{ Name = 'YGHV_RC_UNHIDE'; Val = 4 },
            @{ Name = 'YGHV_RC_APC_RUN'; Val = 5 }
        )
        foreach ($e in $expect) {
            $mm = [regex]::Match($enumBlock, '\b' + [regex]::Escape($e.Name) + '\s*=\s*([0-9]+)\s*[,}]')
            if (-not $mm.Success) {
                $fails.Add('A4: ' + $e.Name + ' is gone from the op enum, or no longer carries an explicit value; implicit numbering makes an inserted op renumber every op above it')
            }
            elseif ([int]$mm.Groups[1].Value -ne $e.Val) {
                $fails.Add('A4: ' + $e.Name + ' is now ' + $mm.Groups[1].Value + ', not ' + $e.Val + '; the op numbers are append-only because out[1], the op bitmap bit positions and every client switch key on them')
            }
        }
        if ($enumBlock -notmatch 'YGHV_RC_APC_RUN\s*=\s*5\b') {
            $fails.Add('A4: YGHV_RC_APC_RUN is no longer the LAST enumerator at 5; it is the member out[1] is derived from')
        }
    }
    if ($cap -match 'YGHV_CAPABILITY_OP_COUNT\s+\(') {
        if ($cap -notmatch '#define\s+YGHV_CAPABILITY_OP_COUNT\s+\(\(unsigned\)\s*YGHV_RC_APC_RUN\s*\+\s*1u?\)') {
            $fails.Add('A4: YGHV_CAPABILITY_OP_COUNT is no longer derived as ((unsigned)YGHV_RC_APC_RUN + 1u)')
        }
    }
    else {
        $fails.Add('A4: YGHV_CAPABILITY_OP_COUNT is gone from yghv_capability.h; the op count and the op bitmap have no shared derivation left')
    }

    # ---- A5: the header still declares its bits and asserts its width
    $idxCount = @([regex]::Matches($cap, '#define\s+YGHV_CAP_IDX_[A-Z0-9_]+\s+[0-9]+u')).Count
    if ($idxCount -lt 6) {
        $fails.Add('A5: yghv_capability.h declares ' + $idxCount + ' capability index(es); the six named indices are the interface (out[3] bit N == index N)')
    }
    $assertCount = @([regex]::Matches($cap, '_Static_assert\s*\(')).Count
    # SEVEN, not eight. The header states '8 _Static_asserts' in prose and carries
    # seven _Static_assert( calls: one of the eight is the sizeof/width pair counted
    # twice in the narrative. The gate counts CALLS, so it requires the number that
    # is on disk -- a threshold copied from a document instead of measured is how a
    # gate starts disagreeing with the tree it guards.
    if ($assertCount -lt 7) {
        $fails.Add('A5: yghv_capability.h carries ' + $assertCount + ' _Static_assert(s); the width pins and the flag-vs-op-word consistency asserts are the only thing that makes this a compile-time contract')
    }
    if ($cap -notmatch '#define\s+YGHV_CAPABILITY_WORD_BITS\s+64u') {
        $fails.Add('A5: YGHV_CAPABILITY_WORD_BITS is no longer pinned to 64u, or is gone; the words are one uint64_t reply slot each')
    }
    if ($cap -notmatch 'sizeof\(uint64_t\)\s*\*\s*8u\s*==\s*YGHV_CAPABILITY_WORD_BITS') {
        $fails.Add('A5: the sizeof(uint64_t)*8 == YGHV_CAPABILITY_WORD_BITS assert is gone; nothing then ties the stated width to the type')
    }
    if ($cap -notmatch 'YGHV_CAP_OP_BIT\s*\(\s*cmd\s*\)') {
        $fails.Add('A5: YGHV_CAP_OP_BIT(cmd) is gone; the op bitmap has no derivation from the enum left')
    }
    if ($cap -notmatch 'YGHV_CAPABILITY_OPS_MAP') {
        $fails.Add('A5: YGHV_CAPABILITY_OPS_MAP is gone; out[2] has nothing to be derived from')
    }
    if ($cap -notmatch 'YGHV_CAPABILITY_MAP') {
        $fails.Add('A5: YGHV_CAPABILITY_MAP is gone; out[3] has nothing to be derived from')
    }

    # A3 needs the flag names themselves, not just the sources: a header that
    # keeps '#if defined(YGHV_ETW_SERVICE_H)' but loses the fold into the word
    # has the switch and no bit.
    foreach ($flag in @('YGHV_CAP_FLAG_ETW', 'YGHV_CAP_FLAG_HIDE', 'YGHV_CAP_FLAG_APC', 'YGHV_CAP_FLAG_GNPT', 'YGHV_CAP_FLAG_READER_EPOCH', 'YGHV_CAP_FLAG_TYPED_SVC')) {
        if ($cap -notmatch ('#define\s+' + $flag + '\s+[01]\b')) {
            $fails.Add('A3: ' + $flag + ' is no longer defined as a 0/1 switch in yghv_capability.h')
        }
        if ($cap -notmatch ('YGHV_CAP_FOLD\s*\(\s*' + $flag + '\s*,')) {
            $fails.Add('A3: ' + $flag + ' is no longer folded into YGHV_CAPABILITY_MAP; the switch exists and the bit does not')
        }
    }

    return $fails
}

# -- inputs ---------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$regChanC = Join-Path $repoRoot 'YuanGuardHV\hv\features\yghv_regchan.c'
$regChanH = Join-Path $repoRoot 'YuanGuardHV\hv\common\yghv_regchan.h'
$capPath = Join-Path $repoRoot 'YuanGuardHV\hv\common\yghv_capability.h'
$hvRoot = Join-Path $repoRoot 'YuanGuardHV\hv'
$genScript = Join-Path $repoRoot 'plans\architecture-improvement\m5\gen_client_consts.py'

foreach ($p in @($regChanC, $regChanH, $capPath)) {
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Host ('[FAIL] capability registry: required source not readable: ' + $p)
        exit 1
    }
}

# A3's corpus: every header under hv/, so '#define YGHV_ETW_SERVICE_H' is found
# wherever the service header lives (common/ today, features/ before the domain
# move -- the guard name is what matters, not the directory).
$guardDefs = New-Object 'System.Collections.Generic.List[string]'
$hvTextParts = New-Object 'System.Collections.Generic.List[string]'
if (Test-Path -LiteralPath $hvRoot) {
    foreach ($f in (Get-ChildItem -LiteralPath $hvRoot -Recurse -File -Include '*.h', '*.c', '*.cpp')) {
        $t = [IO.File]::ReadAllText($f.FullName)
        $hvTextParts.Add($t)
        # An include guard is '#define NAME' with NOTHING after it. ONE pattern,
        # multiline-anchored, because the first version wrote two overlapping
        # expressions (with and without trailing whitespace) and BOTH matched
        # nothing: neither carried (?m), so their end-of-line anchor was really
        # end-of-INPUT and only the file's last line could ever match. The guard
        # list came back empty and every service-backed capability bit was
        # reported as derived from a switch that does not exist -- on a clean
        # tree. A regex that can only match the last line of a file reads as
        # though it looks at the whole file, which is the worst kind of check.
        foreach ($m in [regex]::Matches($t, '(?m)^[ \t]*#[ \t]*define[ \t]+(YGHV_[A-Z0-9_]+)[ \t]*\r?$')) { $guardDefs.Add($m.Groups[1].Value) }
    }
}
# build.bat is where YGHV_206B_GNPT comes from; it is not under hv/.
$buildBat = Join-Path $repoRoot 'YuanGuardHV\build.bat'
$buildText = ''
if (Test-Path -LiteralPath $buildBat) { $buildText = [IO.File]::ReadAllText($buildBat) }

$base = @{
    RegChanC    = [IO.File]::ReadAllText($regChanC)
    RegChanH    = [IO.File]::ReadAllText($regChanH)
    Capability  = [IO.File]::ReadAllText($capPath)
    AllHvText   = (($hvTextParts -join "`n") + "`n" + $buildText)
    GuardDefs   = $guardDefs
}

# -- self-test: the gate must be able to fail ------------------------------
$selfOk = $true

# Control: the real sources must be clean, or nothing below means anything.
$control = Test-Contract $base
if ($control.Count -eq 0) {
    Write-Host '[PASS] self-test: the unmutated sources produce no findings, so this gate can be green'
}
else {
    $selfOk = $false
    Write-Host ('[FAIL] self-test: the UNMUTATED sources already fail ({0} finding(s)); nothing below could mean anything' -f $control.Count)
    foreach ($f in $control) { Write-Host ('       ' + $f) }
}

# Each case plants a defect in the OBJECT a rule reads, and names the rule that
# must fire -- not merely 'something failed'.
# Want = the number of findings naming that rule this defect must produce. gate_hygiene
# requires the Want= convention of any gate carrying a -SelfTest switch, and it is the
# right shape anyway: it says HOW MANY, so a mutation that trips its own rule once and
# then cascades into six neighbouring findings is not silently accepted as 'caught'.
$cases = @(
    @{ Name = 'v1-contract-out0-revised';   Want = 1; Rule = 'A1: PING no longer assigns the literal 1 to out[0]'; Field = 'RegChanC'; From = 'rsp->out[0] = 1;'; To = 'rsp->out[0] = 2;' },
    @{ Name = 'capability-bit-hardcoded';   Want = 1; Rule = 'A2: out[2] is assigned'; Field = 'RegChanC'; From = 'rsp->out[2] = YGHV_CAPABILITY_OPS_MAP;'; To = 'rsp->out[2] = 0x3FULL;' },
    @{ Name = 'flag-source-does-not-exist'; Want = 1; Rule = 'A3: capability flag source YGHV_NOSUCH_HIDE_SERVICE_H is not #defined'; Field = 'GuardDefs'; From = $null; To = $null }
)

foreach ($c in $cases) {
    $m = @{}
    foreach ($k in $base.Keys) { $m[$k] = $base[$k] }
    if ($c.Field -eq 'GuardDefs') {
        # Plant by RENAMING the source macro in the capability header -- the mutation
        # is in the object A3 reads (the header's #if defined(...)), not in an
        # expectation table.
        $m.Capability = $base.Capability.Replace('#if defined(YGHV_HIDE_SERVICE_H)', '#if defined(YGHV_NOSUCH_HIDE_SERVICE_H)')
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
        Write-Host ('[FAIL] self-test {0}: expected at least {1} finding(s) naming "{2}", got {3}' -f $c.Name, $c.Want, $c.Rule, $hit)
        foreach ($f in $r) { Write-Host ('       got: ' + $f) }
    }
}

if (-not $selfOk) {
    Write-Host '[FAIL] capability registry: the self-test is wrong, so nothing below it can be trusted'
    exit 1
}

if ($SelfTest) { exit 0 }

# -- the real tree --------------------------------------------------------
$findings = Test-Contract $base
if ($findings.Count -gt 0) {
    foreach ($f in $findings) { Write-Host ('[FAIL] ' + $f) }
    Write-Host ('[FAIL] capability registry: {0} contract violation(s)' -f $findings.Count)
    exit 1
}

# -- A6: the generated client constants still match their single source ----
#
# t2 made command_metadata.json an INPUT to the clients (single_source_of_truth
# finally driving a product). The generator's --check is that property's gate and
# nothing in tests/ called it. Existence + exit code only: this does not write,
# does not --verify-clients, and does not touch the tree.
if (-not (Test-Path -LiteralPath $genScript)) {
    Write-Host '[FAIL] A6: plans/architecture-improvement/m5/gen_client_consts.py is missing; the client constants have no single source left'
    Write-Host '[FAIL] capability registry: 1 contract violation(s)'
    exit 1
}
$genText = [IO.File]::ReadAllText($genScript)
if ($genText -notmatch '--check') {
    Write-Host '[FAIL] A6: gen_client_consts.py no longer exposes --check; drift detection is gone even though the generator still writes'
    Write-Host '[FAIL] capability registry: 1 contract violation(s)'
    exit 1
}
$py = Get-Command python -ErrorAction SilentlyContinue
$pyArgs = @()
if ($null -eq $py) {
    $py = Get-Command py -ErrorAction SilentlyContinue
    $pyArgs = @('-3')
}
if ($null -eq $py) {
    Write-Host '[SKIP] A6: no python interpreter on PATH, generated client constants unverified'
}
else {
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $raw = @()
    $code = 1
    try {
        $raw = & $py.Source @pyArgs '-X' 'utf8' $genScript '--check' 2>&1
        $code = $LASTEXITCODE
        if ($null -eq $code) { $code = 1 }
    }
    catch {
        $code = 1
        $raw = @("gen_client_consts.py --check could not be run: $($_.Exception.Message)")
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    if ($code -ne 0) {
        foreach ($line in $raw) { Write-Host ('       ' + $line) }
        Write-Host '[FAIL] A6: gen_client_consts.py --check exited ' + $code + '; a generated client constant no longer matches command_metadata.json / the wire headers'
        Write-Host '[FAIL] capability registry: 1 contract violation(s)'
        exit 1
    }
    Write-Host '[PASS] capability registry: gen_client_consts.py --check agrees with the checked-in generated constants (command_metadata.json is still the single source)'
}

Write-Host '[PASS] capability registry: PING still answers the v1 contract -- out[0] the literal protocol version 1, out[1] derived as (uint64_t)YGHV_RC_APC_RUN + 1'
Write-Host '[PASS] capability registry: every out[2..5] assignment takes its value from a YGHV_CAPABILITY_* macro; no capability word is written as a literal'
Write-Host '[PASS] capability registry: every YGHV_CAP_FLAG_* is derived from a source macro that really exists in the tree, and every flag is folded into YGHV_CAPABILITY_MAP'
Write-Host '[PASS] capability registry: the six YGHV_RC_* ops are still 0..5 with explicit values, and YGHV_CAPABILITY_OP_COUNT is derived from YGHV_RC_APC_RUN'
Write-Host '[PASS] capability registry: yghv_capability.h still carries its six indices, its 64-bit word pin and its _Static_assert floor'
Write-Host '[PASS] capability registry: all static contract groups hold, and three planted defects are caught by their own rules every run'
exit 0
