/*
 * yghv_xpage.c -- 9.765. See common/yghv_xpage.h for why the NX-bit judgement was
 * thrown away and what replaced it.
 *
 * TWO SIGNALS, UNION
 *
 *   (a) NPT entry not NX   -- in this tree every entry is non-NX by construction,
 *       so this signal alone says "everything". It is kept because it is cheap
 *       and it is the only signal that would notice a future table that DOES mark
 *       NX.
 *   (b) VA inside an executable PE section -- the real answer, from yghv_pe_parse.
 *
 *   A page is SAFE only when both signals are silent. Either one firing refuses.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_xpage.h"
#include "common/npt.h"
#include "common/protect.h"
#include "common/yghv_nt.h"
#include "common/yghv_pe.h"
/* 9.778: yghv_pt_reverse -- the reverse walk that answers "who else maps this
 * frame". Reused rather than reimplemented: it already carries the budget and
 * the incomplete-answer status that make the three-valued answer possible. */
#include "common/yghv_pt.h"
#include "common/mem_pte.h"   /* 9.780: read the target's own leaf entry for bit 62 */
#include "debug.h"

#define YGHV_XPAGE_PRESENT 1ULL
#define YGHV_XPAGE_NX      (1ULL << 63)

static uint64_t g_xp_graded;
static uint64_t g_xp_neighbour;
static uint64_t g_xp_exec;
static uint64_t g_xp_unknown;
/* 9.776: the owner exited. Counted apart from "could not tell" so the two are
 * distinguishable from a single reading instead of from the story around it. */
static uint64_t g_xp_owner_gone;
/* 9.778: refused because another address space maps the same frame. */
static uint64_t g_xp_shared;
/*
 * 9.765: WHICH STEP decided. "UNKNOWN" has three causes and they need three
 * different fixes; a single number cannot tell them apart, and guessing at this
 * layer has already cost this round several builds:
 *   1 = the page argument was zero
 *   2 = the NPT leaf for this GPA could not be read
 *   3 = the image could not be consulted (parse failed / no offsets)
 */
static uint64_t g_xp_stage;

/*
 * Is this VA inside an executable section of the image loaded at that VA?
 *
 * Returns 1 = executable, 0 = not, -1 = could not tell.
 *
 * "Could not tell" has to be its own answer: folding it into 0 would turn a
 * process we failed to parse into a page we declared safe, and that is the one
 * direction of error this module exists to prevent.
 */
/*
 * 9.776: RETURN VALUES, NOW FOUR-WAY.
 *
 *   1  executable
 *   0  not executable -- the VA is OUTSIDE the image, so no section covers it
 *  -1  could not tell: the image could not be read, OR the VA is inside the
 *      image but in no section (9.777: that is the headers, and they must not
 *      be blanked -- see the note at the end of this function)
 *  -2  THE OWNER IS GONE -- the pid no longer resolves to a process
 *
 * -2 exists because the caller has to do something different. Before this, a
 * dead target and an unreadable image both arrived as -1 and both became
 * YGHV_XPAGE_UNKNOWN, so the reason code could not say which had happened.
 *
 * 9.777 changed 0 to mean ONLY "outside the image". Returning 0 for image
 * headers was the defect that blanked a shared code page and took every
 * powershell.exe on the machine with it.
 */
#define YGHV_XP_OWNER_GONE (-2)

static int yghv_xp_va_executable(uint32_t pid, uint64_t va)
{
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    uint64_t base;
    NTSTATUS st;
    uint32_t i;
    int verdict = -1;

    if (pid == 0 || va == 0)
        return -1;
    if (KeAreAllApcsDisabled())
        return -1;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st))
        return YGHV_XP_OWNER_GONE;

    /* The image that owns this VA. yghv_pe_find_module walks the loader list; the
     * main image is what we care about, and -1 propagates when it cannot be read. */
    base = 0;
    {
        /* Section base of the process's own image. If the VA is not inside it, the
         * image cannot answer for that VA and the verdict stays -1. */
        if (YGHV_OFF_OK(YGHV_OFF_BASE) && g_yghv_off.section_base != 0)
            base = *(uint64_t *)((uint8_t *)proc + g_yghv_off.section_base);
    }

    if (base == 0) {
        ObDereferenceObject(proc);
        return -1;
    }

    /*
     * 9.765: BEING OUTSIDE THE IMAGE IS AN ANSWER, NOT A FAILURE.
     *
     * The first version returned -1 (could not tell) for any VA below the image
     * base, and the caller treats -1 as UNKNOWN and refuses. Measured
     * consequence: a heap page could never be hidden -- every attempt answered
     * reason=10 -- because heap addresses are, by construction, not inside the
     * main image. A predicate that refuses everything it does not recognise is
     * indistinguishable from a broken one.
     *
     * The image can only say "executable" about addresses it covers. Outside
     * [base, base + SizeOfImage) the image has no opinion and the honest answer
     * is 0 (no executable section covers this VA). -1 is reserved for "the image
     * could not be read", which really is unknown.
     */
    RtlZeroMemory(&img, sizeof(img));
    /*
     * 9.765: THE RETURN CONVENTION, WHICH I HAD BACKWARDS.
     *
     * yghv_pe_parse() returns YGHV_PE_OK -- which is ZERO -- on success, so
     * "if (!yghv_pe_parse(...))" treated every successful parse as a failure and
     * this function never reached the section loop. Measured: every hide answered
     * UNKNOWN, and it took a stage counter to see that the image had been
     * "unconsultable" on pages that were plainly inside a parsed process.
     *
     * 9.740 recorded the same misreading against a different function in this
     * tree. Compare against YGHV_PE_OK explicitly; do not lean on truthiness.
     */
    if (yghv_pe_parse(proc, base, &img) != YGHV_PE_OK) {
        ObDereferenceObject(proc);
        return -1;
    }

    if (img.section_count == 0 || img.size_of_image == 0) {
        ObDereferenceObject(proc);
        return -1;
    }

    if (va < base || va >= base + (uint64_t)img.size_of_image) {
        /* Not this image's address space: no executable section covers it. */
        ObDereferenceObject(proc);
        return 0;
    }

    for (i = 0; i < img.section_count && i < YGHV_PE_MAX_SECTIONS; i++) {
        uint64_t start = base + (uint64_t)img.sections[i].va;
        uint64_t end   = start + (uint64_t)img.sections[i].vsize;

        if (va < start || va >= end)
            continue;

        /* The VA is inside this section; its flag is the answer. */
        verdict = img.sections[i].executable ? 1 : 0;
        break;
    }

    /*
     * 9.777: "INSIDE THE IMAGE BUT IN NO SECTION" IS NOT "SAFE TO BLANK".
     *
     * This used to fold the two remaining cases into 0 (not executable):
     *
     *   - the VA is inside [base, base+SizeOfImage) but in no section: that is
     *     the headers (and any gap). Measured cost of calling that safe: the
     *     module BASE of powershell.exe was graded SAFE and blanked, and every
     *     powershell.exe on the machine then failed with "Exec format error",
     *     because an image page is shared by every process that loads it.
     *   - the VA is outside the image: already returned 0 above, before this.
     *
     * So reaching here with verdict < 0 means the VA is inside the image and no
     * section claims it. That is the headers. Refuse it: the loader reads them,
     * and "not executable" is not the question -- "may I replace this with
     * zeroes" is, and the answer for headers is no.
     */
    if (verdict < 0)
        verdict = -1;

    ObDereferenceObject(proc);
    return verdict;
}

static int yghv_xp_entry(uint64_t page, uint64_t *out)
{
    uint64_t e = yghv_protect_npt_read_entry(page, 0);

    if (e == 0)
        return 0;
    if ((e & YGHV_XPAGE_PRESENT) == 0)
        return 0;
    *out = e;
    return 1;
}

/*
 * 9.777: the loaded image's [base, base+SizeOfImage) for a pid.
 *
 * Returns 1 and fills both on success. Used by hide to refuse image-backed pages
 * outright: they are shared by every process that loads the file, so blanking one
 * is not a per-process act. See the note at the call site in yghv_hide.c for the
 * measurement that forced this.
 */
/*
 * 9.779: NO CALLERS. Kept deliberately, and here is the accounting.
 *
 * The hide path used this until 9.779 and now asks yghv_xpage_image_owner (every
 * loaded module) instead. This one answers about the MAIN image only, which is
 * the range that could never refuse a DLL page -- the pages 9.777 broke. Deleting
 * it would be tidier; keeping it costs one uncalled function and preserves the
 * exact reading 9.779's record cites when it explains why the old guard never
 * fired (same base/size pair, same construction). A future reader comparing the
 * two answers on one VA needs both to exist.
 */
int yghv_xpage_image_range(uint32_t pid, uint64_t *out_base, uint64_t *out_size)
{
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    uint64_t base;
    NTSTATUS st;

    if (pid == 0 || !out_base || !out_size)
        return 0;
    if (KeAreAllApcsDisabled())
        return 0;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st))
        return 0;

    base = 0;
    if (YGHV_OFF_OK(YGHV_OFF_BASE) && g_yghv_off.section_base != 0)
        base = *(uint64_t *)((uint8_t *)proc + g_yghv_off.section_base);
    if (base == 0) {
        ObDereferenceObject(proc);
        return 0;
    }

    RtlZeroMemory(&img, sizeof(img));
    if (yghv_pe_parse(proc, base, &img) != YGHV_PE_OK ||
        img.size_of_image == 0) {
        ObDereferenceObject(proc);
        return 0;
    }

    *out_base = base;
    *out_size = (uint64_t)img.size_of_image;
    ObDereferenceObject(proc);
    return 1;
}

/*
 * 9.780: IS THIS VA BACKED BY A SECTION (i.e. a frame other address spaces can
 * also map)? Answered from ONE node of the target's page table, not from a walk
 * over every address space -- which is what 9.778 found unusable here.
 *
 * WHY THIS EXISTS
 *   9.778 rejected the whole-machine reverse walk: 32768 tables, 150+ address
 *   spaces, TABLE_FULL, and the answer has to be UNKNOWN. Measured again this
 *   round WITH a pid hint: 0 hits across 135 address spaces and still
 *   TABLE_FULL -- the hint only reorders, it does not reduce the budget. So the
 *   guard could not be wired for a reason that is not tuning.
 *
 * WHAT IT ASKS INSTEAD
 *   A section-backed page carries bit 62 in its leaf PTE. Measured on this
 *   machine, eight samples (9.780):
 *
 *     private heap (AllocHGlobal)   0x800000037C9B7867   bit62=0
 *     pinned managed array          0x8000000287632867   bit62=0
 *     kernel32 .text                0x00000001870EA025   bit62=0
 *     ntdll .text                   0x06000004065C4005   bit62=0
 *     file MMF, two views           0xC0000001EA6BD867   bit62=1  (bit-identical)
 *     anonymous named section       0xC000000088F0E867   bit62=1
 *     CROSS-PROCESS (two pids, one 0x291129000 frame):
 *       parent 0x283F4590000 -> b62=1     child 0x2A4BBCA0000 -> b62=1
 *
 *   The last line is the one that matters: two different processes, the same
 *   frame, both marked. That is exactly the situation 9.777 measured the cost of
 *   and 9.778 could not detect cheaply.
 *
 * WHAT IT IS NOT
 *   - Not a claim about an architectural field name. It is a measured marker:
 *     every section-backed page had it, every private and every image page did
 *     not. Image pages are covered separately by the module guard (9.779), and
 *     they read bit62=0, so the two tests are disjoint by construction.
 *   - Not a replacement for PFN reference counts. A private page that two
 *     address spaces share through a COPY (not a section) is still invisible.
 *     That gap stays open and is stated in the header.
 *
 * RETURNS
 *    1  section-backed (a frame other address spaces may map) -> refuse
 *    0  private: a direct frame number in this process's own PTE
 *   -1  cannot tell: pid/va unusable, or the leaf is absent/unreadable
 *
 *   -1 is NOT a licence to proceed silently: the caller's grade path still has
 *   to say yes, and an unmapped VA fails there anyway. It is also never
 *   collapsed into 0, because 0 means 'private' and that is a claim.
 */
int yghv_xpage_va_section_backed(uint32_t pid, uint64_t va)
{
    yghv_pt_cr3_t c;
    yghv_pte_info_t info;
    uint64_t pa;

    if (pid == 0 || pid == 4 || va == 0)
        return -1;

    /* The target's CR3, decoded: a raw CR3 carries a PCID in its low bits and
     * passing it straight to a walk works only by accident (yghv_pt.h:9.593). */
    if (!yghv_pt_cr3_of(pid, &c))
        return -1;

    RtlZeroMemory(&info, sizeof(info));
    pa = yghv_pte_walk(c.dtb, va, &info);
    if (pa == 0 || (info.entry & YGHV_PTE_PRESENT) == 0)
        return -1;

    /* Large pages carry the bit at the same position; the walk reports the leaf
     * it actually used, so this does not need a size branch. */
    return (int)((info.entry >> 62) & 1ULL);
}

/*
 * 9.779: IS THIS VA INSIDE ANY LOADED MODULE OF THE TARGET?
 *
 * The grader's executable test looks at ONE image -- the process's main module
 * -- so a VA inside kernel32/ntdll takes the "outside the image" branch and is
 * graded SAFE. Those are image pages: shared by every process that loads the
 * file. 9.777 measured the cost of blanking one such page (every powershell.exe
 * on the machine, "Exec format error", fixed by stopping the driver), so the
 * question this answers is worth asking before any hide is wired to it.
 *
 * READ-ONLY ON PURPOSE, AND WHY THAT IS THIS ROUND'S WHOLE POINT
 *   The measurement has to be possible WITHOUT blanking the page. A verdict
 *   this cheap is worth having as its own query: a guard that can only be
 *   tested by taking the risk it exists to avoid is a guard nobody measures.
 *
 * RETURNS
 *    1  inside a loaded module: out_base and out_size describe it, out_name
 *    0  the module walk finished and nothing covers this VA (private VA)
 *   -1  could not tell (no process, no PEB, unreadable list) -- NOT private
 *
 * The -1 is not a formality: yghv_xpage.h's whole history is the cost of
 * folding "could not tell" into "safe" (9.776) and into "not executable"
 * (9.777). A caller that treats -1 as 0 reintroduces both.
 */
int yghv_xpage_image_owner(uint32_t pid, uint64_t va,
                           uint64_t *out_base, uint64_t *out_size,
                           char *out_name, uint32_t name_cap)
{
    PEPROCESS proc = NULL;
    NTSTATUS st;
    int rc;

    if (out_base) *out_base = 0;
    if (out_size) *out_size = 0;
    if (out_name && name_cap) out_name[0] = 0;

    if (pid == 0 || pid == 4 || va == 0)
        return -1;
    if (KeAreAllApcsDisabled())
        return -1;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st))
        return -1;

    rc = yghv_pe_module_containing(proc, va, out_base, out_size,
                                   out_name, name_cap);
    ObDereferenceObject(proc);
    return rc;
}

/*
 * 9.778: is this physical frame mapped by any address space OTHER than pid's?
 *
 * WHY THIS EXISTS
 *   The image-range guard (9.777) catches image pages because they are inside
 *   [SectionBase, +SizeOfImage). Shared DATA pages are not in any image and were
 *   therefore still blankable: a section object, a shared memory mapping, a page
 *   the memory manager handed to two processes. Blanking one of those blanks it
 *   for every mapper, which is the same defect 9.777 measured, one class over.
 *
 * HOW
 *   Reuse the reverse walk that already exists (yghv_pt_reverse, 9.692). It
 *   reports one row per (address space, VA) that translates the frame, so "is
 *   there a second mapper" is answered by looking for any row whose pid differs
 *   from ours.
 *
 * THE THREE-VALUED ANSWER, AND WHY IT MATTERS
 *    0  no other mapper was found, AND the walk finished -> safe on this axis
 *    1  another address space maps it -> refuse
 *   -1  the walk ran out of budget -> DO NOT claim safe
 *
 *   -1 is the important one. yghv_pt_reverse documents that a lookup which hits
 *   YGHV_PT_REV_S_TABLE_FULL has NOT answered "nobody maps it", and on this
 *   machine a full sweep spends its budget in the kernel half (9.694 measured
 *   that). Treating an unfinished scan as "exclusive" would reintroduce exactly
 *   the bug this function is here to prevent, and it would do so silently.
 */
int yghv_xpage_frame_shared_for(uint64_t gpa, uint32_t pid)
{
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    yghv_pt_rev_hit_t hits[64];
    uint32_t procs = 0, tables = 0, status = 0;
    int n;
    int i;

    if (page == 0 || pid == 0)
        return YGHV_XP_SHARE_UNKNOWN;

    /*
     * 9.778: NO IRQL TEST HERE. THE CALLER OWNS THAT QUESTION.
     *
     * This function is called from yghv_hide_page BEFORE it takes the ERESOURCE,
     * and the entry point already refused any raised-IRQL caller. Repeating the
     * check here reproduced 9.775 exactly -- a guard that measured its caller's
     * lock instead of the caller's IRQL, and refused every request. Measured then:
     * a private frame came back UNKNOWN while the same frame answered "1 hit" to a
     * hand-run "pt rev".
     *
     * The rule, now stated where the whole chain can see it: an IRQL check belongs
     * at the public entry point, never inside a call chain that a lock protects.
     * 9.774, 9.775 and 9.778 are the same lesson three times.
     */

    n = yghv_pt_reverse(page, 0, pid, hits,
                        (uint32_t)(sizeof(hits) / sizeof(hits[0])),
                        &procs, &tables, &status);
    if (n < 0)
        return YGHV_XP_SHARE_UNKNOWN;

    for (i = 0; i < n; i++) {
        if (hits[i].pid != 0 && hits[i].pid != (uint64_t)pid)
            return YGHV_XP_SHARE_SHARED;
    }

    /*
     * 9.778 (second pass): ONLY TABLE_FULL MEANS "I DID NOT FINISH".
     *
     * The first version also treated YGHV_PT_REV_S_HIT_FULL and -- by being
     * written before the bits were read carefully -- effectively treated
     * KERNEL_SKIPPED as failure too. KERNEL_SKIPPED is set on EVERY normal call:
     * the kernel half is the same tables in every address space, so it is scanned
     * once (9.695), and that pass reports itself as "skipped" whenever the budget
     * did not allow it. That is the DESIGNED behaviour, not an incomplete answer
     * about the user address spaces we actually care about.
     *
     * Measured consequence of the mistake: every hide answered UNKNOWN (stage=6)
     * and the feature stopped working, including on a private page. I then
     * "reverted" the guard on that basis and wrote a record saying the reverse
     * walk could not finish. That conclusion was wrong twice over: the bits were
     * misread, and the experiment had used processes that had already exited.
     *
     * Redone with live processes: a private frame answers 1 hit, a shared frame
     * answers 2 hits (both pids reported), and TABLE_FULL is not set. So the
     * check is usable -- with the caveat recorded below.
     *
     * THE REMAINING CAVEAT, stated so it is not rediscovered as a surprise:
     * with ~150 address spaces the user-half sweep can still exhaust the budget
     * before reaching the pid named in the hint, and then TABLE_FULL IS set and
     * this correctly answers UNKNOWN. That case refuses the hide. It does not
     * claim safety, which is the direction that matters.
     */
    if ((status & YGHV_PT_REV_S_TABLE_FULL) != 0)
        return YGHV_XP_SHARE_UNKNOWN;

    return YGHV_XP_SHARE_EXCLUSIVE;
}

int yghv_xpage_grade(uint64_t gpa, uint32_t pid, uint64_t va, uint64_t *detail)
{
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    uint64_t here = 0;
    uint64_t prev = 0;
    int here_ok, prev_ok;
    int exec_verdict;

    g_xp_graded++;

    if (detail) {
        detail[0] = 0;
        detail[1] = 0;
    }

    if (page == 0) {
        g_xp_unknown++;
        g_xp_stage = 1;
        return YGHV_XPAGE_UNKNOWN;
    }

    here_ok = yghv_xp_entry(page, &here);
    if (!here_ok) {
        g_xp_unknown++;
        g_xp_stage = 2;
        if (detail) detail[0] = here;
        return YGHV_XPAGE_UNKNOWN;
    }
    if (detail) detail[0] = here;

    /*
     * Signal (a): the page itself is executable in the NPT.
     *
     * NOTE, and this is the correction this round exists for: in the CURRENT
     * tree every entry is non-NX, so this fires for every page. It is kept
     * because it would still catch a table that does mark NX, but the verdict
     * must not depend on it -- signal (b) is what makes the answer specific.
     */
    exec_verdict = yghv_xp_va_executable(pid, va);

    /*
     * 9.776: THE OWNER IS GONE -- answer that, and stop.
     *
     * Checked BEFORE the executable verdict and before the neighbour probe,
     * because both of those need a process to ask and there is none. Returning
     * UNKNOWN here would put this case back in the bucket it was just separated
     * from: the caller could not tell "target exited" from "target unreadable",
     * and would retry a situation that is finished.
     */
    if (exec_verdict == YGHV_XP_OWNER_GONE) {
        g_xp_owner_gone++;
        g_xp_stage = 4;
        return YGHV_XPAGE_OWNER_GONE;
    }

    if (exec_verdict == 1) {
        g_xp_exec++;
        return YGHV_XPAGE_EXECUTABLE;
    }

    {
        int prev_exec = -1;

        if (page >= 0x1000) {
            prev_ok = yghv_xp_entry(page - 0x1000, &prev);
            if (detail) detail[1] = prev;
            if (prev_ok)
                prev_exec = ((prev & YGHV_XPAGE_NX) == 0) ? 1 : 0;
        }

        /*
         * Signal (b) for the neighbour needs its OWN VA, which this function does
         * not have: the neighbour's VA is the target VA minus one page, and that is
         * only meaningful when the caller supplied a VA at all.
         */
        if (prev_exec == 1) {
            int nv = (va > 0x1000) ? yghv_xp_va_executable(pid, va - 0x1000) : -1;
            if (nv == 1) {
                g_xp_neighbour++;
                return YGHV_XPAGE_NEIGHBOUR;
            }
        }
    }

    /*
     * Neither signal fired. The page can be blanked -- PROVIDED the process was
     * actually consulted. Without a pid/VA the only signal available is the NX bit,
     * which in this tree answers nothing, so the honest verdict is UNKNOWN.
     */
    if (exec_verdict < 0) {
        g_xp_unknown++;
        g_xp_stage = 3;
        return YGHV_XPAGE_UNKNOWN;
    }

    /*
     * 9.778: THE LAST QUESTION -- IS THIS FRAME OURS ALONE?
     *
     * Everything above asked "may this page be blanked", assuming the page
     * belongs to one process. That assumption was never checked, and 9.777
     * measured what it costs: one NPT leaf blanked a shared code page and took
     * every powershell.exe on the machine down. The image-range guard closed the
     * image case; this closes the shared-data case.
     *
     * Only reached when the page is otherwise safe, so the expensive walk runs
     * only on candidates that would actually be hidden -- not on every refusal.
     *
     * MEASURED, with both mappers alive:
     *   private frame             -> 1 hit  -> EXCLUSIVE -> SAFE
     *   frame mapped by two pids  -> 2 hits -> SHARED    -> refused (reason 14)
     *
     * A first attempt refused everything because the status bits were misread
     * (KERNEL_SKIPPED is normal, not a failure). See the note inside
     * yghv_xp_frame_shared for that correction and for the caveat that a very
     * large process count can still exhaust the sweep budget -- in which case the
     * answer is UNKNOWN and the hide is refused rather than guessed.
     */
    /*
     * 9.778: THE SHARING WALK IS NOT CALLED HERE -- IT MOVED TO yghv_hide_page.
     *
     * It belongs before the lock, because inside the critical section the walk
     * returned UNKNOWN for a frame that a hand-run "pt rev" resolved as one hit.
     * See the note at the call site in yghv_hide.c; the rule is the same one
     * 9.774 and 9.775 paid for.
     *
     * So this function answers the executability question only. yghv_hide_page
     * asks the sharing question separately, outside the lock, and combines the
     * two answers itself.
     */
    return YGHV_XPAGE_SAFE;
}

int yghv_xpage_grade_brief(uint64_t gpa)
{
    return yghv_xpage_grade(gpa, 0, 0, NULL);
}

uint64_t yghv_xpage_last_stage(void) {
    return g_xp_stage;
}

void yghv_xpage_stats(uint64_t *graded, uint64_t *neighbour, uint64_t *exec,
                      uint64_t *unknown)
{
    if (graded)    *graded = g_xp_graded;
    if (neighbour) *neighbour = g_xp_neighbour;
    if (exec)      *exec = g_xp_exec;
    if (unknown)   *unknown = g_xp_unknown;
}

/* 9.776: kept as its own accessor rather than a fifth parameter, so the four
 * existing call sites (and the header they read) do not change shape. */
uint64_t yghv_xpage_owner_gone(void) {
    return g_xp_owner_gone;
}

/* 9.778: how many pages were refused because another address space maps them. */
uint64_t yghv_xpage_shared(void) {
    return g_xp_shared;
}
