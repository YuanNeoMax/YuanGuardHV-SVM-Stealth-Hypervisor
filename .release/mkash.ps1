$f = 'yuanguard_hv_v0.4.3_20261114.sys'
$p = Join-Path (Get-Location) $f
$s256 = (Get-FileHash $p -Algorithm SHA256).Hash
$md5  = (Get-FileHash $p -Algorithm MD5).Hash
$s1   = (Get-FileHash $p -Algorithm SHA1).Hash
[IO.File]::WriteAllText("$p.sha256", $s256)
[IO.File]::WriteAllText("$p.md5", $md5)
[IO.File]::WriteAllText("$p.sha1", $s1)
Write-Host "sha256=$s256"
Write-Host "md5=$md5"
Write-Host "sha1=$s1"
