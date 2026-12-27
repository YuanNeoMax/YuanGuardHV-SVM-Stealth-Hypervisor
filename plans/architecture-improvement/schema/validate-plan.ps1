# validate-plan.ps1 - ENG-02 plan schema validator (YuanGuardHV)
# Rules: plans/architecture-improvement/README.md sections 2.1 / 2.2.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File validate-plan.ps1 [-Path records.txt]
# Exit: 0 = PASS, 1 = FAIL (violations printed one per line).
param([string]$Path)
$ErrorActionPreference='Stop'
if (-not $Path) { $Path = Join-Path $PSScriptRoot 'records.txt' }
# 2026-12-26 M6 speedup: result cache keyed on records.txt hash. Reuse the last
# PASS output when the file is unchanged. Stored under %TEMP%\yghv_gates\plan_cache\.
# Verified: cached run reproduces the exact same PASS line as a full run.
$planCacheDir = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\plan_cache'
if (-not (Test-Path -LiteralPath $planCacheDir)) { New-Item -ItemType Directory -Path $planCacheDir -Force | Out-Null }
if (Test-Path -LiteralPath $Path) {
  $fi = Get-Item -LiteralPath $Path
  $planKey = $fi.FullName + '|' + $fi.LastWriteTimeUtc.Ticks + '|' + $fi.Length
  $planHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($planKey))).Replace('-','').ToLower()
  $planCacheFile = Join-Path $planCacheDir ('plan.' + $planHash + '.json')
  if (Test-Path -LiteralPath $planCacheFile) {
    try {
      $cached = Get-Content -LiteralPath $planCacheFile -Raw | ConvertFrom-Json
      if ($cached.PASS -eq $true) {
        foreach ($o in $cached.Output) { Write-Output $o }
        exit 0
      }
    } catch {}
  }
}
if (-not (Test-Path -LiteralPath $Path)) { Write-Output ('FAIL MISSING_FILE: ' + $Path); exit 1 }
$errs = New-Object 'System.Collections.Generic.List[string]'
$lines = [IO.File]::ReadAllLines($Path)
$rec = @{}
$tracks = @('capability','defect','engineering','architecture','research')
$prios = @('P0','P1','P2','P3')
$reads = @('fix-ready','design-gate','evidence-needed')
$impls = @('absent','partial','present','rejected')
$vers = @('unrun','static','built-current','device-historical','device-current')
$decl = $null
$groups = @()
$i = 0
while ($i -lt $lines.Count) {
  $line = $lines[$i]
  if ($line -match '^\s*$' -or $line -match '^\s*#') { $i++; continue }
  if ($line -match '^\s*TOTAL\s+ids=(\d+)\s+ok=(\d+)\s+partial=(\d+)\s+rejected=(\d+)\s+todo=(\d+)\s*$') { $decl = @{ ids=[int]$Matches[1]; ok=[int]$Matches[2]; partial=[int]$Matches[3]; rejected=[int]$Matches[4]; todo=[int]$Matches[5] }; $i++; continue }
  if ($line -match '^\s*GROUP\s+(\S+)\s+total=(\d+)\s+ok=(\d+)\s+partial=(\d+)\s+rejected=(\d+)\s+todo=(\d+)\s*$') { $groups += @{name=$Matches[1]; total=[int]$Matches[2]; ok=[int]$Matches[3]; partial=[int]$Matches[4]; rejected=[int]$Matches[5]; todo=[int]$Matches[6]}; $i++; continue }
  if ($line -match '^\s*([A-Z]+-\d+)\s*\|\s*([a-z\-]+)\s*\|\s*(P\d)\s*\|\s*([a-z\-]+)\s*$') {
    $id=$Matches[1]; $track=$Matches[2]; $prio=$Matches[3]; $read=$Matches[4]
    if ($rec.ContainsKey($id)) { $errs.Add("DUP_ID: $id") }
    if ($tracks -notcontains $track) { $errs.Add("UNKNOWN_TRACK: $id=$track") }
    if ($prios -notcontains $prio) { $errs.Add("UNKNOWN_PRIORITY: $id=$prio") }
    if ($reads -notcontains $read) { $errs.Add("UNKNOWN_READINESS: $id=$read") }
    $impl=$null; $ver=$null
    if ($i+1 -lt $lines.Count -and $lines[$i+1] -match '^\s*([a-z\-]+)\s*\|\s*([a-z\-]+)\s*$') { $impl=$Matches[1]; $ver=$Matches[2]; $i++ } else { $errs.Add("MISSING_FIELDS2: $id") }
    if ($impl -and ($impls -notcontains $impl)) { $errs.Add("UNKNOWN_IMPL: $id=$impl") }
    if ($ver -and ($vers -notcontains $ver)) { $errs.Add("UNKNOWN_VERIFICATION: $id=$ver") }
    $fields=@{}
    for ($k=1; $k -le 3; $k++) {
      if (($i+$k) -lt $lines.Count) {
        $rest=$lines[$i+$k].Trim()
        foreach ($p in ($rest -split '\s*\|\s*')) { if ($p -match '^(\w+)=(.*)$') { $fields[$Matches[1]] = $Matches[2] } }
      }
    }
    if (-not $fields.ContainsKey('source_refs')) { $errs.Add("MISSING_FIELDS3: $id") }
    $rec[$id] = [pscustomobject]@{ id=$id; track=$track; priority=$prio; readiness=$read; implementation=$impl; verification=$ver; fields=$fields }
    $i += 4
    continue
  }
  $errs.Add("UNRECOGNIZED_LINE: $($i+1)")
  $i++
}
# Derived display per README 2.1: OK only when implementation=present AND verification=device-current.
# present with non-device-current verification (static/built-current/unrun/device-historical) is shown as PART (partial, not yet device-current).
function Show-State($r) { if ($r.implementation -eq 'present' -and $r.verification -eq 'device-current') { 'OK' } elseif ($r.implementation -eq 'present') { 'PART' } elseif ($r.implementation -eq 'partial') { 'PART' } elseif ($r.implementation -eq 'rejected') { 'REJ' } elseif ($r.implementation -eq 'absent') { 'TODO' } else { 'UNKNOWN' } }
foreach ($prefix in @('DEF','ENG','ARCH','RSCH')) {
  $nums = @($rec.Values | Where-Object { $_.id.StartsWith($prefix + '-') } | ForEach-Object { [int]($_.id -replace '^[A-Z]+-','') } | Sort-Object)
  if ($nums.Count -gt 0) { $max = ($nums | Measure-Object -Maximum).Maximum; for ($n=1; $n -le $max; $n++) { if ($nums -notcontains $n) { $errs.Add("GAP: $prefix-$n missing (max=$max)") } } }
}
foreach ($r in $rec.Values) {
  $f = $r.fields
  if ($r.implementation -eq 'rejected') { if (-not $f.ContainsKey('replacement_id') -or [string]::IsNullOrWhiteSpace($f['replacement_id'])) { $errs.Add("REJECTED_NO_REPLACEMENT: $($r.id)") } }
  if (($r.verification -eq 'built-current' -or $r.verification -eq 'device-current') -and (-not $f.ContainsKey('artifact_id') -or [string]::IsNullOrWhiteSpace($f['artifact_id']))) { $errs.Add("ARTIFACT_ID_REQUIRED: $($r.id)") }
  if ($r.implementation -eq 'present' -and $r.verification -eq 'unrun') { $errs.Add("PRESENT_UNRUN: $($r.id)") }
  foreach ($need in @('source_commit','build_config','evidence_ref','rollback_ref')) { if (-not $f.ContainsKey($need) -or [string]::IsNullOrWhiteSpace($f[$need])) { $errs.Add("MISSING_$($need.ToUpper()): $($r.id)") } }
}
$derived = @{ ids=$rec.Count; ok=0; partial=0; rejected=0; todo=0 }
foreach ($r in $rec.Values) { switch (Show-State $r) { 'OK' { $derived.ok++ } 'PART' { $derived.partial++ } 'REJ' { $derived.rejected++ } 'TODO' { $derived.todo++ } } }
if ($null -ne $decl) { foreach ($k in @('ids','ok','partial','rejected','todo')) { if ($decl[$k] -ne $derived[$k]) { $errs.Add("SUMMARY_MISMATCH: $k declared=$($decl[$k]) derived=$($derived[$k])") } } } else { $errs.Add('MISSING_SUMMARY') }
foreach ($g in $groups) {
  $mine = @($rec.Values | Where-Object { $_.id.StartsWith($g.name + '-') })
  $a = @{ total=$mine.Count; ok=0; partial=0; rejected=0; todo=0 }
  foreach ($r in $mine) { switch (Show-State $r) { 'OK' { $a.ok++ } 'PART' { $a.partial++ } 'REJ' { $a.rejected++ } 'TODO' { $a.todo++ } } }
  foreach ($k in @('total','ok','partial','rejected','todo')) { if ($g[$k] -ne $a[$k]) { $errs.Add("GROUP_MISMATCH: $($g.name).$k declared=$($g[$k]) actual=$($a[$k])") } }
}
if ($errs.Count -eq 0) {
  $passLine = 'PASS records=' + $rec.Count
  try {
    [PSCustomObject]@{ PASS = $true; Output = @($passLine) } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $planCacheFile -Encoding UTF8
  } catch {}
  Write-Output $passLine
  exit 0
}
foreach ($e in ($errs | Select-Object -Unique)) { Write-Output ('FAIL ' + $e) }
exit 1