$ErrorActionPreference = 'Stop'

# script_call_check -- 9.717
#
# WHAT THIS CATCHES: a PowerShell file that calls a command nobody defines. Nothing else
# in this tree would notice -- the scripts parse fine, PSScriptAnalyzer is not installed
# here, and a call site that is never exercised never runs.
#
# WHY IT WAS WORTH WRITING: the first run found ConvertTo-U64, called three times by the
# 'win set' and 'win get' commands and defined nowhere. Those two commands threw
# CommandNotFoundException the moment they were reached, and since nothing calls them in
# the test suite, the defect had been sitting there unnoticed.
#
# METHOD: parse every .ps1 and .psm1 under tests/ and tools/, collect every function
# defined anywhere in that set, and compare against every command call. A call that is
# neither defined here nor a known built-in is reported.
#
# WHAT IT CANNOT SEE: a call through a variable (& $name), a function defined by dot-sourced
# code from outside these two directories, and anything provided by a module that is not
# loaded when this runs. External executables are excluded by an explicit list, which is
# the honest way to say "these are not PowerShell".

$root = Split-Path -Parent $PSScriptRoot
$selfTest = $env:YGHV_CALL_CHECK_SELFTEST -eq '1'

# 2026-12-26 (t3/t5 ARCH-04 review): FIX THE 5.1 PSModulePath BEFORE Get-Command.
#
# Measured, twice: when this checker runs as a child of pwsh 7 (or from a shell
# whose PSModulePath carries pwsh 7 module dirs), Get-Command -Name <builtin>
# resolves against the WRONG module set and returns $null for built-ins like
# Get-FileHash / Get-Command -- so this gate reported four files as calling
# undefined commands while the identical gate passed when run by hand from a
# clean 5.1 window. A gate whose verdict depends on the parent shell is worse
# than no gate (9.719's lesson, one layer up).
#
# Fix: pin PSModulePath to the 5.1 system-wide + user module roots before any
# resolution happens. This is what a clean powershell.exe -NoProfile window
# sees, so the verdict is the same whether the parent is 5.1, pwsh 7, or the
# build.bat child.
if ($PSVersionTable.PSVersion.Major -lt 6) {
    $sysMod = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\Modules'
    $usrMod = Join-Path $HOME 'Documents\WindowsPowerShell\Modules'
    $env:PSModulePath = ($sysMod, $usrMod -join ';')
}

# external programs -- not PowerShell commands, so they are out of scope by definition
$external = @('powershell', 'pwsh', 'cmd', 'python', 'clang-cl', 'cl', 'link', 'signtool',
              'certutil', 'sc', 'robocopy', 'msbuild', 'devenv', 'java', 'javac')

function Get-ScriptFiles([string]$Root) {
    $out = New-Object 'System.Collections.Generic.List[string]'
    foreach ($d in @((Join-Path $Root 'tests'), (Join-Path $Root 'tools'))) {
        if (-not (Test-Path -LiteralPath $d)) { continue }
        # M6 (t9): PowerShell modules (.psm1) under tests/ and tools/ are part of the
        # same command surface. Their exported functions are collected exactly like the
        # functions defined in a .ps1, so a call to a module helper is not reported as
        # undefined. The gate's own self-test plants a .psm1 to prove it.
        foreach ($pattern in @('*.ps1', '*.psm1')) {
            foreach ($f in [IO.Directory]::GetFiles($d, $pattern, [IO.SearchOption]::AllDirectories)) {
                $out.Add($f)
            }
        }
    }
    return $out
}

function Test-Tree([string]$Root) {
    $files = Get-ScriptFiles $Root
    if ($files.Count -eq 0) {
        return @{ Error = 'no .ps1 files found -- the checker, not the tree, is broken' }
    }
    $defined = @{}
    $asts = @{}
    foreach ($f in $files) {
        $err = $null
        $ast = [System.Management.Automation.Language.Parser]::ParseFile($f, [ref]$null, [ref]$err)
        if ($err.Count -gt 0) { continue }
        $asts[$f] = $ast
        foreach ($fn in $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $true)) {
            $defined[$fn.Name] = $true
        }
    }
    if ($defined.Count -eq 0) {
        return @{ Error = 'no function definitions parsed -- the walk saw nothing' }
    }
    # 9.719: DO NOT ENUMERATE EVERY COMMAND UP FRONT.
    #
    # This used to build a hashtable from one Get-Command call and treat anything
    # missing as undefined. The size of that enumeration depends on which modules the
    # host has loaded: measured 2,727 entries in one session and fewer in another, and
    # under build.bat (powershell.exe, child process per gate) Get-FileHash was not in
    # it -- so four files were reported as calling an undefined command while the very
    # same gate passed when run by hand from pwsh. A gate whose verdict depends on the
    # host it runs in is worse than no gate.
    #
    # Resolve the specific name instead. That answer does not depend on enumeration.
    $builtinCache = @{}
    $missing = New-Object 'System.Collections.Generic.List[string]'
    foreach ($f in $asts.Keys) {
        $leaf = Split-Path $f -Leaf
        foreach ($c in $asts[$f].FindAll({ param($n) $n -is [System.Management.Automation.Language.CommandAst] }, $true)) {
            $name = $c.GetCommandName()
            if (-not $name) { continue }
            if ($name -match '^[.\$]') { continue }
            if ($external -contains $name) { continue }
            if ($defined.ContainsKey($name)) { continue }
            if (-not $builtinCache.ContainsKey($name)) {
                $builtinCache[$name] = ($null -ne (Get-Command -Name $name -ErrorAction SilentlyContinue))
            }
            if ($builtinCache[$name]) { continue }
            $missing.Add(('{0}:{1} {2}' -f $leaf, $c.Extent.StartLineNumber, $name))
        }
    }
    return @{ Missing = $missing; Defined = $defined.Count; Files = $files.Count }
}

if ($selfTest) {
    $tmp = Join-Path $env:TEMP ('callcheck_' + [guid]::NewGuid().ToString('N'))
    $nl = [string][char]10
    try {
        New-Item -ItemType Directory -Path (Join-Path $tmp 'tools') -Force | Out-Null
        # a script that calls a function defined in a sibling file must stay SILENT
        [IO.File]::WriteAllText((Join-Path $tmp 'tools\a.ps1'),
            (@('function Helper-One { return 1 }', 'Helper-One') -join $nl))
        $r = Test-Tree $tmp
        if ($r.ContainsKey('Error')) { Write-Host ('[FAIL] self-test: ' + $r.Error); exit 1 }
        if ($r.Missing.Count -ne 0) { Write-Host ('[FAIL] self-test: a defined call was reported: ' + $r.Missing[0]); exit 1 }
        Write-Host '[PASS] self-test: a call to a function defined in another file stays silent'
        # M6 (t9): a function defined in a .psm1 module is part of the command surface
        # too -- a .ps1 call to it must stay silent, and the module must be counted.
        [IO.File]::WriteAllText((Join-Path $tmp 'tools\m.psm1'),
            (@('function Helper-Mod { return 2 }', 'Export-ModuleMember -Function Helper-Mod') -join $nl))
        [IO.File]::WriteAllText((Join-Path $tmp 'tools\c.ps1'),
            (@('Helper-Mod') -join $nl))
        $r = Test-Tree $tmp
        if ($r.ContainsKey('Error')) { Write-Host ('[FAIL] self-test: ' + $r.Error); exit 1 }
        if ($r.Missing.Count -ne 0) { Write-Host ('[FAIL] self-test: a call to a .psm1 function was reported: ' + $r.Missing[0]); exit 1 }
        if ($r.Files -ne 3) { Write-Host ('[FAIL] self-test: the .psm1 module was not counted as a file (got ' + $r.Files + ')'); exit 1 }
        Write-Host '[PASS] self-test: a call to a function defined in a .psm1 module stays silent'
        # a call to something nobody defines must be caught
        [IO.File]::WriteAllText((Join-Path $tmp 'tools\b.ps1'),
            (@('No-Such-Function -x 1') -join $nl))
        $r = Test-Tree $tmp
        if (-not ($r.Missing -match 'No-Such-Function')) {
            Write-Host '[FAIL] self-test: an undefined call was NOT reported'; exit 1
        }
        Write-Host '[PASS] self-test: a call to an undefined command was reported'
    }
    finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
    exit 0
}

$r = Test-Tree $root
if ($r.ContainsKey('Error')) {
    Write-Host ('[FAIL] script calls: ' + $r.Error)
    exit 1
}
Write-Host ('[script-call] {0} file(s), {1} function definition(s) collected' -f $r.Files, $r.Defined)
if ($r.Missing.Count -gt 0) {
    foreach ($m in $r.Missing) { Write-Host ('[FAIL] script calls: ' + $m) }
    Write-Host ('[FAIL] script calls: {0} call(s) to commands nothing defines' -f $r.Missing.Count)
    exit 1
}
Write-Host '[PASS] script calls: every command called in tests/ and tools/ is defined or built in'
