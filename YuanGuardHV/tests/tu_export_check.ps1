$ErrorActionPreference = 'Stop'

# tu_export_check -- 9.709
#
# The rule: a function with EXTERNAL linkage that is used only inside its own file,
# and declared in no header, should be static.
#
# WHAT IS NOT THE RULE, measured: "declared in a header" alone is not it. 78 externally
# linked definitions have no header declaration and most are used elsewhere anyway --
# they lean on a prototype inside another .c. The question that matters is "does anyone
# outside this file use it".
#
# FOUR EXCLUSIONS, each learned by getting it wrong first:
#
#   kernel entry points   ZwYieldExecution / KeInitializeApc are declared locally because
#                         the WDK does not expose a prototype for every one of them
#   the vendored mainline Sv* belongs to the upstream project (same judgement as 9.698)
#   macros                YGHV_STATIC_ASSERT_BP reads like a call site eight times over,
#                         but a name introduced by #define has no linkage at all
#   assembly              yghv_sv_handle_vmexit is called FROM the stub, which no C
#                         compiler ever sees -- so .asm and .S count as another user

$root = Split-Path -Parent $PSScriptRoot
$hv = Join-Path $root 'hv'
$selfTest = $env:YGHV_EXPORT_SELFTEST -eq '1'

$OwnPrefix = '^(yghv_|npt_|cpu_|svm_core_)'
$KernelPrefix = '^(Zw|Nt|Ke|Ps|Io|Mm|Ex|Rtl|Ob|Se|Hal|Kf|Interlocked|Dbg|Probe|Initialize|Sv|_|memcpy|memmove|memset|str|wc)'
$DeclRx = [regex]'([A-Za-z_][A-Za-z0-9_]*)[ ]*[(]'

function Get-Sources([string]$HvRoot) {
    $out = New-Object 'System.Collections.Generic.List[string]'
    $stack = New-Object 'System.Collections.Generic.Stack[string]'
    $stack.Push($HvRoot)
    while ($stack.Count -gt 0) {
        $d = $stack.Pop()
        foreach ($e in [IO.Directory]::GetFileSystemEntries($d)) {
            if ([IO.Directory]::Exists($e)) { $stack.Push($e); continue }
            $out.Add($e)
        }
    }
    return $out
}

function Get-DeclaredNames([object[]]$Files) {
    $set = @{}
    foreach ($f in $Files) {
        if ($f -notmatch '[.](h|hpp)$') { continue }
        $raw = [IO.File]::ReadAllText($f)
        $raw = [regex]::Replace($raw, '(?s)/[*].*?[*]/', ' ')
        $raw = [regex]::Replace($raw, '//[^\r\n]*', ' ')

        # PASS 1, line by line: a line ending in a semicolon is a declaration.
        foreach ($line in ($raw -split '[\r\n]+')) {
            $l = $line.Trim()
            if ($l.Length -eq 0) { continue }
            if ($l.StartsWith('#')) { continue }
            if ($l -notmatch ';\s*$') { continue }
            if ($l -match '^(typedef|struct|union|enum|extern)\b') { continue }
            if ($l -match '=') { continue }
            $m = $DeclRx.Match($l)
            if (-not $m.Success) { continue }
            $set[$m.Groups[1].Value] = $true
        }

        # PASS 2, statement by statement: a declaration split across lines has no line
        # that carries both its name and the semicolon. A statement containing a brace is
        # a BODY, not a declaration -- the self-test caught that one.
        $flat = $raw -replace '[\r\n]+', ' '
        foreach ($stmt in ($flat -split ';')) {
            if ($stmt -match '=') { continue }
            if ($stmt -match '\{') { continue }
            $all = $DeclRx.Matches($stmt)
            if ($all.Count -eq 0) { continue }
            $nm = $all[$all.Count - 1].Groups[1].Value
            if ($nm -match '^(if|while|for|switch|return|sizeof|defined)$') { continue }
            $set[$nm] = $true
        }
    }
    return $set
}

function Get-Definitions([object[]]$Files) {
    $defs = New-Object 'System.Collections.Generic.List[object]'
    foreach ($f in $Files) {
        if ($f -notmatch '[.](c|cpp)$') { continue }
        $lines = [IO.File]::ReadAllText($f) -split '[\r\n]+'
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $l = $lines[$i]
            if ($l -match '^[ \t]') { continue }
            if ($l -match '^(static|typedef|struct|union|enum|#|//|/\*|\}|extern)') { continue }
            if ($l -match ';') { continue }
            $m = $DeclRx.Match($l)
            if (-not $m.Success) { continue }
            $nm = $m.Groups[1].Value
            if ($nm -eq 'main') { continue }
            if (@($defs | Where-Object { $_.File -eq $f -and $_.Name -eq $nm }).Count -gt 0) { continue }
            $defs.Add([pscustomobject]@{ File = $f; Line = $i + 1; Name = $nm })
        }
    }
    return $defs
}

function Get-MacroNames([object[]]$Files) {
    $set = @{}
    foreach ($f in $Files) {
        if ($f -notmatch '[.](c|cpp|h|hpp)$') { continue }
        $text = [IO.File]::ReadAllText($f)
        foreach ($m in [regex]::Matches($text, '(?m)^[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)')) {
            $set[$m.Groups[1].Value] = $true
        }
    }
    return $set
}

function Test-Tree([string]$HvRoot) {
    $files = Get-Sources $HvRoot
    $declared = Get-DeclaredNames $files
    $macros = Get-MacroNames $files
    $defs = Get-Definitions $files
    $texts = @{}
    foreach ($f in $files) {
        if ($f -match '[.](c|cpp|asm|S)$') { $texts[$f] = [IO.File]::ReadAllText($f) }
    }
    $findings = New-Object 'System.Collections.Generic.List[string]'
    foreach ($d in $defs) {
        if ($d.Name -match $KernelPrefix) { continue }
        if ($d.Name -notmatch $OwnPrefix) { continue }
        if ($macros.ContainsKey($d.Name)) { continue }
        if ($declared.ContainsKey($d.Name)) { continue }
        $rxName = [regex]('\b' + [regex]::Escape($d.Name) + '\b')
        $usedElsewhere = $false
        foreach ($k in $texts.Keys) {
            if ($k -eq $d.File) { continue }
            if ($rxName.IsMatch($texts[$k])) { $usedElsewhere = $true; break }
        }
        if ($usedElsewhere) { continue }
        $own = $rxName.Matches($texts[$d.File]).Count
        if ($own -le 1) { continue }
        $leaf = Split-Path $d.File -Leaf
        $findings.Add(('{0}:{1} {2} -- external linkage, used only in its own file ({3} use(s)), declared in no header' -f $leaf, $d.Line, $d.Name, ($own - 1)))
    }
    return $findings
}

if ($selfTest) {
    $tmp = Join-Path $env:TEMP ('export_selftest_' + [guid]::NewGuid().ToString('N'))
    $nl = [string][char]10
    try {
        New-Item -ItemType Directory -Path (Join-Path $tmp 'hv') -Force | Out-Null
        $a = Join-Path $tmp 'hv\a.c'
        $b = Join-Path $tmp 'hv\b.c'
        # a definition never ends in a semicolon on its own line, so the fixture is written
        # the way this tree writes them: name and brace on one line, body indented
        $defText = @(
            'int yghv_lonely(int x) {',
            '    return x;',
            '}',
            'int yghv_user(void) {',
            '    return yghv_lonely(1);',
            '}'
        ) -join $nl
        [IO.File]::WriteAllText($a, $defText)
        $f = Test-Tree (Join-Path $tmp 'hv')
        if (-not ($f -match 'yghv_lonely')) { Write-Host '[FAIL] self-test: an own-file-only export was not reported'; exit 1 }
        Write-Host '[PASS] self-test: an own-file-only export was reported'
        [IO.File]::WriteAllText((Join-Path $tmp 'hv\a.h'), 'int yghv_lonely(int x);')
        $f = Test-Tree (Join-Path $tmp 'hv')
        if ($f.Count -ne 0) { Write-Host ('[FAIL] self-test: a declared export still reported ' + $f.Count); exit 1 }
        Write-Host '[PASS] self-test: a header-declared export stays silent'
        $multi = @('int yghv_lonely(int x,', '                int y);') -join $nl
        [IO.File]::WriteAllText((Join-Path $tmp 'hv\a.h'), $multi)
        $f = Test-Tree (Join-Path $tmp 'hv')
        if ($f.Count -ne 0) { Write-Host ('[FAIL] self-test: a MULTI-LINE declaration still reported ' + $f.Count); exit 1 }
        Write-Host '[PASS] self-test: a declaration split across lines still counts'
        Remove-Item (Join-Path $tmp 'hv\a.h')
        [IO.File]::WriteAllText($b, ('int yghv_other(void) {' + $nl + '    return yghv_lonely(2);' + $nl + '}'))
        $f = Test-Tree (Join-Path $tmp 'hv')
        if ($f.Count -ne 0) { Write-Host ('[FAIL] self-test: a cross-unit use still reported ' + $f.Count); exit 1 }
        Write-Host '[PASS] self-test: a cross-unit use stays silent'
        Remove-Item $b
        [IO.File]::WriteAllText((Join-Path $tmp 'hv\s.asm'), '    call yghv_lonely')
        $f = Test-Tree (Join-Path $tmp 'hv')
        if ($f.Count -ne 0) { Write-Host ('[FAIL] self-test: an assembly caller still reported ' + $f.Count); exit 1 }
        Write-Host '[PASS] self-test: an assembly caller keeps the symbol external'
    }
    finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
    exit 0
}

$findings = Test-Tree $hv
if ($findings.Count -gt 0) {
    foreach ($f in $findings) { Write-Host ('[FAIL] tu export: ' + $f) }
    Write-Host ('[FAIL] tu export: {0} externally linked function(s) are used only inside their own file' -f $findings.Count)
    exit 1
}
Write-Host '[PASS] tu export: no externally linked function is used only inside its own file'
