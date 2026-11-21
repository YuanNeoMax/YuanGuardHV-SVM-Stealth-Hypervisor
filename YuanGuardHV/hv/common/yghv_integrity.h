/*
 * yghv_integrity.h -- 9.653: does anything own a table it should not own?
 *
 * WHAT THIS ASKS
 * --------------
 * Every "protect against being changed" claim in this tree is about OUR
 * structures (NPT tables, breakpoint slots, view pages). None of them asks the
 * other direction: are the kernel tables we RELY ON still pointing where the
 * kernel put them?
 *
 * Three tables decide whether every syscall, every page fault and every IRP
 * reaches the code the kernel intended:
 *
 *   the IDT            (what a #PF, a #DB and every other vector runs)
 *   a driver's MajorFunction table (where an IRP is dispatched)
 *   our own .text      (the code that does all of the above)
 *
 * A hook does not have to be clever to be invisible: it only has to be in a
 * place nobody reads. This module reads all three and answers with COUNTS OF
 * THINGS THAT ARE NOT IN A LOADED IMAGE -- the one property a trampoline in
 * pool memory cannot fake, because it is not a module and has no PE header.
 *
 * WHAT IT DELIBERATELY DOES NOT CLAIM
 * -----------------------------------
 *  - "in an image" is not "unmodified". A hook that patches bytes INSIDE
 *    ntoskrnl is in an image and passes the IDT/MajorFunction test. That is
 *    what the .text page hashes are for: 9.653 covered OUR pages, 9.654 added
 *    the same measurement for the kernel's own executable sections (roadmap
 *    133), selected by the `b` argument of SELFTEXT/BASELINE/STATUS.
 *  - SSDT (roadmap 121/122), KiFastCallEntry/KiSystemCall64 (126/127) and
 *    Zw/Nt pointer tables are NOT here: on this build ntoskrnl exports none of
 *    those symbols (measured from the on-disk export table in 9.653's record),
 *    so locating them needs signature work, not a table read.
 *  - Coverage of MajorFunction is OUR driver object. Enumerating other drivers
 *    means walking \Driver or the object directory, which is a different
 *    capability with different failure modes.
 *
 * IRQL
 * ----
 * PASSIVE only, all of it. RtlPcToFileHeader walks the loader list, the IDT
 * read is a plain memory read and the self-hash touches several hundred KB;
 * none of that belongs in an exit path. The dispatch refuses above PASSIVE
 * rather than returning a plausible zero.
 */
#ifndef YGHV_INTEGRITY_H
#define YGHV_INTEGRITY_H

#include <ntddk.h>
#include <stdint.h>

/* Rides on IOCTL_YGHV_VIEW op 16, a = action, b = a parameter (page slot etc). */
#define YGHV_INTEG_ACT_STATUS    0
#define YGHV_INTEG_ACT_IDT       1
#define YGHV_INTEG_ACT_MAJOR     2
#define YGHV_INTEG_ACT_SELFTEXT  3
#define YGHV_INTEG_ACT_BASELINE  4
#define YGHV_INTEG_ACT_CI        5   /* 9.655: signing/debug state of the box */
#define YGHV_INTEG_ACT_SYSCALL   6   /* 9.656: the entry the CPU itself jumps to */
#define YGHV_INTEG_ACT_IMAGE     7   /* 9.657: a target process's EXECUTE pages */
#define YGHV_INTEG_ACT_SYSMSR    8   /* 9.661: CSTAR / STAR / SFMASK */
#define YGHV_INTEG_ACT_SELFPROT  9   /* 9.662: are our own entry points still ours */
#define YGHV_INTEG_ACT_NOTIFY   10   /* 9.663: is our notify registration still there */
#define YGHV_INTEG_ACT_NFYIMAGE 11   /* 9.664: and the load-image one */

/*
 * ARGUMENT MAPPING (9.657, learned the hard way).
 *
 * The dispatch in control_device.c passes (action, client_b, client_c) into
 * (action, a, b) of yghv_integrity_op. So 'a' is the caller's FIRST argument
 * after the action name and 'b' is the SECOND. 9.654 and 9.656 both read 'b'
 * where they meant 'a' -- which is invisible in testing, because a zero there
 * silently selects the default branch.
 */

/* Which image SELFTEXT / BASELINE / STATUS hash (9.654). */
#define YGHV_INTEG_WHICH_SELF    0   /* our own driver image */
#define YGHV_INTEG_WHICH_KERNEL  1   /* ntoskrnl.exe, resolved by name */

/* out[0] of STATUS is a bitmask of what this module has actually looked at. */
#define YGHV_INTEG_F_READY        (1ULL << 0)  /* something was measured */
#define YGHV_INTEG_F_IDT_OK       (1ULL << 1)  /* every live vector is in an image */
#define YGHV_INTEG_F_IDT_RAN      (1ULL << 2)  /* the IDT was read at all */
#define YGHV_INTEG_F_MAJOR_RAN    (1ULL << 3)
#define YGHV_INTEG_F_MAJOR_OK     (1ULL << 4)
#define YGHV_INTEG_F_TEXT_BASE    (1ULL << 5)  /* a baseline exists */
#define YGHV_INTEG_F_TEXT_OK      (1ULL << 6)  /* and the pages still hash to it */
#define YGHV_INTEG_F_TEXT_PARTIAL (1ULL << 7)  /* .text larger than the page table */
#define YGHV_INTEG_F_SYS_BASE     (1ULL << 8)  /* 9.654: kernel .text baseline exists */
#define YGHV_INTEG_F_SYS_OK       (1ULL << 9)  /* and those pages still hash to it */
#define YGHV_INTEG_F_SYS_PARTIAL  (1ULL << 10) /* kernel .text larger than the table */
/* 9.655: what the code-integrity query said, and what it implies for us. */
#define YGHV_INTEG_F_CI_RAN       (1ULL << 11) /* the query returned successfully */
#define YGHV_INTEG_F_CI_ENABLED   (1ULL << 12) /* options bit 0: CI is on at all */
#define YGHV_INTEG_F_CI_TESTSIGN  (1ULL << 13) /* options bit 1: test signing on */
#define YGHV_INTEG_F_CI_UMCI      (1ULL << 14) /* options bit 2: user-mode CI on */
#define YGHV_INTEG_F_CI_HVCI      (1ULL << 15) /* options bit 8: HVCI (memory integrity) */
#define YGHV_INTEG_F_CI_DEBUGGER  (1ULL << 16) /* a kernel debugger is enabled */
/* 9.656: the syscall entry, read from the MSR the CPU actually uses. */
#define YGHV_INTEG_F_SC_INIMAGE    (1ULL << 17) /* LSTAR points into a loaded image */
#define YGHV_INTEG_F_SC_HOOKJMP    (1ULL << 18) /* it starts with E9 or FF25 */
#define YGHV_INTEG_F_SC_BASE       (1ULL << 19) /* a baseline prologue was captured */
#define YGHV_INTEG_F_SC_SAME       (1ULL << 20) /* the prologue still hashes the same */
#define YGHV_INTEG_F_SC_DIFF       (1ULL << 21) /* it does NOT -- the finding */
#define YGHV_INTEG_F_SC_LSTARMOVED (1ULL << 22) /* LSTAR is not the captured one */
#define YGHV_INTEG_F_SC_GATE2E_OK  (1ULL << 23) /* the 0x2E gate points into an image */
#define YGHV_INTEG_F_SC_GATE2E_BAD (1ULL << 24) /* ...or it does not */
/* 9.661: the compat entry and the selectors/mask the instruction rides on. */
#define YGHV_INTEG_F_MSR_BASE        (1ULL << 25) /* a CSTAR baseline was captured */
#define YGHV_INTEG_F_MSR_SAME        (1ULL << 26) /* prologue + STAR + SFMASK unchanged */
#define YGHV_INTEG_F_MSR_DIFF        (1ULL << 27) /* at least one of them changed */
#define YGHV_INTEG_F_MSR_CSTARMOVED  (1ULL << 28) /* CSTAR is not the captured one */
#define YGHV_INTEG_F_MSR_CSTAR_SHAPE (1ULL << 29) /* its prologue starts with E9 / FF25 */
#define YGHV_INTEG_F_MSR_CSTAR_NOIMG (1ULL << 30) /* CSTAR is not inside any image */
#define YGHV_INTEG_F_MSR_SFMASK_WEAK (1ULL << 31) /* IF / DF / AC are not all cleared */
#define YGHV_INTEG_F_MSR_STAR_ODD    (1ULL << 32) /* kernel CS is not the documented 0x10 */
/* 9.662: pointer equality on the table we installed ourselves. */
#define YGHV_INTEG_F_SP_BASE          (1ULL << 33) /* a pointer baseline was captured */
#define YGHV_INTEG_F_SP_SAME          (1ULL << 34) /* every slot still points where it did */
#define YGHV_INTEG_F_SP_DIFF          (1ULL << 35) /* at least one does not */
#define YGHV_INTEG_F_SP_UNLOAD        (1ULL << 36) /* DriverUnload was replaced */
#define YGHV_INTEG_F_SP_HANDLER_NOIMG (1ULL << 37) /* a handler is not claimed by any image */
#define YGHV_INTEG_F_SP_DEVOBJ        (1ULL << 38) /* the device object's DriverObject is not ours */
/* 9.663: our callbacks found in the kernel's own writable data. */
#define YGHV_INTEG_F_NFY_RAN          (1ULL << 39) /* the scan has been run at least once */
#define YGHV_INTEG_F_NFY_PROC         (1ULL << 40) /* the process callback is still referenced */
#define YGHV_INTEG_F_NFY_THREAD       (1ULL << 41) /* the thread callback is still referenced */
#define YGHV_INTEG_F_NFY_PARTIAL      (1ULL << 42) /* the scan stopped at its page cap */
/* 9.664: the load-image callback, same value search, its own entry point. */
#define YGHV_INTEG_F_NFY_IMAGE        (1ULL << 43) /* the load-image callback is still referenced */

/*
 * One action, up to eight qwords out. out[0] is always this action's own
 * verdict (op 16 is exempt from the dispatch's ok-overwrite).
 */
int yghv_integrity_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out);

/*
 * OUT LAYOUTS (b is only read by MAJOR, as the first slot to look at).
 *
 *   STATUS    [0] flag bitmask above   [1] IDT base   [2] IDT limit
 *             [3] present gates        [4] gates not in an image
 *             [5] MajorFunction slots checked  [6] not in an image
 *             [7] executable pages in the baseline
 *   IDT       [0] present gates        [1] not in an image
 *             [2..7] three (vector, handler) pairs, zero-filled
 *   MAJOR     [0] start slot           [1] offenders   [2] slots checked
 *             [3] resume slot (0 = the table ends here)
 *             [4],[5] first offender    [6],[7] second offender
 *             Two pairs, because three would write out[8] -- one qword past
 *             the reply buffer (9.643 is the same mistake in another form).
 *   SELFTEXT  [0] 1 measured / 0 no baseline / 2 pages unreadable
 *             [1] 1 identical   [2] pages   [3] partial
 *             [4] first bad page index   [5] its address
 *             [6] hash now   [7] hash in the baseline
 *   BASELINE  [0] 1 captured / 0 failed   [2] pages   [3] partial
 *   SYSCALL   [0] 1 measured / 0 not     [1] LSTAR (the address of
 *             KiSystemCall64, straight from the MSR)   [2] 1 = it is inside a
 *             loaded image / 0 = it is not   [3] the first eight prologue bytes
 *             as a qword (little endian, eyeball material)   [4] flags
 *             [5] the IDT 0x2E handler   [6] FNV-1a of the first 32 bytes
 *             (0 = unreadable)   [7] the same hash from the baseline, 0 if none
 *             b: 0 report, 1 capture baseline, 2 compare
 *   IMAGE     a = pid, b = mode (0 report, 1 capture, 2 compare).
 *             [0] status 1 ok / 2 no such process / 3 no image base /
 *             4 PE parse failed / 5 no EXECUTE pages / 6 a page read failed
 *             (nothing was compared)   [1] pid   [2] image base
 *             [3] SizeOfImage   [4] pages hashed   [5] verdict
 *             (bit 8 = the page set was truncated: only the first
 *             YGHV_INTEG_TGT_PAGES pages were hashed)   [6] first differing
 *             page index, 0xFFFFFFFF when none   [7] that page's address
 *             verdict: 0 reported only / 1 captured / 2 same / 3 different /
 *             4 no baseline / 5 the baseline belongs to another process or
 *             image (the image moved, so the comparison would be noise)
 *   SYSMSR    a = mode (0 report, 1 capture, 2 compare)
 *             [0] 1 measured / 0 not    [1] CSTAR (the 32-bit compat entry,
 *             straight from the MSR)   [2] 1 = it is inside a loaded image
 *             [3] STAR (raw)   [4] SFMASK (raw)
 *             [5] flags   [6] FNV-1a of CSTAR's first 32 bytes now
 *             (0 = unreadable)   [7] the same hash from the baseline, 0 if none
 *             STAR and SFMASK are printed raw because their "documented"
 *             values are a shape claim; the measured part is the baseline
 *             comparison, and the two documented-value checks only add a flag
 *             each (kernel CS 0x10, SFMASK clears IF/DF/AC).
 *   SELFPROT  a = mode (0 report, capturing on first use, 1 capture, 2 compare)
 *             [0] 1 measured / 0 no device object
 *             [1] how many MajorFunction slots differ   [2] the first one
 *             [3] its pointer now   [4] its pointer in the baseline
 *             [5] flags   [6] device object   [7] driver object
 *             Pointer equality, not a hash: a hook placed by rewriting the
 *             table is caught here even when the target is inside our image.
 *   NOTIFY    [0] 1 measured / 0 nothing to look for or no kernel image
 *             [1] the process callback address   [2] how many kernel-data slots
 *             hold it (0 = the registration was un-linked)   [3] the first such
 *             address   [4] the thread callback   [5] how many slots hold it
 *             [6] pages scanned   [7] flags (bit40/41 = found, bit42 = capped)
 *   NFYIMAGE  [0] 1 measured / 0 not (the callback was never registered)
 *             [1] the load-image callback address   [2] how many kernel-data
 *             slots hold it (0 = the registration was un-linked)
 *             [3] the first such address   [4] pages scanned   [5] flags
 *             (bit43 = found, bit42 = capped)
 *   CI        [0] 1 queried / 0 failed    [1] options (raw bitmask)
 *             [2] NTSTATUS of the query   [3] Length the kernel reported
 *             [4] 1 = a kernel debugger is enabled
 *             [5] how many "loosened" indicators were seen, counted from
 *                 {CI not enabled, test signing on, debugger on} -- a count,
 *                 not a verdict, because two of the three are legitimate on a
 *                 developer machine
 *
 * b selects the image for SELFTEXT / BASELINE / STATUS (9.654):
 *   b = 0 (or absent)  our own driver image     -- 192 page slots
 *   b = 1              ntoskrnl.exe .text       -- 2048 page slots
 *
 * STATUS with b = 1 answers the kernel block instead of the IDT/MajorFunction
 * block, because three tables plus two page-hash table counts do not fit in
 * eight qwords:
 *             [0] flags   [1] image base   [2] pages   [3] partial
 *             [4] 1 = the pages still hash to the baseline (0 = never taken,
 *                 2 = unreadable)   [5] first bad page index
 *             [6] hash now   [7] hash in the baseline
 */

/* How many pages of .text the baseline covers (reported, not guessed). */
#define YGHV_INTEG_TEXT_PAGES 192

/*
 * 9.654: the kernel image is an order of magnitude bigger than ours, so its
 * table gets its own bound. 2048 pages = 8 MB of executable sections, which
 * covers ntoskrnl with room to spare; anything bigger sets SYS_PARTIAL rather
 * than being silently truncated (and STATUS prints the count actually hashed).
 */
#define YGHV_INTEG_SYS_PAGES  2048

#endif /* YGHV_INTEGRITY_H */
