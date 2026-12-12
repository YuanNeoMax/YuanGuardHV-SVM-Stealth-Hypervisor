/*
 * yghv_xpage.h -- 9.765: would blanking this page break an instruction that
 * straddles its boundary, or stop a fetch that lands in it?
 *
 * THE PROBLEM
 *
 *   A page remapped to a zero frame reads as 0x00 bytes. For DATA that is a
 *   clean answer. For a page a core can EXECUTE it is not: two 0x00 bytes decode
 *   as an instruction (add [rax],al), so the core runs something plausible and
 *   wrong. This tree has no ALLOW loop to serve such a fetch (9.450b).
 *
 *   Second, quieter case: an instruction may BEGIN in the last 15 bytes of the
 *   page BELOW and END inside this one. Blanking this page then corrupts an
 *   instruction issued from the neighbour.
 *
 * THE JUDGEMENT THAT HAD TO BE THROWN AWAY
 *
 *   The first version read the NPT entry's NX bit (bit 63) and refused when it
 *   was clear. Measured on the machine: EVERY page refused -- a heap page, an
 *   image page, all of them. The reason is structural, not incidental:
 *
 *       NPT_4K_PAGE_FLAGS = PRESENT|WRITABLE|USER|ACCESSED     (no NX)
 *       npt_core.c: when the flag set has no NX, it CLEARS bit 63
 *
 *   So in this tree every NPT entry is executable by construction, and a
 *   predicate built on that bit answers "executable" for every page. A check
 *   that refuses everything is not conservative, it is broken: it reports a
 *   verdict it did not measure.
 *
 * THE JUDGEMENT THAT REPLACES IT
 *
 *   Ask the IMAGE what it is. A guest VA inside a PE section whose
 *   Characteristics carry IMAGE_SCN_MEM_EXECUTE is executable by definition, and
 *   yghv_pe_parse() already answers that question for a given process.
 *
 *   Two signals, and the answer is their UNION -- either one saying "a fetch
 *   could land here" is enough to refuse:
 *
 *     (a) the NPT entry is not NX          -> could be executable
 *     (b) the VA is inside an executable PE section -> is executable
 *
 *   Union, not intersection. A wrong 'safe' costs a bugcheck; a wrong 'unsafe'
 *   costs a refused request with a reason code.
 *
 * WHAT IT STILL CANNOT SEE (stated, not papered over)
 *
 *   JIT'd and otherwise dynamically-executable pages are not in any PE section
 *   and are not marked by anything this driver can read statically. A caller who
 *   knows better can pass YGHV_XPAGE_FORCE, and the record says so.
 */
#ifndef YGHV_XPAGE_H
#define YGHV_XPAGE_H

#include <ntddk.h>
#include <stdint.h>

/* Risk grades. Higher is worse; 0 is safe. */
typedef enum _YGHV_XPAGE_RISK {
    YGHV_XPAGE_SAFE       = 0,
    YGHV_XPAGE_NEIGHBOUR  = 1,  /* this page is safe, but the page below is
                                 * executable: a straddling instruction could be
                                 * issued from its last 15 bytes INTO this page */
    YGHV_XPAGE_EXECUTABLE = 2,  /* this page itself is executable/unknown */
    YGHV_XPAGE_UNKNOWN    = 3,  /* no verdict was possible -- refuse, do not guess */
    /*
     * 9.776: THE OWNER IS GONE, AND THAT IS NOT THE SAME ANSWER AS "I COULD NOT
     * TELL".
     *
     * Both used to arrive as UNKNOWN, because PsLookupProcessByProcessId failing
     * and the PE image being unparseable both returned -1. Measured while running
     * hide/unhide cycles: once the target process exited, every hide answered
     * grade=3 -- indistinguishable from the case where the process is alive and
     * merely hard to read.
     *
     * The two need different actions from the caller. "Owner gone" is a finished
     * situation: the page no longer needs hiding, and re-hiding it would attach a
     * zero frame to a frame the memory manager has already reassigned (the 9.767
     * mechanism, which corrupts the next owner). "Could not tell" is a temporary
     * failure worth retrying. Folding them together hides the distinction exactly
     * where it changes what should happen next.
     */
    YGHV_XPAGE_OWNER_GONE = 4,
    /*
     * 5: another address space maps this same physical frame.
     *
     * Not the same as EXECUTABLE: the page may be perfectly ordinary data and
     * still be the wrong page to blank, because the blanking is per-frame while
     * the request was per-process. 9.777 measured the image-page half of this;
     * a shared data page (section object, shared mapping) is the other half.
     */
    YGHV_XPAGE_SHARED     = 5
} yghv_xpage_risk_t;

/* The maximum length of an x86-64 instruction: the straddle bound. */
#define YGHV_XPAGE_MAX_INSN 15

/*
 * Grade one guest page.
 *
 * pid/va may be 0: without them only the NPT signal is available, which is
 * exactly the signal that is useless in this tree, so a page graded without a
 * process comes back UNKNOWN and is refused.
 *
 * *detail receives up to two raw readings (the page's entry, the neighbour's) so a
 * refusal can say more than its name.
 */
int yghv_xpage_grade(uint64_t gpa, uint32_t pid, uint64_t va, uint64_t *detail);

/* Grade a page and its neighbour with no process context. */
int yghv_xpage_grade_brief(uint64_t gpa);

/* Counters: graded / refused for a neighbour / refused as executable / unknown. */
/* 9.776: how many pages were refused because their owner process had exited.
 * Separate from the UNKNOWN counter: "owner gone" is a finished situation, not a
 * failure to observe. */
uint64_t yghv_xpage_owner_gone(void);

/* 9.778: pages refused because a second address space maps the same frame. */
uint64_t yghv_xpage_shared(void);

/* 9.778: is this frame mapped by any address space other than the caller's?
 * Call at PASSIVE, OUTSIDE any lock the caller holds (see yghv_hide.c). */
#define YGHV_XP_SHARE_EXCLUSIVE  0   /* only this process maps it, walk finished */
#define YGHV_XP_SHARE_SHARED     1   /* another address space maps it            */
#define YGHV_XP_SHARE_UNKNOWN   (-1) /* the walk did not finish -- NOT exclusive */

int yghv_xpage_frame_shared_for(uint64_t gpa, uint32_t pid);

/* 9.780: is this VA backed by a SECTION -- a frame another address space may
 * also map?
 *   1  yes: the leaf PTE carries bit 62 (measured marker, 9.780)
 *   0  no: a direct frame number in this process's own PTE (private)
  -1  cannot tell (pid/va unusable, leaf absent or unreadable) -- NOT private
 *
 * One leaf read in the target's own tables, not a machine-wide walk: the walk
 * was measured at 32768 tables over 135 address spaces and TABLE_FULL even with
 * a pid hint (9.780). Image pages also matter here but read 0 on this bit and are
 * covered by the module guard (9.779), so the two tests are disjoint.
 *
 * KNOWN GAP, stated not papered over: a private page shared by COPY (not through
 * a section) is invisible to this test. Closing that needs PFN reference counts.
 */
int yghv_xpage_va_section_backed(uint32_t pid, uint64_t va);

/* 9.779: does this VA fall inside ANY loaded module of this process?
 *   1  yes; base/size/name describe the module
 *   0  module walk finished and nothing covers the VA -- a private VA
 *  -1  could not tell (no process / no PEB / unreadable list) -- NOT private
 *
 * Read-only: exists so the "is this an image page" question can be measured
 * without blanking the page. See the note in yghv_xpage.c. */
#define YGHV_XP_IMG_OUTSIDE   0
#define YGHV_XP_IMG_INSIDE    1
#define YGHV_XP_IMG_UNKNOWN  (-1)
int yghv_xpage_image_owner(uint32_t pid, uint64_t va,
                           uint64_t *out_base, uint64_t *out_size,
                           char *out_name, uint32_t name_cap);

/* 9.777: the loaded image range for a pid. 1 on success, 0 when it cannot be
 * established. Used to refuse image-backed pages, which are shared by every
 * process that loads the same file. */
int yghv_xpage_image_range(uint32_t pid, uint64_t *out_base, uint64_t *out_size);

void yghv_xpage_stats(uint64_t *graded, uint64_t *neighbour, uint64_t *exec,
                      uint64_t *unknown);

/* Which step produced the last verdict: 0 none, 1 zero page, 2 NPT leaf unreadable,
 * 3 image not consultable. */
uint64_t yghv_xpage_last_stage(void);

#endif /* YGHV_XPAGE_H */
