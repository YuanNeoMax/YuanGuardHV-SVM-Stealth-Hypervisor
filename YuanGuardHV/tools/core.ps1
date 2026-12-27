# core.ps1 -- 9.699
#
# The client transport library: IOCTL call, qword split, request builders, readers.
# Lifted verbatim out of yghv_ctl.ps1 (293 lines). The main script dot-sources this
# file and keeps only the dispatch table; that is the split this round delivers.
#
# NOTE ON SCOPE: the 79-case dispatch table itself stays in yghv_ctl.ps1. Splitting
# each case into a domain module needs the case BODIES, and PowerShell's AST does
# not hand them out for a switch this shape (measured: Clause.Body is null for the
# big switch). That work is a separate, larger job -- recorded in HANDOFF 9.699.

function Get-YghvMemTypeId {
    param([string]$Name)
    switch ($Name.ToLower()) {
        'u8'    { 0 }  'byte'  { 0 }
        'u16'   { 1 }  'i16'   { 5 }
        'u32'   { 2 }  'int32' { 6 }  'i32' { 6 }
        'u64'   { 3 }  'int64' { 7 }  'i64' { 7 }
        'i8'    { 4 }
        'f32'   { 8 }  'float' { 8 }
        'f64'   { 9 }  'double'{ 9 }
        'str'   { 10 } 'ascii' { 10 }
        'wstr'  { 11 } 'utf16' { 11 }
        'utf8'  { 12 }
        'bytes' { 13 } 'hex'   { 13 }
        'vec3'  { 14 }
        'mat4'  { 15 }
        default { -1 }
    }
}

function Get-YghvMemTypeSize {
    param([int]$Type)
    switch ($Type) {
        0 { 1 } 1 { 2 } 2 { 4 } 3 { 8 }
        4 { 1 } 5 { 2 } 6 { 4 } 7 { 8 }
        8 { 4 } 9 { 8 }
        14 { 12 } 15 { 64 }
        default { 0 }   # strings / bytes are variable
    }
}

function Format-YghvMemValue {
    param([int]$Type, [byte[]]$Bytes, [int]$Count)
    if ($Bytes.Length -eq 0) { return '(no data)' }
    switch ($Type) {
        0  { return ("0x{0:X2} ({0})" -f $Bytes[0]) }
        1  { return ("0x{0:X4} ({0})" -f [BitConverter]::ToUInt16($Bytes,0)) }
        2  { return ("0x{0:X8} ({0})" -f [BitConverter]::ToUInt32($Bytes,0)) }
        3  { return ("0x{0:X16} ({0})" -f [BitConverter]::ToUInt64($Bytes,0)) }
        4  { return ("{0}" -f [sbyte]$Bytes[0]) }
        5  { return ("{0}" -f [BitConverter]::ToInt16($Bytes,0)) }
        6  { return ("{0}" -f [BitConverter]::ToInt32($Bytes,0)) }
        7  { return ("{0}" -f [BitConverter]::ToInt64($Bytes,0)) }
        8  { return ("{0:G9}" -f [BitConverter]::ToSingle($Bytes,0)) }
        9  { return ("{0:G17}" -f [BitConverter]::ToDouble($Bytes,0)) }
        10 { return ('"' + [Text.Encoding]::ASCII.GetString($Bytes).TrimEnd([char]0) + '"') }
        11 { return ('"' + [Text.Encoding]::Unicode.GetString($Bytes).TrimEnd([char]0) + '"') }
        12 { return ('"' + [Text.Encoding]::UTF8.GetString($Bytes).TrimEnd([char]0) + '"') }
        13 { return (($Bytes | ForEach-Object { '{0:X2}' -f $_ }) -join ' ') }
        14 {
            $f = @(); for($i=0;$i -lt 3;$i++){ $f += ('{0:G6}' -f [BitConverter]::ToSingle($Bytes,$i*4)) }
            return ('vec3(' + ($f -join ', ') + ')')
        }
        15 {
            $f = @(); for($i=0;$i -lt 16;$i++){ $f += ('{0:G6}' -f [BitConverter]::ToSingle($Bytes,$i*4)) }
            return ('mat4[' + ($f -join ' ') + ']')
        }
        default { return (($Bytes | ForEach-Object { '{0:X2}' -f $_ }) -join ' ') }
    }
}

function ConvertTo-YghvMemBytes {
    param([int]$Type, [string]$Value)
    $v = $Value.Trim()
    # Integer parses must not see a 0x prefix: [uint64]::Parse('0x..') throws
    # and NumberStyles::HexNumber does not accept the prefix either.
    $vi = $v -replace '^0[xX]',''
    switch ($Type) {
        0  { return ,([byte[]]@([byte]([uint32]::Parse($vi, [Globalization.NumberStyles]::HexNumber)))) }
        1  { return ,([BitConverter]::GetBytes([uint16]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        2  { return ,([BitConverter]::GetBytes([uint32]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        3  { return ,([BitConverter]::GetBytes([uint64]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        4  { return ,([byte[]]@([byte]([int32]::Parse($vi, [Globalization.NumberStyles]::HexNumber) -band 0xFF))) }
        5  { return ,([BitConverter]::GetBytes([int16]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        6  { return ,([BitConverter]::GetBytes([int32]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        7  { return ,([BitConverter]::GetBytes([int64]::Parse($vi, [Globalization.NumberStyles]::HexNumber))) }
        8  { return ,([BitConverter]::GetBytes([single]::Parse($v, [Globalization.CultureInfo]::InvariantCulture))) }
        9  { return ,([BitConverter]::GetBytes([double]::Parse($v, [Globalization.CultureInfo]::InvariantCulture))) }
        10 { return ,([Text.Encoding]::ASCII.GetBytes($v)) }
        11 { return ,([Text.Encoding]::Unicode.GetBytes($v)) }
        12 { return ,([Text.Encoding]::UTF8.GetBytes($v)) }
        13 {
            $hx = ($v -replace '[\s,]','')
            if ($hx.Length % 2) { throw 'hex payload needs an even digit count' }
            $b = New-Object byte[] ($hx.Length/2)
            for ($i=0; $i -lt $b.Length; $i++) { $b[$i] = [Convert]::ToByte($hx.Substring($i*2,2),16) }
            return ,$b
        }
        14 {
            $p = ($v -split '[\s,]+') | Where-Object { $_ -ne '' }
            if ($p.Count -ne 3) { throw 'vec3 needs 3 floats' }
            $b = New-Object byte[] 12
            for($i=0;$i -lt 3;$i++){ [BitConverter]::GetBytes([single]::Parse($p[$i],[Globalization.CultureInfo]::InvariantCulture)).CopyTo($b,$i*4) }
            return ,$b
        }
        15 {
            $p = ($v -split '[\s,]+') | Where-Object { $_ -ne '' }
            if ($p.Count -ne 16) { throw 'mat4 needs 16 floats' }
            $b = New-Object byte[] 64
            for($i=0;$i -lt 16;$i++){ [BitConverter]::GetBytes([single]::Parse($p[$i],[Globalization.CultureInfo]::InvariantCulture)).CopyTo($b,$i*4) }
            return ,$b
        }
        default { throw "unsupported type $Type" }
    }
}

# DEF-02: pure reply-length contract check (no I/O), so it can be exercised offline.
# Returns $null when acceptable, otherwise an error string. Rules:
#  - returned > OutLen is a protocol error (never read past the buffer).
#  - OutLen > 0 and returned == 0 is a zero-length reply -> error.
#  - MinReturned > 0 and returned < MinReturned is truncation -> error.
#  - otherwise the reply is valid (possibly a shorter valid prefix of the buffer).
function Test-YghvReplyLength {
    param([uint32]$Code, [uint32]$Returned, [uint32]$OutLen, [uint32]$MinReturned = 0)
    if ($OutLen -gt 0) {
        if ($Returned -gt $OutLen) {
            return ("DeviceIoControl 0x{0:X8} protocol error: returned {1} > out_len {2}" -f $Code, $Returned, $OutLen)
        }
        if ($Returned -eq 0) {
            return ("DeviceIoControl 0x{0:X8} zero-length reply (returned=0, out_len={1})" -f $Code, $OutLen)
        }
    }
    if ($MinReturned -gt 0 -and $Returned -lt $MinReturned) {
        return ("DeviceIoControl 0x{0:X8} truncated reply: returned {1} < required {2}" -f $Code, $Returned, $MinReturned)
    }
    return $null
}

function Invoke-YghvIoctl {
    # DEF-02: keep and validate the Win32 lpBytesReturned value.
    #  - returned > OutputLength is a protocol error (never read past the buffer).
    #  - returned == 0 on a reply request is a zero-length reply and fails.
    #  - returned < MinReturned (when the caller declares a minimum) is truncation.
    #  - otherwise the valid prefix is returned as before (callers reading the full
    #    buffer should declare -MinReturned).
    param([uint32]$Code, [byte[]]$InBytes = $null, [uint32]$OutputLength = 0, [uint32]$MinReturned = 0)
    if ($null -eq $InBytes) { $InBytes = New-Object byte[] 0 }
    $out = New-Object byte[] $OutputLength
    $returned = [uint32]0
    $ok = [YghvCtlNative]::DeviceIoControl(
        $handle, $Code, $InBytes, [uint32]$InBytes.Length,
        $out, $OutputLength, [ref]$returned, [IntPtr]::Zero)
    if (-not $ok) {
        throw ("DeviceIoControl 0x{0:X8} failed, Win32 error 0x{1:X8}" -f
            $Code, [Runtime.InteropServices.Marshal]::GetLastWin32Error())
    }
    $lenErr = Test-YghvReplyLength -Code $Code -Returned $returned -OutLen $OutputLength -MinReturned $MinReturned
    if ($lenErr) { throw $lenErr }
    return $out
}

# 9.611 -- New-ProcReq IS DEFINED HERE, NOT INSIDE THE 'proc' BRANCH.
#
# It used to live at the top of the 'proc' case body. A PowerShell function
# declared inside a switch branch only EXISTS once that branch has run, so
# 'escalate' and 'hide-thread' -- which are siblings of 'proc', not children --
# called an undefined function and died with:
#
#     The term 'New-ProcReq' is not recognized as the name of a cmdlet...
#
# Measured: a hide-thread invocation against a live driver never reached the
# IOCTL at all, and the experiment that followed looked like a driver failure.
# That is the same shape as the 9.608 missing brace: the feature parses, the
# command is documented, and it cannot run.
function New-ProcReq {
    # 9.612: an explicit param() block, not a parenthesised parameter list.
    #
    # Two reasons, and the second is the one that bit. First, this file's own
    # client_undefined_vars.ps1 only understands param() when it enumerates
    # declared names -- a function signature only yields its FIRST parameter,
    # so $a0/$a1 looked like reads that nothing ever assigns. Lifting the
    # function out of the 'proc' case (9.611) changed how the checker's
    # string-stripping paired quotes, and the same 4 occurrences that had been
    # invisible for a year became two hard failures. The checker was right
    # about the shape and wrong about the file; param() makes it right about
    # both.
    param([uint32]$op, [uint32]$pidVal, [uint64]$a0, [uint32]$a1, [uint32]$fl)
    # 9.629 -- one door for YGHV_PROC_F_ALLOW_SYSTEM (0x100), instead of a
    # per-command keyword.
    #
    # 9.627 gave 'proc threads' a literal "system" argument, which fixed the op
    # that happened to be under test and left the other thirteen the same way:
    # 'proc guard 4' still answers Win32 0x5 with no syntax that could change it.
    # The flag is not op-specific -- it says "I mean pid 0 or 4 on purpose" -- so
    # it belongs where every request is built.
    #
    # The default stays refusal. Setting the variable is the operator stating an
    # intent; nothing here sets it for them.
    if ($env:YGHV_ALLOW_SYSTEM -eq '1') { $fl = [uint32]($fl -bor 0x100) }
    $req = New-Object byte[] 56
    [BitConverter]::GetBytes([uint32]$op).CopyTo($req, 0)
    [BitConverter]::GetBytes([uint32]$pidVal).CopyTo($req, 4)
    [BitConverter]::GetBytes([uint64]$a0).CopyTo($req, 8)
    [BitConverter]::GetBytes([uint32]$a1).CopyTo($req, 16)
    [BitConverter]::GetBytes([uint32]$fl).CopyTo($req, 20)
    return ,$req
}

# 9.628 -- splitting a qword, correctly this time.
#
# Two wrong ways were in this file. The first was "-band 0xFFFFFFFF" (9.608,
# 9.627): 0xFFFFFFFF is Int32 -1, so the expression promotes the qword to
# SIGNED int64 and a legitimate packed value comes back negative.
#
# The second is worse because it looks like the fix. "$v / 4294967296" looks
# exact, but PowerShell performs integer division by promoting to DOUBLE, and
# a double holds 53 bits of mantissa. 0xFFFFFFFFFFFFFFFF / 2^32 loses its low
# bits and the high half comes out 0 instead of 0xFFFFFFFF. Measured on this
# machine: for v = 0x00000002FFFFFFFF the "modulo" form returns hi = 3.
#
# Shifting is the only form with no promotion anywhere: mask with a [uint64]
# literal, then -shr. Verified against all-ones, zero and the 0xFFFFFFFF-low
# case; the two forms disagree exactly where the double runs out of bits.
function Get-QwordLo32([uint64]$v) { return [uint32]($v -band ([uint64]4294967295)) }
function Get-QwordHi32([uint64]$v) { return [uint32](($v -shr 32) -band ([uint64]4294967295)) }

function Read-YghvState {
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x805)) -OutputLength 12
    return @{
        active    = [BitConverter]::ToUInt32($out, 0)
        pid       = [BitConverter]::ToUInt32($out, 4)
        pageCount = [BitConverter]::ToUInt32($out, 8)
    }
}

function Read-YghvTarget {
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x806)) -OutputLength 24
    return @{
        active    = [BitConverter]::ToUInt32($out, 0)
        pid       = [BitConverter]::ToUInt32($out, 4)
        pageCount = [BitConverter]::ToUInt32($out, 8)
        hookCount = [BitConverter]::ToUInt32($out, 12)
        cr3       = [BitConverter]::ToUInt64($out, 16)
    }
}

function Read-YghvPages {
    #
    # 9.748: 1560, not 1544. The reply grew four ULONGs at the tail:
    #   +1544 armed_mirror_listed   +1548 armed_mirror_cap
    #   +1552 refused_lo            +1556 refused_hi
    #
    # Asking for the full size is what makes the driver fill them; a client that
    # kept 1544 still works and simply gets the old prefix back (the driver gates
    # on out_len). The old constant is kept below as $v1 so the split is visible.
    $v1 = 1544
    $len = 1560
    $buf = New-Object byte[] $len
    [BitConverter]::GetBytes([uint32]64).CopyTo($buf, 0)
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x807)) `
        -InBytes $buf -OutputLength $len
    $total = [BitConverter]::ToUInt32($out, 0)
    $returned = [BitConverter]::ToUInt32($out, 4)
    $pages = @()
    for ($i = 0; $i -lt [Math]::Min($returned, 64); $i++) {
        $base = 8 + $i * 24
        $pages += [pscustomobject]@{
            gpa       = ('0x{0:X}' -f [BitConverter]::ToUInt64($out, $base))
            targetVa  = ('0x{0:X}' -f [BitConverter]::ToUInt64($out, $base + 8))
            flags     = $out[$base + 16]
            armed     = $out[$base + 17]
        }
    }
    #
    # 9.748: `count` now answers "how many pages are registered in total" while
    # `returned` answers "how many rows this reply carried". Before, both were
    # capped at 64 and a truncated list was indistinguishable from a short one.
    #
    $mirror = $null
    if ($out.Length -ge $len) {
        $mirror = [pscustomobject]@{
            listed  = [BitConverter]::ToUInt32($out, $v1)
            cap     = [BitConverter]::ToUInt32($out, $v1 + 4)
            refused = ([uint64][BitConverter]::ToUInt32($out, $v1 + 8)) -bor
                      ([uint64][BitConverter]::ToUInt32($out, $v1 + 12) -shl 32)
        }
    }
    return @{ total = $total; returned = $returned; pages = $pages; mirror = $mirror }
}

function Read-YghvHooks {
    $buf = New-Object byte[] 104
    [BitConverter]::GetBytes([uint32]4).CopyTo($buf, 0)
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x808)) `
        -InBytes $buf -OutputLength 104
    $returned = [BitConverter]::ToUInt32($out, 4)
    $hooks = @()
    for ($i = 0; $i -lt $returned; $i++) {
        $base = 8 + $i * 24
        $hooks += [pscustomobject]@{
            funcVa   = ('0x{0:X}' -f [BitConverter]::ToUInt64($out, $base))
            hookId   = [BitConverter]::ToUInt32($out, $base + 8)
            installed = [BitConverter]::ToUInt32($out, $base + 12)
            patchLen = [BitConverter]::ToUInt32($out, $base + 16)
        }
    }
    return @{ returned = $returned; hooks = $hooks }
}

function Read-YghvTargets {
    $buf = New-Object byte[] 104
    [BitConverter]::GetBytes([uint32]4).CopyTo($buf, 0)
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80E)) `
        -InBytes $buf -OutputLength 104
    $returned = [BitConverter]::ToUInt32($out, 4)
    $targets = @()
    for ($i = 0; $i -lt $returned; $i++) {
        $base = 8 + $i * 24
        $targets += [pscustomobject]@{
            active    = [BitConverter]::ToUInt32($out, $base)
            pid       = [BitConverter]::ToUInt32($out, $base + 4)
            pageCount = [BitConverter]::ToUInt32($out, $base + 8)
            hookCount = [BitConverter]::ToUInt32($out, $base + 12)
            cr3       = [BitConverter]::ToUInt64($out, $base + 16)
        }
    }
    return @{ returned = $returned; targets = $targets }
}

function Read-YghvConfig {
    # 9.303: the struct grew to 16 bytes (auto_disarm, deny_status,
    # sync_enable, sync_interval_ms).
    $out = Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x80B)) -OutputLength 16
    return @{
        autoDisarm = [BitConverter]::ToUInt32($out, 0)
        denyStatus = [BitConverter]::ToUInt32($out, 4)
        syncEnable = [BitConverter]::ToUInt32($out, 8)
        syncMs     = [BitConverter]::ToUInt32($out, 12)
    }
}

function New-YghvHookInstallBuffer {
    param([string]$NameOrVa, [uint32]$HookId)
    $buf = New-Object byte[] 144
    [BitConverter]::GetBytes($HookId).CopyTo($buf, 0)
    if ($NameOrVa -match '^0x') {
        $va = [Convert]::ToUInt64($NameOrVa.Substring(2), 16)
        [BitConverter]::GetBytes([uint64]$va).CopyTo($buf, 8)
    } else {
        if ($NameOrVa.Length -gt 63) {
            throw 'install-hook: name too long (max 63 chars)'
        }
        $bytes = [System.Text.Encoding]::Unicode.GetBytes($NameOrVa)
        $bytes.CopyTo($buf, 16)
    }
    return $buf
}

