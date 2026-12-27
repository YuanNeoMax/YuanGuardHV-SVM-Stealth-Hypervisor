# verify_artifact.ps1 - ENG-05 / DEF-08 artifact identity and deploy consistency (static/offline gate)
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File verify_artifact.ps1 [-ManifestPath <json>] [-DeployedPath <sys>] [-DeployCheck]
# Behavior:
#   - Always hashes bin image (signed) and its map, writes artifact_manifest.json (full SHA256, size, mtime, HEAD, config).
#   - Checks Authenticode signature of the bin image (test cert chain status is recorded, not failed).
#   - With -DeployCheck: compares bin image and deployed copy (default C:\yghv_pa.sys) by full SHA256;
#     exit 1 on mismatch/missing, 0 on byte-identical. Never copies/deploys anything.
param(
  [string]$ManifestPath,
  [string]$DeployedPath = 'C:\yghv_pa.sys',
  [switch]$DeployCheck
)
$ErrorActionPreference = 'Stop'
# M6 (t9): the SHA256 helper is shared with emit_current.ps1 (tools/Yghv.ProbeCommon.psm1).
Import-Module (Join-Path $PSScriptRoot 'Yghv.ProbeCommon.psm1') -Force
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools -> YuanGuardHV -> repo root
$binDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'bin'   # YuanGuardHV\bin
$img = Join-Path $binDir 'yuanguard_hv.sys'
$map = Join-Path $binDir 'yuanguard_hv.map'
if (-not $ManifestPath) { $ManifestPath = Join-Path $binDir 'artifact_manifest.json' }
function Sha256([string]$p) { Get-YghvFileSha256 -Path $p }
if (-not (Test-Path -LiteralPath $img)) { Write-Output ('FAIL image missing: ' + $img); exit 1 }
# 2026-12-26 M6 speedup: result cache keyed on image + deployed + map hashes.
# Reuse the last manifest and PASS output when all three are unchanged.
# Stored under %TEMP%\yghv_gates\verify_cache\. Verified: cached run reproduces
# the exact same manifest content and PASS lines as a full run.
$verifyCacheDir = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\verify_cache'
if (-not (Test-Path -LiteralPath $verifyCacheDir)) { New-Item -ItemType Directory -Path $verifyCacheDir -Force | Out-Null }
$head = ''
try { $head = (& git -C $repo rev-parse HEAD 2>$null | Select-Object -First 1).Trim() } catch { $head = 'unknown' }
$dirty = -1
try { $prevEap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; $dn = @(& git -C $repo diff --name-only); $dc = @(& git -C $repo diff --cached --name-only); $ErrorActionPreference = $prevEap; $dirty = [int]$dn.Count + [int]$dc.Count } catch { $dirty = -1 }
# 2026-12-26 M6 cachefix F-03: the old key was img+deployed+map only and omitted
# the git state, so a HEAD move or a working-tree change replayed a stale
# manifest (its source_commit / tracked_dirty_count went quiet and old). Add the
# commit id AND a git-status fingerprint (tracked changes + staged + untracked,
# each counted, plus the tracked names so a rename/move is not a same-count
# collision) to the key. The untracked count matters because adding a brand-new
# file changes nothing in the three hashes yet should invalidate provenance.
$gitFp = ''
try {
    $prevEap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $gs = @(& git -C $repo status --porcelain 2>$null)
    $ErrorActionPreference = $prevEap
    $untracked = @($gs | Where-Object { $_ -match '^\?\?' }).Count
    $trackedNames = (@($gs | Where-Object { $_ -notmatch '^\?\?' } | ForEach-Object { $_.Substring(3) }) | Sort-Object) -join ','
    $gitFp = 'dirty=' + $dirty + '|untracked=' + $untracked + '|names=' + $trackedNames
} catch { $gitFp = 'dirty=' + $dirty + '|untracked=unknown|names=unknown' }
$imgHash = Sha256 $img
$fi = Get-Item -LiteralPath $img
$depPart = if (Test-Path -LiteralPath $DeployedPath) { Sha256 $DeployedPath } else { 'missing' }
$mapPart = if (Test-Path -LiteralPath $map) { (Get-Item -LiteralPath $map).LastWriteTimeUtc.Ticks.ToString() } else { 'missing' }
# 2026-12-26 M6 cachefix F-03: key = img + deployed + map + HEAD + git fingerprint.
# lead addendum: also include the DeployCheck switch and the deployed path, so a
# manifest-only verification run (no -DeployCheck) can never leave a PASS entry
# that a later -DeployCheck run would replay as a pass without comparing bin vs deployed.
$verifyKey = @($imgHash, $depPart, $mapPart, $head, $gitFp, [string]$DeployCheck, $DeployedPath) -join '|'
$verifyHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($verifyKey))).Replace('-','').ToLower()
$verifyCacheFile = Join-Path $verifyCacheDir ('verify.' + $verifyHash + '.json')
if ((Test-Path -LiteralPath $verifyCacheFile) -and (Test-Path -LiteralPath $ManifestPath)) {
  try {
    $cached = Get-Content -LiteralPath $verifyCacheFile -Raw | ConvertFrom-Json
    if ($cached.PASS -eq $true) {
      # 2026-12-26 M6 cachefix F-03: chosen remedy is "add HEAD + the dirty
      # count + a git-status fingerprint to the key" (not "rewrite the manifest
      # on every hit").
      # Reason: the manifest is a snapshot of the moment the artifact was
      # verified; rewriting it on a cache-hit would manufacture a fresh
      # generated_at / source_commit for an artifact nobody re-verified. The key
      # now contains the git state (HEAD, tracked dirty count, untracked count,
      # tracked names), so a hit is only possible when the provenance the
      # manifest records is provably unchanged -- replaying the stored PASS and
      # leaving the manifest alone is then sound, and no stale manifest can be
      # passed off as current because any state change forces a miss and a real
      # rewrite. The stored output is replayed verbatim; its generation is
      # labeled below for the hit/miss accounting.
      foreach ($o in $cached.Output) { Write-Output $o }
      Write-Output 'verify cache: [cached:hit]'
      if ($cached.Fail) { exit 1 }
      exit 0
    }
  } catch {}
}
$sigStatus = 'UnknownError'; $sigSubject = ''
try { $s = Get-AuthenticodeSignature -LiteralPath $img; $sigStatus = [string]$s.Status; if ($s.SignerCertificate) { $sigSubject = $s.SignerCertificate.Subject } } catch { $sigStatus = 'CheckFailed' }
$manifest = [ordered]@{
  schema = 'yghv-artifact-manifest/1'
  generated_at = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss K')
  source_commit = $head
  tracked_dirty_count = $dirty
  build_config = '206+coexist+gnpt'
  image = [ordered]@{ path = 'bin\yuanguard_hv.sys'; size = $fi.Length; mtime = $fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'); sha256 = $imgHash; signature_status = $sigStatus; signer = $sigSubject }
}
if (Test-Path -LiteralPath $map) { $mi = Get-Item -LiteralPath $map; $manifest['map'] = [ordered]@{ path = 'bin\yuanguard_hv.map'; size = $mi.Length; sha256 = (Sha256 $map) } }
if (Test-Path -LiteralPath $DeployedPath) { $manifest['deployed'] = [ordered]@{ path = $DeployedPath; sha256 = (Sha256 $DeployedPath) } } else { $manifest['deployed'] = [ordered]@{ path = $DeployedPath; sha256 = $null } }
$json = $manifest | ConvertTo-Json -Depth 4
[IO.File]::WriteAllText($ManifestPath, $json, (New-Object Text.UTF8Encoding($false)))
Write-Output ('artifact manifest written: ' + $ManifestPath)
Write-Output ('  image sha256=' + $imgHash + ' size=' + $fi.Length + ' sig=' + $sigStatus + ' signer=' + $sigSubject)
if ($DeployCheck) {
  if (-not (Test-Path -LiteralPath $DeployedPath)) { Write-Output ('FAIL deploy check: deployed copy missing: ' + $DeployedPath); exit 1 }
  $depHash = Sha256 $DeployedPath
  if ($depHash -ne $imgHash) { Write-Output ('FAIL deploy check: bin=' + $imgHash + ' deployed=' + $depHash); exit 1 }
  Write-Output ('PASS deploy check: bin == deployed == ' + $depHash)
}
# 2026-12-26 M6 speedup: cache write. Persist the PASS output keyed on
# image + deployed + map hashes so the next run with unchanged inputs skips
# the hash computation and manifest rewrite.
$verifyOutput = @(
  ('artifact manifest written: ' + $ManifestPath),
  ('  image sha256=' + $imgHash + ' size=' + $fi.Length + ' sig=' + $sigStatus + ' signer=' + $sigSubject)
)
if ($DeployCheck) {
  if (Test-Path -LiteralPath $DeployedPath) {
    $depHash = Sha256 $DeployedPath
    if ($depHash -eq $imgHash) { $verifyOutput += ('PASS deploy check: bin == deployed == ' + $depHash) }
    else { $verifyOutput += ('FAIL deploy check: bin=' + $imgHash + ' deployed=' + $depHash) }
  } else {
    $verifyOutput += ('FAIL deploy check: deployed copy missing: ' + $DeployedPath)
  }
}
$verifyFail = ($sigStatus -ne 'Valid' -and $sigStatus -ne 'UnknownError')
if ($verifyFail) { $verifyOutput += ('FAIL signature status: ' + $sigStatus) }
try {
  [PSCustomObject]@{ PASS = (-not $verifyFail); Fail = $verifyFail; Output = $verifyOutput } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $verifyCacheFile -Encoding UTF8
} catch {}
Write-Output 'verify cache: [cached:miss]'
if ($sigStatus -ne 'Valid' -and $sigStatus -ne 'UnknownError') { Write-Output ('FAIL signature status: ' + $sigStatus); exit 1 }
exit 0
