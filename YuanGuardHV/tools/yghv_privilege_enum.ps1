<#
.SYNOPSIS
9.730 independent privilege enumeration: ask WINDOWS what a token has enabled.

WHY THIS EXISTS
  yghv_proc.c's ESCALATE now reports enabled=<popcount of Present> after setting
  Enabled = Present. On the machine that reading was 24. A number a program
  computed about its own write is not evidence that the write meant what the
  program thought: the bitmaps could be the right shape and still be read at the
  wrong offset, and the popcount would stay self-consistent.

  The only thing that settles it is an INDEPENDENT implementation. This script
  uses GetTokenInformation(TokenPrivileges) -- the kernel's own enumeration,
  unrelated to our struct parsing -- on the same pid, before and after.

  It reports:
    count    : PrivilegeCount, the number of privileges the token carries
    enabled  : how many of those have SE_PRIVILEGE_ENABLED set
    names    : each privilege resolved through LookupPrivilegeName, so the list
               can be eyeballed against 'whoami /priv' rather than trusted

WHY NOT whoami /priv
  whoami only ever describes the CALLER. It cannot look at another process, which
  is the only thing this needs to do.

WHAT IT NEEDS
  PROCESS_QUERY_LIMITED_INFORMATION on the target and TOKEN_QUERY on its token.
  For an ordinary process of the same user that is enough; SeDebugPrivilege is
  required for anything protected, and a refusal is reported as a refusal rather
  than an empty result -- an empty privilege list and a failed query look
  identical if you only print the count.
#>
param(
    [Parameter(Mandatory = $true)][int]$TargetPid,
    [switch]$Json
)

$ErrorActionPreference = 'Stop'

$sig = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class YghvPriv {
    [StructLayout(LayoutKind.Sequential)]
    public struct LUID { public uint Low; public int High; }

    [StructLayout(LayoutKind.Sequential)]
    public struct LUID_AND_ATTRIBUTES { public LUID Luid; public uint Attributes; }

    [StructLayout(LayoutKind.Sequential)]
    public struct TOKEN_PRIVILEGES {
        public uint PrivilegeCount;
        // The array follows in memory; we read it by offset, not by this field.
    }

    [DllImport("advapi32.dll", SetLastError = true)]
    public static extern bool OpenProcessToken(IntPtr h, uint access, out IntPtr tok);

    [DllImport("advapi32.dll", SetLastError = true)]
    public static extern bool GetTokenInformation(IntPtr tok, int cls, IntPtr buf, uint len, out uint ret);

    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool LookupPrivilegeName(string sys, ref LUID luid, System.Text.StringBuilder name, ref uint chars);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);

    [DllImport("kernel32.dll")]
    public static extern bool CloseHandle(IntPtr h);

    public const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
    public const uint TOKEN_QUERY = 0x0008;
    public const int TokenPrivileges = 3;
    public const uint SE_PRIVILEGE_ENABLED = 0x00000002;

    public static string Describe(int pid) {
        IntPtr hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
        if (hProc == IntPtr.Zero)
            return "ERR|OpenProcess|" + Marshal.GetLastWin32Error();
        IntPtr hTok = IntPtr.Zero;
        try {
            if (!OpenProcessToken(hProc, TOKEN_QUERY, out hTok))
                return "ERR|OpenProcessToken|" + Marshal.GetLastWin32Error();

            uint need = 0;
            GetTokenInformation(hTok, TokenPrivileges, IntPtr.Zero, 0, out need);
            if (need == 0)
                return "ERR|size|" + Marshal.GetLastWin32Error();

            IntPtr buf = Marshal.AllocHGlobal((int)need);
            try {
                uint got = 0;
                if (!GetTokenInformation(hTok, TokenPrivileges, buf, need, out got))
                    return "ERR|GetTokenInformation|" + Marshal.GetLastWin32Error();

                uint count = (uint)Marshal.ReadInt32(buf);
                int enabled = 0;
                var names = new List<string>();
                // TOKEN_PRIVILEGES is { ULONG PrivilegeCount; LUID_AND_ATTRIBUTES
                // Privileges[ANYSIZE_ARRAY]; } -- the array starts at offset 4, not
                // at 8, because LUID_AND_ATTRIBUTES is 12 bytes with 4-byte
                // alignment (LUID 8 + ULONG 4).
                //
                // MEASURED 9.730, and this is why the offset matters: with off = 8
                // the loop read each entry's Low from the PREVIOUS entry's High and
                // its Attributes from the previous entry's Attributes, so every LUID
                // came out garbage and LookupPrivilegeName answered ERROR_NO_SUCH_
                // PRIVILEGE (1313) for all 24 of them. The count itself was right,
                // which is exactly the trap: 'count=24' looked like a working
                // instrument while every name was '?'.
                int off = 4;
                for (uint i = 0; i < count; i++) {
                    LUID luid = new LUID();
                    luid.Low  = (uint)Marshal.ReadInt32(buf, off);
                    luid.High = Marshal.ReadInt32(buf, off + 4);
                    uint attr = (uint)Marshal.ReadInt32(buf, off + 8);
                    if ((attr & SE_PRIVILEGE_ENABLED) != 0) enabled++;

                    uint chars = 256;
                    var sb = new System.Text.StringBuilder(256);
                    string nm = "?";
                    if (LookupPrivilegeName(null, ref luid, sb, ref chars)) nm = sb.ToString();
                    names.Add(nm + (((attr & SE_PRIVILEGE_ENABLED) != 0) ? " [ON]" : " [off]"));
                    off += 12;   // LUID_AND_ATTRIBUTES = 4+4+4
                }
                return "OK|" + count + "|" + enabled + "|" + string.Join(";", names.ToArray());
            }
            finally { Marshal.FreeHGlobal(buf); }
        }
        finally {
            if (hTok != IntPtr.Zero) CloseHandle(hTok);
            CloseHandle(hProc);
        }
    }
}
'@

Add-Type -TypeDefinition $sig -ErrorAction Stop

$r = [YghvPriv]::Describe($TargetPid)
$parts = $r -split '\|', 4
if ($parts[0] -ne 'OK') {
    # A refusal is reported as a refusal. Printing "count=0" here would be
    # indistinguishable from a token that really has no privileges.
    throw ('privilege enumeration refused: ' + $parts[1] + ' (Win32 error ' + $parts[2] + ') for pid ' + $TargetPid)
}

$count = [int]$parts[1]
$enabled = [int]$parts[2]
$names = @()
if ($parts.Count -gt 3 -and $parts[3]) { $names = $parts[3] -split ';' }

if ($Json) {
    [pscustomobject]@{ pid = $TargetPid; count = $count; enabled = $enabled; names = $names } |
        ConvertTo-Json -Depth 3
} else {
    Write-Output ('pid={0} count={1} enabled={2}' -f $TargetPid, $count, $enabled)
    foreach ($n in $names) { Write-Output ('  ' + $n) }
}
