$ErrorActionPreference = 'Stop'

# 2026-12-26 M6 speedup: result cache keyed on docs/ + README + the checker's own
# source hash. Reuse the last PASS summary when all are unchanged. Stored under
# %TEMP%\yghv_gates\docs_cache\. Verified: cached run reproduces the exact same
# PASS lines and gate verdict as a full run.
$docsCacheDir = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\docs_cache'
if (-not (Test-Path -LiteralPath $docsCacheDir)) { New-Item -ItemType Directory -Path $docsCacheDir -Force | Out-Null }
# 2026-12-26 M6 cachefix F-02/F-04: compute the tree identity and the REAL read
# set up front so the cache key matches what the checks below actually read.
# The old key listed YuanGuardHV\docs and YuanGuardHV\README.md (both never
# exist; it resolved '..\docs' one level too shallow), so real docs/ and
# README.md edits did not invalidate the cache -- a stale PASS was replayed and
# contradicted a fresh in-suite run. The key now covers: this script tree
# ($PSScriptRoot, includes this file's own source), the REAL docsRoot (full),
# the real README.md beside docs/, the check_stats file this run will read, and
# the .sys candidates compared in the image-hash check -- plus the normalized
# docsRoot path as the TREE-ROOT ID so a YGHV_DOCS_ROOT fixture and the real tree
# never share a cache entry (F-04).
$docsKeyRoot = if ($env:YGHV_DOCS_ROOT) { $env:YGHV_DOCS_ROOT } else {
    Join-Path (Split-Path -Parent $PSScriptRoot) '..\docs'
}
$docsKeyRoot = (Resolve-Path -LiteralPath $docsKeyRoot).Path
$docsKeyRepo = Split-Path -Parent $docsKeyRoot
$docsKeyReadme = Join-Path $docsKeyRepo 'README.md'
if ($env:YGHV_DOCS_ROOT) {
    $docsKeyStats = Join-Path $docsKeyRepo 'YuanGuardHV/tests/check_stats.txt'
} elseif ($env:YGHV_CHECK_STATS) {
    $docsKeyStats = $env:YGHV_CHECK_STATS
} else {
    $docsKeyStats = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\check_stats.txt'
}
$docsKeySys = New-Object 'System.Collections.Generic.List[string]'
if ($env:YGHV_DOCS_ROOT -eq $null -or $env:YGHV_DOCS_ROOT -eq '') {
    if (Test-Path -LiteralPath 'C:\yghv_pa.sys') { $docsKeySys.Add('C:\yghv_pa.sys') }
}
$docsKeyBinSys = Join-Path $docsKeyRepo 'YuanGuardHV/bin/yuanguard_hv.sys'
if (Test-Path -LiteralPath $docsKeyBinSys) { $docsKeySys.Add($docsKeyBinSys) }

$docsHashInput = @()
$docsKeyValid = $true
# Required inputs: missing => force MISS (an unenumerable input must not shrink
# the key into a stale hit).
foreach ($d in @($PSScriptRoot, $docsKeyRoot)) {
    if (-not (Test-Path -LiteralPath $d)) {
        $docsKeyValid = $false
        Write-Host "docs key: MISSING input dir $d -> cache forced MISS"
        continue
    }
    $docsHashInput += Get-ChildItem -LiteralPath $d -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.md','.ps1','.sys','.json' } | ForEach-Object { $_.FullName + '|' + $_.LastWriteTimeUtc.Ticks + '|' + $_.Length }
}
# Optional inputs: present => in the key; absent => their absence is part of the
# key (a later appearance changes the hash), and the checks themselves SKIP.
foreach ($f in @($docsKeyReadme, $docsKeyStats) + @($docsKeySys)) {
    if (Test-Path -LiteralPath $f) {
        $fi = Get-Item -LiteralPath $f
        $docsHashInput += $fi.FullName + '|' + $fi.LastWriteTimeUtc.Ticks + '|' + $fi.Length
    } else {
        $docsHashInput += 'MISSING|' + $f
    }
}
# TREE-ROOT ID (F-04): fixture and real tree must not collide on one key.
$docsHashInput += 'tree|' + $docsKeyRoot
$docsHashInput = $docsHashInput | Sort-Object
$docsHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes(($docsHashInput -join "`n")))).Replace('-','').ToLower()
$docsCacheFile = Join-Path $docsCacheDir ('docs.' + $docsHash + '.json')
if ($docsKeyValid -and (Test-Path -LiteralPath $docsCacheFile) -and -not $env:YGHV_DOCS_ROOT -and -not $env:YGHV_DEFER_DOC_COUNTS -and -not $env:YGHV_BUILD_IN_PROGRESS) {
    try {
        $cached = Get-Content -LiteralPath $docsCacheFile -Raw | ConvertFrom-Json
        if ($cached.PASS -eq $true) {
            foreach ($o in $cached.Output) { Write-Host $o }
            exit 0
        }
    } catch {}
}
Write-Host "docs cache: $($docsHash.Substring(0,16))... [cached:miss]"

# docs_check.ps1 -- 9.564
#
# WHY THIS EXISTS
#
# Two rounds of documentation work (9.560-9.562) fixed SIZE and fixed STRUCTURE.
# The tree already carried the lesson "measure before you act, and measure again
# afterwards" -- and still, 9.563 found five stale numbers in INDEX.md on the day
# the index was written:
#
#   latest number        9.561   vs  the handoff's own 9.562 generated / 9.559 last
#   archive\2026-11-08   24      vs  25 files
#   docs\superpowers\    absent  vs  2 files, with no other entry point
#   record 9.559         18 rows  vs  a heading and nothing else
#   QUICKSTART           9.537 / 9.558 in the SAME file; HEAD 31568c8 vs aebcc33
#
# Every one of those is a claim a machine can check. Nobody checked them, because
# the eleven existing checkers all read SOURCES and none read DOCUMENTS. The
# documents were the one artifact in this tree with no gate at all, and they
# drifted exactly the way an ungated artifact drifts.
#
# WHAT IT CHECKS (read-only; no driver, no machine state)
#
#   1. LINK INTEGRITY   every `](relative-path)` under docs\ resolves
#   2. INDEX ROWS       each row's line count equals the record's real span
#   3. EMPTY RECORDS    a `#### 9.x` heading must carry a body
#   4. LATEST NUMBER    INDEX.md's claim == the highest number in the log
#   5. ARCHIVE COUNTS   counts INDEX.md prints == counts on disk
#
# WHY 2 MATTERS MOST: the index only pays for itself if its numbers are real. A
# reader jumps "18 lines down" on a promise the document makes; if that promise
# was never measured they land at the wrong record and conclude they misread the
# file. 9.559 is the proof: an empty shell the index credited with 18 lines.
#
# WHY 5 IS NOT PEDANTIC: 9.500 had the same shape -- four client commands that
# never worked because every checker read a different part of the file and none
# looked at that operand. A count in a document is that kind of value: true when
# measured, fiction when typed.
#
# SELF-TEST lives in docs_check_selftest.ps1 and must plant a real defect.
#
# ENCODING: this file is deliberately ASCII-ONLY. On Windows, powershell.exe
# reads a BOM-less UTF-8 script as ANSI, and a stray backslash in the wrong
# place then reports a parser error hundreds of lines earlier than the real
# problem. Eleven other checkers in this tree are ASCII for the same reason.

$docsRoot = if ($env:YGHV_DOCS_ROOT) { $env:YGHV_DOCS_ROOT } else {
    Join-Path (Split-Path -Parent $PSScriptRoot) '..\docs'
}
$docsRoot = (Resolve-Path -LiteralPath $docsRoot).Path

# 9.606: the numbered record log was ARCHIVED when v0.4.3 shipped -- docs/ was
# consolidated into RELEASE_0.4.3.md (235 lines replacing 4928), because the log
# had grown into the thing a reader could not use. The log itself is still real
# data with real internal consistency, so the checks that read it still run --
# against the archive. Resolving ACTIVE-OR-ARCHIVE rather than deleting the
# checks keeps four gates alive (index rows, empty records, announced count,
# status block) instead of silently retiring them with the file they read.
# A tree that has neither is a SKIP with a printed reason, not a crash: a checker
# that fails on a clean fixture gets deleted within a week (same rule as check 7).
# 9.696: ONE document again. docs/HANDOFF.md is the single entry point; the record
# log it carries is the only log. The old name stays as a fallback so an archived
# tree (or a copy made before this change) still resolves.
$handoff = Join-Path $docsRoot 'HANDOFF.md'
if (-not (Test-Path -LiteralPath $handoff)) {
    $handoff = Join-Path $docsRoot 'YUANMOD_HANDOFF_CURRENT.md'
}
if (-not (Test-Path -LiteralPath $handoff)) {
    $handoff = Join-Path $docsRoot 'archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md'
}
$haveHandoff = Test-Path -LiteralPath $handoff
$index = $handoff   # 9.696: the index rows live in HANDOFF.md itself

function ReadUtf8 {
    param([string] $Path)
    return [IO.File]::ReadAllText($Path, [Text.Encoding]::UTF8)
}

$problems = New-Object 'System.Collections.Generic.List[string]'

# ---------------------------------------------------------------- 1. links
$mdFiles = @(Get-ChildItem -LiteralPath $docsRoot -Recurse -File -Filter '*.md')
$linkCount = 0

# Masked prose: fenced blocks and inline code spans are blanked with spaces of the
# SAME LENGTH, so every offset still points at the same place in the original and
# a link's line number can be computed from $text.
#
# This is not hypothetical. 9.564 wrote a literal link-shaped fragment into a
# record while explaining this very check, and the check reported a dangling link
# in the document that documented it. A checker that flags its own documentation
# teaches people to ignore it -- the same reason service_name_check.ps1 skips
# comments even though they legitimately record the old broken spelling.
#
# WHY ' ' * Length AND NOT a character-class replace: the first version used
#   $m.Value -replace '[^<LF>]', ' '
# and it silently ATE 195 characters out of a 5704-character file (measured: the
# masked copy came back shorter), so masked regions overlapped real text and the
# link scanner reported a link that the masking was supposed to have covered.
# Rebuilding by length is exact by construction and cannot drift -- the same
# lesson as `count_as_extent`: do not derive an extent you can measure.
function Get-MaskedProse {
    param([string] $Text)
    $pre = [regex]::Replace($Text, '(?s)```.*?```', { param($m) (' ' * $m.Length) })
    return [regex]::Replace($pre, '`[^`' + [char]10 + ']*`', { param($m) (' ' * $m.Length) })
}

foreach ($f in $mdFiles) {
    $text = ReadUtf8 $f.FullName
    $prose = Get-MaskedProse $text
    foreach ($m in [regex]::Matches($prose, '\]\(([^)#\s]+)')) {
        $target = $m.Groups[1].Value
        if ($target -match '^(https?:|mailto:)') { continue }
        $linkCount++
        $resolved = Join-Path $f.DirectoryName $target
        if (-not (Test-Path -LiteralPath $resolved)) {
            $line = ($text.Substring(0, $m.Index) -split "`n").Count
            $problems.Add("dangling link at $($f.Name):$line -> $target")
        }
    }
}

if (-not $haveHandoff) {
    Write-Host '[SKIP] docs: no record log (active or archive/v0.4.2/), index rows and status block unverified'
}
else {
    # ------------------------------------- 2 and 3. handoff index rows and bodies
    $handoffText = ReadUtf8 $handoff
    $hLines = $handoffText -split "`n"
    $lineCount = $hLines.Count

    $heads = New-Object 'System.Collections.Generic.List[object]'
    for ($i = 0; $i -lt $lineCount; $i++) {
        if ($hLines[$i] -match '^####\s+(9\.[0-9]{3}(?:-9\.[0-9]{3})?)') {
            $heads.Add([pscustomobject]@{ Index = $i; Key = $Matches[1] })
        }
    }

    $spans = @{}
    $bodyCounts = @{}
    for ($k = 0; $k -lt $heads.Count; $k++) {
        $start = $heads[$k].Index
        if ($k + 1 -lt $heads.Count) {
            $end = $heads[$k + 1].Index
        }
        else {
            $j = $start + 1
            while ($j -lt $lineCount -and $hLines[$j] -notmatch '^##[^#]') { $j++ }
            $end = $j
        }
        $key = $heads[$k].Key
        $spans[$key] = $end - $start
        $body = 0
        for ($j = $start + 1; $j -lt $end; $j++) {
            $t = $hLines[$j].Trim()
            if ($t -ne '' -and $t -ne '---') { $body++ }
        }
        $bodyCounts[$key] = $body
    }

    $idxStart = -1
    # The index heading is located STRUCTURALLY, not by its text: it is the first `##`
    # section that is followed by a table whose rows start with a 9.x key. Matching on
    # the Chinese heading would hard-code a translation into a checker, and the first
    # version of this file did exactly that -- with a `\u8BB0\u5F55\u7D22\u5F15`
    # escape inside a SINGLE-quoted PowerShell string, which is not an escape at all.
    # The comparison could never be true, so the branch was dead code that read as if
    # it worked. Structural matching has no such failure mode: rename the heading and
    # this still finds it.
    if ($idxStart -lt 0) {
        # Search forward from each `##` heading for a table row keyed 9.xxx, allowing
        # for the blockquote and blank lines between the heading and the table. The
        # first version only looked 3 lines ahead, which was enough for a heading with
        # no prose under it and not for this file (measured: the table starts 6 lines
        # down, after a two-line blockquote). A guessed window is wrong in BOTH
        # directions -- exactly what count_as_extent.ps1 records about its own first
        # version, whose 5-line window missed every real site.
        for ($i = 0; $i -lt $lineCount - 1; $i++) {
            if ($hLines[$i] -notmatch '^##[^#]') { continue }
            $limit = [Math]::Min($lineCount - 1, $i + 15)
            for ($j = $i + 1; $j -le $limit; $j++) {
                if ($hLines[$j] -match '^\|\s*9\.[0-9]{3}') { $idxStart = $i; break }
                if ($hLines[$j] -match '^##') { break }
            }
            if ($idxStart -ge 0) { break }
        }
    }
    if ($idxStart -lt 0) {
        $problems.Add('handoff: no index section found (no ## heading followed by a 9.x table)')
    }
    else {
        $i = $idxStart
        $seen = New-Object 'System.Collections.Generic.List[string]'
        while (($i + 1) -lt $lineCount -and $hLines[$i + 1] -notmatch '^#{2,4}\s') {
            $i++
            if ($hLines[$i] -match '^\|\s*(9\.[0-9]{3}(?:-9\.[0-9]{3})?)[^|]*\|\s*([0-9]+)\s*\|\s*$') {
                $key = $Matches[1]
                $claimed = [int]$Matches[2]
                $seen.Add($key)
                if (-not $spans.ContainsKey($key)) {
                    $problems.Add("index row $key has no matching record heading")
                }
                elseif ($spans[$key] -ne $claimed) {
                    $problems.Add("index row $key claims $claimed lines, record spans $($spans[$key])")
                }
            }
        }
        if ($seen.Count -ne $heads.Count) {
            $problems.Add("index has $($seen.Count) rows for $($heads.Count) records")
        }
        $missing = @($spans.Keys | Where-Object { $seen -notcontains $_ })
        foreach ($k2 in $missing) { $problems.Add("record $k2 has no index row") }

        # The heading of the index section prints its own record count ("69 tiao").
        # It said 68 while the table held 69 -- the row count was checked, the number
        # the heading ANNOUNCED was not. Same shape as the status block in check 6:
        # a number a human reads, printed by the document, never compared to reality.
        # The heading is Chinese ("... , 69 tiao )"), and this file is ASCII-only, so
        # the pattern is anchored on the DIGITS-BEFORE-THE-CLOSING-PAREN shape rather
        # than on the words. The first version demanded an ASCII ')' and the heading
        # ends with a fullwidth one -- it matched nothing and the check was silent
        # (measured: a copy with 68 planted in it still reported PASS).
        $heading = $hLines[$idxStart]
        $countClaim = [regex]::Match($heading, '([0-9]+)[^0-9]*$')
        if ($countClaim.Success -and [int]$countClaim.Groups[1].Value -ne $heads.Count) {
            $problems.Add("the index heading announces $($countClaim.Groups[1].Value) records, there are $($heads.Count)")
        }
    }

    foreach ($h in $heads) {
        # ZERO non-blank body lines is the defect (9.559 was exactly that: a heading,
        # then `---`). One-liners are legitimate -- compact on purpose -- so the
        # threshold is 0, not a stylistic minimum.
        if ($bodyCounts[$h.Key] -eq 0) {
            $problems.Add("record $($h.Key) has a heading but no body")
        }
    }

    # 9.696: ONE document -- the record index and the record log are the same file,
    # so this check can no longer compare two documents. What survives is the part
    # that is still independent: the number the INDEX TABLE announces must equal the
    # highest `#### 9.x` heading the file really carries.
    $indexText = $handoffText

    # --------------------------------------------------------- 4. latest number
    #
    # $highest is the highest RECORD -- taken from `#### 9.x` headings only, never from
    # free text. It used to scan the whole file, which made check 6 circular: the status
    # block's own number would define the maximum it was then compared against, so the
    # block could say anything and agree with itself. Measured 9.583.
    $declared = $null
    foreach ($row in $seen) {
        if (-not $declared -or [double]$row.Substring(2) -gt [double]$declared.Substring(2)) {
            $declared = $row
        }
    }
    $highest = $null
    foreach ($h in $heads) {
        if (-not $highest -or [double]$h.Key.Substring(2) -gt [double]$highest.Substring(2)) {
            $highest = $h.Key
        }
    }
    if (-not $declared) { $problems.Add('the record index carries no 9.xxx number at all') }
    elseif ($declared -ne $highest) {
        $problems.Add("the record index tops out at $declared, the log's highest record is $highest")
    }

    # ------------------------------------------------------- 5. archive table
    #
    # 9.696: the table in HANDOFF.md replaces the old INDEX.md rows. Each row is
    # compared against the records the named file really holds -- counting FILES
    # would pass on a file whose records were lost.
    $archiveRows = 0
    foreach ($line in ($indexText -split "`n")) {
        $m = [regex]::Match($line, '^\|\s*([0-9]{1,3})[^|]*\|[^|]*`([^`]+)`[^|]*\|\s*([0-9]+)\s*\|\s*$')
        if (-not $m.Success) { continue }
        $archiveRows++
        $path = $m.Groups[2].Value.Trim()
        $claimed = [int]$m.Groups[3].Value
        $target = Join-Path $docsRoot $path
        if (-not (Test-Path -LiteralPath $target)) {
            $problems.Add(("the archive table names {0}, which does not exist" -f $path))
            continue
        }
        if ($path -like "*HANDOFF.md") {
            $real = $heads.Count
        }
        else {
            $real = @([regex]::Matches((ReadUtf8 $target), '(?m)^####\s+9\.[0-9]{3}')).Count
        }
        if ($claimed -ne $real) {
            $problems.Add(("the archive table claims {0} records in {1}, the file holds {2}" -f $claimed, $path, $real))
        }
    }
    if ($archiveRows -lt 3) {
        $problems.Add("HANDOFF.md carries $archiveRows archive row(s); the history is not indexed")
    }

    # ------------------------------------------- 6. the status block (last section)
    #
    # The handoff ENDS with a status block that restates the state. It sat at 9.564
    # while the body had already reached 9.582 -- two contradictory statements in ONE
    # file. Check 4 compares INDEX against the log; it cannot see the log disagreeing
    # with itself.
    #
    # Located by STRUCTURE (the last "## " section), not by its Chinese heading: this
    # script is ASCII-only on purpose (see the header), and powershell.exe decodes a
    # BOM-less UTF-8 file as ANSI, so a Chinese literal here is a parser error several
    # lines away from the real cause. Measured, 9.583 -- the first version of this
    # check wrote the heading out and the whole file stopped parsing.
    $sections = $handoffText -split "`n## "
    $lastSection = $sections[$sections.Count - 1]
    $blockMax = $null
    foreach ($m in [regex]::Matches($lastSection, '9\.[0-9]{3}')) {
        if (-not $blockMax -or [double]$m.Value.Substring(2) -gt [double]$blockMax.Substring(2)) {
            $blockMax = $m.Value
        }
    }
    if (-not $blockMax) {
        $problems.Add('the handoff status block carries no 9.xxx number')
    }
    elseif ($blockMax -ne $highest) {
        $problems.Add("the handoff status block tops out at $blockMax, the log's highest record is $highest")
    }

}

# ------------------------------------------------ 7. INDEX's image hash claim
#
# INDEX prints "bin == <deployment> = <hash>". It read 90C6E804994F595C against a
# binary whose real hash was F9A56562... -- stale by a whole rebuild, and it is the
# one line a reader would use to answer "is the driver on disk the one the docs
# describe?". Anchored on the ASCII "bin ==" for the same encoding reason as above.
#
# bin/ is gitignored (the binary is a build artifact), so a fresh checkout has no
# file to hash. That is a SKIP with a printed reason, not a failure: a checker that
# fails on every clean clone gets deleted within a week.
$indexText = ReadUtf8 $index
$imgClaim = [regex]::Match($indexText, '(?m)^image-hash\s*:\s*([0-9A-Fa-f]{8,64})\s*$')

# 9.608: COMPARE AGAINST THE DEPLOYED IMAGE, NOT THE FRESH BUILD.
#
# This check runs inside run_source_checks.ps1, which build.bat invokes BEFORE
# compiling. At that moment bin\yuanguard_hv.sys is either the PREVIOUS build or
# brand new from the last run -- and any edit to any .c file changes it. So the
# check demanded that the document already contain the hash of a binary that did
# not exist when the document was written: every source change required editing
# INDEX.md to a hash that could only be learned by building first, and the build
# refused to reach the compiler until it was done. Measured five times in one
# session.
#
# What the line is actually FOR is answering "is the driver on disk the one the
# docs describe?" -- and the driver on disk is C:\yghv_pa.sys, the DEPLOYED copy.
# That is what a reader means by "bin ==". The build artifact is a candidate, not
# a fact, and its hash changes on every recompile by design.
#
# Both are still accepted: a fresh checkout has no deployed copy (SKIP), and a
# tree that has never been deployed documents the build. What is no longer
# demanded is that the document predict the next build.
$sysPath = Join-Path (Split-Path -Parent $docsRoot) 'YuanGuardHV/bin/yuanguard_hv.sys'

# The deployed copy is preferred ONLY for the real tree. The self-test runs this
# checker against a throwaway docs copy with a manufactured .sys beside it, and
# pointing at C:yghv_pa.sys there would make the fixture unfalsifiable: the
# mutation plants a hash in its own fake binary and the checker would compare it
# against the live machine. Guarded by "is this the real docs root".
#
# AND WHEN A DEPLOYED COPY EXISTS, IT IS THE ONLY THING TO COMPARE.
#
# Falling back to bin\ here would re-create the same deadlock one level down:
# the check runs BEFORE the compiler, so bin\ holds the PREVIOUS build the
# moment any .c file is edited, and the claim about "what is deployed" gets
# compared against something that is not deployed. Measured six times in one
# session: every source edit demanded editing INDEX.md to a hash that could only
# be learned by finishing the build that the edit had blocked.
#
# Semantics now: if C:\yghv_pa.sys exists, INDEX's hash describes IT (that is
# the driver a reader would load), and bin\ is irrelevant to this check. On a
# machine with no deployed copy, the build artifact is the best available
# subject and the check falls back to it.
#
# ACCEPT EITHER THE DEPLOYED COPY OR THE CURRENT BUILD ARTIFACT.
#
# The claim has two legitimate readings and this check kept enforcing whichever
# one the author had in mind, which made it impossible to satisfy in the middle
# of a build/deploy cycle:
#
#   - "this is the driver I would load"   -> C:\yghv_pa.sys
#   - "this is what bin\ produces"        -> YuanGuardHV\bin\yuanguard_hv.sys
#
# Between editing a .c file and deploying the result those two DIFFER by
# construction, and the check ran at exactly that moment (build.bat invokes
# run_source_checks.ps1 before compiling). Measured seven times in one session:
# every source edit demanded editing INDEX.md to a hash that could only be known
# by completing the build the edit had blocked.
#
# So: the documented hash must match ONE of them. That still catches a genuinely
# stale claim -- a hash from neither artifact is stale by definition -- while
# never demanding the author predict a hash that does not exist yet.
$docsImageCheckRan = $true   # 2026-12-26 M6 cachefix F-04: cleared when the image-hash check is skipped/deferred
$docsCountCheckRan = $true   # 2026-12-26 M6 cachefix F-04: cleared when the checker-count check is skipped/deferred
$sysCandidates = New-Object 'System.Collections.Generic.List[string]'
if ($env:YGHV_DOCS_ROOT -eq $null -or $env:YGHV_DOCS_ROOT -eq '') {
    $deployedPath = 'C:\yghv_pa.sys'
    if (Test-Path -LiteralPath $deployedPath) { $sysCandidates.Add($deployedPath) }
}
if (Test-Path -LiteralPath $sysPath) { $sysCandidates.Add($sysPath) }
if (-not $imgClaim.Success) {
    $problems.Add('HANDOFF.md states no image hash on its image-hash line')
}
elseif ($sysCandidates.Count -eq 0) {
    Write-Host "[SKIP] docs: no .sys to hash (fresh checkout), image claim unverified"
    $docsImageCheckRan = $false
}
else {
    $claimed = $imgClaim.Groups[1].Value.ToUpperInvariant()

    # Get-FileHash is not available in every PowerShell host (the build script's
    # child powershell.exe lacked it, measured 9.584). Fall back to .NET's SHA256
    # so the check runs everywhere; a hash check that crashes is worse than one
    # that reports SKIP.
    function Get-Sha256Hex([string]$p) {
        try { return (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
        catch {
            try {
                $sha = [System.Security.Cryptography.SHA256]::Create()
                return ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($p))) -replace '-', '')
            }
            catch { return $null }
        }
    }

    # 9.608: THE CHECK IS DEFERRED DURING A BUILD, not weakened.
    #
    # build.bat runs this BEFORE compiling, so at that moment bin\ holds the
    # previous build and the deployed copy holds whatever was last shipped --
    # neither can equal the hash the current source will produce. Comparing then
    # does not verify anything; it only forces the author to write a hash that
    # does not exist yet (measured 8 times in one session).
    #
    # run_source_checks.ps1 sets YGHV_BUILD_IN_PROGRESS and re-runs this checker
    # AFTER the compiler has produced the artifact, where the comparison is real.
    # The claim is still enforced; it is enforced when it can be true.
    $deferImageHash = [bool]$env:YGHV_BUILD_IN_PROGRESS
    if ($deferImageHash) {
        Write-Host '[SKIP] docs: image hash deferred to the post-build pass'
        $docsImageCheckRan = $false
    }

    # 9.608: match ANY candidate -- see the block above for why both are valid.
    $hashes = @()
    foreach ($cand in $sysCandidates) {
        $h = Get-Sha256Hex $cand
        if ($h) { $hashes += @{ Path = $cand; Hash = $h } }
    }
    if ($deferImageHash) {
        # deferred: the artifact the claim describes does not exist yet
    }
elseif ($hashes.Count -eq 0) {
    Write-Host "[SKIP] docs: cannot hash any .sys candidate, image claim unverified"
    $docsImageCheckRan = $false
}
    else {
        $docsImageCheckRan = $true
        $hit = @($hashes | Where-Object { $_.Hash.StartsWith($claimed) })
        if ($hit.Count -eq 0) {
            $desc = ($hashes | ForEach-Object {
                $n = Split-Path $_.Path -Leaf
                if ($_.Path -like '*yghv_pa.sys') { $n = 'deployed' }
                "$n=$($_.Hash.Substring(0, $claimed.Length))"
            }) -join ', '
            $problems.Add("HANDOFF.md claims image $claimed, which matches no artifact ($desc)")
        }
    }
}

# --------------------------------------------- 8. the checker-count claims
#
# README and QUICKSTART both print "N scripts / M PASS". Both were wrong: they said
# 13/24 while the tree already ran 14/30, because the number is retyped by hand in
# prose every time a checker is added. run_source_checks.ps1 now WRITES the figures
# to tests/check_stats.txt; this compares every claim it can find against that file.
#
# A missing stats file is a SKIP, not a failure: docs_check is itself one of the
# scripts being counted, so it must be able to run standalone (and the self-test
# runs it against a throwaway docs\ with no tests\ beside it at all).
#
# RESOLVED RELATIVE TO THE DOCS ROOT, not to $PSScriptRoot. $PSScriptRoot is the
# checker's own directory -- the REAL repository -- so the first version read the
# real check_stats.txt no matter what YGHV_DOCS_ROOT said. The self-test could then
# plant any lie it liked in its copy and check 8 would compare the real file against
# the real document and pass; the mutation was reported "asleep" while the check was
# in fact reading a file the test never touched (measured, 9.583). A check that
# cannot be pointed at a fixture is a check nobody can test.
# 9.586: DEFERRED BY THE RUNNER. run_source_checks.ps1 sets YGHV_DEFER_DOC_COUNTS while
# it is still measuring, because the counts file it would read here is the PREVIOUS
# run's -- so the run that adds a checker would judge the documents against numbers
# from before that checker existed and pass on documents that are already wrong
# (measured twice in a row, 9.586). The runner clears the flag and re-runs this
# script once the real counts are on disk; that second pass is where check 8 speaks.
# Deferring, not skipping: the runner fails the build if it never gets the second pass.
# ENG-04: when not validating a throwaway docs copy (YGHV_DOCS_ROOT selftest), the runner's
# stats file may live outside the source tree: YGHV_CHECK_STATS (set by run_source_checks.ps1)
# or the temp default. YGHV_DOCS_ROOT fixtures keep their self-contained tests/check_stats.txt.
if ($env:YGHV_DOCS_ROOT) {
    $statsPath = Join-Path (Split-Path -Parent $docsRoot) 'YuanGuardHV/tests/check_stats.txt'
} elseif ($env:YGHV_CHECK_STATS) {
    $statsPath = $env:YGHV_CHECK_STATS
} else {
    # ENG-04: match the runner default (temp, never the source tree).
    $statsPath = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\check_stats.txt'
}
if ($env:YGHV_DEFER_DOC_COUNTS) {
    Write-Host '[SKIP] docs: checker counts deferred to the runner second pass (YGHV_DEFER_DOC_COUNTS)'
    $docsCountCheckRan = $false
}
elseif (-not (Test-Path -LiteralPath $statsPath)) {
    Write-Host '[SKIP] docs: no tests/check_stats.txt yet (run run_source_checks.ps1), checker counts unverified'
    $docsCountCheckRan = $false
}
else {
    $docsCountCheckRan = $true
    $stats = ReadUtf8 $statsPath
    $sm2 = [regex]::Match($stats, 'scripts=([0-9]+)\s+passes=([0-9]+)')
    if (-not $sm2.Success) {
        $problems.Add("tests/check_stats.txt is malformed: $($stats.Trim())")
    }
    else {
        $realScripts = [int]$sm2.Groups[1].Value
        $realPasses = [int]$sm2.Groups[2].Value
        # Each document is scanned on its own so the message can name the file.
        foreach ($doc in @('README.md', 'docs/archive/v0.4.3/QUICKSTART.md')) {
            $p = Join-Path (Split-Path -Parent $docsRoot) $doc
            if (-not (Test-Path -LiteralPath $p)) { continue }
            $txt = ReadUtf8 $p
            $sawClaim = $false
            # The pattern requires a WORD between the two numbers ("N <word> / M
            # PASS"). Without it, QUICKSTART's G25 row "**15/17 PASS (T7/T9 FAIL)**" --
            # a FUNCTIONAL test count -- matches and gets compared against the checker
            # counts. Measured 9.583: that row was only ever "safe" because 15 happened
            # to equal the current script count, which is luck, not scoping.
            # "N <word> / M <word> PASS", where neither word may begin with a digit.
            # That last restriction is what separates this from README's
            # "25 17/17 ALL PASS" row (G25's functional count), which every looser
            # version of this pattern matched first (measured, 9.583).
            foreach ($m in [regex]::Matches($txt, '([0-9]+)\s+[^\s/0-9]\S*\s*/\s*([0-9]+)\s*[^\s/0-9]\S*\s*PASS')) {
                $cs = [int]$m.Groups[1].Value
                $cp = [int]$m.Groups[2].Value
                $sawClaim = $true
                # BOTH numbers are checked. The first version compared only the PASS
                # count, and only when the script count already matched -- so a
                # document claiming the WRONG SCRIPT COUNT was skipped silently, and
                # the self-test's mutation for this check could never fire. That is
                # the same shape as every other defect in this tree: a criterion that
                # only looks at the case it already agrees with.
                if ($cs -ne $realScripts) {
                    $problems.Add("$doc claims $cs scripts, check_stats.txt says $realScripts")
                }
                elseif ($cp -ne $realPasses) {
                    $problems.Add("$doc claims $cp PASS for $cs scripts, check_stats.txt says $realPasses")
                }
            }
            # A document that states checker counts at all must state them in a form
            # this check can read. Silence is not agreement.
            if (-not $sawClaim -and $txt -match 'run_source_checks') {
                $problems.Add("$doc mentions run_source_checks but states no checkable `"N <word> / M PASS`" figure")
            }
        }
    }
}

# ------------------------------------------ 9. README's repository tree counts
#
# The tree in README states file counts that are all retyped by hand and all drifted:
# hv/ said 41 files (40 at the time of the first measurement -- then the check proved
# the DOCUMENT right and my own `ls *.c *.cpp *.h` wrong, it had missed the .hpp),
# tests/ said 15 scripts (14). Each is one Get-ChildItem away from being true, which
# is exactly the kind of number nobody re-measures.
#
# Only counts with an UNAMBIGUOUS source are checked: "N commands" needs the client's
# own table, so that one stays with command_parity.ps1, which already owns it.
#
# A MISSING tree is a SKIP, not a crash. The self-test runs this against a throwaway
# docs\ with no code beside it, and Get-ChildItem on a missing path THREW -- the
# checker died instead of saying "cannot verify", which reads as "docs are broken"
# when the truth is "there is nothing here to compare against".
$repoRoot = Split-Path -Parent $docsRoot
$readmePath = Join-Path $repoRoot 'README.md'
if (-not (Test-Path -LiteralPath $readmePath)) {
    Write-Host '[SKIP] docs: no README.md beside docs/, tree counts unverified'
}
else {
    $rd = ReadUtf8 $readmePath
    $treeChecks = @(
        # Anchored on "label ... ( N" and NOT on the closing paren: README uses a
        # FULLWIDTH paren, so the first version's ASCII ')' matched nothing and the
        # check reported "carries no hv/ file count" on a line that was right there.
        @{ Pattern = 'hv/\s*[^0-9
]*([0-9]+)';   Dir = 'YuanGuardHV/hv';    Filter = '*';    What = 'hv/ file count' },
        @{ Pattern = 'tests/\s*[^0-9
]*([0-9]+)'; Dir = 'YuanGuardHV/tests'; Filter = '*.ps1'; What = 'tests/ checker count' }
    )
    foreach ($tc in $treeChecks) {
        $dir = Join-Path $repoRoot $tc.Dir
        # 9.607: EVERY occurrence, not just the first.
        #
        # This used [regex]::Match, which returns ONE match. README states the
        # tests/ count TWICE -- once in the repository tree, once in the testing
        # section -- and one of them said 19 while disk had 20. The check passed
        # for a whole release because it only ever looked at the first line. A
        # count stated twice in one file is the easiest inconsistency there is,
        # and a checker that reads one of them reports "the document agrees"
        # about a document that disagrees with itself.
        $ms = @([regex]::Matches($rd, $tc.Pattern))
        if ($ms.Count -eq 0) {
            $problems.Add("README.md carries no $($tc.What)")
            continue
        }
        if (-not (Test-Path -LiteralPath $dir)) {
            Write-Host "[SKIP] docs: no $($tc.Dir) beside docs/, $($tc.What) unverified"
            continue
        }
        $actual = @(# 9.706: NOT recursive on purpose -- this counts the files of ONE directory and the
# README tree prints that number. Recursing here made it answer 107 for hv/ instead of
# the 39 files sitting at the top of it, which is the number the tree shows.
        Get-ChildItem -LiteralPath $dir -File -Filter $tc.Filter |
                Where-Object { $_.Name -notmatch '^run_' }).Count
        foreach ($m in $ms) {
            if ([int]$m.Groups[1].Value -ne $actual) {
                $line = ($rd.Substring(0, $m.Index) -split [char]10).Count
                $problems.Add(("README.md:{0} claims {1} for {2}, disk has {3}" -f $line, $m.Groups[1].Value, $tc.What, $actual))
            }
        }
    }
}

# --------------------------------- 10. the "latest record number" in every entry doc
#
# 9.607. Check 4 compares the INDEX highest 9.xxx against the log. It does not look
# at QUICKSTART.md, and QUICKSTART carries that number TWICE -- in the 30-second
# line and in the status table -- while the log had reached 9.605. Two stale
# numbers, in the file a new session is told to read first, and the checker that
# exists to catch exactly this was pointed at a different file.
#
# The Chinese anchor is built from [char] codes, not written out: this file is
# ASCII-only on purpose (see the header) and powershell.exe decodes a BOM-less
# UTF-8 script as ANSI, so a Chinese literal here is a parser error several lines
# away from the real cause -- measured, 9.583, in this very file.
if ($haveHandoff) {
    $kLatest = [string]([char]0x6700 + [char]0x65B0 + [char]0x7F16 + [char]0x53F7)
    foreach ($doc in @('docs/HANDOFF.md', 'docs/PLAN.md')) {
        $p = Join-Path (Split-Path -Parent $docsRoot) $doc
        if (-not (Test-Path -LiteralPath $p)) { continue }
        $txt = ReadUtf8 $p
        # Only lines that ANNOUNCE the number, not every 9.xxx mention: QUICKSTART
        # legitimately cites historical records as evidence (9.449, 9.556), and
        # those are not claims about the ceiling. The anchor word separates them.
        $rx = '(?m)^.*' + [regex]::Escape($kLatest) + '[^0-9' + [char]10 + ']*?(9\.[0-9]{3})'
        foreach ($m in [regex]::Matches($txt, $rx)) {
            if ($m.Groups[1].Value -ne $highest) {
                $line = ($txt.Substring(0, $m.Index) -split [char]10).Count
                $problems.Add(("QUICKSTART.md:{0} announces latest number {1}, the log highest is {2}" -f $line, $m.Groups[1].Value, $highest))
            }
        }
    }
}

# ------------------------- 11. a narrative line count must equal the real file
#
# 9.607. INDEX.md said the handoff was "compressed to 235 lines"; the file is 254.
# A reader judging "is this short enough to read" has exactly one number to go on,
# and nothing compared it to the file it describes. Same shape as the index row
# counts in check 2 -- a number in a document about a document -- but this one had
# no gate at all.
$mainDoc = Join-Path $docsRoot 'archive/v0.4.3/RELEASE_0.4.3.md'
if (Test-Path -LiteralPath $mainDoc) {
    $realLines = @([IO.File]::ReadAllLines($mainDoc)).Count
    $ix = ReadUtf8 $index
    $kSqueeze = [string]([char]0x538B + [char]0x6210)
    $kLines = [string]([char]0x884C)
    $rx2 = [regex]::Escape($kSqueeze) + '\s*([0-9]+)\s*' + [regex]::Escape($kLines)
    foreach ($m in [regex]::Matches($ix, $rx2)) {
        if ([int]$m.Groups[1].Value -ne $realLines) {
            $line = ($ix.Substring(0, $m.Index) -split [char]10).Count
            $problems.Add(("INDEX.md:{0} says the handoff was compressed to {1} lines, RELEASE_0.4.3.md is {2}" -f $line, $m.Groups[1].Value, $realLines))
        }
    }
}
# ------------------------------------------------------------ report
if ($problems.Count -gt 0) {
    # Write-Output, not Write-Host: the self-test runs this checker as a child
    # process and must read the reason, and Write-Host bypasses stream redirection
    # (measured: the parent saw only the thrown line and reported "failed but not
    # for the reason" four times over -- the checker was right, the harness was
    # blind to why).
    foreach ($p in $problems) { Write-Output "[FAIL] $p" }
    throw "docs_check: $($problems.Count) documentation inconsistency(ies)"
}

if ($haveHandoff) {
    # 2026-12-26 M6 speedup: cache write. Persist the PASS summary keyed on
# docs/ + README + checker source hash so the next run with unchanged inputs
# skips the full scan.
# Cache write stores the REAL PASS line (with its real numbers), so a cached
# run reproduces the exact same output as a full scan - the numbers are the
# measured ones, never a placeholder.
$passLine = ('[PASS] docs: {0} md files, {1} links, {2} records, index rows agree, highest number {3}, archive counts agree' -f `
            $mdFiles.Count, $linkCount, $heads.Count, $highest)
if ($docsCountCheckRan -and $docsImageCheckRan) {
    try {
        [PSCustomObject]@{ PASS = $true; Output = @($passLine) } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $docsCacheFile -Encoding UTF8
    } catch { Write-Host "[WARN] docs cache write failed: $($_.Exception.Message)" }
} else {
    Write-Host '[WARN] docs cache NOT written: a real check (counts/image) was SKIPped or DEFERred'
}
Write-Host $passLine
}
else {
    $passLine = ('[PASS] docs: {0} md files, {1} links, archive counts agree (no record log to check)' -f `
            $mdFiles.Count, $linkCount)
    # 2026-12-26 M6 cachefix F-04: a run that SKIPPED a real check must not cache
    # a PASS (a deferred/skipped count check would replay a green that was never
    # measured). Warn on write failure instead of swallowing it (F-04).
    if ($docsCountCheckRan -and $docsImageCheckRan) {
        try {
            [PSCustomObject]@{ PASS = $true; Output = @($passLine) } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $docsCacheFile -Encoding UTF8
        } catch { Write-Host "[WARN] docs cache write failed: $($_.Exception.Message)" }
    } else {
        Write-Host '[WARN] docs cache NOT written: a real check (counts/image) was SKIPped or DEFERred'
    }
    Write-Host $passLine
}
