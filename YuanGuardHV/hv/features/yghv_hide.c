/*
 * yghv_hide.c -- 9.765. See common/yghv_hide.h for what this adds over the
 * existing view mechanism and why every table must agree.
 *
 * THE INVARIANT THIS MODULE EXISTS TO KEEP
 *
 *   After a successful hide of page G:
 *     - main NPT leaf for G maps the zero page
 *     - alt  NPT leaf for G maps the zero page
 *     - the original main frame and raw entry are in g_hide_rec[]
 *   After a successful unhide of page G: both leaves are back to the original
 *   main frame and the raw entry is restored verbatim.
 *
 *   Every exit path below either establishes that, or puts back what was there
 *   and returns a reason code. There is no path that leaves one table changed
 *   and the other not, because that state is observable from the guest and is
 *   precisely the inconsistency a detector looks for.
 *
 * WHY THE ZERO PAGE IS ALLOCATED AND CLAIMED, NOT BORROWED
 *
 *   9.637 established that an NPT leaf may only point at a frame this driver
 *   still owns and has registered: a decoy from anywhere else is the 0x1C7
 *   mechanism (leaf pointing at somebody else's freed memory). The zero page is
 *   therefore allocated once, registered through yghv_view_own_frame, and freed
 *   only after every leaf that pointed at it has been restored -- which is what
 *   yghv_hide_release_all() does at unload.
 *
 * WHY THE SPLIT COMES FIRST
 *
 *   npt_map_page() writes the leaf for the 4K page it is given, but when the
 *   containing entry is a 2MB large page that write has 2MB granularity -- so
 *   hiding "one page" would blank its 511 neighbours. yghv_protect_npt_split_4k
 *   splits first and already refuses above PASSIVE; this module calls it before
 *   anything else touches the tables.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_hide.h"
#include "common/mem_view.h"
#include "common/npt.h"
#include "common/protect.h"
#include "common/yghv_xpage.h"
#include "debug.h"


#define YGHV_HIDE_TAG 'ediH'

/*
 * 9.766: THE REPLACEMENT PAGE MUST BE READ-ONLY.
 *
 * Measured consequence of getting this wrong, and it is the worst kind: the
 * zero page was mapped with the normal attribute set (which includes WRITABLE),
 * so a guest that kept writing to a page we had hidden wrote into the SHARED
 * zero frame. Reading that frame back afterwards gave
 *
 *     pa-io read 0xC7CCC000 -> 00 73 73 79 00 61 61 73
 *
 * -- not zeroes. Every hidden page then reads back whatever was last written
 * through any of them, and if the hidden page was one the kernel uses, the
 * kernel dereferences that garbage: 0x0A IRQL_NOT_LESS_OR_EQUAL, Arg2 = 2
 * (a read at DISPATCH), which is what bugchecked this machine on 12-12 10:25.
 *
 * With WRITABLE removed, a write to a hidden page raises #NPF, the NPF path has
 * no handler for it, and the guest gets a #PF -- the page really is unreadable
 * AND unwritable except as zeroes. That is what "hidden" has to mean.
 */
#define YGHV_HIDE_RO_FLAGS ((NPT_4K_PAGE_FLAGS & ~NPT_PERM_WRITABLE) | NPT_PERM_NX)
/* 2026-12-26: frame bits of a raw NPT entry. ~0xFFF alone KEEPS bit 63 (NX),
 * so a read-back entry (zero_spa | NX) never compared equal to zero_spa. */
#define YGHV_HIDE_SPA_MASK 0x000FFFFFFFFFF000ULL

static yghv_hide_rec_t g_hide_rec[YGHV_HIDE_MAX_PAGES];
static volatile LONG   g_hide_count;
static uint64_t        g_hide_zero_spa;
static PVOID           g_hide_zero_va;
/* 2026-12-26: private WRITABLE sink. A guest store to a hidden page is redirected
 * here for one instruction (TF) and the sink is zeroed again by the #DB rehide;
 * the shared zero frame is never made writable (9.766). */
static uint64_t        g_hide_sink_spa;
static PVOID           g_hide_sink_va;

/*
 * 9.774: ONE LOCK FOR ALL OF THE MODULE STATE.
 *
 * Measured gap: g_hide_rec[] had no lock at all. Two concurrent hide calls
 * could (a) hand out the same free slot, (b) each allocate a zero page and have
 * the second overwrite the first -- leaking a contiguous frame per race -- and
 * (c) leave a record visible to the process-exit walker with gpa written and
 * had_page not yet set, so the walker would restore the wrong page.
 *
 * The first attempt used ExAcquireFastMutex, not a spinlock, on the reasoning
 * that "every entry point already refuses to run above PASSIVE, and the critical
 * section does NPT remaps and pool allocation, which must not happen at raised
 * IRQL". That reasoning was right about the REQUIREMENT and wrong about the
 * PRIMITIVE: a FastMutex *creates* the raised IRQL it was supposed to avoid.
 * 9.775 replaced it with an ERESOURCE. See the note below.
 */
/*
 * 9.775: ERESOURCE, NOT FAST_MUTEX -- AND THE REASON IS THE WHOLE POINT.
 *
 * 9.774 used ExAcquireFastMutex, which raises IRQL to APC_LEVEL for the whole
 * critical section. The body it protects calls a chain of functions that each
 * begin with `if (KeAreAllApcsDisabled()) return 0;` -- and under the mutex that
 * predicate is TRUE, because the mutex is what made it true. Measured
 * consequences, all from the same lock:
 *
 *   yghv_xp_va_executable      -> -1  => grade UNKNOWN => hide refused (risk=3)
 *   yghv_protect_npt_split_4k  -> 0   => reason=5
 *   yghv_protect_npt_remap_flags -> 0 => reason=6/7
 *   yghv_mem_read (PTE engine) -> STATUS_INVALID_DEVICE_STATE => falls back to
 *     the API engine, i.e. MmCopyVirtualMemory, at APC_LEVEL -- which is the
 *     path 9.735 recorded as "can walk straight into an unmapped kernel address
 *     with no handler". That is the freeze: 17:11:22 and 18:20:44 both ended in
 *     an unexpected shutdown with NO bugcheck (6008 without 1001), which is what
 *     a wedged machine looks like rather than a crashed one.
 *
 * So the lock must serialize WITHOUT raising IRQL. An ERESOURCE does exactly
 * that: ExAcquireResourceExclusiveLite waits, and a wait cannot happen at raised
 * IRQL, so it leaves us at PASSIVE where every guarded callee is happy.
 *
 * Why not "move the PASSIVE work outside the lock": that splits hide into a
 * grade-then-publish sequence and opens a window where two threads grade the
 * same page and both proceed. Serialization is the correct property here; the
 * mistake was the primitive, not the extent.
 *
 * The entry points still refuse when KeAreAllApcsDisabled() is true, BEFORE
 * acquiring: an ERESOURCE may only be acquired at PASSIVE_LEVEL, so that check
 * is what makes the acquire legal rather than merely polite.
 */
static ERESOURCE       g_hide_lock;
static int             g_hide_lock_ready;

static uint64_t        g_hide_installs;
static uint64_t        g_hide_restores;
static uint64_t        g_hide_failures;
/* 9.765: the last executability grade, as a number. "refused for exec risk" does
 * not say WHICH signal fired, and the two lead to different fixes. */
static uint64_t        g_hide_last_risk = 0xFFFFFFFFull;

uint64_t yghv_hide_count(void) {
    return (uint64_t)InterlockedCompareExchange(&g_hide_count, 0, 0);
}

uint64_t yghv_hide_zero_page(void) {
    return g_hide_zero_spa;
}

/*
 * Get (or create) the shared zero page.
 *
 * Returned frame is page-aligned, zero-filled by construction, contiguous (so a
 * later remap cannot tear it), and registered as ours. All three matter: a
 * non-contiguous frame makes MmGetPhysicalAddress a half-truth, and an
 * unregistered frame is refused by the view layer for good reason.
 */
static int yghv_hide_zero_page_get(void) {
    PHYSICAL_ADDRESS hi;
    PVOID va;
    uint64_t spa;

    if (g_hide_zero_spa != 0)
        return 1;

    /*
     * 9.774: NO IRQL TEST HERE.
     *
     * This function is only reached from yghv_hide_page_locked(), i.e. while
     * the module lock is held. The test was removed because under 9.774's
     * FastMutex it measured our own lock: holding one raises IRQL to APC_LEVEL,
     * which makes KeAreAllApcsDisabled() TRUE, so every allocation was refused
     * with reason=1. Measured on the first run after adding the lock:
     *
     *     hidepage hide: ... ok=0 reason=1 live=0
     *
     * 9.775 moved the lock to an ERESOURCE, so the predicate would no longer be
     * true here -- but the test STAYS OUT, because the rule it encodes belongs at
     * the entry point: the caller IRQL is checked once, before the acquire, and
     * a second check deeper in the call chain can only report something other
     * than what the caller was promised.
     */

    /* Same <4GB ceiling the rest of this driver allocates under. */
    hi.QuadPart = 0xFFFFFFFFULL;
    va = MmAllocateContiguousMemory(PAGE_SIZE, hi);
    if (va == NULL) {
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    RtlZeroMemory(va, PAGE_SIZE);

    spa = (uint64_t)MmGetPhysicalAddress(va).QuadPart & ~(uint64_t)0xFFFULL;
    if (spa == 0) {
        MmFreeContiguousMemory(va);
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    if (!yghv_view_init() || !yghv_view_own_frame(spa, YGHV_HIDE_TAG)) {
        MmFreeContiguousMemory(va);
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    g_hide_zero_va = va;
    g_hide_zero_spa = spa;

    /* 2026-12-26: the writable sink used by the NPF write-fault redirect. */
    {
        PVOID sva = MmAllocateContiguousMemory(PAGE_SIZE, hi);
        uint64_t sspa;
        if (sva != NULL) {
            RtlZeroMemory(sva, PAGE_SIZE);
            sspa = (uint64_t)MmGetPhysicalAddress(sva).QuadPart & ~(uint64_t)0xFFFULL;
        } else sspa = 0;
        if (sva == NULL || sspa == 0) {
            if (sva != NULL) MmFreeContiguousMemory(sva);
            (void)yghv_view_disown_frame(g_hide_zero_spa);
            MmFreeContiguousMemory(g_hide_zero_va);
            g_hide_zero_va = NULL;
            g_hide_zero_spa = 0;
            InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
            return 0;
        }
        g_hide_sink_va = sva;
        g_hide_sink_spa = sspa;
    }
    return 1;
}

/*
 * 9.774: called from DriverEntry before anything can reach the device or the
 * registry channel. Until it runs, the entry points refuse rather than use an
 * uninitialised mutex.
 */
void yghv_hide_init(void) {
    if (g_hide_lock_ready)
        return;
    /* 9.775: ERESOURCE keeps us at PASSIVE. See the note above g_hide_lock. */
    ExInitializeResourceLite(&g_hide_lock);
    g_hide_lock_ready = 1;
}

static yghv_hide_rec_t *yghv_hide_find(uint64_t page) {
    int i;
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (g_hide_rec[i].had_page && g_hide_rec[i].gpa == page)
            return &g_hide_rec[i];
    }
    return NULL;
}

static yghv_hide_rec_t *yghv_hide_free_slot(void) {
    int i;
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (!g_hide_rec[i].had_page)
            return &g_hide_rec[i];
    }
    return NULL;
}

/* 2026-12-26: the flag word to hand back to yghv_protect_npt_remap_flags for a
 * raw entry recorded at hide time. The low 12 bits carry the attribute set;
 * bit 63 (NX) is NOT in those 12 bits and used to be dropped on unhide, so a
 * non-executable page came back executable. Keep NX too. */
static uint64_t yghv_hide_entry_flags(uint64_t raw)
{
    uint64_t f = raw & 0xFFFULL;
    if (f == 0)
        f = NPT_4K_PAGE_FLAGS;
    return f | (raw & NPT_PERM_NX);
}

static int yghv_hide_page_locked(uint64_t gpa, uint64_t va, uint64_t pid, uint64_t decoy_spa_hint,
                   uint64_t *why) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    uint64_t orig_spa = 0;
    uint64_t orig_entry = 0;
    uint64_t orig_alt_entry = 0;
    uint64_t zero_spa;
    yghv_hide_rec_t *rec;

    if (why) *why = YGHV_HIDE_OK;

    if (page == 0) {
        if (why) *why = YGHV_HIDE_BAD_ARG;
        return 0;
    }

    /*
     * 9.766: SYSTEM PROCESSES ARE REFUSED BY NAME.
     *
     * A hidden page returns zeroes. If one of those pages belongs to the kernel
     * -- and pid 4's address space is entirely kernel -- then every kernel read
     * of it returns zero, and the first pointer read from it is dereferenced as
     * NULL. That is not a probe we get to make on the operator's machine.
     *
     * This guard was LOST when hide_page grew its va/pid parameters in 9.765:
     * the pid arrived and nothing checked it. Restored here, and it is checked
     * before anything is allocated, split or recorded.
     */
    if (pid == 0 || pid == 4) {
        if (why) *why = YGHV_HIDE_BAD_ARG;
        return 0;
    }

    /* Already hidden: idempotent success, and say so by returning the zero page
     * in the record rather than re-programming (a second remap of the same page
     * would overwrite orig_spa with the zero frame and lose the real one). */
    rec = yghv_hide_find(page);
    if (rec != NULL) {
        if (why) *why = YGHV_HIDE_OK;
        return 1;
    }

    if (!yghv_hide_zero_page_get()) {
        if (why) *why = YGHV_HIDE_ZERO_FAIL;
        return 0;
    }
    zero_spa = g_hide_zero_spa;

    /*
     * A caller may nominate its own decoy frame; if it does, it must own it.
     * An unregistered frame is refused by yghv_view_own_frame's registry, so
     * this is the same rule the view path applies -- stated here because the
     * hint is an input and inputs get trusted by mistake.
     */
    if (decoy_spa_hint != 0) {
        uint64_t hint = decoy_spa_hint & ~(uint64_t)0xFFFULL;
        if (hint == 0 || !yghv_view_is_owned(hint)) {
            if (why) *why = YGHV_HIDE_ZERO_FAIL;
            return 0;
        }
        zero_spa = hint;
    }

    rec = yghv_hide_free_slot();
    if (rec == NULL) {
        if (why) *why = YGHV_HIDE_FULL;
        return 0;
    }

    /* ---- 0. would a fetch land in this page? DECIDED BEFORE ANY WRITE ---- */
    /*
     * 9.765. Two failure modes, and the second is the one people miss:
     *
     *   - the page itself is executable: blanking it means a fetch decodes 0x00
     *     bytes as 'add [rax], al'. This tree has no ALLOW loop for that (9.450b).
     *   - the page BELOW it is executable: an instruction may start in that
     *     page's last 15 bytes and finish inside this one, so blanking THIS page
     *     corrupts an instruction issued from the neighbour.
     *
     * The verdict is static on purpose. Doing it at #NPF time (the way hyper-reV
     * does) would put a control-flow decision in the NPF path, and 9.416 / 9.757
     * are what that costs here.
     *
     * NOTHING HAS BEEN WRITTEN AT THIS POINT, so a refusal costs nothing to undo:
     * no split, no remap, no record. That ordering is the whole reason this block
     * sits above the split rather than beside the remap.
     */
    {
        uint64_t xdetail[2] = { 0, 0 };
        int risk = yghv_xpage_grade(page, (uint32_t)pid, va, xdetail);

        InterlockedExchange64((volatile LONG64 *)&g_hide_last_risk, (LONG64)risk);

        if (risk != YGHV_XPAGE_SAFE) {
            /*
             * 9.776: "THE OWNER IS GONE" GETS ITS OWN REASON CODE.
             *
             * Both cases refuse, and refusing is correct either way, but they are
             * not the same event and the caller cannot act on them the same way.
             * EXEC_RISK means "this page might be executed; do not blank it".
             * OWNER_GONE means "there is nothing left to hide" -- the process that
             * owned the frame has exited, and 9.767's exit callback has already
             * given its pages back.
             *
             * Folding them together is how a caller ends up retrying a finished
             * situation, or reading a normal shutdown as a safety refusal.
             */
            if (risk == YGHV_XPAGE_SHARED) {
                if (why) *why = YGHV_HIDE_SHARED_PAGE;
                InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
                yghv_trace_u64("hide refused, shared frame pid", pid);
                return 0;
            }
            if (risk == YGHV_XPAGE_OWNER_GONE) {
                if (why) *why = YGHV_HIDE_OWNER_GONE;
                InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
                yghv_trace_u64("hide refused, owner gone pid", pid);
                return 0;
            }
            if (why) *why = YGHV_HIDE_EXEC_RISK;
            /* Keep the grade and the two entries for the caller: "refused" without
             * the reason is the shape this project has paid for repeatedly. */
            InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
            yghv_trace_u64("hide refused, exec risk", (UINT64)risk);
            yghv_trace_u64("hide refused, this entry", xdetail[0]);
            yghv_trace_u64("hide refused, prev entry", xdetail[1]);
            return 0;
        }
    }

    /*
     * 9.777: AN IMAGE-BACKED PAGE IS NEVER OURS TO BLANK, EVEN WHEN THE GRADER
     * SAYS SAFE.
     *
     * Measured cost of not having this check: the module BASE of powershell.exe
     * was graded SAFE (it is inside the image but in no section, and that used to
     * mean "not executable"), was blanked, and every powershell.exe on the machine
     * then failed with "Exec format error". The frame was an image page, shared by
     * every process that loads that file, so one NPT leaf blanked the code page
     * for all of them. Stopping the driver restored PowerShell immediately, which
     * is what made the cause certain.
     *
     * WHY THE RANGE TEST AND NOT A VAD WALK
     *   The precise question is "is this frame mapped by more than one address
     *   space", and answering it needs the VAD/section tree, which this tree has
     *   no offsets for. What it does have is the image range: EPROCESS.SectionBase
     *   plus the parsed SizeOfImage. A VA inside that range belongs to an image,
     *   and image pages are shared by construction -- the loader maps one copy per
     *   file and every process points at the same frames.
     *
     *   So the test is conservative in the right direction: it refuses everything
     *   image-backed (correct) and does not refuse private anonymous pages (which
     *   is where hide is actually useful). Shared *data* sections remain a gap --
     *   stated here rather than papered over, because a range test cannot see them.
     */
    /*
     * 9.779: THE IMAGE TEST IS NO LONGER HERE.
     *
     * It moved to yghv_hide_page, before the lock, and it now asks every loaded
     * module instead of the main image only. See the note at its new site for the
     * measurement that forced both changes: in the locked body the range test was
     * false by construction (grade only says SAFE for VAs outside that range), and
     * the main image's range cannot see a DLL's pages at all -- which are the
     * pages that took the machine down in 9.777.
     *
     * This position is kept as a comment rather than deleted silently: a reader
     * looking for the guard will look here first, find nothing, and needs to know
     * where it went and why it could not stay.
     */

    /* ---- 1. split first: a write to a large entry has 2MB granularity ---- */
    if (!yghv_protect_npt_split_4k(page)) {
        if (why) *why = YGHV_HIDE_SPLIT_FAIL;
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }
    /* 2026-12-26: split the alt table through the PASSIVE (alloc-origin) path
     * as well. The island-safe path took one page from the shared reserve pool
     * per hidden 2MB region and unhide never gave it back; this path allocates
     * normally and merge returns it, so hiding consumes no reserve page. */
    if (!yghv_protect_npt_split_4k_alt(page)) {
        if (why) *why = YGHV_HIDE_SPLIT_FAIL;
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    /* ---- 2. record what is there BEFORE changing it ---- */
    orig_entry = yghv_protect_npt_read_entry(page, 0);
    orig_spa = orig_entry & YGHV_HIDE_SPA_MASK;
    orig_alt_entry = yghv_protect_npt_read_entry(page, 1);

    rec->gpa = page;
    rec->pid = pid;   /* 9.767: who to give it back to when they exit */
    rec->orig_spa = orig_spa;
    rec->orig_entry = orig_entry;
    rec->orig_alt_entry = orig_alt_entry;
    /* 2026-12-26: publish BEFORE the leaves change. The #NPF write path asks
     * this table whether the page is hidden; a store that slips in between
     * the leaf switch and the old late publish used to fall into the heal
     * path and turn the hidden leaf into a writable shared zero page. */
    InterlockedExchange64((volatile LONG64 *)&rec->had_page, 1);

    /* ---- 3. main table ---- */
    if (!yghv_protect_npt_remap_flags(page, zero_spa, 0, YGHV_HIDE_RO_FLAGS)) {
        InterlockedExchange64((volatile LONG64 *)&rec->had_page, 0);
        if (why) *why = YGHV_HIDE_MAIN_FAIL;
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    /* ---- 4. alt table; on failure put the main table back ---- */
    if (!yghv_protect_npt_remap_flags(page, zero_spa, 1, YGHV_HIDE_RO_FLAGS)) {
        (void)yghv_protect_npt_remap_flags(page, orig_spa, 0, yghv_hide_entry_flags(orig_entry));
        InterlockedExchange64((volatile LONG64 *)&rec->had_page, 0);
        if (why) *why = YGHV_HIDE_ALT_FAIL;
        InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
        return 0;
    }

    /* ---- 5. read both back. The measurement, not the return code. ---- */
    {
        uint64_t main_now = yghv_protect_npt_read_entry(page, 0) & YGHV_HIDE_SPA_MASK;
        uint64_t alt_now = yghv_protect_npt_read_entry(page, 1) & YGHV_HIDE_SPA_MASK;

        if (main_now != zero_spa || alt_now != zero_spa) {
            yghv_trace_u64("hide verify failed main_now", main_now);
            yghv_trace_u64("hide verify failed alt_now", alt_now);
            yghv_trace_u64("hide verify failed zero_spa", zero_spa);
            (void)yghv_protect_npt_remap_flags(page, orig_spa, 0, yghv_hide_entry_flags(orig_entry));
            (void)yghv_protect_npt_remap_flags(page, orig_spa, 1, yghv_hide_entry_flags(orig_alt_entry));
            InterlockedExchange64((volatile LONG64 *)&rec->had_page, 0);
            if (why) *why = YGHV_HIDE_VERIFY_FAIL;
            InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
            return 0;
        }
    }

    InterlockedIncrement(&g_hide_count);
    InterlockedIncrement64((volatile LONG64 *)&g_hide_installs);
    return 1;
}

static int yghv_unhide_page_locked(uint64_t gpa, uint64_t *why) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    yghv_hide_rec_t *rec;

    if (why) *why = YGHV_HIDE_OK;


    rec = yghv_hide_find(page);
    if (rec == NULL) {
        if (why) *why = YGHV_HIDE_NOT_FOUND;
        return 0;
    }

    /*
     * 9.766: PUT BACK THE ORIGINAL ATTRIBUTES, NOT THE DEFAULT ONES.
     *
     * yghv_protect_npt_remap() always programs NPT_4K_PAGE_FLAGS, which is
     * WRITABLE. Using it here would take a page that was read-only before the
     * hide and hand it back writable -- a silent change of protection state that
     * nobody asked for, on a page somebody chose to hide precisely because it
     * mattered.
     *
     * The raw entry was recorded at hide time for exactly this reason. Its low
     * 12 bits are the attribute set; take them from there and let the map
     * function write them back.
     */
    {
        /* 2026-12-26: each table is restored from ITS OWN raw entry (the alt
         * table was split from the same large page, so its leaf flag word can
         * differ from main's); flags keep the recorded NX bit. */
        uint64_t main_flags = yghv_hide_entry_flags(rec->orig_entry);
        uint64_t alt_flags = yghv_hide_entry_flags(rec->orig_alt_entry);

        if (!yghv_protect_npt_remap_flags(page, rec->orig_spa, 0, main_flags)) {
            if (why) *why = YGHV_HIDE_MAIN_FAIL;
            return 0;
        }
        if (!yghv_protect_npt_remap_flags(page, rec->orig_spa, 1, alt_flags)) {
            if (why) *why = YGHV_HIDE_ALT_FAIL;
            return 0;
        }
    }

    {
        uint64_t main_now = yghv_protect_npt_read_entry(page, 0) & YGHV_HIDE_SPA_MASK;
        uint64_t alt_now = yghv_protect_npt_read_entry(page, 1) & YGHV_HIDE_SPA_MASK;
        if (main_now != rec->orig_spa || alt_now != rec->orig_spa) {
            if (why) *why = YGHV_HIDE_VERIFY_FAIL;
            return 0;
        }
    }

    rec->had_page = 0;
    InterlockedDecrement(&g_hide_count);
    InterlockedIncrement64((volatile LONG64 *)&g_hide_restores);
    /* 2026-12-26: give the split page table back once the page is restored.
     * A hide splits the containing 2MB region in both tables; without the
     * merge each hidden region permanently removed one PT page from the
     * reserve pool (unload reported reserve pages left 0x1fe instead of
     * 0x200). Merge is best-effort: a region that cannot merge right now
     * (another page in it is referenced) simply stays split and its later
     * merge/unload reclaims it. */
    (void)yghv_protect_npt_try_merge_2mb(page, 0);
    (void)yghv_protect_npt_try_merge_2mb(page, 1);
    return 1;
}

/*
 * Unload path. Restores every hidden page and then gives the zero frame back.
 *
 * ORDER IS LOAD-BEARING: an NPT leaf that still points at the zero page after
 * the zero page is freed is a live leaf into released memory -- the 0x1C7
 * mechanism -- and it would be reached by the guest long after we are gone.
 * So: restore all leaves, then disown, then free.
 */
/*
 * 9.767: THE OWNER DIED; TAKE THE PAGE BACK BEFORE SOMEBODY ELSE GETS IT.
 *
 * This is the gap 9.766 wrote down as known: hide is only meaningful while the
 * frame still belongs to the process it was hidden from. Once that process is
 * gone the memory manager may reassign the physical page, and a stale "reads as
 * zero" leaf then corrupts the new owner -- silently, from a place with none of
 * our frames on the stack.
 *
 * Called from the process-exit notify path, which is PASSIVE_LEVEL, so the NPT
 * remap (and its TLB flush) is allowed here.
 *
 * Order matters: restore the mapping FIRST, free the record SECOND. If a restore
 * fails we leave the record in place, so release_all can try again at unload and
 * the page is never quietly forgotten while still blanked.
 */
int yghv_hide_release_for_pid(uint64_t pid) {
    int i;
    int restored = 0;
    uint64_t why = 0;

    if (pid == 0)
        return 0;
    if (KeAreAllApcsDisabled())
        return 0;
    if (!g_hide_lock_ready)
        return 0;

    /* 9.774: the walker reads the records while other threads may be writing
     * them, so it takes the same lock as the writers.
     * 9.775: ERESOURCE, so the unhide body inside still runs at PASSIVE. */
    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (!g_hide_rec[i].had_page)
            continue;
        if (g_hide_rec[i].pid != pid)
            continue;
        if (yghv_unhide_page_locked(g_hide_rec[i].gpa, &why))
            restored += 1;
    }
    ExReleaseResourceLite(&g_hide_lock);

    return restored;
}

void yghv_hide_release_all(void) {
    int i;
    int still_hidden = 0;
    uint64_t why = 0;

    if (KeAreAllApcsDisabled())
        return;
    if (!g_hide_lock_ready)
        return;

    /* 9.774: hold the lock across the whole sweep so no record can be added or
     * removed between the had_page test and the unhide that follows it. */
    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (!g_hide_rec[i].had_page)
            continue;
        if (!yghv_unhide_page_locked(g_hide_rec[i].gpa, &why))
            still_hidden += 1;
    }
    ExReleaseResourceLite(&g_hide_lock);

    /*
     * 9.765: THE ZERO PAGE IS ONLY GIVEN BACK WHEN NOTHING POINTS AT IT ANY MORE.
     *
     * The first version freed it unconditionally after trying to unhide, and the
     * first unload with a hidden page measured 'hide live at unload = 0x1' -- one
     * page was still blanked when the frame behind it was released. That is
     * exactly the shape 9.571 recorded: an NPT leaf pointing at a frame we have
     * given back, reached by the guest long after the driver is gone.
     *
     * So the frame is released ONLY when every recorded page came back. If any
     * unhide failed, the frame is deliberately leaked -- a leaked page costs
     * memory; a dangling leaf costs a bugcheck, and the memory is the cheaper of
     * the two by a wide margin.
     *
     * The count is reported through g_hide_failures so the unload trace says which
     * of the two outcomes happened instead of leaving the reading ambiguous.
     */
    if (still_hidden == 0) {
        if (g_hide_zero_spa != 0) {
            (void)yghv_view_disown_frame(g_hide_zero_spa);
            if (g_hide_zero_va != NULL)
                MmFreeContiguousMemory(g_hide_zero_va);
            g_hide_zero_va = NULL;
            g_hide_zero_spa = 0;
        }
        /* 2026-12-26: the writable sink is referenced only during a one-instruction
         * write redirect; nothing points at it here. */
        if (g_hide_sink_va != NULL) {
            MmFreeContiguousMemory(g_hide_sink_va);
            g_hide_sink_va = NULL;
            g_hide_sink_spa = 0;
        }
    } else {
        /* Leak on purpose, and make it visible. */
        InterlockedExchangeAdd64((volatile LONG64 *)&g_hide_failures,
                                 (LONG64)still_hidden);
    }
}

/*
 * 9.775: AN ERESOURCE HAS A LIFETIME THAT A FASTMUTEX DOES NOT.
 *
 * ExInitializeFastMutex allocates nothing, so 9.774's version needed no teardown
 * and the unload path was correct by accident. ExInitializeResourceLite puts the
 * resource on a system-wide list; leaving it there after the image is gone gives
 * the kernel a pointer into released memory -- the same class of defect as the
 * dangling NPT leaf this file already guards against, one layer up.
 *
 * Called from DriverUnload AFTER yghv_hide_release_all(), which is the last
 * consumer. The ready flag is cleared so any straggling entry point refuses with
 * YGHV_HIDE_NOT_READY instead of touching a deleted resource.
 */
void yghv_hide_teardown(void) {
    if (!g_hide_lock_ready)
        return;
    g_hide_lock_ready = 0;
    ExDeleteResourceLite(&g_hide_lock);
}

uint64_t yghv_hide_last_risk(void) {
    return g_hide_last_risk;
}

void yghv_hide_stats(uint64_t *installs, uint64_t *restores,
                     uint64_t *failures, uint64_t *live) {
    if (installs) *installs = g_hide_installs;
    if (restores) *restores = g_hide_restores;
    if (failures) *failures = g_hide_failures;
    if (live)     *live = (uint64_t)InterlockedCompareExchange(&g_hide_count, 0, 0);
}

/*
 * 9.774: THE PUBLIC ENTRY POINTS TAKE THE LOCK; THE BODY ASSUMES IT.
 *
 * Split rather than nested: neither FastMutex nor an exclusive ERESOURCE is
 * recursive, so a release path that holds the lock and calls the public unhide
 * would deadlock against itself. Every internal caller uses the _locked form,
 * every external caller uses these.
 */
int yghv_hide_page(uint64_t gpa, uint64_t va, uint64_t pid, uint64_t decoy_spa_hint,
                   uint64_t *why) {
    int ok;

    if (!g_hide_lock_ready) {
        if (why) *why = YGHV_HIDE_NOT_READY;
        return 0;
    }
    /* 9.775: this check is what makes the acquire LEGAL, not merely polite: an
     * ERESOURCE may only be acquired at PASSIVE_LEVEL. It also keeps the
     * "wrong IRQL" answer a reason code instead of a hang. */
    if (KeAreAllApcsDisabled()) {
        if (why) *why = YGHV_HIDE_IRQL;
        return 0;
    }
    /*
     * 9.778: THE SHARING WALK IS NOT CALLED HERE. MEASURED, TWICE, AND IT DOES
     * NOT HOLD UP.
     *
     * The intent: refuse a frame that a second address space also maps, closing
     * the shared-DATA half of 9.777. The query exists (yghv_xpage_frame_shared_for)
     * and it answers correctly when it can answer at all -- a frame mapped by two
     * live pids comes back SHARED and is refused with reason 14, verified.
     *
     * What it cannot do is answer reliably for the common case. With ~150 address
     * spaces on this machine, yghv_pt_reverse spends its 32768-table budget before
     * finishing, and then it must say UNKNOWN. Measured, with the walk called from
     * here:
     *
     *   private frame of a LIVE process -> "share walk -> unknown" -> refused
     *   same frame, hand-run "pt rev"    -> 1 hit, correct pid     -> would be fine
     *
     * So the SAME frame gets a different answer depending on who asks and when,
     * because the budget is marginal: the walk sometimes finishes and sometimes
     * not. Wiring it in means a private page is refused whenever the sweep runs
     * short -- which on this machine is most of the time.
     *
     * That is not a tuning problem I can close by moving the call or raising the
     * budget: the budget exists because a full sweep of every address space is
     * genuinely expensive, and hide is a per-page request. Answering "is this
     * frame exclusive" cheaply needs a different question -- the frame's own PFN
     * entry or prototype PTE share count -- not a whole-machine reverse walk.
     *
     * So: 9.777's image-range guard stays (cheap, exact, covers the pages that
     * actually self-harm), and the shared-data guard stays unwired with its reason
     * recorded here and in 9.778. A guard that refuses the normal case is worse
     * than a documented gap, because it makes the feature useless while looking
     * like it is protecting something.
     */

    /*
     * 9.779: AN IMAGE-BACKED VA IS NOT OURS TO BLANK -- ASKED BEFORE THE LOCK,
     * OF THE MODULE LIST RATHER THAN THE MAIN IMAGE, AND ONLY ONCE.
     *
     * 9.777 put this test INSIDE the locked body and against the MAIN image
     * range. Measured, that combination could never fire: yghv_xpage_grade only
     * returns SAFE when the VA is OUTSIDE [SectionBase, +SizeOfImage), so by the
     * time the old test ran, its range test was false by construction. HANDOFF
     * carries zero 'reason=13' readings and the 9.777 replay recorded reason=10,
     * i.e. the UNKNOWN fold, not this guard.
     *
     * The range was also the wrong range. A VA inside kernel32/ntdll is BELOW the
     * main image's base, so it answered 'outside the image' -> not executable ->
     * SAFE. Those are image pages: one copy per file, mapped by every process that
     * loads it. Measured read-only on image 45ca59e1: kernel32's .text first page
     * came back grade=0(SAFE) image=1(INSIDE KERNEL32.DLL). 9.777 blanked one
     * powershell.exe code page and every powershell.exe on the machine failed with
     * 'Exec format error'; the same mistake aimed at kernel32 is wider.
     *
     * So the question moved here: before the lock (the walk reads the target's PEB
     * and needs PASSIVE, like the entry point's own IRQL check), and against every
     * loaded module instead of one image.
     *
     * WHY -1 IS NOT A REFUSAL
     *   image_owner returns 1 inside / 0 outside / -1 could not tell. -1 means the
     *   PEB or the list could not be read, which is exactly the case
     *   yghv_xpage_grade already answers: it asks the same process and returns
     *   OWNER_GONE or UNKNOWN, and both refuse. Turning -1 into a refusal here
     *   would duplicate that answer AND would refuse every hide on a process whose
     *   PEB we merely failed to parse -- 9.778's 'a guard that refuses the normal
     *   case'. The one thing -1 must never do is become 0 and mean 'private'; it
     *   does not, because the grade path still has to say yes.
     */
    if (pid != 0 && va != 0) {
        uint64_t img_base = 0;
        uint64_t img_size = 0;
        char img_name[24];
        int own;

        own = yghv_xpage_image_owner((uint32_t)pid, va, &img_base, &img_size,
                                     img_name, (uint32_t)sizeof(img_name));
        if (own == YGHV_XP_IMG_INSIDE) {
            if (why) *why = YGHV_HIDE_IMAGE_PAGE;
            InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
            yghv_trace_u64("hide refused, image-backed va", va);
            yghv_trace_u64("hide refused, image base", img_base);
            yghv_trace_u64("hide refused, image size", img_size);
            return 0;
        }
        yghv_trace_u64("hide image owner answer (1 in / 0 out / -1 unknown)",
                       (UINT64)(int64_t)own);
    }

    /*
     * 9.780: THE SHARED-DATA HALF, AND WHY IT IS NOW CHEAP ENOUGH TO ASK.
     *
     * 9.778 measured the whole-machine reverse walk from this exact position and
     * refused to wire it: a private frame came back UNKNOWN while a hand-run
     * 'pt rev' answered one hit, because 32768 tables cannot cover 150+ address
     * spaces on a per-page call. Re-measured this round WITH a pid hint: 0 hits,
     * 135 address spaces entered, TABLE_FULL. The hint reorders the scan; it does
     * not buy budget. So that route is closed for a structural reason, not for
     * lack of effort.
     *
     * What replaced it is one leaf read in the target's own page table: a
     * section-backed page carries bit 62. Measured (9.780), eight samples incl.
     * a CROSS-PROCESS pair on the same frame -- private 0, image 0, file MMF 1,
     * anonymous section 1, and both pids of one shared frame 1.
     *
     * Image pages read 0 on that bit, so this does not duplicate the 9.779 guard:
     * the module range catches images, this catches sections. A page can be
     * caught by either; both refuse with their own reason code, and 14 says
     * 'another address space may map this', which is the fact, not the mechanism.
     *
     * KNOWN GAP: a private page shared by COPY (not via a section) is invisible
     * to both tests. That needs PFN reference counts, which is new offsets -- the
     * decision 9.778 deferred and this round did not take.
     */
    if (pid != 0 && va != 0) {
        int backed = yghv_xpage_va_section_backed((uint32_t)pid, va);

        if (backed == 1) {
            if (why) *why = YGHV_HIDE_SHARED_PAGE;
            InterlockedIncrement64((volatile LONG64 *)&g_hide_failures);
            yghv_trace_u64("hide refused, section-backed va", va);
            yghv_trace_u64("hide refused, section-backed gpa", gpa);
            return 0;
        }
        yghv_trace_u64("hide section-backed answer (1 yes / 0 no / -1 unknown)",
                       (UINT64)(int64_t)backed);
    }

    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);
    ok = yghv_hide_page_locked(gpa, va, pid, decoy_spa_hint, why);
    ExReleaseResourceLite(&g_hide_lock);
    return ok;
}

int yghv_unhide_page(uint64_t gpa, uint64_t *why) {
    int ok;

    if (!g_hide_lock_ready) {
        if (why) *why = YGHV_HIDE_NOT_READY;
        return 0;
    }
    /* 9.775: see the note in yghv_hide_page -- the ERESOURCE acquire requires
     * PASSIVE, so this refusal is a precondition, not a courtesy. */
    if (KeAreAllApcsDisabled()) {
        if (why) *why = YGHV_HIDE_IRQL;
        return 0;
    }
    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);
    ok = yghv_unhide_page_locked(gpa, why);
    ExReleaseResourceLite(&g_hide_lock);
    return ok;
}

/*
 * 2026-12-26: ISLAND-SAFE (DISPATCH, GIF=0, lock-free) handlers for guest writes
 * to a hidden page.
 *
 * What was wrong: the hidden leaf is read-only, so a guest store to it raised
 * #NPF; the NPF handler did not know the page and its NONE+write fallback called
 * yghv_protect_heal_page_bare(), which made the leaf PRESENT|WRITABLE while it
 * still pointed at the SHARED zero frame. The store then landed in the zero
 * page (9.766''s pollution) and the hidden page stopped being read-only: the
 * next reader of any hidden page saw whatever was written there.
 *
 * The write is now served for exactly one instruction: the leaf is pointed at a
 * private writable sink page, TF is set, and the #DB handler calls
 * yghv_hide_rehide_bare() to zero the sink and put the read-only zero-page leaf
 * back. Reads still return zeroes, stores are discarded, and the shared zero
 * frame is never writable.
 */
int yghv_hide_write_fault_bare(uint64_t gpa)
{
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int i;

    if (page == 0 || g_hide_sink_spa == 0)
        return 0;
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (InterlockedCompareExchange64((volatile LONG64 *)&g_hide_rec[i].had_page, 0, 0) != 0 &&
            g_hide_rec[i].gpa == page) {
            return yghv_protect_npt_map_bare(page, g_hide_sink_spa, NPT_4K_PAGE_FLAGS);
        }
    }
    return 0;
}

int yghv_hide_rehide_bare(uint64_t gpa)
{
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    volatile uint64_t *sink;
    uint32_t k;
    int i;

    if (page == 0 || g_hide_zero_spa == 0 || g_hide_sink_va == NULL)
        return 0;
    for (i = 0; i < YGHV_HIDE_MAX_PAGES; i++) {
        if (InterlockedCompareExchange64((volatile LONG64 *)&g_hide_rec[i].had_page, 0, 0) != 0 &&
            g_hide_rec[i].gpa == page) {
            /* discard what the single store wrote into the sink */
            sink = (volatile uint64_t *)g_hide_sink_va;
            for (k = 0; k < PAGE_SIZE / sizeof(uint64_t); k++)
                sink[k] = 0;
            return yghv_protect_npt_map_bare(page, g_hide_zero_spa,
                                            YGHV_HIDE_RO_FLAGS | (1ULL << 5) | (1ULL << 6));
        }
    }
    return 0;
}