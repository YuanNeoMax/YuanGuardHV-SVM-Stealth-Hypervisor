/*
 * yghv_ctl_tsc.cs -- TSC and CPUID views.
 *
 * 9.716: lifted out of yghv_ctl.ps1, where it sat inside an Add-Type here-string.
 * Two reasons. A here-string is not a file, so no tool can syntax-check what is
 * inside it -- not the compiler, not PSScriptAnalyzer. And 601 lines of C# in the
 * middle of a 7,462-line script is the only reason that script is 420 KB.
 */
/* 9.368 (B1/B2, Tier 5.1): GUEST-side RDTSC / RDTSCP.
   Same reason as YghvCpuid above: __rdtsc called from the DRIVER would read the
   host clock and never reach SvHandleVmExit. A time test built on a driver-side
   read proves nothing about what the guest sees. */
public static class YghvTsc
{
    [System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError = true)]
    private static extern System.IntPtr VirtualAlloc(System.IntPtr addr, System.UIntPtr size,
        uint allocType, uint protect);

    /*  mfence; rdtsc; shl rdx,32; or rax,rdx; ret   (Win64: retval in rax)
     *  mfence is required: without it rdtsc may execute before earlier stores,
     *  which makes interval measurements noisy enough to hide a real effect. */
    private static readonly byte[] RdtscStub = new byte[]
    {
        0x0F, 0xAE, 0xF0,              /* mfence                  */
        0x0F, 0x31,                    /* rdtsc                   */
        0x48, 0xC1, 0xE2, 0x20,        /* shl rdx, 32             */
        0x48, 0x09, 0xD0,              /* or rax, rdx             */
        0xC3                           /* ret                     */
    };

    [System.Runtime.InteropServices.UnmanagedFunctionPointer(
        System.Runtime.InteropServices.CallingConvention.Cdecl)]
    private delegate ulong TscFn();

    private static TscFn _fn;

    public static ulong Read()
    {
        if (_fn == null)
        {
            System.IntPtr mem = VirtualAlloc(System.IntPtr.Zero,
                (System.UIntPtr)RdtscStub.Length, 0x3000, 0x40);
            if (mem == System.IntPtr.Zero)
                throw new System.InvalidOperationException("VirtualAlloc for RDTSC stub failed");
            System.Runtime.InteropServices.Marshal.Copy(RdtscStub, 0, mem, RdtscStub.Length);
            _fn = (TscFn)System.Runtime.InteropServices.Marshal.GetDelegateForFunctionPointer(
                mem, typeof(TscFn));
        }
        return _fn();
    }
}

public static class YghvCpuid
{
    [System.Runtime.InteropServices.UnmanagedFunctionPointer(
        System.Runtime.InteropServices.CallingConvention.Cdecl)]
    private delegate void CpuidFn(int leaf, int sub, out int a, out int b, out int c, out int d);

    /* Marshal the four output registers as int[4] so the caller does not need
       four out-parameters. CPUID itself cannot be called from C# directly, so
       the stub below is emitted as machine code into a private RWX region. */
    public static int[] Query(int leaf, int sub)
    {
        int a, b, c, d;
        Native(leaf, sub, out a, out b, out c, out d);
        return new int[] { a, b, c, d };
    }

    [System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError = true)]
    private static extern System.IntPtr VirtualAlloc(System.IntPtr addr, System.UIntPtr size,
        uint allocType, uint protect);

    /*  x86-64 stub (Win64 ABI): args are leaf->ecx? no: (leaf, sub, &a, &b, &c, &d)
     *  rcx=leaf rdx=sub r8=&a r9=&b  [rsp+0x28]=&c [rsp+0x30]=&d
     *
     *      push rbx
     *      mov  eax, ecx          ; leaf
     *      mov  ecx, edx          ; subleaf
     *      cpuid
     *      mov  [r8], eax
     *      mov  [r9], ebx
     *      mov  r10, [rsp+0x30]   ; &c  (0x28 after push +0x08 for ret addr)
     *      mov  [r10], ecx
     *      mov  r11, [rsp+0x38]   ; &d
     *      mov  [r11], edx
     *      pop  rbx
     *      ret
     */
    private static readonly byte[] Stub = new byte[]
    {
        0x53,                                            /* push rbx                */
        0x89, 0xC8,                                      /* mov eax, ecx            */
        0x89, 0xD1,                                      /* mov ecx, edx            */
        0x0F, 0xA2,                                      /* cpuid                   */
        0x41, 0x89, 0x00,                                /* mov [r8], eax           */
        0x41, 0x89, 0x19,                                /* mov [r9], ebx           */
        0x4C, 0x8B, 0x54, 0x24, 0x30,                    /* mov r10, [rsp+0x30]     */
        0x41, 0x89, 0x0A,                                /* mov [r10], ecx          */
        0x4C, 0x8B, 0x5C, 0x24, 0x38,                    /* mov r11, [rsp+0x38]     */
        0x41, 0x89, 0x13,                                /* mov [r11], edx          */
        0x5B,                                            /* pop rbx                 */
        0xC3                                             /* ret                     */
    };

    private static CpuidFn _fn;

    private static void Native(int leaf, int sub, out int a, out int b, out int c, out int d)
    {
        if (_fn == null)
        {
            System.IntPtr mem = VirtualAlloc(System.IntPtr.Zero, (System.UIntPtr)Stub.Length,
                0x3000 /*COMMIT|RESERVE*/, 0x40 /*PAGE_EXECUTE_READWRITE*/);
            if (mem == System.IntPtr.Zero)
                throw new System.InvalidOperationException("VirtualAlloc for CPUID stub failed");
            System.Runtime.InteropServices.Marshal.Copy(Stub, 0, mem, Stub.Length);
            _fn = (CpuidFn)System.Runtime.InteropServices.Marshal.GetDelegateForFunctionPointer(
                mem, typeof(CpuidFn));
        }
        _fn(leaf, sub, out a, out b, out c, out d);
    }
}
