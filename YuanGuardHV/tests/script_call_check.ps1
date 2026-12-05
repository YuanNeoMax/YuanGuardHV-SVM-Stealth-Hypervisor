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
# METHOD: parse every .ps1 under tests/ and tools/, collect every function defined anywhere
# in that set, and compare against every command call. A call that is neither defined here
# nor a known built-in is reported.
#
# WHAT IT CANNOT SEE: a call through a variable (& $name), a function defined by dot-sourced
# code from outside these two directories, and anything provided by a module that is not
# loaded when this runs. External executables are excluded by an explicit list, which is
# the honest way to say "these are not PowerShell".

$root = Split-Path -Parent $PSScriptRoot
$selfTest = $env:YGHV_CALL_CHECK_SELFTEST -eq '1'

# external programs -- not PowerShell commands, so they are out of scope by definition
$external = @('powershell', 'pwsh', 'cmd', 'python', 'clang-cl', 'cl', 'link', 'signtool',
              'certutil', 'sc', 'robocopy', 'msbuild', 'devenv', 'java', 'javac')

function Get-ScriptFiles([string]$Root) {
    $out = New-Object 'System.Collections.Generic.List[string]'
    foreach ($d in @((Join-Path $Root 'tests'), (Join-Path $Root 'tools'))) {
        if (-not (Test-Path -LiteralPath $d)) { continue }
        foreach ($f in [IO.Directory]::GetFiles($d, '*.ps1', [IO.SearchOption]::AllDirectories)) {
            $out.Add($f)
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
