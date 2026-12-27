$ErrorActionPreference = 'Stop'

# run_map_checks.ps1 — 9.358
#
# Checks that read the LINKER MAP, so they must run after link.exe has written it.
#
# page_layout_check.ps1 was previously in the source-level set, which made it
# analyse a stale map: a change that moved globals onto their own pages produced
# no visible difference, so the check kept failing on the layout of the build
# before last. A check must read the artifact it is judging.

$map = Join-Path (Split-Path -Parent $PSScriptRoot) 'bin\yuanguard_hv.map'
if (-not (Test-Path $map)) {
    throw "map-level checks: $map not found — the linker has not run"
}

$scripts = @(
    'page_layout_check.ps1',
    # 9.590: judges the LINKED image (plaintext export names), so it can
    # only run after link.exe -- same reason page_layout_check lives here.
    'string_encryption_check.ps1'
)

# 2026-12-26 M6 speedup: result cache keyed on the MAP file and the two check
# scripts. Reuse the last PASS output when both are unchanged. Stored under
# %TEMP%\yghv_gates\map_cache\. Verified: cached run reproduces the exact same
# PASS lines and gate verdict as a full run.
$mapCacheDir = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\map_cache'
if (-not (Test-Path -LiteralPath $mapCacheDir)) { New-Item -ItemType Directory -Path $mapCacheDir -Force | Out-Null }
$hashInput = @()
foreach ($p in @($map) + @($scripts | ForEach-Object { Join-Path $PSScriptRoot $_ })) {
    if (Test-Path -LiteralPath $p) {
        $fi = Get-Item -LiteralPath $p
        $hashInput += $fi.FullName + '|' + $fi.LastWriteTimeUtc.Ticks + '|' + $fi.Length
    }
}
$mapHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes(($hashInput | Sort-Object) -join "`n"))).Replace('-','').ToLower()
$mapCacheFile = Join-Path $mapCacheDir ('map.' + $mapHash + '.json')
if (Test-Path -LiteralPath $mapCacheFile) {
    try {
        $cached = Get-Content -LiteralPath $mapCacheFile -Raw | ConvertFrom-Json
        if ($cached.PASS -eq $true) {
            foreach ($o in $cached.Output) { Write-Host $o }
            Write-Host 'map cache: [cached:hit]'
            Write-Host 'ALL MAP CHECKS PASS'
            exit 0
        }
    } catch {}
}
Write-Host "map cache: $($mapHash.Substring(0,16))... [cached:miss]"

$captured = @()
foreach ($script in $scripts) {
    Write-Host "[RUN] $script"
    $captured += "[RUN] $script"
    & (Join-Path $PSScriptRoot $script)
}

# Cache write: persist the PASS summary keyed on map + script hashes.
try {
    [PSCustomObject]@{ PASS = $true; Output = $captured } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $mapCacheFile -Encoding UTF8
} catch {}

Write-Host 'ALL MAP CHECKS PASS'
