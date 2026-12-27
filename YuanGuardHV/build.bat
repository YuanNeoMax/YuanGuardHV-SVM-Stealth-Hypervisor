@echo off
setlocal enabledelayedexpansion

set "PROJECT_DIR=%~dp0"
set "HV_DIR=%PROJECT_DIR%hv"
set "BIN_DIR=%PROJECT_DIR%bin"
set "WDK_ROOT=C:\Program Files (x86)\Windows Kits\10"
rem =====================================================================
rem U-01 (U01-a): THE SHIPPED CONFIGURATION IS THE DEFAULT NOW.
rem
rem 206 + 206B coexist + GNPT is the image this tree ships. Until now those
rem three values existed only as environment variables that whoever ran the
rem build had to remember: YGHV_BAREMETAL_STEP=206, YGHV_206B_COEXIST=1,
rem YGHV_206B_GNPT=1. Forgetting them did NOT fail the build. It silently
rem compiled a DIFFERENT image (step 0, no 206 entry vehicle, no GNPT) and
rem printed the same "Build SUCCESS", so the only trace was a hash nobody
rem happened to compare. A default that must be remembered is not a default.
rem
rem So an UNSET variable is set here, and an EXPLICITLY SET one is left
rem exactly as the caller passed it -- a default must never overwrite a
rem decision. The echo lines below print which of the two happened for each
rem of the three flags, so the log states the provenance of the image it is
rem about to produce instead of leaving a reader to guess.
set "YGHV_SRC_STEP=env"
set "YGHV_SRC_COEXIST=env"
set "YGHV_SRC_GNPT=env"
if "%YGHV_BAREMETAL_STEP%"=="" ( set "YGHV_BAREMETAL_STEP=206" & set "YGHV_SRC_STEP=default" )
if "%YGHV_206B_COEXIST%"=="" ( set "YGHV_206B_COEXIST=1" & set "YGHV_SRC_COEXIST=default" )
if "%YGHV_206B_GNPT%"=="" ( set "YGHV_206B_GNPT=1" & set "YGHV_SRC_GNPT=default" )
if "%YGHV_SRC_STEP%%YGHV_SRC_COEXIST%%YGHV_SRC_GNPT%"=="defaultdefaultdefault" (
    echo [YuanGuardHV] defaults: BAREMETAL_STEP=206 COEXIST=1 GNPT=1 ^(no env override^)
)
echo [YuanGuardHV] config: BAREMETAL_STEP=%YGHV_BAREMETAL_STEP% [%YGHV_SRC_STEP%] COEXIST=%YGHV_206B_COEXIST% [%YGHV_SRC_COEXIST%] GNPT=%YGHV_206B_GNPT% [%YGHV_SRC_GNPT%]
rem =====================================================================

rem =====================================================================
rem U-01 (U01-b): A NON-206 TARGET IS REJECTED BEFORE ANYTHING RUNS.
rem
rem The 206 execution environment is the only one this build promises. Every
rem other step (0/1..205/207+) is a LEGACY EXPERIMENT: the sources still carry
rem its #if branches, but the linker has no entry vehicle for it (yghv_hv.cpp
rem and yghv_hv_x64.asm are only built on the 206 path), so a legacy link dies
rem with 62 unresolved yghv_hv_* symbols. That number is a property of the
rem :no206 branch, not of whatever the author was trying to do, and it buried
rem the real message under LNK2019 noise -- six minutes of compiling to learn
rem something knowable from three variables on line 1.
rem
rem So the check runs HERE, before the source gate and before the compiler:
rem a refused build costs nothing and leaves bin\ untouched (the previous
rem artifact keeps its hash, so a refused build cannot quietly replace the
rem baseline with a half-linked one). The legacy path is not removed -- it is
rem opt-in, because a branch somebody still needs must stay reachable by an
rem explicit decision rather than by forgetting a variable.
rem =====================================================================
set "YGHV_LEGACY_REQ=0"
if "%YGHV_LEGACY_OPT_IN%"=="1" set "YGHV_LEGACY_REQ=1"
if "%YGHV_BAREMETAL_STEP%"=="206" goto :u01_step_ok
if "%YGHV_LEGACY_REQ%"=="1" goto :u01_legacy_accepted
echo [ERROR] YGHV_BAREMETAL_STEP=%YGHV_BAREMETAL_STEP% is not the supported 206 execution environment.
echo [ERROR] Default builds are 206 + 206B_COEXIST + 206B_GNPT only; every
echo [ERROR] other step is isolated as a LEGACY experimental target, and the
echo [ERROR] 206 entry vehicle (yghv_hv.cpp / yghv_hv_x64.asm) is not built
echo [ERROR] into it, so linking legacy sources fails with unresolved symbols.
echo [ERROR] Nothing was compiled and bin\ was not touched.
echo [ERROR] Build refused. To build the legacy target on purpose, set
echo [ERROR]   YGHV_LEGACY_OPT_IN=1
echo [ERROR] and pass the step you want, e.g. YGHV_BAREMETAL_STEP=0
echo [ERROR] YGHV_LEGACY_OPT_IN=1 YGHV_BAREMETAL_STEP=0
exit /b 1
:u01_legacy_accepted
echo [YuanGuardHV] LEGACY target accepted: BAREMETAL_STEP=%YGHV_BAREMETAL_STEP% (YGHV_LEGACY_OPT_IN=1)
echo [YuanGuardHV] WARNING: the 206 entry vehicle is NOT built on this path;
echo [YuanGuardHV] WARNING: expect unresolved yghv_hv_* symbols at link time.
goto :u01_step_ok
:u01_step_ok
rem =====================================================================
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
rem ENG-04: gate stats go under bin\ (build output), never the source tree.
set "YGHV_CHECK_STATS=%BIN_DIR%\check_stats.txt"
rem 2026-12-26 M6 speedup: prefer pwsh (PowerShell 7) for the check suite runner.
rem run_source_checks.ps1 uses ForEach-Object -Parallel (16 threads) when PS >= 7,
rem cutting the gate stage from ~309s to ~104s. pwsh is optional: when it is not
rem installed the runner falls back to its own serial loop under Windows
rem PowerShell 5.1 with identical output order, failure collection and PASS
rem counting (verified both paths: 264 passes / 203 selftests, ALL PASS).
set "PS_RUNNER=powershell"
where pwsh >nul 2>nul && set "PS_RUNNER=pwsh"
%PS_RUNNER% -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tests\run_source_checks.ps1"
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

rem --- M3 fault-injection variant plumbing (default empty) ---
rem YGHV_FAULT_INJECT* are opt-in build switches for the controlled
rem failure-injection scenarios. They take effect ONLY when the
rem YGHV_FAULT_INJECT_VARIANT=1 gate is set; with the gate absent or
rem different, YGHV_FI_DEFS stays empty and the default image is unchanged.
rem F3 hardening: when the gate IS set, the scenario must be explicit (1..4)
rem and the FI-1 build dependency (BAREMETAL_STEP=206 + 206B_COEXIST=1) must
rem hold; otherwise fail before compiling instead of silently producing a
rem normal image. FI-DEFS must reach BOTH compilers: clang-cl through CFLAGS
rem and cl.exe (yghv_hv.cpp) through YGHV_HV_DEFS below.
set "YGHV_FI_DEFS="
if not "%YGHV_FAULT_INJECT_VARIANT%"=="1" goto :fi_defs_done
rem --- F3 gate: explicit scenario 1..4 only (empty/0/other = hard error). ---
if "%YGHV_FAULT_INJECT%"=="1" goto :fi_val_ok
if "%YGHV_FAULT_INJECT%"=="2" goto :fi_val_ok
if "%YGHV_FAULT_INJECT%"=="3" goto :fi_val_ok
if "%YGHV_FAULT_INJECT%"=="4" goto :fi_val_ok
echo [ERROR] YGHV_FAULT_INJECT_VARIANT=1 requires YGHV_FAULT_INJECT to be 1, 2, 3 or 4 (got "%YGHV_FAULT_INJECT%"); refusing silent non-injected build
exit /b 1
:fi_val_ok
if not "%YGHV_BAREMETAL_STEP%"=="206" (
    echo [ERROR] YGHV_FAULT_INJECT_VARIANT=1 requires YGHV_BAREMETAL_STEP=206 [got "%YGHV_BAREMETAL_STEP%"]; FI hooks would be compiled out
    exit /b 1
)
if not "%YGHV_206B_COEXIST%"=="1" (
    echo [ERROR] YGHV_FAULT_INJECT_VARIANT=1 requires YGHV_206B_COEXIST=1 [got "%YGHV_206B_COEXIST%"]; FI-1 hook is only built in coexist
    exit /b 1
)
if "%YGHV_FAULT_INJECT_CORE%"=="" set "YGHV_FAULT_INJECT_CORE=1"
set "YGHV_FI_DEFS=/DYGHV_FAULT_INJECT=%YGHV_FAULT_INJECT% /DYGHV_FAULT_INJECT_CORE=%YGHV_FAULT_INJECT_CORE%"
:fi_defs_done
if not "%YGHV_FI_DEFS%"=="" if "%YGHV_NO_DEVICE%"=="1" (
    echo [ERROR] YGHV_FAULT_INJECT variant cannot be combined with YGHV_NO_DEVICE=1
    exit /b 1
)
if not "%YGHV_FI_DEFS%"=="" set "CFLAGS=%CFLAGS% %YGHV_FI_DEFS%"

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
set "HV_MODULES=main common/yghv_trace arch/yghv_core arch/npt_core vmexit/vmexit vmexit/vmmcall multi_core protect protect_hook protect_config protect_diag control/control_device control/control_protect control/control_mem loader/loader_stealth features/yghv_port mem/mem_pte mem/mem_pa mem/mem_engine mem/mem_scan mem/mem_bench mem/mem_share features/yghv_sync features/yghv_sections mem/mem_selfmap mem/mem_coop mem/mem_island mem/mem_view selftest mem/mem_watch mem/mem_time mem/mem_cache mem/mem_bp mem/mem_frame features/yghv_fail features/yghv_guard features/yghv_crypto features/yghv_auth features/yghv_channel features/yghv_unload_trace features/yghv_sentry features/yghv_offsets features/yghv_sig features/yghv_pmem features/yghv_tlb features/yghv_proc features/yghv_inject features/yghv_pt features/yghv_obguard features/yghv_win features/yghv_safe features/yghv_pe features/yghv_map features/yghv_cid features/yghv_vprobe features/yghv_integrity features/yghv_etw features/yghv_etw_service features/yghv_etw_adapter features/yghv_hide features/yghv_hide_service features/yghv_regchan features/yghv_hide_adapter features/yghv_apc_adapter features/yghv_apc features/yghv_apc_service features/yghv_xpage features/yghv_win_adapter features/yghv_proc_adapter features/yghv_inject_adapter features/yghv_pt_adapter"
rem 2026-12-26 M6 buildfix: ONE-SHOT FULL REBUILD. build.bat full (or
rem YGHV_FULL=1) deletes every obj in bin\ first, so nothing can be served
rem from cache this run.
set "YGHV_DO_FULL="
if /i "%~1"=="full" set "YGHV_DO_FULL=1"
if "%YGHV_FULL%"=="1" set "YGHV_DO_FULL=1"
if "%YGHV_DO_FULL%"=="1" (
    echo   full rebuild: deleting bin\*.obj
    if exist "%BIN_DIR%\*.obj" del /q "%BIN_DIR%\*.obj"
)

rem 2026-12-26 M6 buildfix: obj freshness prescan (tools\obj_freshness.ps1).
rem ONE DateTime-value pass decides which objs are stale and deletes them, so
rem :compile below needs only its existence fast path. This is what makes
rem header-only edits rebuild (defect 1: the old loop compared its .c only)
rem and what removes the localized time-STRING comparison (defect 2: string
rem order is not chronological order - measured false verdicts at 00:10 vs
rem 11:50 on one day and 5/12 vs 26/12 across dates).
%PS_RUNNER% -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tools\obj_freshness.ps1"
if errorlevel 1 (
    echo [ERROR] obj freshness prescan failed
    goto :error
)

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
if not "%YGHV_FI_DEFS%"=="" set "YGHV_HV_DEFS=%YGHV_HV_DEFS% %YGHV_FI_DEFS%"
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

rem ENG-05: Build SUCCESS is printed only after sign + verify + manifest succeed.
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
rem 2026-12-26 M6 speedup P3: run docs_check and verify_artifact in parallel.
rem Both read the same signed artifact and are independent of each other;
rem running them concurrently cuts the tail from ~5s to ~max(2s,2s).
rem Each writes its own exit code file so a failure is still attributed to the
rem right gate - parallelism must not blur WHICH check failed.
echo [YuanGuardHV] Re-checking docs against the artifact just built...
echo [YuanGuardHV] Verifying artifact identity...
rem 2026-12-26 M6 speedup P3 (REVERTED to sequential tail, measured):
rem The parallel form (start /b, call :label helper, generated helper scripts)
rem failed across SIX distinct cmd.exe mechanisms: %ERRORLEVEL% not expanding in
rem a child, inline -Command quoting writing an empty path, echo-generated
rem scripts breaking on braces, LF-only line endings breaking label parsing,
rem call :label quoting stripping/adding quotes, and 'cannot find the batch
rem label'. Each fix surfaced the next failure - the classic sign that the
rem mechanism, not the code, is wrong.
rem The saving was ~2s (docs_check cache hit 1.87s + verify_artifact 2.01s run
rem concurrently vs sequentially) - far less than the risk of a build gate that
rem attributes failure to the wrong check. Sequential it is: same output, same
rem exit code attribution, one mechanism, no cleverness.
powershell -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tests\docs_check.ps1"
if errorlevel 1 (
    echo [ERROR] Docs disagree with the artifact just built
    exit /b 1
)

rem ENG-05/DEF-08: artifact identity manifest + signature check for the built image.
echo [YuanGuardHV] Verifying artifact identity...
powershell -NoProfile -ExecutionPolicy Bypass -File "%PROJECT_DIR%tools\verify_artifact.ps1"
if errorlevel 1 (
    echo [ERROR] artifact identity / signature failed
    goto :error
)

echo [YuanGuardHV] Build SUCCESS: %BIN_DIR%\yuanguard_hv.sys
exit /b 0

:compile
rem 2026-12-26 M6 speedup P2: incremental compile. M6 buildfix: defects 1+2.
rem Freshness is decided ONCE, before the loop, by tools\obj_freshness.ps1: it
rem deletes every obj that is missing, older than its own .c, or older than any
rem header under hv\. Existence is therefore the whole check here - a stale obj
rem does not exist anymore. What was deleted: a LOCALIZED time-STRING comparison
rem of obj vs .c only. It missed every header-only change (defect 1), and string
rem order is not chronological order (defect 2) - measured false verdicts at
rem 00:10 vs 11:50 on one day and at 5/12 vs 26/12 across dates, readings true
rem of the string and false of the conclusion. Evidence: the M6 buildfix
rem report (work m6-briefs m6-buildfix-report.md), tests T1-T4.
if exist "%BIN_DIR%\%~n1.obj" (
    echo   %1.c ^(cached^)
    exit /b 0
)
echo   %1.c
"%CLANG_CL%" %CFLAGS% %INCLUDES% /c /Fo"%BIN_DIR%\%~n1.obj" "%HV_DIR%\%1.c"
if errorlevel 1 exit /b 1
exit /b 0

:error
echo [ERROR] Build FAILED
exit /b 1
