/*
 * yghv_ctl_mem.cs -- memory basic information.
 *
 * 9.716: lifted out of yghv_ctl.ps1, where it sat inside an Add-Type here-string.
 * Two reasons. A here-string is not a file, so no tool can syntax-check what is
 * inside it -- not the compiler, not PSScriptAnalyzer. And 601 lines of C# in the
 * middle of a 7,462-line script is the only reason that script is 420 KB.
 */
using System;
using System.Runtime.InteropServices;

public static class YghvMem
{
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern IntPtr OpenProcess(uint access, bool inherit,
        uint pid);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool VirtualQueryEx(IntPtr hProcess, IntPtr addr,
        out MEMORY_BASIC_INFORMATION mbi, uint len);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool ReadProcessMemory(IntPtr h, IntPtr addr,
        byte[] buf, uint size, out uint read);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool WriteProcessMemory(IntPtr h, IntPtr addr,
        byte[] buf, uint size, out uint written);

    [StructLayout(LayoutKind.Sequential)]
    public struct MEMORY_BASIC_INFORMATION
    {
        public IntPtr BaseAddress;
        public IntPtr AllocationBase;
        public uint AllocationProtect;
        public IntPtr RegionSize;
        public uint State;
        public uint Protect;
        public uint Type;
    }

    public static MEMORY_BASIC_INFORMATION VirtualQueryEx(IntPtr h,
        IntPtr addr)
    {
        MEMORY_BASIC_INFORMATION mbi;
        bool r = VirtualQueryEx(h, addr, out mbi,
            (uint)Marshal.SizeOf(typeof(MEMORY_BASIC_INFORMATION)));
        if (!r)
        {
            mbi = new MEMORY_BASIC_INFORMATION();
            mbi.BaseAddress = IntPtr.Zero;
            mbi.RegionSize = IntPtr.Zero;
        }
        return mbi;
    }
}
