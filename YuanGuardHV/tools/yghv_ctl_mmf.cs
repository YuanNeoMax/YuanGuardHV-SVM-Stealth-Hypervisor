/*
 * yghv_ctl_mmf.cs -- file-backed MMF view helper.
 *
 * 9.716: lifted out of yghv_ctl.ps1, where it sat inside an Add-Type here-string.
 * Two reasons. A here-string is not a file, so no tool can syntax-check what is
 * inside it -- not the compiler, not PSScriptAnalyzer. And 601 lines of C# in the
 * middle of a 7,462-line script is the only reason that script is 420 KB.
 */
using System;
using System.Runtime.InteropServices;

public sealed class YghvMapView
{
    public IntPtr View;
    public IntPtr Map;
    public IntPtr File;
}

public static class YghvMmf
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateFileW(string name, uint access,
        uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr CreateFileMappingW(IntPtr hFile, IntPtr sa,
        uint protect, uint sizeHigh, uint sizeLow, IntPtr name);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr MapViewOfFile(IntPtr hMap, uint access,
        uint offHigh, uint offLow, UIntPtr bytes);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool UnmapViewOfFile(IntPtr baseAddr);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr h);

    public static YghvMapView MapFile(string path, uint size)
    {
        IntPtr f = CreateFileW(path, 0x80000000u | 0x40000000u,
            0x1u | 0x2u, IntPtr.Zero, 4 /* OPEN_ALWAYS */, 0, IntPtr.Zero);
        if (f == (IntPtr)(-1))
            throw new Exception("CreateFile failed, Win32 error " +
                Marshal.GetLastWin32Error());
        IntPtr m = CreateFileMappingW(f, IntPtr.Zero, 0x4 /* PAGE_READWRITE */,
            0, size, IntPtr.Zero);
        if (m == IntPtr.Zero)
        {
            CloseHandle(f);
            throw new Exception("CreateFileMapping failed, Win32 error " +
                Marshal.GetLastWin32Error());
        }
        IntPtr v = MapViewOfFile(m, 0x2u | 0x4u /* FILE_MAP_WRITE|READ */,
            0, 0, (UIntPtr)size);
        if (v == IntPtr.Zero)
        {
            CloseHandle(m);
            CloseHandle(f);
            throw new Exception("MapViewOfFile failed, Win32 error " +
                Marshal.GetLastWin32Error());
        }
        YghvMapView r = new YghvMapView();
        r.View = v; r.Map = m; r.File = f;
        return r;
    }

    /*
     * 9.372 (C1): an EXECUTABLE mapping of the same section.
     *
     * MapFile above asks for PAGE_READWRITE, so a byte written there can never be
     * fetched - and a 0xCC that is never fetched cannot raise #BP. That is why
     * the INT3 test since Tier 4.4 has only ever proved "the byte was written and
     * restored": its own target page comment says "never executed".
     *
     * This variant asks for PAGE_EXECUTE_READWRITE and VirtualProtect's the view
     * executable, so the same section can be RUN FROM. The page is still a guest
     * physical page we can point mem-bp int3 at, which is what makes the hot path
     * testable.
     */
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool VirtualProtect(IntPtr addr, System.UIntPtr size,
        uint newProtect, out uint oldProtect);

    public static YghvMapView MapFileExec(string path, uint size)
    {
        /*
         * 9.372 (C1) CORRECTION: a file mapping object CANNOT be created with
         * PAGE_EXECUTE_READWRITE.
         *
         * Measured: CreateFileMapping(..., PAGE_EXECUTE_READWRITE, ...) returns
         * Win32 error 5 (ACCESS_DENIED). The section object has no "executable"
         * notion - executability is a property of the VIEW, applied by
         * MapViewOfFile's access mask and then by VirtualProtect. Asking the
         * mapping for XRW looks like the obvious spelling and is simply invalid.
         *
         * So the section is created PAGE_READWRITE (the only thing it accepts),
         * the view is mapped with FILE_MAP_ALL_ACCESS, and VirtualProtect makes
         * the VIEW executable. The physical page is the same either way, which is
         * what matters: mem-bp int3 patches the GPA, and this process fetches
         * from that GPA.
         */
        IntPtr f = CreateFileW(path, 0x80000000u | 0x40000000u,
            0x1u | 0x2u, IntPtr.Zero, 4 /* OPEN_ALWAYS */, 0, IntPtr.Zero);
        if (f == (IntPtr)(-1))
            throw new Exception("CreateFile failed, Win32 error " +
                Marshal.GetLastWin32Error());
        IntPtr m = CreateFileMappingW(f, IntPtr.Zero, 0x4 /* PAGE_READWRITE */,
            0, size, IntPtr.Zero);
        if (m == IntPtr.Zero)
        {
            CloseHandle(f);
            throw new Exception("CreateFileMapping failed, Win32 error " +
                Marshal.GetLastWin32Error());
        }
        IntPtr v = MapViewOfFile(m, 0xF001Fu /* FILE_MAP_ALL_ACCESS */, 0, 0, (UIntPtr)size);
        if (v == IntPtr.Zero)
        {
            CloseHandle(m);
            CloseHandle(f);
            throw new Exception("MapViewOfFile failed, Win32 error " +
                Marshal.GetLastWin32Error());
        }
        YghvMapView r = new YghvMapView();
        r.View = v; r.Map = m; r.File = f;
        return r;
    }

    /*
     * 9.372 (C1): make an ALREADY-MAPPED view executable.
     *
     * Separate from the mapping because VirtualProtect on a fresh view failed
     * with error 87 in this container: the protect must come AFTER the pages are
     * touched, not before. Ordering it this way also means the executable window
     * is as short as it can be - the stub is written, then the page becomes
     * executable, then it is called.
     */
    public static string MakeExecutable(IntPtr view, uint size)
    {
        uint old = 0;
        /* Return the error instead of a bool: "false" alone cannot distinguish
           an invalid argument from a refused protection, and both were seen. */
        if (VirtualProtect(view, new System.UIntPtr(size), 0x40, out old))
            return "OK";
        return "ERR " + Marshal.GetLastWin32Error();
    }

    /*
     * 9.372 (C1): allocate a page, write the `xor eax,eax; ret` stub, return its VA.
     *
     * PAGE_EXECUTE_READWRITE at allocation time is what makes the page both
     * patchable (mem-bp writes 0xCC through the GPA) and fetchable (we call it).
     * The same pattern already works for the CPUID/RDTSC stubs above.
     *
     * A FILE MAPPING CANNOT DO THIS - measured twice: CreateFileMapping with
     * PAGE_EXECUTE_READWRITE returns error 5 (a section has no executability),
     * and VirtualProtect on a mapped view returns error 87. An allocated page is
     * also exactly what mem-pte can resolve to a GPA, which is the property the
     * INT3 test actually needs.
     */
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern System.IntPtr VirtualAlloc(System.IntPtr addr,
        System.UIntPtr size, uint allocType, uint protect);

    [System.Runtime.InteropServices.UnmanagedFunctionPointer(
        System.Runtime.InteropServices.CallingConvention.Cdecl)]
    private delegate int ExecStubFn();

    public static ulong AllocExecStub()
    {
        System.IntPtr mem = VirtualAlloc(System.IntPtr.Zero, (System.UIntPtr)4096,
            0x3000 /* COMMIT|RESERVE */, 0x40 /* PAGE_EXECUTE_READWRITE */);
        if (mem == System.IntPtr.Zero)
            throw new Exception("VirtualAlloc(RWX) failed, Win32 error " +
                Marshal.GetLastWin32Error());
        byte[] stub = new byte[] { 0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90, 0x90, 0x90 };
        Marshal.Copy(stub, 0, mem, stub.Length);
        return (ulong)mem.ToInt64();
    }

    /*
     * Call into a guest page with the fault CATCHABLE.
     *
     * A 0xCC we placed should be handled and re-executed, so the caller sees a
     * normal return. If the chain is broken the exception reaches this managed
     * frame, and an unhandled one in a powershell child is a WER dialog and a dead
     * process - indistinguishable from "the driver hung". So the outcome is
     * RETURNED as a string.
     *
     * This has to be a REAL call. A placeholder that reported success without
     * transferring control would make the INT3 test pass while never fetching the
     * 0xCC, which is exactly the defect C1 exists to remove.
     */
    [System.Runtime.ExceptionServices.HandleProcessCorruptedStateExceptions]
    [System.Security.SecurityCritical]
    public static string CallAddress(ulong va)
    {
        try
        {
            ExecStubFn fn = (ExecStubFn)System.Runtime.InteropServices.Marshal
                .GetDelegateForFunctionPointer(new System.IntPtr((long)va), typeof(ExecStubFn));
            int r = fn();
            return "returned " + r;
        }
        catch (System.AccessViolationException) { return "AVE"; }
        catch (System.Exception ex_) { return "EX " + ex_.GetType().Name; }
    }

    public static string CallView(System.IntPtr view)
    {
        return CallAddress((ulong)view.ToInt64());
    }


    public static void UnmapFile(YghvMapView v)
    {
        if (v == null) return;
        if (v.View != IntPtr.Zero) UnmapViewOfFile(v.View);
        if (v.Map != IntPtr.Zero) CloseHandle(v.Map);
        if (v.File != IntPtr.Zero) CloseHandle(v.File);
        v.View = v.Map = v.File = IntPtr.Zero;
    }

    /* 9.286: the AVE must be caught INSIDE this C# frame - PowerShell's
     * dynamic call site cannot catch cross-boundary AVEs even with the CSE
     * attributes (the mmf-write child died unhandled in run_c18). */
    [System.Runtime.ExceptionServices.HandleProcessCorruptedStateExceptions]
    [System.Security.SecurityCritical]
    public static string TryRead(IntPtr view, out long value)
    {
        try
        {
            value = Marshal.ReadInt64(view);
            return "OK";
        }
        catch (AccessViolationException)
        {
            value = 0;
            return "AVE";
        }
    }

    /* 9.284: CSE-protected - a read right after a DENY-injected #PF can
     * still catch an in-flight AV; without the attribute the mmf-write
     * child dies unhandled before printing BLOCKED (run_c18 gate2). */
    [System.Runtime.ExceptionServices.HandleProcessCorruptedStateExceptions]
    [System.Security.SecurityCritical]
    public static long ReadVal(IntPtr view)
    {
        return Marshal.ReadInt64(view);
    }

    /*
     * 9.529: COMMIT one page of a mapped view.
     *
     * MEASURED, not assumed: on a mapped file only a STORE commits a page. Two
     * cheaper-looking alternatives were tried and BOTH failed on this machine:
     *   - VirtualLock reported success for 8 pages while mem-pte showed pages
     *     6-7 still NOT MAPPED (it pins, it does not bring in);
     *   - PrefetchVirtualMemory reported success for all 8 while mem-pte showed
     *     ALL 8 NOT MAPPED (it is a hint, not a commit).
     * And the pre-fix code, re-measured: page 0 MAPPED, pages 1-7 NOT MAPPED.
     *
     * So a store is required, and the store is safe because of ORDERING:
     * mmf-hold runs BEFORE guard add arms the page, so it cannot trip write
     * protection. The value carries the page index in its low bits, so a later
     * roll-back can be attributed to a specific page - one repeated constant
     * would make "restored page N" and "restored the wrong page" identical.
     *
     * This does mean mmf-hold stores once per page, which contradicts its old
     * "never writes" comment; that comment was corrected where the loop lives
     * rather than left to disagree with the code. The property that actually
     * matters survives: after seeding it never writes again, so a read following
     * OUR write is unambiguous.
     */
    public static void SeedPage(IntPtr view, int offset, long value)
    {
        Marshal.WriteInt64(new IntPtr(view.ToInt64() + offset), value);
    }

    /*
     * 9.529: FLUSH the whole view after seeding.
     *
     * Measured without this: 8 pages seeded, only 6 of them MAPPED
     * (p0-p5 yes, p6-p7 NOT MAPPED) - and the same 6-of-8 happened with the
     * old code that seeded one page. So the writes DO commit pages, but the
     * tail of the range stays uncommitted because nothing forces the mapping
     * to materialise.
     *
     * FlushViewOfFile asks the OS to push the range out, which commits every
     * page it touches. It is the only call in this API that acts on the WHOLE
     * range rather than on pages something already happened to touch.
     */
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool FlushViewOfFile(IntPtr addr, UIntPtr numBytes);

    public static void FlushAll(IntPtr view, uint size)
    {
        if (!FlushViewOfFile(view, (UIntPtr)size))
        {
            int err = Marshal.GetLastWin32Error();
            throw new Exception("FlushAll failed, Win32 error " + err);
        }
    }

    public static void WriteVal(IntPtr view, long value)
    {
        Marshal.WriteInt64(view, value);
    }

    /* One machine store, then report. The DENY verdict arrives as an injected
     * #PF (present, write, user) on this store; .NET raises it as an
     * AccessViolationException, which is a corrupted-state exception - only
     * catchable from a method marked HandleProcessCorruptedStateExceptions.
     * Windows PowerShell 5.1 (.NET Framework) honours the attribute; pwsh 7
     * fail-fasts instead, so this must run under powershell.exe. */
    [System.Runtime.ExceptionServices.HandleProcessCorruptedStateExceptions]
    [System.Security.SecurityCritical]
    public static string TryWrite(IntPtr view, long value)
    {
        try
        {
            Marshal.WriteInt64(view, value);
            return "WROTE";
        }
        catch (AccessViolationException)
        {
            return "BLOCKED";
        }
    }
}
