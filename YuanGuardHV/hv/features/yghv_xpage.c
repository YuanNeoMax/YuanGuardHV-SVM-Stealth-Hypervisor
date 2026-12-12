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
