# Yghv.ProbeCommon.psm1 -- shared helpers for the tools/ probe runbooks.
#
# M6 PowerShell split (t9): the evidence runbooks each carried their own copy of
# the same host-side helpers -- device link discovery, the section header, hex
# formatting, mem-read byte parsing and the SHA256 of a file. They are lifted
# here verbatim; each runbook keeps a one-line wrapper with its old name so call
# sites and printed output are unchanged.
#
# WHY Invoke-Client IS NOT HERE: it was tried and reverted. The captured text of
# a THROWING client embeds the PowerShell error record, whose caller location
# names the file and line of the & powershell.exe call. Inside this module that
# location became Yghv.ProbeCommon.psm1:44 instead of the runbook's own line, so
# the verdict text was not byte-identical. A helper that changes what a failing
# run prints is not a behaviour-preserving extraction; it stays in each runbook.
# ASCII only: Windows PowerShell 5.1 reads BOM-less files in the ANSI codepage.

# One section header: blank line then '=== <Text>'.
function Write-YghvProbeHead {
    param([string]$Text)
    Write-Host ''
    Write-Host ('=== ' + $Text)
}

# The link name is randomised on every load; the log's last 'dev: link name'
# block is the only place it is written down. Returns the YuanGuardHV_xxxxxxxx
# name or $null.
function Get-YghvDevicePath {
    param([string]$LogPath)
    if (-not (Test-Path -LiteralPath $LogPath)) { return $null }
    $all = Get-Content -LiteralPath $LogPath -ErrorAction SilentlyContinue
    if (-not $all) { return $null }
    for ($i = $all.Count - 1; $i -ge 0; $i--) {
        if ($all[$i] -match 'dev: link name') {
            $stop = [Math]::Min($i + 6, $all.Count)
            for ($j = $i; $j -lt $stop; $j++) {
                if ($all[$j] -match '(YuanGuardHV_[0-9a-f]{8})') { return $Matches[1] }
            }
            return $null
        }
    }
    return $null
}

function ConvertTo-YghvHex {
    param([byte[]]$Bytes)
    return (($Bytes | ForEach-Object { '{0:X2}' -f $_ }) -join '')
}

# mem-read prints one 'value:' line. Anything else means there is nothing to
# compare, which makes the leg SKIPPED and never a silent pass.
function Get-YghvReadBytes {
    param([string]$Text)
    $m = [regex]::Match($Text, 'value:\s*([0-9A-Fa-f ]+)')
    if (-not $m.Success) { return $null }
    return @($m.Groups[1].Value.Trim() -split '\s+' | Where-Object { $_ })
}

# Uppercase SHA256 of a file's bytes.
function Get-YghvFileSha256 {
    param([string]$Path)
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant()
}

Export-ModuleMember -Function Write-YghvProbeHead, Get-YghvDevicePath, ConvertTo-YghvHex, Get-YghvReadBytes, Get-YghvFileSha256
