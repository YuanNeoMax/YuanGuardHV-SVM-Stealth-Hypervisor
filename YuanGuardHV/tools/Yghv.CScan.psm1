# Yghv.CScan.psm1 -- shared C-source text scanners for the tests/ source gates.
#
# M6 PowerShell split (t9): the same three helpers were copied into several
# checkers (Strip-Comments / Get-Definitions / Get-Closure). They are lifted here
# verbatim so the gates share one implementation. Behaviour is unchanged:
#   - Remove-YghvCComment   default: block and line comments become a single space.
#                           -KeepLines -BlankExtern: comments and extern declarations
#                           are blanked in place, newlines kept, so line N of the
#                           result is line N of the input (teardown/unload gates).
#   - Get-YghvCDefinition   name -> body hashtable; -WithWhere also returns the
#                           index of the text each definition came from.
#   - Get-YghvCClosure      call-graph closure from a set of root names.
# ASCII only: Windows PowerShell 5.1 reads BOM-less files in the ANSI codepage.

function Remove-YghvCComment {
    param([string]$Text, [switch]$KeepLines, [switch]$BlankExtern)
    if ($KeepLines) {
        $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
        $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
        if ($BlankExtern) {
            # A declaration reads like a call to a text matcher: extern lines are
            # blanked in place to keep the line count for line-based rules.
            $t = [regex]::Replace($t, '\bextern\b[^;{}]*;', { param($m) ($m.Value -replace '[^\r\n]', ' ') })
        }
        return $t
    }
    $t = [regex]::Replace($Text, '/\*[\s\S]*?\*/', ' ')
    $t = [regex]::Replace($t, '//[^\r\n]*', ' ')
    return $t
}

# Returns name -> body. With -WithWhere returns @{ Defs = name -> body; Where = name -> index of the text it came from }.
function Get-YghvCDefinition {
    param([string[]]$texts, [switch]$WithWhere)
    $defs = @{}
    $where = @{}
    for ($i = 0; $i -lt $texts.Count; $i++) {
        if ($WithWhere) { $code = Remove-YghvCComment -Text $texts[$i] -KeepLines -BlankExtern }
        else { $code = Remove-YghvCComment -Text $texts[$i] }
        foreach ($m in [regex]::Matches($code, '(?m)^[\w\*\s]*?\b(\w+)\s*\([^;{]*?\)\s*\{')) {
            $name = $m.Groups[1].Value
            if ($name -match '^(if|for|while|switch|return|else|sizeof)$') { continue }
            if ($defs.ContainsKey($name)) { continue }
            $start = $m.Index
            $depth = 0
            $end = -1
            for ($k = $start; $k -lt $code.Length; $k++) {
                if ($code[$k] -eq '{') { $depth++ }
                elseif ($code[$k] -eq '}') { $depth--; if ($depth -eq 0) { $end = $k; break } }
            }
            if ($end -lt 0) { continue }
            $defs[$name] = $code.Substring($start, $end - $start)
            $where[$name] = $i
        }
    }
    if ($WithWhere) { return @{ Defs = $defs; Where = $where } }
    return $defs
}

function Get-YghvCClosure {
    param([hashtable]$defs, [string[]]$roots)
    $seen = @{}
    $queue = New-Object 'System.Collections.Generic.Queue[string]'
    foreach ($r in $roots) { if ($defs.ContainsKey($r) -and -not $seen.ContainsKey($r)) { $seen[$r] = $true; $queue.Enqueue($r) } }
    while ($queue.Count -gt 0) {
        $n = $queue.Dequeue()
        foreach ($c in [regex]::Matches($defs[$n], '\b(\w+)\s*\(')) {
            $callee = $c.Groups[1].Value
            if ($seen.ContainsKey($callee)) { continue }
            if (-not $defs.ContainsKey($callee)) { continue }
            $seen[$callee] = $true
            $queue.Enqueue($callee)
        }
    }
    return $seen
}

Export-ModuleMember -Function Remove-YghvCComment, Get-YghvCDefinition, Get-YghvCClosure
