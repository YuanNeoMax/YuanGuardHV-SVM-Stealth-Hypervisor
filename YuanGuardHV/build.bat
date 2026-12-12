@echo off
setlocal enabledelayedexpansion

set "PROJECT_DIR=%~dp0"
set "HV_DIR=%PROJECT_DIR%hv"
set "BIN_DIR=%PROJECT_DIR%bin"
set "WDK_ROOT=C:\Program Files (x86)\Windows Kits\10"

rem 9.358: source-level checks run BEFORE compiling (they read sources only).
rem The map-dependent checks (page layout) are deferred to AFTER the link, because
rem they read bin\yuanguard_hv.map - and running them here read the PREVIOUS
rem build's map. Measured: aligning four guard globals to their own pages changed
rem nothing that the check could see, so it kept reporting the old layout and
rem failing the build it had not yet produced.
echo [YuanGuardHV] Running source-level checks...
rem 9.711: docs_check.ps1 defers its image-hash comparison while this flag is set,
rem and its comment said run_source_checks.ps1 set it -- that line never existed. It
rem went unnoticed because the hash had not changed in six builds; the moment source
rem changed, the pre-build pass compared the claim against the PREVIOUS artifact and
rem failed the build before the compiler ran. The flag belongs here: this script runs
rem the checks BEFORE linking, so at that point the artifact does not exist yet.
set "YGHV_BUILD_IN_PROGRESS=1"
rem 9.719: CLEAR PSModulePath BEFORE LAUNCHING THE RUNNER.
rem
rem Windows PowerShell finds its built-in modules (Microsoft.PowerShell.Utility and
rem friends) by walking PSModulePath. If the value this script inherits is damaged, the
rem cmdlets that live in those modules stop resolving -- measured here: a PSModulePath
rem beginning with a stray backslash made Get-FileHash and Get-AuthenticodeSignature
rem resolve to nothing, and script_call_check reported eight calls "to commands nothing
rem defines" while the same gate passed when run by hand. The build was red for a
rem reason that had nothing to do with the tree.
rem
rem Clearing it makes powershell.exe fall back to its own default module path, which is
rem what it needs. The session this script starts does not use modules otherwise.
set "PSModulePath="
powershell -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tests\run_source_checks.ps1"
if errorlevel 1 (
    echo [ERROR] Static checks failed
    exit /b 1
)

if not exist "%BIN_DIR%" mkdir "%BIN_DIR%"

echo [YuanGuardHV] Building AMD-V Hypervisor Driver...

rem Find LLVM
set "LLVM_DIR=C:\LLVM\bin"
if exist "%LLVM_DIR%\clang-cl.exe" (
    set "CLANG_CL=%LLVM_DIR%\clang-cl.exe"
) else (
    for %%i in (clang-cl.exe) do set "CLANG_CL=%%~$PATH:i"
)
if "%CLANG_CL%"=="" (
    echo [ERROR] clang-cl not found
    exit /b 1
)
echo   clang-cl: %CLANG_CL%

rem Find MSVC link.exe
set "MSVC_LINK=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\link.exe"
if exist "%MSVC_LINK%" goto :have_link
echo [ERROR] MSVC link.exe not found at "%MSVC_LINK%"
exit /b 1
:have_link
echo   link.exe: %MSVC_LINK%

rem Find WDK
if exist "%WDK_ROOT%" goto :have_wdk
echo [ERROR] WDK not found at %WDK_ROOT%
exit /b 1
:have_wdk

set "WDK_VER=10.0.19041.0"

set "INCLUDES=/I"%WDK_ROOT%\Include\%WDK_VER%\km""
set "INCLUDES=%INCLUDES% /I"%WDK_ROOT%\Include\%WDK_VER%\shared""
set "INCLUDES=%INCLUDES% /I"%WDK_ROOT%\Include\%WDK_VER%\um""
rem 9.704: hv/ itself is on the include path too. The memory sources moved into
rem hv/mem/, and their #include "mem_bench.h" style neighbours (three headers still
rem live at the top of hv/) no longer resolve from the source directory. Adding the
rem directory is one line; rewriting fifteen include lines is fifteen chances to
rem miss one. Checked: no header name exists in both hv/ and hv/common, so this
rem cannot shadow a different file.
set "INCLUDES=%INCLUDES% /I"%HV_DIR%\common" /I"%HV_DIR%""
set "INCLUDES=%INCLUDES% /I"%HV_DIR%\pool""

set "CFLAGS=/nologo /O2 /kernel /GR- /EHs-c- /Zl /GS-"
set "CFLAGS=%CFLAGS% -Wno-microsoft -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-visibility -Wno-pragma-pack"
rem 9.349: make ONLY the silently-wrong-behaviour warnings fatal.
rem
rem hide_core() was declared uint32_t, counted the pages it hid, then fell off its
rem end with no return, so it returned whatever the register held. Measured on the
rem first clean-boot run: "hid 0 page(s)" while the counters showed hidden=3.
rem
rem The compiler DID warn (-Wreturn-type), but this build emits 208 warnings from
rem cl.exe's kernel-intrinsic set and the real one was invisible among them.
rem Making every warning fatal is not possible (those 208 are not defects).
rem Making the ones that mean "this code has no defined behaviour" fatal is:
rem such a value cannot be a warning to skim past, because the caller receives
rem something arbitrary that looks plausible.
set "CFLAGS=%CFLAGS% -Werror=return-type"
rem 9.713: THE ONE WARNING CLASS THAT BELONGS TO THE HEADERS, SWITCHED OFF BY NAME.
rem
rem The WDK marks every intrinsic we cannot call with #pragma intrinsic, and clang-cl
rem answers each with 'is not a recognized builtin' -- 1,421 of them, once per
rem translation unit. That is the headers talking, not us. Turning it off BY NAME is
rem what makes -Werror usable: every other diagnostic still stops the build.
set "CFLAGS=%CFLAGS% -Wno-ignored-pragma-intrinsic"

rem 9.713: OUR WARNINGS ARE ERRORS NOW. Measured before this line went in: 8 warnings
rem from our own files, 0 after fixing them. A warning is how a real bug announces
rem itself long before it crashes a machine -- control_device.c had an unsequenced
rem read-and-write of an index that was off by one and had been working for months.
set "CFLAGS=%CFLAGS% -Werror"
set "CFLAGS=%CFLAGS% /D_KERNEL_MODE /D_AMD64_ /DNTDDI_VERSION=0x0A000005 /DYGHV_DEBUG_LOG"
if "%YGHV_BAREMETAL_NO_RESIDENT%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_BAREMETAL_NO_RESIDENT=1"
if not "%YGHV_BAREMETAL_STEP%"=="" set "CFLAGS=%CFLAGS% /DYGHV_BAREMETAL_STEP=%YGHV_BAREMETAL_STEP%"
if "%YGHV_R1_EXCLUDE_PRIVATE%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_R1_EXCLUDE_PRIVATE=1"
if "%YGHV_REAL_HOOK_TEST%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_REAL_HOOK_TEST=1"
if "%YGHV_LOADER_STEALTH%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_LOADER_STEALTH=1"
if "%YGHV_UNLOAD_GUARD%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_UNLOAD_GUARD=1"
if "%YGHV_NO_APIC_SHADOW%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_NO_APIC_SHADOW=1"
if "%YGHV_NO_MSV_DEEP%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_NO_MSV_DEEP=1"
if "%YGHV_APIC_IDENTITY%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_APIC_IDENTITY=1"
if "%YGHV_APIC_PASSTHROUGH%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_APIC_PASSTHROUGH=1"
if "%YGHV_APIC_SHADOW%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_APIC_SHADOW=1"
if "%YGHV_NO_CR3_INTERCEPT%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_NO_CR3_INTERCEPT=1"
if "%YGHV_HOST_ISR%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_HOST_ISR=1"
if "%YGHV_SINGLECORE%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_SINGLECORE=1"
if "%YGHV_203Q%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_203Q=1"
if "%YGHV_206B_COEXIST%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_206B_COEXIST=1"
if "%YGHV_206B_GNPT%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_206B_GNPT=1"
rem 9.375 (Tier 9.1): build with NO control device, so the CPUID channel can be
rem tested without the IOCTL path being available to explain the result.
if "%YGHV_NO_DEVICE%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_NO_DEVICE=1"
if "%YGHV_CATCHALL%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_CATCHALL=1"
if "%YGHV_V101_4VEC%"=="1" set "CFLAGS=%CFLAGS% /DYGHV_V101_4VEC=1"

set "LINKS=/nologo /SUBSYSTEM:NATIVE /DRIVER:WDM /ENTRY:DriverEntry /MACHINE:X64"
set "LINKS=%LINKS% /OPT:NOREF,NOICF"
rem 9.590: /Brepro makes the image byte-identical across rebuilds.
rem Measured cause of the churn: the PE header carries a link timestamp,
rem so the same sources produced a different SHA256 every time. That made
rem docs_check owner of a number nobody could reproduce - the documented
rem hash was right only for the one build that wrote it, and every rebuild
rem had to edit two documents before the static checks would pass again.
rem A reproducible hash turns that field into a real assertion: it now
rem says the sources produce this image, which is checkable by anyone.
set "LINKS=%LINKS% /Brepro"
rem 9.304: emit a MAP file. Three BSODs this session had to be triaged by hand
rem (disassembling raw bytes and reading .pdata) because no symbol map existed;
rem with /MAP, "yghv+0x12e13" resolves to a named function in one lookup.
set "LINKS=%LINKS% /MAP:"%BIN_DIR%\yuanguard_hv.map""
set "LINKS=%LINKS% /LIBPATH:"%WDK_ROOT%\Lib\%WDK_VER%\km\x64""

echo   WDK Version: %WDK_VER%
echo   Compiling...

rem 2026-10-11 Phase 1: mem_pte added (page-table walk, Engine B foundation).
rem 9.703: ONE list. The compile loop and the link line both read HV_MODULES.
rem Until now they were two hand-kept lists, so every new translation unit had to be
rem added in BOTH places. Missing the second one is not a compile error -- it is
rem LNK2019 at link time, which reads like a code defect. Measured twice: selftest.obj
rem in 9.697 and yghv_pmem.obj in 9.701.
set "HV_MODULES=main arch/yghv_core arch/npt_core vmexit/vmexit vmexit/vmmcall multi_core protect control/control_device loader/loader_stealth features/yghv_port mem/mem_pte mem/mem_pa mem/mem_engine mem/mem_scan mem/mem_bench mem/mem_share features/yghv_sync features/yghv_sections mem/mem_selfmap mem/mem_coop mem/mem_island mem/mem_view selftest mem/mem_watch mem/mem_time mem/mem_cache mem/mem_bp mem/mem_frame features/yghv_fail features/yghv_guard features/yghv_crypto features/yghv_auth features/yghv_channel features/yghv_unload_trace features/yghv_sentry features/yghv_offsets features/yghv_sig features/yghv_pmem features/yghv_tlb features/yghv_proc features/yghv_inject features/yghv_pt features/yghv_obguard features/yghv_win features/yghv_safe features/yghv_pe features/yghv_map features/yghv_cid features/yghv_vprobe features/yghv_integrity features/yghv_etw features/yghv_hide features/yghv_regchan features/yghv_apc features/yghv_xpage"
set "YGHV_OBJS="
for %%f in (%HV_MODULES%) do call :compile %%f || goto :error
for %%f in (%HV_MODULES%) do set "YGHV_OBJS=!YGHV_OBJS! "%BIN_DIR%\%%~nf.obj""

echo   yghv_trampoline.S
"%CLANG_CL%" %CFLAGS% %INCLUDES% /c /Fo"%BIN_DIR%\yghv_trampoline.obj" "%HV_DIR%\yghv_trampoline.S"
if errorlevel 1 goto :error

echo   yghv_port.S
"%CLANG_CL%" %CFLAGS% %INCLUDES% /c /Fo"%BIN_DIR%\yghv_port_asm.obj" "%HV_DIR%\yghv_port.S"
if errorlevel 1 goto :error

set "YGHV_HV_OBJS="
if not "%YGHV_BAREMETAL_STEP%"=="206" goto :no206
rem step206-A: vendored VERBATIM upstream SimpleSvm as the entry vehicle.
rem C++ .cpp via MSVC cl + .asm via ml64, using the proven build_simplesvm flags.
set "MSVC_DIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207"
set "SS_INC=%WDK_ROOT%\Include\10.0.26100.0\km\crt;%WDK_ROOT%\Include\10.0.26100.0\km;%WDK_ROOT%\Include\10.0.26100.0\shared;%WDK_ROOT%\Include\10.0.26100.0\shared\win32;%WDK_ROOT%\Include\10.0.26100.0\ucrt;%MSVC_DIR%\include"
set "SS_LIB=%WDK_ROOT%\Lib\10.0.26100.0\km\x64;%MSVC_DIR%\lib\x64"
echo   yghv_hv_x64.asm (ml64)...
"%MSVC_DIR%\bin\Hostx64\x64\ml64.exe" /nologo /c /Fo"%BIN_DIR%\yghv_hv_asm.obj" "%HV_DIR%\arch\yghv_hv_x64.asm"
if errorlevel 1 goto :error
echo   yghv_hv.cpp (cl)...
set "INCLUDE=%HV_DIR%;%HV_DIR%\common;%SS_INC%"
set "YGHV_HV_DEFS=/D_AMD64_ /DNDEBUG /DNTDDI_VERSION=0x0A000005 /D_WIN32_WINNT=0x0A00 /DYGHV_BAREMETAL_STEP=%YGHV_BAREMETAL_STEP%"
if "%YGHV_206B_COEXIST%"=="1" set "YGHV_HV_DEFS=%YGHV_HV_DEFS% /DYGHV_206B_COEXIST=1"
if "%YGHV_206B_GNPT%"=="1" set "YGHV_HV_DEFS=%YGHV_HV_DEFS% /DYGHV_206B_GNPT=1"
"%MSVC_DIR%\bin\Hostx64\x64\cl.exe" /nologo /c /kernel /O2 /GS- /GR- /EHs-c- /Zl /std:c++17 /utf-8 %YGHV_HV_DEFS% /Fo"%BIN_DIR%\yghv_hv.obj" "%HV_DIR%\arch\yghv_hv.cpp"
if errorlevel 1 goto :error
set "YGHV_HV_OBJS="%BIN_DIR%\yghv_hv.obj" "%BIN_DIR%\yghv_hv_asm.obj""
:no206

echo   Linking (MSVC)...
set "LIB=%SS_LIB%"
"%MSVC_LINK%" %LINKS% /OUT:"%BIN_DIR%\yuanguard_hv.sys" ^
    !YGHV_OBJS! ^
    "%BIN_DIR%\yghv_port_asm.obj" ^
    "%BIN_DIR%\yghv_trampoline.obj" ^
    !YGHV_HV_OBJS! ^
    "%WDK_ROOT%\Lib\%WDK_VER%\km\x64\ntoskrnl.lib"
if errorlevel 1 goto :error

rem 9.358: map-dependent checks run HERE, after the linker has written the map.
echo [YuanGuardHV] Running map-level checks...
powershell -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tests\run_map_checks.ps1"
if errorlevel 1 (
    echo [ERROR] Map-level checks failed
    exit /b 1
)

echo [YuanGuardHV] Build SUCCESS: %BIN_DIR%\yuanguard_hv.sys
echo   signing...
rem 9.608: THE SIGNING RESULT MUST GATE THE BUILD.
rem
rem This script used to run signtool, ignore its exit code, print the hash
rem and exit 0. Measured: one build produced an UNSIGNED driver and said
rem "Build SUCCESS"; sc start then failed with 577 "cannot verify the
rem digital signature", which reads as a certificate or test-signing
rem problem rather than "the signer did not run".
rem
rem An artifact that reports success and cannot be loaded is the exact
rem shape this tree keeps paying for: the check did not observe the event.
"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe" sign /fd SHA256 /a /f "%PROJECT_DIR%yuanguard_test.cer" "%BIN_DIR%\yuanguard_hv.sys"
if errorlevel 1 (
    echo [ERROR] signtool FAILED - the driver would not load
    goto :error
)
certutil -hashfile "%BIN_DIR%\yuanguard_hv.sys" SHA256
rem 9.711: THE COMPARISON MUST SEE THE SIGNED ARTIFACT.
rem
rem docs_check compares the claimed hash against the built image. signtool appends
rem the certificate, which changes the file (+1408 bytes measured), so a comparison made
rem before signing reads a DIFFERENT artifact than the one HANDOFF records. Measured: it
rem failed a build over a hash that was correct all along, in the other direction.
rem 9.711: the second half of that deferral. run_source_checks.ps1 is documented to
rem re-run docs_check AFTER the compiler produced the artifact, where the hash claim can
rem actually be checked. Nothing did that either. Here it is.
rem 9.711: CLEAR the flag for this one call. While it is set the checker defers the
rem hash comparison, so re-running it here with the flag still set would print PASS
rem without comparing anything -- the same shape as a gate that measures nothing.
set "YGHV_BUILD_IN_PROGRESS="
echo [YuanGuardHV] Re-checking docs against the artifact just built...
powershell -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tests\docs_check.ps1"
if errorlevel 1 (
    echo [ERROR] Docs disagree with the artifact just built
    exit /b 1
)

exit /b 0

:compile
echo   %1.c
"%CLANG_CL%" %CFLAGS% %INCLUDES% /c /Fo"%BIN_DIR%\%~n1.obj" "%HV_DIR%\%1.c"
if errorlevel 1 exit /b 1
exit /b 0

:error
echo [ERROR] Build FAILED
exit /b 1
