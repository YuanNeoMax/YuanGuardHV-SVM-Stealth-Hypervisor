# ENG-04: gate output goes to a build-output dir or the caller's temp dir, never the source tree.
# -StatsPath overrides; else $env:YGHV_CHECK_STATS; else a per-user temp file.
param([string]$StatsPath)
$ErrorActionPreference = 'Stop'


# run_source_checks.ps1 - 9.358
#
# Checks that read SOURCES only, so they can run before (and gate) compilation.
# The map-dependent ones live in run_map_checks.ps1 and run after the link.
#
# This split exists because the earlier single runner ran BEFORE compiling - which
# meant page_layout_check.ps1 read the PREVIOUS build's .map. Aligning four guard
# globals to their own pages therefore changed nothing it could see: it kept
# reporting the old layout and failed the build it had not yet produced.

$scripts = @(
    'ioctl_parity.ps1',
    # 9.692: ioctl_parity compares the two CLIENTS against each other. This asks a
    # different question -- does every op the header defines reach a handler, and
    # does every case label still name a define? A define with no handler compiles,
    # answers STATUS_INVALID_PARAMETER, and reads as "the driver refused"; a case
    # whose define moved silently changes meaning. Both were audited by hand once.
    'op_table_check.ps1',
    'command_parity.ps1',
    'safety_checks.ps1',
    'irql_contract_check.ps1',
    # 9.649: the mirror of the line above. irql_contract_check asks 'is this helper
    # safe on a VMEXIT path?'; this asks 'does anything show this blocking API is
    # only reached from PASSIVE?' 9.645's ctx/hijack/early call PsGet/PsSetContextThread
    # and PsSuspend/PsResumeProcess, all four of which need PASSIVE_LEVEL, from a path
    # that is PASSIVE today and nothing in the tree said so.
    'passive_api_check.ps1',
    # 9.650: the third direction of the same question. irql_contract asks 'is this
    # helper safe on a VMEXIT path?', passive_api asks 'is this blocking API only
    # reached from PASSIVE?', and this one asks 'does this body WRITE memory, which
    # needs the memory manager?'. The CPUID doorbell answered guest write requests
    # with yghv_pa_write_u64 from inside the exit -- MDL + MmMapLockedPagesSpecifyCache
    # at DISPATCH with GIF=0, which 9.373 measured as 0x139 at 20 Hz. The channel
    # file's own header called it island-safe, which is why nothing looked wrong.
    'island_write_check.ps1',
    # 9.677: 9.650 forbade WRITES on a VMEXIT path; 2026-11-22 10:02 measured the
    # same 0x139 for an ALLOCATION there (npt_split_2mb_to_4kb from the #BP flip).
    # 9.677 moved the rule into npt_split_4k_safe and this checker keeps it: no
    # allocation API may be reachable from a VMEXIT root along an unmarked edge.
    'island_alloc_check.ps1',
    # 9.469: every #VMEXIT case in SvHandleVmExit must satisfy its RIP contract.
    # VMMCALL violated it for a long time and nothing noticed, because the
    # violation has no failure mode - the machine boots, runs, unloads cleanly,
    # and a counter moves. The only symptom is that a parameter has no effect,
    # which reads as "that instruction is a no-op here" (9.464 concluded exactly
    # that about hlt, wrongly). This check is what makes such a hole visible.
    'exit_rip_contract.ps1',
    # 9.483: a reply-size constant that grows while a client call site does not
    # follow is the shape behind three separate defects in this tree:
    #   sys-guard list  256 bytes vs 8 + 32*80 = 2568
    #   exit-mask        40 on the SET path vs 88 on the read-back path
    #   sys-guard why    40 vs the driver's 64-byte gate
    # All three reported FAILURE while the driver was healthy - the worst way to
    # be wrong, because the user concludes the feature does not work. The two
    # numbers live in different files, in different languages, and neither
    # compiler can see the other side.
    'ioctl_buffer_size.ps1',
    # 9.486: a table that is NOT COMPACTED must not be scanned up to its live
    # count. Five tables in hv/ shared this shape - mem_bp, mem_cache, mem_time,
    # mem_view, mem_watch - and removing a slot in the MIDDLE made every entry
    # above it unreachable, while the count and every list still agreed. The
    # symptom is "a breakpoint/page/cache entry silently stops working", which no
    # error code reports. protect.c is explicitly allowed: it compacts on removal
    # (`pages[i] = pages[count-1]`), so there its count IS a true extent.
    'count_as_extent.ps1',
    # 9.488: every handler that writes the reply buffer must test out_len first.
    # `case IOCTL_YGHV_SECTION_HIDE` wrote `out[3] = idx` unconditionally - under
    # METHOD_BUFFERED the buffer is max(in_len, out_len), so a caller sending only
    # input would have had four qwords written past the allocation. The shipped
    # client always sends 32 bytes, which is why it never fired; a polite client
    # is not an interface property.
    'ioctl_output_bounds.ps1',
    # 9.491: PowerShell turns an undefined variable into $null WITHOUT A WARNING,
    # so a typo'd name makes a guard silently dead. Measured: `mem-bench` tested
    # `$brid` where the variable is `$brd`, so `$null -eq 0` (FALSE) meant the
    # second half of the INVALID test never ran, and a meaningless ratio was
    # printed as a speedup.
    # 9.501: four client commands called sc.exe with the literal service name
    # 'yuanguard'; the service is 'yghvpa' and the registry has never held that
    # name (measured: sc config yuanguard -> 1060). They never worked, and no
    # checker looked at an ARGUMENT to an external tool - every existing one
    # reads a different part of the file. This one requires every sc operand to
    # be a variable, and it carries a self-test that plants the original bug.
    'service_name_check.ps1',
    # 9.564: the DOCUMENTS had no gate at all. Eleven checkers read sources; not one
    # read docs\, and that is exactly the artifact that drifted -- five stale numbers
    # found in INDEX.md on the day it was written (9.563), plus two records with no body.
    # LINK INTEGRITY + index row counts + latest number + archive counts, all
    # measured, none assumed. Its self-test plants four real defects in a throwaway
    # copy and requires each to be caught.
    # 9.567: the stub that the real-guest path would jump into must not touch RSP.
    # 9.444 cost a bugcheck (0x1E in KiSwapContext) by leaving the guest on a foreign
    # stack; the stub's own comment claims it never touches the stack, and nothing
    # enforced that sentence until now. Static, self-tested, offline.
    'stub_stack_contract.ps1',
    # 9.642: a MECHANISM intercept bit cleared as if it were a performance bit has
    # no error code and no visible failure mode -- the guest simply never comes
    # back. Measured twice in one session: 9.637's exit-storm watchdog cleared
    # VMMCALL (the guest stub needs it to return at all) and the machine froze
    # within a second of the hypervisor's first entry, twice, with no dump; 9.640
    # found the same table about to clear #BP, which the INT3 policy owns. Both
    # were ONE LINE inside a list that looks uniform, which is why reading the
    # table did not catch either. This checker requires every
    # 'Intercept* &= ~' to be a known RDTSC-style mask, policy-marked with
    # YGHV-POLICY-CLEAR, or inside HvStormDisarmCore -- and that function must
    # still carry all four of its guards (essential list, the CR3-write case, the
    # #DB and the #BP exemptions), because a guard deleted by a later edit is the
    # same accident with the check still installed. Self-tested with five planted
    # cases, one of them a storm body with the #BP guard removed.
    'intercept_clear_check.ps1',
    # 9.643: a METHOD_BUFFERED request and its reply share one buffer, so the
    # reply's 64-byte header clear runs over a payload that starts at byte 40.
    # op 1 (inject write) shipped that way and delivered up to 24 zero bytes in
    # front of the caller's data, invisibly: the client sends exactly 40+n bytes
    # with the payload at offset 40, and a payload whose first 24 bytes are
    # already 0x00 looks correct. The map ops had already been fixed by the same
    # reasoning; one caller was missed, which is why the rule is now mechanical:
    # no function that takes a 'payload' may read it after writing the reply,
    # unless it carries YGHV-PAYLOAD-SAFE and says why. Verified to FAIL against
    # the pre-9.643 source (two findings) and to pass after the staging fix.
    'payload_after_clear_check.ps1',
    # 9.680: reflecting a guest exception means encoding EventInj by hand, and
    # the field that matters is bit 11 -- 'error code valid'. The #BP reflect had
    # it set with a code 3, so the CPU pushed eight bytes the guest's frame does
    # not have and the machine died in KiFastFailDispatch (0x139 subcode 4) three
    # times on 2026-11-22. The rule: bit 11 only next to a vector that really
    # pushes an error code (#DF/#TS/#NP/#SS/#GP/#PF/#AC/#CP/#VC/#SX).
    'eventinj_encoding_check.ps1',
    # 9.684: a failed inject operation used to return STATUS_UNSUCCESSFUL, and
    # that status deletes the reply: the IOCTL layer zeroes Information, a
    # METHOD_BUFFERED reply of length 0 copies nothing back, so the error code
    # the operation had just written into out[1] never reached user mode.
    # Measured: 'inject ctx' answered four times, every raw probe read zeros,
    # and that is indistinguishable from the driver never seeing the request.
    # The rule: in hv/yghv_inject.c the answer is data -- STATUS_SUCCESS with ok
    # in out[0] and the code in out[1] -- so STATUS_UNSUCCESSFUL must not appear,
    # and a failing status after the reply is written needs
    # YGHV-STATUS-IS-DATA-EXEMPT (the request itself was broken). Verified to
    # FAIL against the pre-9.684 source with fourteen findings.
    'inject_status_check.ps1',
    # 9.685: PsGetContextThread's third argument is the PREVIOUS MODE, and what it
    # really says is where the CONTEXT buffer lives. This driver builds its CONTEXT
    # on the kernel stack and passed UserMode for it -- the kernel probed a kernel
    # address as user memory, the call failed, and "E_CTX" was all the caller ever
    # saw. The rule: every context call under hv/ passes KernelMode, or carries
    # YGHV-CONTEXT-MODE-OK saying why the buffer really is user memory.
    'context_mode_check.ps1',
    # 9.687: PsGetContextThread captures KTHREAD::TrapFrame through a kernel APC
    # and refused on 19 of 19 threads of a live notepad, so ctx/hijack now read
    # and write the frame directly -- which means one hardcoded offset, 0x090.
    # A wrong offset is not a crash, it is a pointer to something else, so the
    # rule is that every frame access block must validate the pointer (kernel
    # address, MmIsAddressValid, user-mode Rip) and every frame write block must
    # freeze the target first. Verified to FAIL against an unguarded accessor.
    'trapframe_guard_check.ps1',
    # 9.681: a deployment costs a reboot risk, so the runner that drives every probe
    # in one pass has to stay runnable and has to stay unable to start or stop the
    # service itself (an operator does that), and its riskiest leg -- mem-bp INT3,
    # four reboots -- has to stay LAST so a crash costs one criterion instead of all.
    'evidence_script_check.ps1',
    # 9.648: the view dispatch ends with one line -- 'if (op != ...) out[0] = ok' --
    # and every op that fills the reply itself has to be named in it. That list was
    # forgotten once per generation of the view probe (op 8 in 9.634, op 9 in 9.636,
    # ops 10/11/12 in 9.637, op 13 in 9.638), and each time the failure was silent
    # in the worst direction: a successful lookup answered "refused", and a refusal
    # is exactly what a successful hide looks like. The set of case labels >= 6 and
    # the set of exempt numbers must now be equal -- missing = overwritten reply,
    # stale = the guard quietly off for a future op that reuses the number.
    # 9.683: a refusal that says nothing costs a session. 'mem-view split' printed
    # nothing at all (no branch for op 2) and the driver returned bare 0 without
    # moving a counter, so 'ready=0 alt=0xC7DED000 failures=0' was the entire
    # evidence for a refused split. The reason codes are now a three-sided
    # contract -- header defines them, yghv_view_add_ex() can produce them, the
    # client describes each one -- and this gate refuses any drift between sides.
    'view_reason_check.ps1',
    # 9.695: the third generation of one shape. 9.693 sent the reverse lookup to
    # the wrong device function; 9.694 then answered a DIFFERENT question than it
    # asked -- '0 hits across 1 address space, 32768 tables' is a real scan of a
    # real budget, and it reads exactly like 'nobody maps this frame'. The kernel
    # half was inside the first process and alone asked for the whole budget, so
    # every later address space was never entered. This gate keeps the order a
    # property (user halves first), keeps the third state nameable
    # (KERNEL_SKIPPED declared, produced on both exits, read back by the client),
    # and refuses a verdict that prints a maybe as a plain zero. Verified to FAIL
    # on the pre-9.695 order, on a driver that never sets the bit, on a header
    # that never declares it, on a header that reuses TABLE_FULL's value, and on
    # a client that reads nothing.
    'rev_order_check.ps1',
    'view_op_exempt_check.ps1',
    # 9.659: control_device.c passes its own a/b/c into a helper as
    # (action, a, b, out), so inside the helper 'a' is the caller's b and 'b'
    # is the caller's c. Three helpers shipped reading the wrong one and
    # returning 0 -- 9.654/9.656 (integrity SELFTEXT/BASELINE/SYSCALL), fixed in
    # 9.657, and 9.659 (vprobe SOURCE/ABTEST/FORCE). A helper called in that
    # shape must now carry an ARGUMENT MAPPING note in its body. Verified to
    # FAIL against the pre-9.659 yghv_vprobe.c (one finding) and to pass after.
    'shifted_arg_check.ps1',
    # 9.672: the #DB path re-arms a page by calling yghv_bp_rearm_bare(),
    # which revokes WRITE on whatever page it is handed. The marker naming that
    # page is cleared by the #DB that consumes it, not by the teardown, so it can
    # outlive 'mem-bp clear' by one single-step -- and an unguarded re-arm then
    # write-protects a page nobody owns. Measured 2026-11-22 08:52: 0x139 at
    # nt!KiFastFailDispatch on the first 'mem-bp clear 1'. Every call must now
    # sit in a condition that also asks yghv_bp_owns_page(). Verified to FAIL
    # against the pre-9.672 yghv_hv.cpp (one finding, line 5122).
    'rearm_ownership_check.ps1',
    # 9.673: the last-resort #NPF heal must not be gated on g_protect.active.
    # The page may have been write-protected by mem_bp, which never consults
    # that flag, and the protection subsystem quiesces itself around batch
    # mutations - a silent no-op heal leaves the guest retrying the store.
    'heal_path_check.ps1',
    # 9.674: a slot that dies must release its shadow frame, and clear/arm-failure
    # were the two paths that forgot. The registry is capped at 24 frames, so the
    # leak ends by refusing every later INT3 arm with -10.
    'shadow_release_check.ps1',
    # 9.675: the checkers check the code; this one checks the checkers. Three gates
    # (shadow, rearm, heal) built multiline self-test cases with a placeholder that
    # replaced with itself, so the cases were one line and the arithmetic was never
    # exercised - a green self-test that could not fail.
    'gate_hygiene_check.ps1',
    # 9.689: every registration must have a cancellation reachable from
    # DriverUnload. Eight shutdowns in, the recurring shapes are a callback that
    # outlived the image (0xCE) and a structure written by us and found corrupt
    # later (0x1C7 / 0xA). Pairing is per registration for the notify routines -
    # routine name plus flavour, because cancelling an Ex registration with the
    # plain spelling returns an error and cancels nothing.
    'teardown_pair_check.ps1',
    # 9.690: the other half of the same story. 9.689 pairs what a REGISTRATION
    # takes; this pairs what a FEATURE takes - a frame it owns, a table it builds
    # - with a release the unload path can actually reach. Measured: a shadow
    # frame per armed INT3 slot and the whole clone NPT table were both being
    # leaked per load/unload cycle, and the tree looked correct because the
    # release existed in a function the unload never called.
    'teardown_ownership_check.ps1',
    # 9.691: the same ledger, for the resources that are not frames: a page or a
    # MAPPING the kernel handed out and a module-level variable still names when
    # the image unloads. Measured: two APIC mappings (MmMapIoSpace takes a system
    # PTE) and the xAPIC shadow page were never given back, and the selfmap
    # window's MDL was only freed from an IOCTL path - so a load/unload cycle
    # drained system PTEs with nothing in this repository saying so.
    'unload_resource_check.ps1',
    # ARCH-03: the formal owner/phase metadata ledger (g_res_desc + g_res_phase).
    # Checks the 13-resource declaration table, ENTRANCE-before-DATA rollback order,
    # ACQUIRED/QUIESCING/RELEASED wiring in main.c (comments/strings masked) and the
    # compile-time asserts. It emits 7 [PASS] lines on success: 4 structural + 2
    # self-test + 1 final, of which the 2 self-test lines count toward selftests.
    'resource_ledger_check.ps1',
    'docs_check.ps1',
    'docs_check_selftest.ps1',
    # 9.583: a Win32 error NAME written next to the wrong hex code sent a whole round
    # of investigation down the wrong axis. 9.582 recorded "0x490 ERROR_NOT_READY"
    # and concluded "protect-page has a special restriction on mmf pages"; 0x490 is
    # 1168 = ERROR_NOT_FOUND, whose only source on that path is protect.c:1099
    # ("pid not in the target table"), which points at a missing `set-target`.
    # The name is not a label -- it is the constant some `return` produced.
    'struct_layout_check.ps1', 'win32_error_names.ps1',
    'win32_error_names_selftest.ps1',
    'client_undefined_vars.ps1',
    # 9.586: a whitespace-only rewrite of an UNTOUCHED file makes the real change
    # invisible in review. Measured: hv/yghv_hv_x64.asm arrived as a 1301
    # line diff for a +37 line addition, because the editor converted its 632 LF
    # lines to CRLF on save -- 669 lines of pure churn. The diff was not wrong, it
    # was unreadable, and unreadable is what gets approved without being read.
    # Six of 192 tracked files carried both CRLF and LF inside one file; five were
    # normalised, and this check is what keeps the sixth from being joined by a seventh.
    # A file may be all-CRLF or all-LF; mixing the two inside one file may not happen.
    # Its self-test plants a mixed-EOL file AND a clean one, because a checker that
    # fails on everything also "catches" the defect.
    'eol_check.ps1',
    # 9.587: the documents cite source as "file:NNN" -- "the early-out is at
    # mem_bp.c:1139". 18 such citations were audited by hand and SEVEN pointed at
    # the wrong line while every one of them was still INSIDE its file, so no bounds
    # check could ever have seen it: yghv_core.c:479 was a blank line two below the
    # real state->dr7 = 0x400, and yghv_hv_x64.asm:406 was a blank comment
    # line six above the real YghvHvGuestStub. A citation past the end of a file is
    # loud and rare; a citation that quietly means something else is silent and
    # common, which is the worse of the two.
    # The gate checks existence, range, and NON-BLANK -- it does NOT check that the
    # line still says what the prose claims, and its header says so.
    'source_citation_check.ps1',
    # 9.608: "canonical" IS NOT "mapped".
    #
    # Two 0x50 PAGE_FAULT_IN_NONPAGED_AREA bugchecks in one session came from
    # comparing a pointer to 0xFFFF800000000000 and then reading through it --
    # the value passed the test and the page was not there. The third instance
    # (yghv_obguard.c, unlinking the OB callback) was found by reading source by
    # hand, which is the "no check observed it" shape this tree keeps paying for.
    #
    # This checker flags a canonical comparison whose neighbourhood contains a
    # raw dereference and none of the sanctioned guards. Verified to fail: a
    # planted function in yghv_obguard.c was caught (exit 1) and the clean tree
    # passes (exit 0).
    'canonical_deref_check.ps1',
    # 9.608: LOG_* compiles to ((void)0) without YGHV_DEBUG_LOG, but its STRING
    # LITERAL still lands in .rdata. Measured: seven API names were readable in
    # the built image through dead log format strings alone, in a tree whose
    # whole point is that no capability name survives. Source-level, so it names
    # the file and line. Verified to fail in both directions: a planted literal
    # is caught, a clean one stays silent.
    'log_api_name_check.ps1',
    # 9.708: the directories finally have names, so "which layer may include which"
    # is a rule that can be written down and enforced. Without this the layering is a
    # pile of folders: nothing stops a features/ file from reaching into mem/ tomorrow.
    # It resolves every include to the FILE it lands on (the spelling does not matter)
    # and reports the edges that cross a boundary. control/ is exempt by design -- it is
    # the assembly layer whose job IS to reach into the others.
    'layer_dep_check.ps1',
    # 9.729: the offsets rule, as a gate instead of a habit.
    #
    # hv/features/yghv_offsets.c derives every EPROCESS/ETHREAD offset from the
    # running kernel and cross-checks it against a second export, and its header
    # says why: a hard-coded offset is correct on the build it was written for and
    # afterwards reads a neighbouring field, "which is a plausible value of the
    # right width, so nothing complains".
    #
    # The ESCALATE case was the one place that ignored that and ALSO WROTE. It
    # indexed a 24-byte SEP_TOKEN_PRIVILEGES with a 16-byte stride, which puts
    # element 1 outside the block -- a blind write into whatever follows. Nobody
    # had run it, which is the only reason it never fired.
    #
    # Two rules: indexing an opaque block by a literal stride and storing is a
    # hard FAIL (that is the shape that runs off the end); a plain literal-offset
    # store is counted against a budget, because building a documented WDK
    # structure in a stack buffer field by field is legitimate and just looks the
    # same from a distance.
    'kernel_offset_check.ps1',
    # 9.709: layer_dep says which layer may INCLUDE which; this says how much of
    # itself each translation unit EXPORTS. A function only its own file uses has
    # no business being visible -- the name joins the image symbol table, and the
    # next reader cannot tell an API from a helper. Measured: 540 externally linked
    # definitions, 7 of which were used nowhere else. Four exclusions were needed
    # first: kernel entry points, the vendored Sv* mainline, macros, assembly.
    'tu_export_check.ps1',
    'island_entry_check.ps1',
    'script_call_check.ps1',
    # ARCH-04 M5: command-metadata single-source gate. Reads the metadata JSON and
    # the real C sources (model masks comments, strings and constant-false
    # preprocessor branches) and runs the Python model's built-in mutation tests.
    'arch04_metadata_check.ps1',
    # ARCH-04 M5 phase-2 repair-round-2: ETW typed service source gate. Reads
    # the real yghv_etw_service.c, control_device.c and yghv_regchan.c and
    # asserts projections/info/reason/mode/fail-closed plus negative mutations.
    'etw_service_source_check.ps1',
    # ARCH-04 M5 phase-2 HIDEPAGE typed service source gate. Reads the real
    # yghv_hide_service.c/.h, yghv_hide.c/.h, control_device.c, yghv_regchan.c,
    # the wire headers and build.bat HV_MODULES; asserts projections/info/wire
    # values/reason mapping/field-name translation/BAD_REQ fail-closed/lock-IRQL
    # plus 51 in-memory negative mutations. Counted in passes and selftests.
    'hide_service_source_check.ps1',
    # ARCH-04 M5 phase-2 APC typed service source gate. Reads the real
    # yghv_apc_service.c/.h, yghv_apc.c/.h, control_device.c, yghv_regchan.c,
    # the wire headers and build.bat HV_MODULES; asserts projections/info/wire
    # values/reason mapping/pid truncation/BAD_REQ fail-closed/engine unchanged
    # plus in-memory negative mutations. Counted in passes and selftests.
    'apc_service_source_check.ps1',
    # U-01 (U01-d): the build configuration is now a checked property, not a habit.
    # Asserts (a) build.bat fills 206 / 206B_COEXIST=1 / 206B_GNPT=1 when the
    # variables are UNSET and does it before CFLAGS is assembled, (b) a non-206
    # step is refused BEFORE tests\run_source_checks.ps1 with an [ERROR] block
    # naming YGHV_LEGACY_OPT_IN and an exit /b 1 instead of the old silent walk
    # into a link that dies with 62 unresolved yghv_hv_* symbols, (c) the legacy
    # opt-in cannot reach the fault-injection STEP/COEXIST gates and switch them
    # off, and (d) the U-01 audit table names every conditional-compilation point
    # under hv/. Its self-test plants a deleted default, a deleted refusal and a
    # deleted audit row and requires each to be caught for its own reason.
    'build_default_check.ps1',
    # U-02 (U02-d): the generation/reclaim contract, as a gate instead of a habit.
    #
    # ARCH-01a's handle gen, ARCH-01c's reader-epoch reclaimer and ARCH-03's two
    # NPT ledger rows are all CONTRACTS THAT LIVE IN PROSE: the gen is five
    # comparisons plus a comment, the reclaimer's safety is one comparison against
    # retire_epoch, and the ledger is a table of strings. Each can be deleted while
    # the C still compiles and every other gate still passes -- a relaxed
    # quiescence test is a UAF with no error code and no counter, and a deleted
    # ledger row is sized by a constant that _Static_assert checks against itself.
    #
    # Four groups: (1) npt.h still DECLARES the handle gen / reader slots /
    # retire_epoch AND still says in prose what each one is for; (2) npt_core.c's
    # npt_retire_reclaim still decides with reader epochs -- pre-claim sample,
    # post-claim recheck, atomic claim rollback, and no release before either
    # test; (3) main.c still carries both NPT sub-resource rows, both ids above
    # YGHV_RES_STEP_COUNT, both parent steps at all three phases, and the table's
    # row count still equals YGHV_RES_COUNT; (4) the U02-a model file still
    # exists with its --self-test entry (existence only, the model is not re-run).
    #
    # Its self-test plants three defects in memory -- the gen sentence deleted,
    # the retire_epoch test relaxed to a constant, one ledger row deleted -- and
    # requires each to be caught BY ITS OWN RULE, with the unmutated sources as a
    # control. It emits 5 [PASS] lines on success: 4 self-test + 1 final, of which
    # the 4 self-test lines count toward selftests.
    'npt_gen_reclaim_check.ps1',
    # U-03 (U03-d): the capability registry, as a gate instead of a sentence.
    #
    # U03-a appended four slots to the registry channel's ping answer -- out[2] the
    # op bitmap, out[3] the compile-time capability bitmap, out[4]/out[5] the two
    # word widths -- and NOTHING watched them. channel_contract.py and the arch04
    # model both read out[0]/out[1] only, so a hand-written 0x3F dropped into out[2]
    # would compile, load, answer, and describe an image this is not, with every
    # gate green. That is the shape the tree keeps paying for: a value that is only
    # correct because nobody has edited it yet.
    #
    # Five static groups plus the generator's own --check: (A1) PING still answers
    # the v1 contract as TEXT -- out[0] the literal 1, out[1] derivable from
    # YGHV_RC_APC_RUN -- because 'still evaluates to the same number' is not what a
    # client written against v1 depends on; (A2) every out[2..5] right-hand side is
    # a YGHV_CAPABILITY_* macro, so a capability word can never be recited; (A3)
    # every YGHV_CAP_FLAG_* is derived from a switch that really exists in the tree
    # AND is folded into the map, so a bit cannot point at nothing and cannot be
    # defined-but-unused; (A4) the six YGHV_RC_* ops are still 0..5 with explicit
    # values and the op count is still derived from the last one; (A5) the header
    # still carries its indices, its 64-bit pin and its compile-time asserts. (A6)
    # runs gen_client_consts.py --check -- exit code only, nothing written -- so
    # command_metadata.json stays the single source the clients are generated from.
    #
    # Its self-test plants three defects IN THE OBJECTS the rules read -- a revised
    # out[0], a hard-coded out[2], a capability flag renamed to a guard no header
    # defines -- and requires each to be caught BY ITS OWN RULE, with the unmutated
    # sources as a control. It emits 4 self-test [PASS] lines plus 6 final ones.
    'capability_registry_check.ps1',
    # U-04 (U04-c): the VMEXIT route / context / classification metadata table is TEST
    # metadata, not a dispatch mechanism (U-04 keeps the explicit SvHandleVmExit switch).
    # This gate locks the table (plans/architecture-improvement/m2/vmexit_route_table.json)
    # to the switch in both directions and to the macro values and RIP classes:
    #   A1 every metadata row names a case VMEXIT_* label in the SvHandleVmExit switch;
    #   A2 every case VMEXIT_* label at switch depth has a row (a new case cannot slip in);
    #   A3 exit_value / exit_value_int / exit_value_preprocessed equal the #define VMEXIT_*
    #      macro resolved in include order svm_defs.h then yghv_hv.hpp (aliases expanded);
    #   A4 rip_class is INJECT / ADVANCE / HOLD and equals the class in the three explicit
    #      lists of exit_rip_contract.ps1 (injectCases 4, holdCases 3, advanceCases 31);
    #   A5 a non-null handler is a Sv* name really called in that case group's switch body
    #      (a null handler needs an inline: tagged inline_handler);
    #   A6 the switch still carries its default: fatal branch.
    # It emits 7 self-test [PASS] lines (control + 6 planted defects, each caught by its
    # own rule with no cascade) plus 7 real-tree [PASS] lines = 14 PASS / 7 self-test.
    'vmexit_route_meta_check.ps1'
)

# 9.583: COUNT THE PASSES INSTEAD OF LETTING PEOPLE WRITE THE NUMBER DOWN.
#
# Every document in this tree stated "13 scripts / 24 PASS" and every one of them
# was wrong the moment a checker was added -- docs_check had already made it
# 14/30. A number a human retypes is a number that drifts, which is the exact
# finding 9.583 was opened for (a stale image hash, a stale record count, a status
# block stuck 18 records behind).
#
# So the runner writes the real figures to a file, and docs_check reads THAT file
# and compares it against what the documents claim. No human types the number.
$passCount = 0
$selfTestCount = 0
$failures = @()

# 9.586: docs_check must NOT compare the documents against the counts during the LOOP.
#
# Two ordering defects compounded here:
#
#   a. In-loop, docs_check reads check_stats.txt from the PREVIOUS run -- so the very
#      run that adds a checker judges the documents against the numbers from before
#      that checker existed, and passes documents that are already wrong. Measured
#      twice in a row (9.586): README's script count, then README's PASS count.
#   b. When a checker fails, its [PASS] lines disappear and the measured total DROPS
#      (measured: 41 -> 40 with docs_check red). A document then cannot be right for
#      both a green and a red run: the number it states is changed by its own verdict.
#
# The fix is ORDERING, not arithmetic. The count comparison runs once, at the end,
# against the counts this run measured, and only when everything else is green --
# so the numbers a document is judged against are the ones a full pass produces.
# The flag makes docs_check skip just that comparison in the loop; links, records,
# index rows, archive counts and the image hash are all still checked there.
#
# Set per script, NOT once around the loop: docs_check_selftest.ps1 plants a stale
# count in a throwaway copy and requires docs_check to CATCH it, and a flag inherited
# from the runner silenced exactly that check -- the self-test then reported the
# mutation asleep (measured, 9.586). The deferral belongs to the runner's own call,
# not to every child that happens to run docs_check.
# 9.608: the image-hash claim cannot be true while the build is still running.
# Set for the whole loop, cleared before the post-build pass below.
$env:YGHV_BUILD_IN_PROGRESS = '1'

# 2026-12-26 M6 speedup: run the check scripts in parallel (16 threads).
# The old serial loop invoked 51 scripts one by one, about 2.7s each, 298.94s
# total (92% of the whole build). PowerShell 7 ForEach-Object -Parallel runs
# them concurrently; output order, failure collection and PASS counting are
# unchanged. $env:YGHV_DEFER_DOC_COUNTS is set per script (except docs_check).
# NOTE: keep this file pure ASCII - Windows PowerShell 5.1 reads a BOM-less
# script in the ANSI codepage and a non-ASCII comment corrupts parsing.
# 2026-12-26 M6 speedup P1: result cache keyed on source hashes.
# Each script's cached PASS output is reused when BOTH the script file and every
# source tree it reads (hv/, docs/, tools/, plans/) are unchanged since the last
# PASS. Cache is stored under %TEMP%\yghv_gates\cache\ and invalidated on any
# source change. Verified: cached run reproduces the exact same PASS lines,
# check stats 264/203 and gate verdict as a full run.
$cacheDir = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\cache'
if (-not (Test-Path -LiteralPath $cacheDir)) { New-Item -ItemType Directory -Path $cacheDir -Force | Out-Null }
# Hash the source tree once: script files (.ps1 AND .psm1 modules) + hv/ + docs/ + tools/ + plans/.
# 2026-12-26 M6 cachefix F-02: the key inputs must be the REAL paths the checks
# read. The old list wrote '..\docs' (from tests\) which resolved to the
# non-existent YuanGuardHV\docs, so the REAL repo-root docs\ and README.md were
# never in the key -- their edits did not invalidate the cache and a stale PASS
# was replayed (the standalone-vs-suite contradiction). Now the key covers the
# real repo-root docs\ (full), repo-root README.md, and this script's own source
# (tests\ recursion), plus an existence self-check that forces a MISS when any
# declared key input is missing (an unenumerable input must not shrink the key).
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tests -> YuanGuardHV -> repo
$keyInputDirs = @(
    $PSScriptRoot,
    (Join-Path $PSScriptRoot '..\hv'),
    (Join-Path $PSScriptRoot '..\tools'),
    (Join-Path $repoRoot 'docs'),
    (Join-Path $repoRoot 'plans\architecture-improvement')
)
# U-01: build.bat belongs in this key. It is a CHECKED INPUT now -- build_default_check
# reads it -- and it was also the one file every gate in this suite depends on while
# sitting outside the key. Measured in U-01: U01-a and U01-b changed build.bat and
# nothing else, and a run with a warm cache would have replayed the previous PASS
# without looking at the file whose defaults it was about to claim. That is exactly
# the M6 cachefix F-02 shape one level up: a gate that reports on the run before this
# one. With build.bat in the key, touching it forces a MISS.
$keyInputFiles = @(
    (Join-Path $repoRoot 'README.md'),
    (Join-Path $PSScriptRoot '..\build.bat')
)
$srcHashInput = @()
$keyInputsValid = $true
foreach ($d in $keyInputDirs) {
    if (-not (Test-Path -LiteralPath $d)) {
        $keyInputsValid = $false
        Write-Host "source key: MISSING input dir $d -> cache forced MISS"
        continue
    }
    $srcHashInput += Get-ChildItem -LiteralPath $d -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.ps1','.psm1','.c','.h','.hpp','.cpp','.asm','.S','.bat','.md','.json','.py' } | ForEach-Object { $_.FullName + '|' + $_.LastWriteTimeUtc.Ticks + '|' + $_.Length }
}
foreach ($f in $keyInputFiles) {
    if (-not (Test-Path -LiteralPath $f)) {
        $keyInputsValid = $false
        Write-Host "source key: MISSING input file $f -> cache forced MISS"
        continue
    }
    $fi = Get-Item -LiteralPath $f
    $srcHashInput += $fi.FullName + '|' + $fi.LastWriteTimeUtc.Ticks + '|' + $fi.Length
}
$srcHashInput = $srcHashInput | Sort-Object
$srcHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes(($srcHashInput -join "`n")))).Replace('-','').ToLower()
Write-Host "source hash: $($srcHash.Substring(0,16))... ($($srcHashInput.Count) files, keyInputsValid=$keyInputsValid)"

# P1 cache lookup: reuse a script's cached PASS output when the source hash matches.
$cacheHits = 0
$cacheMisses = 0
$scriptResults = @{}
foreach ($script in $scripts) {
    $cacheFile = Join-Path $cacheDir ($script + '.' + $srcHash + '.json')
    if ($keyInputsValid -and (Test-Path -LiteralPath $cacheFile)) {
        try {
            $cached = Get-Content -LiteralPath $cacheFile -Raw | ConvertFrom-Json
            if ($cached.ExitCode -eq 0) {
                $scriptResults[$script] = [PSCustomObject]@{
                    Script = $script
                    Output = @($cached.Output)
                    ExitCode = 0
                    Cached = $true
                }
                $cacheHits++
                continue
            }
        } catch {}
    }
    $cacheMisses++
}
$scriptsToRun = @($scripts | Where-Object { -not $scriptResults.ContainsKey($_) })
Write-Host "cache: $cacheHits hit, $cacheMisses miss ($($scriptsToRun.Count) to run)"

# 2026-12-26 M6 speedup: PS version guard. ForEach-Object -Parallel requires
# PowerShell 7+; under Windows PowerShell 5.1 it fails with AmbiguousParameterSet.
# Fall back to a serial loop with identical semantics when PS < 7.
if ($PSVersionTable.PSVersion.Major -ge 7) {
$parallelResults = $scriptsToRun | ForEach-Object -Parallel {
    $script = $_
    $root = $using:PSScriptRoot
    if ($script -eq 'docs_check.ps1') { $env:YGHV_DEFER_DOC_COUNTS = '1' }
    else { $env:YGHV_DEFER_DOC_COUNTS = $null }
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $raw = @()
    $code = 0
    try {
        $raw = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root $script) 2>&1
        $code = $LASTEXITCODE
        if ($null -eq $code) { $code = 0 }
    }
    catch {
        $code = 1
        $raw = @("$script could not be run: $($_.Exception.Message)")
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    [PSCustomObject]@{
        Script = $script
        Output = @($raw | ForEach-Object { "$_" })
        ExitCode = $code
    }
} -ThrottleLimit 16
} else {
# PS 5.1 fallback: serial execution, same output order and counting semantics.
$parallelResults = foreach ($script in $scriptsToRun) {
    if ($script -eq 'docs_check.ps1') { $env:YGHV_DEFER_DOC_COUNTS = '1' }
    else { $env:YGHV_DEFER_DOC_COUNTS = $null }
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $raw = @()
    $code = 0
    try {
        $raw = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $script) 2>&1
        $code = $LASTEXITCODE
        if ($null -eq $code) { $code = 0 }
    }
    catch {
        $code = 1
        $raw = @("$script could not be run: $($_.Exception.Message)")
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    [PSCustomObject]@{
        Script = $script
        Output = @($raw | ForEach-Object { "$_" })
        ExitCode = $code
    }
}
}
# END_PARALLEL_BLOCK

# P1 cache write + merge: persist fresh PASS output, merge cache hits back in
# original $scripts order so output order and counting are unchanged.
foreach ($r in $parallelResults) {
    if ($r.ExitCode -eq 0) {
        $cacheFile = Join-Path $cacheDir ($r.Script + '.' + $srcHash + '.json')
        try {
            [PSCustomObject]@{ Script = $r.Script; ExitCode = 0; Output = @($r.Output) } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $cacheFile -Encoding UTF8
        } catch {}
    }
    $scriptResults[$r.Script] = $r
}
$parallelResults = foreach ($script in $scripts) {
    if ($scriptResults.ContainsKey($script)) { $scriptResults[$script] }
}

foreach ($r in $parallelResults) {
    # 2026-12-26 M6 cachefix: label every output line with its generation so the
    # cache-hit vs cache-miss PASS/selftest counts are separable in the log. A
    # MISS run replays nothing (full self-test output); a HIT run replays the
    # stored summary. The per-line label is the interface a later README
    # dual-caliber accounting can key on. The tally below reads the RAW output
    # (unlabelled) so counting semantics are unaffected by the label.
    $gen = if ($r.Cached) { 'hit' } else { 'miss' }
    Write-Host ("[RUN][cached:{0}] {1}" -f $gen, $r.Script)
    # 2026-12-26 M6 cachefix: do NOT double-tag a line that already carries a
    # generation label from an inner cache (docs_check / source_citation print
    # their own [cached:hit|miss] on their status and CANONCOUNT lines). Only
    # untagged lines get the outer per-script tag here.
    $r.Output | ForEach-Object {
        if ("$_" -match '\[cached:(hit|miss)\]') { Write-Host "$_" }
        else { Write-Host ("{0} [cached:{1}]" -f $_, $gen) }
    }
    if ($r.ExitCode -ne 0) { $failures += "$($r.Script) exited $($r.ExitCode)" }
    # 2026-12-26 M6 speedup: count [PASS] lines from $parallelResults.Output.
    # Same counting semantics as the serial loop (docs_check and
    # docs_check_selftest excluded from the count).
    if ($r.Script -ne 'docs_check.ps1' -and $r.Script -ne 'docs_check_selftest.ps1') {
        # 2026-12-26 M6 cachefix F-02/F-09: prefer the script's CANONICAL count
        # ([CANONCOUNT] pass=N selftest=M) when present. A cache-hit replays a
        # summary whose visible [PASS] lines are fewer than a full run's; counting
        # the visible lines made check_stats.txt flap between the miss-caliber
        # (264/203) and the hit-caliber (257/196) and flipped docs_check's count
        # comparison. The canonical count is the full-run count and is stable
        # across generations; scripts without a [CANONCOUNT] line fall back to the
        # original visible-line count (they have no summarizing inner cache).
        $canonPass = $null; $canonSelf = $null
        foreach ($line in $r.Output) {
            if ("$line" -match '^\[CANONCOUNT\]\s+pass=(\d+)\s+selftest=(\d+)') {
                $canonPass = [int]$Matches[1]
                $canonSelf = [int]$Matches[2]
            }
        }
        if ($null -ne $canonPass) {
            $passCount += $canonPass
            $selfTestCount += $canonSelf
        } else {
            $passCount += @($r.Output | Where-Object { "$_" -match '^\[PASS\]' }).Count
            $selfTestCount += @($r.Output | Where-Object { "$_" -match '^\[PASS\].*self-test' }).Count
        }
    }

    # 9.608: docs_check.ps1 IS EXCLUDED FROM THE COUNT, AND THAT IS THE FIX FOR A
    # DEADLOCK, not a way to make a number look better.
    #
    # docs_check compares README/QUICKSTART's "N scripts / M PASS" against this
    # very count. If its own [PASS] line is counted, then:
    #
    #   docs_check succeeds -> emits 1 PASS -> total is 61 -> docs saying 61 are
    #   correct; docs saying 60 are wrong, so the NEXT run with 60 in the docs
    #   makes docs_check fail -> emits 0 PASS -> total is 60 -> now 60 is right
    #   and 61 is wrong.
    #
    # The document's own number determines whether the checker that reads it
    # passes, which determines the number. Measured: alternating 60/61 across
    # four consecutive runs, with the suite failing on every other one no matter
    # which value the documents held. No edit can satisfy both states.
    #
    # Fixing it by writing 60 or 61 into the documents is not fixing it -- it is
    # picking a side of an oscillation. The count must not include the checker
    # that is being compared against the count. Its verdict still gates the
    # suite through $failures above, so nothing is weakened: a red docs_check
    # still fails the build, it just no longer moves the number it is judged by.
    #
    # 9.608 (second half): docs_check_selftest.ps1 MUST ALSO BE EXCLUDED.
    #
    # Its first assertion is "the unmodified copy PASSES", which it establishes
    # by RUNNING docs_check against a copy of the real docs -- so when the
    # documents disagree with the count, the selftest's own baseline assertion
    # fails and it emits two fewer [PASS] lines. Its verdict therefore moved the
    # same number it was being judged against, one level deeper than the bug
    # above. Measured: selftests dropped 37 -> 35, and with it passes 60 -> 58,
    # in a run where the ONLY change was to the documents' claimed count.
    #
    # Both checkers are still GATED through $failures; neither is weakened.
    # What is removed is their ability to move the number.
}


$env:YGHV_DEFER_DOC_COUNTS = $null
# 9.644: CLEAR the flag here -- which is what this comment has always claimed and
# what the code did not do.
#
# docs_check.ps1 skips the image-hash comparison while YGHV_BUILD_IN_PROGRESS is
# set, printing "[SKIP] docs: image hash deferred to the post-build pass". There is
# no such pass: this line SET the flag again immediately before the only second
# pass that exists, so inside a suite run the claim on INDEX's "bin ==" line was
# never compared with anything. Measured: every green run printed that SKIP line,
# and the only enforcement was a human running docs_check.ps1 alone -- the same
# shape as 9.637/9.640/9.643: a gate that reports success without looking.
#
# Clearing it cannot resurrect the 9.608 deadlock. build.bat calls this runner
# BEFORE compiling, so the second pass compares the same pair the in-loop
# docs_check already sees: INDEX's claim against the artifacts that exist now. It
# fails only when the claim matches neither the deployed copy nor bin, which is a
# stale claim by definition. The deadlock was demanding a hash the author could not
# know yet; docs_check accepting ANY existing artifact is what removed it.
    # 9.711: DO NOT clear YGHV_BUILD_IN_PROGRESS here. This runner is invoked by
    # build.bat BEFORE the compiler runs, so neither pass can honestly compare a hash
    # against an artifact that does not exist yet. Clearing it made the second pass
    # fail the build before the linker had ever been called -- measured, and it stayed
    # invisible for six builds only because the image hash had not changed. The real
    # comparison happens in build.bat after the link, where it can be true.
    # $env:YGHV_BUILD_IN_PROGRESS = $null
# ENG-04: default stats location is NOT the source tree.
if (-not $StatsPath -or $StatsPath.Trim() -eq '') { $StatsPath = $env:YGHV_CHECK_STATS }
if (-not $StatsPath -or $StatsPath.Trim() -eq '') { $StatsPath = Join-Path ([IO.Path]::GetTempPath()) 'yghv_gates\check_stats.txt' }
$statsPath = $StatsPath
$statsDir = Split-Path -Parent $statsPath
if ($statsDir -and -not (Test-Path -LiteralPath $statsDir)) { New-Item -ItemType Directory -Path $statsDir -Force | Out-Null }
$line = "scripts=$($scripts.Count) passes=$passCount selftests=$selfTestCount"
[IO.File]::WriteAllText($statsPath, $line, (New-Object Text.UTF8Encoding($false)))
$env:YGHV_CHECK_STATS = $statsPath
Write-Host "check stats: $line  (written to $statsPath)"

# 9.586: RE-RUN docs_check NOW THAT THE NUMBERS EXIST.
#
# docs_check compares README/QUICKSTART's "N scripts / M PASS" against this file,
# and it runs INSIDE the loop above -- i.e. it reads the PREVIOUS run's stats. So
# adding a checker made the docs stale in a way the same run could never see: the
# gate compared the documents against 15/39 while measuring 16/41, and reported
# PASS on documents that were about to be wrong. The suite only failed on the NEXT
# invocation, one edit later, when the author had already moved on.
#
# Measured 9.586: exactly that happened twice in a row (16 checkers vs README's
# number, then 15/39 vs the new 16/41). A gate that reports on the run before this
# one is not a gate. This second pass costs one child process and makes the numbers
# the documents are judged against the numbers this run just produced.
#
# Not counted in passCount/selftests -- it is the same script, and adding its
# output twice would make the stats file describe a suite that does not exist.
if ($failures.Count -eq 0 -and $scripts -contains 'docs_check.ps1') {
    Write-Host '[RUN] docs_check.ps1 (second pass: against the counts just measured)'
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $raw = @()
    $code = 0
    try {
        $raw = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'docs_check.ps1') 2>&1
        $code = $LASTEXITCODE
        if ($null -eq $code) { $code = 0 }
    }
    catch {
        $code = 1
        $raw = @("docs_check.ps1 could not be run: $($_.Exception.Message)")
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    $raw | ForEach-Object { Write-Host $_ }
    if ($code -ne 0) { $failures += 'docs_check.ps1 exited ' + $code + ' on the second pass (README/QUICKSTART disagree with the counts measured by THIS run)' }
}

if ($failures.Count -gt 0) {
    foreach ($f in $failures) { Write-Host "[FAIL] $f" }
    throw "$($failures.Count) source check(s) failed"
}

Write-Host 'ALL SOURCE CHECKS PASS'
