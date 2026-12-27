[CmdletBinding()]
param(
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

# vmexit_route_meta_check.ps1 -- U-04 (U04-c)
#
# WHY THIS EXISTS
#
# U-04 keeps SvHandleVmExit as an explicit switch (plans/architecture-improvement/README.md:847-852:
# no hot-path function-pointer table). U04-a added a TEST/DOCUMENTATION metadata table,
# plans/architecture-improvement/m2/vmexit_route_table.json, with one row per exit type. A table
# that is only correct on the day it was written is a new way to lie about the switch: add a case
# and the table silently misses it; edit a macro value and the table silently disagrees.
#
# This gate locks the two sides together, statically and in both directions. It never loads the
# driver, never builds, never writes to the tree.
#
# WHAT IT CHECKS (all static; comments and string literals are masked before any C token check)
#
#   A1  forward: every row's exit_name has a matching "case VMEXIT_*:" label in the
#       SvHandleVmExit switch (yghv_hv.cpp). 38 rows -> 38 labels today.
#   A2  reverse: every "case VMEXIT_*:" label at switch depth has a row in the table.
#       A new case without a row is red; a row without a case is A1.
#   A3  exit_value: each row's exit_value (and exit_value_int / exit_value_preprocessed when
#       present) equals the integer value of the #define VMEXIT_* macro, resolved in the
#       include order yghv_hv.cpp uses: svm_defs.h first (via npt.h), then yghv_hv.hpp
#       (which redefines several VMEXIT_* names to the same values; C4005). Aliases such as
#       VMEXIT_CPUID -> SVM_EXIT_CPUID -> 0x72 and expressions like (SVM_EXIT_EXCEPTION_BASE + 1)
#       are expanded; the last definition in include order wins, as it does in the compiler.
#   A4  rip_class: each row's rip_class is one of INJECT / ADVANCE / HOLD and equals the class
#       that exit_rip_contract.ps1 assigns in its three explicit lists (injectCases 4,
#       holdCases 3, advanceCases 31). The lists are read from the script TEXT, never dot-sourced.
#   A5  handler: when handler is non-null it must be a Sv* name and must really be CALLED in the
#       masked switch body of that case's fallthrough group. A null handler requires a non-empty
#       inline_handler tagged "inline:".
#   A6  the switch still has its "default:" label at switch depth (the unhandled-exit fatal path).
#
# WHAT IT DELIBERATELY DOES NOT DO
#
#   - It does not read the JSON source_line / handler_call_line numbers as truth: line numbers
#     move when any file above them is edited. Anchors are tokens and labels.
#   - It does not execute the driver or the preprocessor; macro values are resolved by the small
#     evaluator below from the two headers in include order.
#
# SELF-TEST -- THE PART THAT MATTERS
#
# Defects are planted IN THE OBJECT BEING CHECKED (mutated copies of the real JSON text / C++
# text handed to the same Test-Contract the real tree goes through). Each planted defect must be
# caught BY ITS OWN RULE and must produce exactly its own finding count; the unmutated inputs
# are the control and must produce zero findings.

# -- masking ---------------------------------------------------------------
#
# Same-length copy with comments and string/char literal contents blanked and newlines kept, so
# a case label or a handler call inside a comment can never satisfy a rule.
function Get-Masked {
    param([string]$Text)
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

# -- #define table of one header ------------------------------------------
function Get-DefineTable {
    param([string]$Text)
    $defs = @{}
    if ([string]::IsNullOrEmpty($Text)) { return $defs }
    $masked = Get-Masked $Text
    $bs = [string][char]92
    $lf = [string][char]10
    $cr = [string][char]13
    $joined = $masked.Replace($bs + $cr + $lf, ' ').Replace($bs + $lf, ' ')
    foreach ($line in ($joined -split [char]10)) {
        $m = [regex]::Match($line, '^[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)(\([^)]*\))?[ \t]*(.*)$')
        if (-not $m.Success) { continue }
        $name = $m.Groups[1].Value
        if ($m.Groups[2].Success) { $defs[$name] = $null; continue }
        $body = $m.Groups[3].Value.Trim()
        if ($body -eq '') { $defs[$name] = $null; continue }
        $defs[$name] = $body
    }
    return $defs
}

# -- integer macro evaluator ------------------------------------------------
#
# Just enough C for the VMEXIT_* headers: hex/decimal literals with optional U/L suffixes,
# object-like aliases, parentheses, unary + - ~ and the arithmetic / bitwise operators.
$script:MacroTable = @{}
$script:MacroCache = @{}
$script:ExprText = ''
$script:ExprPos = 0

function Convert-MacroLiteral {
    param([string]$Token)
    $t = $Token -replace '(?i)(ull|llu|ul|lu|u|l)$', ''
    if ($t -match '^0[xX][0-9A-Fa-f]+$') { return [int64][Convert]::ToInt64($t.Substring(2), 16) }
    if ($t -match '^[0-9]+$') { return [int64]$t }
    return $null
}

function Expand-MacroBody {
    param([string]$Body, [hashtable]$Active)
    $rx = [regex]'(?i)0x[0-9a-f]+[ul]*|[0-9]+[ul]*|[A-Za-z_][A-Za-z0-9_]*'
    $sb = New-Object System.Text.StringBuilder
    $pos = 0
    foreach ($m in $rx.Matches($Body)) {
        [void]$sb.Append($Body.Substring($pos, $m.Index - $pos))
        $tok = $m.Value
        if ($tok -match '^[0-9]') {
            [void]$sb.Append($tok)
        }
        else {
            $v = Resolve-MacroInt -Name $tok -Active $Active
            if ($null -eq $v) { return $null }
            [void]$sb.Append('(').Append(([int64]$v).ToString([Globalization.CultureInfo]::InvariantCulture)).Append(')')
        }
        $pos = $m.Index + $m.Length
    }
    [void]$sb.Append($Body.Substring($pos))
    return $sb.ToString()
}

function Resolve-MacroInt {
    param([string]$Name, [hashtable]$Active)
    if ($script:MacroCache.ContainsKey($Name)) { return $script:MacroCache[$Name] }
    if (-not $script:MacroTable.ContainsKey($Name)) { return $null }
    $body = $script:MacroTable[$Name]
    if ($null -eq $body) { return $null }
    if ($Active.ContainsKey($Name)) { return $null }
    $Active[$Name] = $true
    $val = $null
    try {
        $expanded = Expand-MacroBody -Body $body -Active $Active
        if ($null -ne $expanded) { $val = Invoke-ExprEval -Expr $expanded }
    }
    catch {
        $val = $null
    }
    finally {
        $Active.Remove($Name)
    }
    if ($null -ne $val) { $script:MacroCache[$Name] = $val }
    return $val
}

function Move-ExprWs {
    while ($script:ExprPos -lt $script:ExprText.Length -and [char]::IsWhiteSpace($script:ExprText[$script:ExprPos])) { $script:ExprPos++ }
}

function Read-ExprPrimary {
    Move-ExprWs
    if ($script:ExprPos -ge $script:ExprText.Length) { throw 'unexpected end of macro expression' }
    $c = $script:ExprText[$script:ExprPos]
    if ($c -eq [char]40) {
        $script:ExprPos++
        $v = Read-ExprOr
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length -or $script:ExprText[$script:ExprPos] -ne [char]41) { throw 'missing )' }
        $script:ExprPos++
        return $v
    }
    $m = [regex]::Match($script:ExprText.Substring($script:ExprPos), '^(0[xX][0-9A-Fa-f]+[uUlL]*|[0-9]+[uUlL]*)')
    if (-not $m.Success) { throw 'not a number' }
    $script:ExprPos += $m.Length
    return (Convert-MacroLiteral $m.Value)
}

function Read-ExprUnary {
    Move-ExprWs
    if ($script:ExprPos -lt $script:ExprText.Length) {
        $c = $script:ExprText[$script:ExprPos]
        if ($c -eq [char]43) { $script:ExprPos++; return (Read-ExprUnary) }
        if ($c -eq [char]45) { $script:ExprPos++; return (-(Read-ExprUnary)) }
        if ($c -eq [char]126) { $script:ExprPos++; return (-bnot (Read-ExprUnary)) }
    }
    return (Read-ExprPrimary)
}

function Read-ExprMul {
    $v = Read-ExprUnary
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length) { break }
        $c = $script:ExprText[$script:ExprPos]
        if ($c -eq [char]42 -or $c -eq [char]47 -or $c -eq [char]37) {
            $script:ExprPos++
            $r = Read-ExprUnary
            if ($c -eq [char]42) { $v = [int64]($v * $r) }
            elseif ($c -eq [char]47) { $v = [int64][Math]::Truncate([double]$v / [double]$r) }
            else { $v = [int64]($v % $r) }
            continue
        }
        break
    }
    return $v
}

function Read-ExprAdd {
    $v = Read-ExprMul
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length) { break }
        $c = $script:ExprText[$script:ExprPos]
        if ($c -eq [char]43 -or $c -eq [char]45) {
            $script:ExprPos++
            $r = Read-ExprMul
            if ($c -eq [char]43) { $v = [int64]($v + $r) } else { $v = [int64]($v - $r) }
            continue
        }
        break
    }
    return $v
}

function Read-ExprShift {
    $v = Read-ExprAdd
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos + 1 -ge $script:ExprText.Length) { break }
        $c = $script:ExprText[$script:ExprPos]
        $d = $script:ExprText[$script:ExprPos + 1]
        if (($c -eq [char]60 -and $d -eq [char]60) -or ($c -eq [char]62 -and $d -eq [char]62)) {
            $script:ExprPos += 2
            $r = Read-ExprAdd
            if ($c -eq [char]60) { $v = [int64]($v -shl [int]$r) } else { $v = [int64]($v -shr [int]$r) }
            continue
        }
        break
    }
    return $v
}

function Read-ExprAnd {
    $v = Read-ExprShift
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length) { break }
        if ($script:ExprText[$script:ExprPos] -eq [char]38) {
            $script:ExprPos++
            $r = Read-ExprShift
            $v = [int64]($v -band $r)
            continue
        }
        break
    }
    return $v
}

function Read-ExprXor {
    $v = Read-ExprAnd
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length) { break }
        if ($script:ExprText[$script:ExprPos] -eq [char]94) {
            $script:ExprPos++
            $r = Read-ExprAnd
            $v = [int64]($v -bxor $r)
            continue
        }
        break
    }
    return $v
}

function Read-ExprOr {
    $v = Read-ExprXor
    while ($true) {
        Move-ExprWs
        if ($script:ExprPos -ge $script:ExprText.Length) { break }
        if ($script:ExprText[$script:ExprPos] -eq [char]124) {
            $script:ExprPos++
            $r = Read-ExprXor
            $v = [int64]($v -bor $r)
            continue
        }
        break
    }
    return $v
}

function Invoke-ExprEval {
    param([string]$Expr)
    $script:ExprText = $Expr
    $script:ExprPos = 0
    $v = Read-ExprOr
    Move-ExprWs
    if ($script:ExprPos -ne $script:ExprText.Length) { throw 'trailing text in macro expression' }
    return [int64]$v
}

function Initialize-MacroTable {
    param([string]$SvmDefsText, [string]$HvHppText)
    $script:MacroTable = @{}
    $script:MacroCache = @{}
    foreach ($t in @($SvmDefsText, $HvHppText)) {
        $d = Get-DefineTable -Text $t
        foreach ($k in $d.Keys) { $script:MacroTable[$k] = $d[$k] }
    }
}

function Format-HexValue {
    param([int64]$Value)
    return ('0x{0:X4}' -f $Value)
}

# -- the switch of SvHandleVmExit -------------------------------------------
#
# Returns the case labels at SWITCH DEPTH only (nested switch statements inside a case body sit
# at depth > 1 and are ignored), the fallthrough groups (consecutive labels with only whitespace
# between them share one body), and the default: label.
function Get-SwitchModel {
    param([string]$RawCpp)
    $res = @{
        Error = $null
        Labels = @()
        Groups = @()
        GroupByLabel = @{}
        Default = $null
        SwitchLine = 0
        CloseLine = 0
    }
    if ([string]::IsNullOrEmpty($RawCpp)) { $res.Error = 'yghv_hv.cpp text is empty'; return $res }
    $fn = [regex]::Match($RawCpp, '(?m)^SvHandleVmExit[ \t]*\(')
    if (-not $fn.Success) { $res.Error = 'SvHandleVmExit definition not found at column 0 of yghv_hv.cpp'; return $res }
    $baseLine = ([regex]::Matches($RawCpp.Substring(0, $fn.Index), [string][char]10)).Count
    $masked = Get-Masked $RawCpp.Substring($fn.Index)
    $swm = [regex]::Match($masked, 'switch[ \t]*\([ \t]*VpData->GuestVmcb\.ControlArea\.ExitCode[ \t]*\)')
    if (-not $swm.Success) { $res.Error = 'switch (VpData->GuestVmcb.ControlArea.ExitCode) not found inside SvHandleVmExit'; return $res }
    $open = $masked.IndexOf([char]123, $swm.Index + $swm.Length)
    if ($open -lt 0) { $res.Error = 'switch body has no opening brace'; return $res }
    $res.SwitchLine = $baseLine + ([regex]::Matches($masked.Substring(0, $swm.Index), [string][char]10)).Count + 1

    $line = $baseLine + ([regex]::Matches($masked.Substring(0, $open), [string][char]10)).Count + 1
    $depth = 0
    $labels = New-Object 'System.Collections.Generic.List[object]'
    $default = $null
    $close = -1
    $i = $open
    while ($i -lt $masked.Length) {
        $c = $masked[$i]
        if ($c -eq [char]10) { $line++; $i++; continue }
        if ($c -eq [char]123) { $depth++; $i++; continue }
        if ($c -eq [char]125) {
            $depth--
            if ($depth -le 0) { $close = $i; break }
            $i++
            continue
        }
        if ($depth -eq 1 -and ($c -eq [char]99 -or $c -eq [char]100)) {
            $pc = 32
            if ($i -gt 0) { $pc = [int]$masked[$i - 1] }
            $prevOk = -not (($pc -ge 48 -and $pc -le 57) -or ($pc -ge 65 -and $pc -le 90) -or ($pc -ge 97 -and $pc -le 122) -or $pc -eq 95)
            if ($prevOk) {
                $len = [Math]::Min(800, $masked.Length - $i)
                $snip = $masked.Substring($i, $len)
                # A label may carry a block comment before its colon (VMEXIT_CR4_WRITE does),
                # which masking turns into whitespace; allow whitespace across lines.
                $m = [regex]::Match($snip, '^case\s+(VMEXIT_[A-Z0-9_]+)\s*:')
                if ($m.Success) {
                    $labels.Add([pscustomobject]@{ Name = $m.Groups[1].Value; Line = $line; Index = $i; EndIndex = $i + $m.Length })
                    $line += ([regex]::Matches($m.Value, [string][char]10)).Count
                    $i = $i + $m.Length
                    continue
                }
                $md = [regex]::Match($snip, '^default\s*:')
                if ($md.Success) {
                    if ($null -eq $default) { $default = [pscustomobject]@{ Line = $line; Index = $i; EndIndex = $i + $md.Length } }
                    $line += ([regex]::Matches($md.Value, [string][char]10)).Count
                    $i = $i + $md.Length
                    continue
                }
            }
        }
        $i++
    }
    if ($close -lt 0) { $res.Error = 'switch body never closes at depth 0'; return $res }
    $res.CloseLine = $baseLine + ([regex]::Matches($masked.Substring(0, $close), [string][char]10)).Count + 1

    $groups = New-Object 'System.Collections.Generic.List[object]'
    foreach ($lab in $labels) {
        $join = $false
        if ($groups.Count -gt 0) {
            $lastG = $groups[$groups.Count - 1]
            $prevEnd = [int]$lastG.LastLabelEnd
            $between = $masked.Substring($prevEnd, $lab.Index - $prevEnd)
            if ($between -match '^\s*$') { $join = $true }
        }
        if ($join) {
            [void]$lastG.Names.Add($lab.Name)
            $lastG.LastLabelEnd = $lab.EndIndex
        }
        else {
            $names = New-Object 'System.Collections.Generic.List[string]'
            [void]$names.Add($lab.Name)
            $groups.Add([pscustomobject]@{ Names = $names; StartLine = $lab.Line; FirstLabelIndex = $lab.Index; LastLabelEnd = $lab.EndIndex; Body = '' })
        }
    }
    $groupByLabel = @{}
    for ($g = 0; $g -lt $groups.Count; $g++) {
        $start = [int]$groups[$g].LastLabelEnd
        $end = $close
        if ($g + 1 -lt $groups.Count) { $end = [int]$groups[$g + 1].FirstLabelIndex }
        elseif ($null -ne $default) { $end = [int]$default.Index }
        if ($end -lt $start) { $end = $start }
        $groups[$g].Body = $masked.Substring($start, $end - $start)
        foreach ($nm in $groups[$g].Names) { $groupByLabel[$nm] = $groups[$g] }
    }
    $res.Labels = $labels
    $res.Groups = $groups
    $res.GroupByLabel = $groupByLabel
    $res.Default = $default
    return $res
}

# -- the three explicit lists in exit_rip_contract.ps1 ----------------------
#
# Read from the script TEXT (never dot-sourced, never executed). A name listed in two lists is a
# contradiction and is reported.
function Get-ContractClasses {
    param([string]$Text)
    $map = @{}
    $problems = New-Object 'System.Collections.Generic.List[string]'
    $specs = @(
        @{ Var = 'injectCases'; Class = 'INJECT' },
        @{ Var = 'holdCases'; Class = 'HOLD' },
        @{ Var = 'advanceCases'; Class = 'ADVANCE' }
    )
    if ([string]::IsNullOrEmpty($Text)) { [void]$problems.Add('exit_rip_contract.ps1 text is empty'); return @{ Map = $map; Problems = $problems } }
    $lines = $Text -split [char]10
    foreach ($s in $specs) {
        $startRe = '^[ \t]*\$' + $s.Var + '[ \t]*=[ \t]*@\([ \t]*\r?$'
        $start = -1
        for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match $startRe) { $start = $i; break } }
        if ($start -lt 0) { [void]$problems.Add('list $' + $s.Var + ' = @( ... ) not found in exit_rip_contract.ps1'); continue }
        $found = 0
        for ($j = $start + 1; $j -lt $lines.Count; $j++) {
            if ($lines[$j] -match '^[ \t]*\)[ \t]*\r?$') { break }
            $code = $lines[$j]
            $hash = $code.IndexOf([char]35)
            if ($hash -ge 0) { $code = $code.Substring(0, $hash) }
            foreach ($nm in [regex]::Matches($code, 'VMEXIT_[A-Z0-9_]+')) {
                $name = $nm.Value
                $found++
                if ($map.ContainsKey($name) -and $map[$name] -cne $s.Class) {
                    [void]$problems.Add($name + ' is listed as ' + $map[$name] + ' and as ' + $s.Class + ' in exit_rip_contract.ps1')
                    continue
                }
                $map[$name] = $s.Class
            }
        }
        if ($found -eq 0) { [void]$problems.Add('list $' + $s.Var + ' in exit_rip_contract.ps1 has no VMEXIT_* entries') }
    }
    return @{ Map = $map; Problems = $problems }
}

# -- the contract -----------------------------------------------------------
function Test-Contract {
    param([hashtable]$S)
    $fails = New-Object 'System.Collections.Generic.List[string]'

    # ---- parse the metadata table
    $j = $null
    try { $j = $S.JsonText | ConvertFrom-Json }
    catch { [void]$fails.Add('A0: vmexit_route_table.json is not valid JSON: ' + $_.Exception.Message); return $fails }
    if ($null -eq $j -or $null -eq $j.PSObject.Properties['routes']) { [void]$fails.Add('A0: vmexit_route_table.json has no routes array'); return $fails }
    $routes = @($j.routes)
    if ($routes.Count -eq 0) { [void]$fails.Add('A0: vmexit_route_table.json routes array is empty'); return $fails }
    $routeMap = @{}
    $routeNames = New-Object 'System.Collections.Generic.List[string]'
    foreach ($r in $routes) {
        $name = [string]$r.exit_name
        if ($name -notmatch '^VMEXIT_[A-Z0-9_]+$') { [void]$fails.Add('A0: metadata row has an illegal exit_name "' + $name + '"'); continue }
        if ($routeMap.ContainsKey($name)) { [void]$fails.Add('A0: exit_name ' + $name + ' appears more than once in vmexit_route_table.json'); continue }
        $routeMap[$name] = $r
        [void]$routeNames.Add($name)
    }

    # ---- the switch, the RIP classes, the macros
    $sw = Get-SwitchModel -RawCpp $S.CppText
    if ($null -ne $sw.Error) { [void]$fails.Add('A1: ' + $sw.Error) }
    $labelSet = @{}
    if ($null -eq $sw.Error) {
        foreach ($lab in $sw.Labels) {
            if ($labelSet.ContainsKey($lab.Name)) { [void]$fails.Add('A0: case ' + $lab.Name + ' appears more than once in the switch (lines ' + $labelSet[$lab.Name] + ' and ' + $lab.Line + ')'); continue }
            $labelSet[$lab.Name] = $lab.Line
        }
    }
    $cc = Get-ContractClasses -Text $S.ContractText
    foreach ($p in $cc.Problems) { [void]$fails.Add('A4: ' + $p) }
    Initialize-MacroTable -SvmDefsText $S.SvmDefs -HvHppText $S.HvHpp

    # ---- A1: forward (table -> switch)
    if ($null -eq $sw.Error) {
        foreach ($name in $routeNames) {
            if (-not $labelSet.ContainsKey($name)) {
                [void]$fails.Add('A1: metadata row ' + $name + ' has no matching "case ' + $name + ':" label in the SvHandleVmExit switch')
            }
        }
    }

    # ---- A2: reverse (switch -> table)
    if ($null -eq $sw.Error) {
        foreach ($lab in $sw.Labels) {
            if (-not $routeMap.ContainsKey($lab.Name)) {
                [void]$fails.Add('A2: switch case ' + $lab.Name + ' (yghv_hv.cpp line ' + $lab.Line + ') has no row in vmexit_route_table.json')
            }
        }
    }

    # ---- A3: exit_value vs the macro value
    foreach ($name in $routeNames) {
        $r = $routeMap[$name]
        $macroVal = Resolve-MacroInt -Name $name -Active @{}
        if ($null -eq $macroVal) {
            [void]$fails.Add('A3: ' + $name + ' is not a resolvable integer macro in svm_defs.h / yghv_hv.hpp')
            continue
        }
        $rawVal = [string]$r.exit_value
        $declared = $null
        if ($rawVal -match '^0[xX][0-9A-Fa-f]+$') { $declared = [int64][Convert]::ToInt64($rawVal.Substring(2), 16) }
        elseif ($rawVal -match '^[0-9]+$') { $declared = [int64]$rawVal }
        if ($null -eq $declared) {
            [void]$fails.Add('A3: ' + $name + ' exit_value "' + $rawVal + '" is not an integer literal')
        }
        elseif ($declared -ne $macroVal) {
            [void]$fails.Add('A3: ' + $name + ' exit_value ' + $rawVal + ' does not match the macro value ' + (Format-HexValue $macroVal) + ' resolved from svm_defs.h / yghv_hv.hpp')
        }
        $intProp = $r.PSObject.Properties['exit_value_int']
        if ($null -ne $intProp -and $null -ne $intProp.Value) {
            $iv = $null
            try { $iv = [int64]$intProp.Value } catch { $iv = $null }
            if ($null -eq $iv -or $iv -ne $macroVal) {
                [void]$fails.Add('A3: ' + $name + ' exit_value_int ' + [string]$intProp.Value + ' does not match the macro value ' + (Format-HexValue $macroVal))
            }
        }
        $ppProp = $r.PSObject.Properties['exit_value_preprocessed']
        if ($null -ne $ppProp -and $null -ne $ppProp.Value) {
            $ps = [string]$ppProp.Value
            $pv = $null
            if ($ps -match '^0[xX][0-9A-Fa-f]+$') { $pv = [int64][Convert]::ToInt64($ps.Substring(2), 16) }
            elseif ($ps -match '^[0-9]+$') { $pv = [int64]$ps }
            if ($null -eq $pv -or $pv -ne $macroVal) {
                [void]$fails.Add('A3: ' + $name + ' exit_value_preprocessed "' + $ps + '" does not match the macro value ' + (Format-HexValue $macroVal))
            }
        }
    }

    # ---- A4: rip_class vs exit_rip_contract.ps1
    foreach ($name in $routeNames) {
        $r = $routeMap[$name]
        $cls = [string]$r.rip_class
        if (@('INJECT', 'ADVANCE', 'HOLD') -cnotcontains $cls) {
            [void]$fails.Add('A4: ' + $name + ' rip_class "' + $cls + '" is not one of INJECT / ADVANCE / HOLD')
            continue
        }
        if (-not $cc.Map.ContainsKey($name)) {
            [void]$fails.Add('A4: ' + $name + ' is not classified in exit_rip_contract.ps1 (injectCases / holdCases / advanceCases)')
            continue
        }
        if ($cc.Map[$name] -cne $cls) {
            [void]$fails.Add('A4: ' + $name + ' rip_class is ' + $cls + ' in the metadata table but exit_rip_contract.ps1 classifies it as ' + $cc.Map[$name])
        }
    }

    # ---- A5: handler names are real calls in that case's switch body
    if ($null -eq $sw.Error) {
        foreach ($name in $routeNames) {
            $r = $routeMap[$name]
            $h = $r.handler
            $inl = $r.inline_handler
            if ($null -eq $h) {
                $inls = [string]$inl
                if ($inls -eq '') {
                    [void]$fails.Add('A5: ' + $name + ' has handler null and no inline_handler')
                }
                elseif ($inls -notmatch '^inline:[A-Za-z0-9_]+$') {
                    [void]$fails.Add('A5: ' + $name + ' inline_handler "' + $inls + '" does not carry the inline: tag')
                }
                continue
            }
            $hs = [string]$h
            if ($hs -notmatch '^Sv[A-Za-z0-9_]+$') {
                [void]$fails.Add('A5: ' + $name + ' handler "' + $hs + '" is not a Sv* function name')
                continue
            }
            if (-not $sw.GroupByLabel.ContainsKey($name)) { continue }
            $body = $sw.GroupByLabel[$name].Body
            if ($body -notmatch ('\b' + [regex]::Escape($hs) + '\s*\(')) {
                [void]$fails.Add('A5: ' + $name + ' names handler ' + $hs + ' but the switch body of its case group never calls it')
            }
        }
    }

    # ---- A6: default branch
    if ($null -eq $sw.Error -and $null -eq $sw.Default) {
        [void]$fails.Add('A6: the SvHandleVmExit switch has no default: label at switch depth; the unhandled-exit fatal path is gone')
    }

    return $fails
}

# -- mutation helper for the self-test ---------------------------------------
function New-MutatedJsonText {
    param([string]$JsonText, [string]$Row, [string]$Prop, [string]$Val, [switch]$DropRow)
    $obj = $JsonText | ConvertFrom-Json
    if ($DropRow) {
        $obj.routes = @($obj.routes | Where-Object { $_.exit_name -ne $Row })
    }
    else {
        foreach ($r in $obj.routes) {
            if ($r.exit_name -eq $Row) { $r.$Prop = $Val }
        }
    }
    return ($obj | ConvertTo-Json -Depth 12)
}

# -- inputs ---------------------------------------------------------------
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$tablePath = Join-Path $repoRoot 'plans\architecture-improvement\m2\vmexit_route_table.json'
$hvRoot = Join-Path $repoRoot 'YuanGuardHV\hv'
$svmDefsPath = Join-Path $hvRoot 'common\svm_defs.h'
$hvHppPath = Join-Path $hvRoot 'arch\yghv_hv.hpp'
$contractPath = Join-Path $PSScriptRoot 'exit_rip_contract.ps1'

foreach ($p in @($tablePath, $svmDefsPath, $hvHppPath, $contractPath)) {
    if (-not (Test-Path -LiteralPath $p)) {
        Write-Host ('[FAIL] vmexit route meta: required input not readable: ' + $p)
        exit 1
    }
}
$cppCandidates = @(Get-ChildItem -Path $hvRoot -Recurse -Filter 'yghv_hv.cpp' -File -ErrorAction SilentlyContinue | Select-Object -First 1)
if ($cppCandidates.Count -eq 0) {
    Write-Host ('[FAIL] vmexit route meta: yghv_hv.cpp not found under ' + $hvRoot)
    exit 1
}

$base = @{
    JsonText     = [IO.File]::ReadAllText($tablePath, [Text.Encoding]::UTF8)
    CppText      = [IO.File]::ReadAllText($cppCandidates[0].FullName, [Text.Encoding]::UTF8)
    SvmDefs      = [IO.File]::ReadAllText($svmDefsPath, [Text.Encoding]::UTF8)
    HvHpp        = [IO.File]::ReadAllText($hvHppPath, [Text.Encoding]::UTF8)
    ContractText = [IO.File]::ReadAllText($contractPath, [Text.Encoding]::UTF8)
}

# -- self-test: the gate must be able to fail ------------------------------
$selfOk = $true

# Control: the real inputs must be clean, or nothing below means anything.
$control = @(Test-Contract $base)
if ($control.Count -eq 0) {
    Write-Host '[PASS] self-test: the unmutated metadata table and sources produce no findings, so this gate can be green'
}
else {
    $selfOk = $false
    Write-Host ('[FAIL] self-test: the UNMUTATED inputs already fail ({0} finding(s)); nothing below could mean anything' -f $control.Count)
    foreach ($f in $control) { Write-Host ('       ' + $f) }
}

# Each case plants a defect in the OBJECT a rule reads and names the rule that must fire, with
# Want = the exact number of findings the whole contract may produce for that defect. The three
# the task requires are A2 (row deleted), A3 (exit_value changed), A4 (rip_class flipped); A1, A5
# and A6 are planted too so every rule has a failing witness.
$cases = @(
    @{ Name = 'A1-switch-label-removed';   Kind = 'cpp-regex'; Want = 1; Rule = 'A1: metadata row VMEXIT_RDTSCP'; Pattern = '(?m)^[ \t]*case VMEXIT_RDTSCP:[ \t]*\r?\n'; Repl = '' },
    @{ Name = 'A2-table-row-deleted';      Kind = 'json-drop'; Want = 1; Rule = 'A2: switch case VMEXIT_NMI'; Row = 'VMEXIT_NMI' },
    @{ Name = 'A3-exit-value-changed';     Kind = 'json-set';  Want = 1; Rule = 'A3: VMEXIT_CPUID exit_value'; Row = 'VMEXIT_CPUID'; Prop = 'exit_value'; Val = '0x0073' },
    @{ Name = 'A4-rip-class-flipped';      Kind = 'json-set';  Want = 1; Rule = 'A4: VMEXIT_CPUID rip_class'; Row = 'VMEXIT_CPUID'; Prop = 'rip_class'; Val = 'INJECT' },
    @{ Name = 'A5-handler-renamed';        Kind = 'json-set';  Want = 1; Rule = 'A5: VMEXIT_CPUID names handler SvHandleCpuidGhost'; Row = 'VMEXIT_CPUID'; Prop = 'handler'; Val = 'SvHandleCpuidGhost' },
    @{ Name = 'A6-default-label-removed';  Kind = 'cpp-regex'; Want = 1; Rule = 'A6:'; Pattern = '(?m)^([ \t]+)default:([ \t]*\r?\n[ \t]*// 9\.250c: an unhandled exit code)'; Repl = '$1//default:$2' }
)

foreach ($c in $cases) {
    $m = @{}
    foreach ($k in $base.Keys) { $m[$k] = $base[$k] }
    if ($c.Kind -eq 'cpp-regex') {
        $m.CppText = [regex]::Replace($base.CppText, $c.Pattern, $c.Repl)
    }
    elseif ($c.Kind -eq 'json-drop') {
        $m.JsonText = New-MutatedJsonText -JsonText $base.JsonText -Row $c.Row -DropRow
    }
    else {
        $m.JsonText = New-MutatedJsonText -JsonText $base.JsonText -Row $c.Row -Prop $c.Prop -Val $c.Val
    }
    $changed = $false
    foreach ($k in $base.Keys) { if ("$($m[$k])" -ne "$($base[$k])") { $changed = $true } }
    if (-not $changed) {
        $selfOk = $false
        Write-Host ('[FAIL] self-test setup: could not plant {0} (the checked object changed shape; update this case)' -f $c.Name)
        continue
    }
    $r = @(Test-Contract $m)
    $hit = @($r | Where-Object { $_.Contains($c.Rule) }).Count
    if ($hit -ge $c.Want -and $r.Count -eq $c.Want) {
        Write-Host ('[PASS] self-test: planted {0} was caught by its own rule ({1} finding(s), all naming it)' -f $c.Name, $r.Count)
    }
    else {
        $selfOk = $false
        Write-Host ('[FAIL] self-test {0}: expected exactly {1} finding(s) naming "{2}", got {3} total / {4} naming it' -f $c.Name, $c.Want, $c.Rule, $r.Count, $hit)
        foreach ($f in $r) { Write-Host ('       got: ' + $f) }
    }
}

if (-not $selfOk) {
    Write-Host '[FAIL] vmexit route meta: the self-test is wrong, so nothing below it can be trusted'
    exit 1
}

if ($SelfTest) { exit 0 }

# -- the real tree --------------------------------------------------------
$findings = @(Test-Contract $base)
if ($findings.Count -gt 0) {
    foreach ($f in $findings) { Write-Host ('[FAIL] ' + $f) }
    Write-Host ('[FAIL] vmexit route meta: {0} contract violation(s)' -f $findings.Count)
    exit 1
}

# -- report ---------------------------------------------------------------
$j = $base.JsonText | ConvertFrom-Json
$rows = @($j.routes)
$byClass = @{ INJECT = 0; ADVANCE = 0; HOLD = 0 }
foreach ($r in $rows) {
    $c = [string]$r.rip_class
    if ($byClass.ContainsKey($c)) { $byClass[$c] = $byClass[$c] + 1 }
}
$handlerRows = @($rows | Where-Object { $null -ne $_.handler }).Count
$inlineRows = $rows.Count - $handlerRows
$sw = Get-SwitchModel -RawCpp $base.CppText

Write-Host ('[PASS] vmexit route meta A1 forward: {0} metadata row(s) each name a case label present in the SvHandleVmExit switch ({1} label(s) parsed)' -f $rows.Count, $sw.Labels.Count)
Write-Host ('[PASS] vmexit route meta A2 reverse: every one of the {0} case VMEXIT_* label(s) at switch depth has a row in vmexit_route_table.json' -f $sw.Labels.Count)
Write-Host ('[PASS] vmexit route meta A3 exit_value: {0}/{0} row(s) agree with the #define VMEXIT_* macros resolved in include order svm_defs.h then yghv_hv.hpp (exit_value, exit_value_int, exit_value_preprocessed)' -f $rows.Count)
Write-Host ('[PASS] vmexit route meta A4 rip_class: {0}/{0} row(s) are INJECT / ADVANCE / HOLD and match the three explicit lists in exit_rip_contract.ps1 (INJECT={1} ADVANCE={2} HOLD={3})' -f $rows.Count, $byClass['INJECT'], $byClass['ADVANCE'], $byClass['HOLD'])
Write-Host ('[PASS] vmexit route meta A5 handler: {0} handler row(s) name a Sv* function really called in that case group body; {1} inline row(s) carry an inline: tag' -f $handlerRows, $inlineRows)
Write-Host ('[PASS] vmexit route meta A6 default: the switch still carries its default: fatal branch at yghv_hv.cpp line {0}' -f $sw.Default.Line)
Write-Host ('[PASS] vmexit route meta: {0}/{0} rows match the SvHandleVmExit switch in both directions, the macro values and the three RIP classes; 6 planted defects were each caught by their own rule' -f $rows.Count)
exit 0
