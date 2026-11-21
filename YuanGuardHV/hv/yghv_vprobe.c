/*
 * yghv_vprobe.c — 9.636: does a per-CR3 NPT choice actually change what a
 * KERNEL-MODE read sees? See common/yghv_vprobe.h for the question and the
 * reason 9.635's answer ("per-CR3 cannot reach a kernel enumeration") does not
 * hold on this box (KVA shadow off => one shared kernel half => the GPA of a
 * kernel read is the same in every process; only the TABLE differs).
 *
 * Two frames, one GPA
 * -------------------
 *   real frame  : MmAllocateContiguousMemory, filled REAL_MAGIC + i
 *   decoy frame : MmAllocateContiguousMemory, filled DECOY_MAGIC + i
 *   yghv_view_add(gpa=real_pa, real_spa=real_pa, decoy_spa=decoy_pa)
 *
 * The probe reads through the real frame's kernel VA, so the GPA is the real
 * frame's PA in every process; which FRAME answers is decided by the NPT the
 * VCPU was started on. Nothing else in the system is split, so a mistake here
 * cannot corrupt anything but this probe.
 *
 * Why a page of its own
 * --------------------
 * Splitting an NPT leaf 4K-splits the 2MB mapping it lives in, and the state
 * below must never share a page with the frames being pointed at: g_vp is
 * page-exact with a separation page, the same rule mem_view.c learned in 9.365
 * (thirteen symbols on one page, hiding the table hid the counters that said
 * whether the table was installed).
 */

#include "yghv_vprobe.h"
#include "mem_view.h"
#include "mem_pa.h"

#define VP_REAL_MAGIC   YGHV_VPROBE_REAL_MAGIC
#define VP_DECOY_MAGIC  YGHV_VPROBE_DECOY_MAGIC
#define VP_WRITE_MAGIC  YGHV_VPROBE_WRITE_MAGIC

/*
 * 9.639: the forced-table flag the prepare path reads every exit.
 *
 * Kept out of g_vp on purpose: the island reads this on the exit path and g_vp
 * is the page that also holds the frame addresses the experiment is about.
 * One read of a plain global costs less than a cross-page dependency here.
 */
volatile LONG   g_vp_force_view = -1;
volatile LONG64 g_vp_force_hits;

typedef struct {
    volatile LONG up;
    volatile LONG ab_runs;
    volatile LONG ab_fail;
    volatile LONG obs_on;
    uint64_t real_va;
    uint64_t real_pa;      /* also the GPA that gets split */
    uint64_t decoy_va;
    uint64_t decoy_pa;
    uint64_t obs_cr3;
    uint64_t last_flags;
    uint64_t atl_delta;    /* pick->alt inside the last abtest */
    uint64_t main_delta;   /* pick->main inside the last abtest */
} yghv_vprobe_state_t;

typedef union {
    yghv_vprobe_state_t s;
    uint8_t             page[4096];
} yghv_vprobe_page_t;

DECLSPEC_ALIGN(4096) static yghv_vprobe_page_t g_vp;
DECLSPEC_ALIGN(4096) static yghv_vprobe_page_t g_vp_pad;   /* separation */

#define VP (g_vp.s)

_Static_assert(sizeof(yghv_vprobe_state_t) <= 4096, "vprobe state fits a page");
_Static_assert(sizeof(yghv_vprobe_page_t) == 4096, "vprobe state is exactly one page");

/* Fill a frame through its VA: qword i holds magic + i, so qword 0 identifies
 * the frame and qword 1 identifies the frame AND the offset. */
static void vp_fill(uint64_t va, uint64_t magic) {
    volatile uint64_t *p = (volatile uint64_t *)(void *)(uintptr_t)va;
    uint32_t i;

    for (i = 0; i < (uint32_t)(HV_PAGE_SIZE / sizeof(uint64_t)); i++)
        p[i] = magic + (uint64_t)i;
}

/* Same inline-asm CR3 read as mem_selfmap.c:25 (the km libs do not export
 * __imp___readcr3 for this target). */
static uint64_t vp_cr3(void) {
    uint64_t v;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(v));
    return v;
}

/* Force one VMEXIT so the next VMRUN re-runs the NPT pick. CPUID is
 * intercepted unconditionally (svm_simplevm206.cpp:5752), and it has no side
 * effects, unlike MOV CR3 (whose full emulation the KiSwapContext PCIDE
 * sequence already triple-faulted once). */
static void vp_exit_trigger(void) {
    int regs[4];
    __cpuidex(regs, 0, 0);
    KeMemoryBarrier();
}

static int vp_setup(uint64_t *out) {
    PHYSICAL_ADDRESS hi;
    PVOID real_va = NULL, decoy_va = NULL;
    uint64_t gpa;

    if (out)
        RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (InterlockedCompareExchange(&VP.up, 0, 0)) {
        if (out) {
            out[0] = 1;
            out[1] = VP.obs_cr3;
            out[2] = VP.real_pa;
            out[3] = VP.decoy_pa;
            out[4] = VP.real_va;
            out[5] = VP.decoy_va;
            out[6] = yghv_view_alt_pa();
            out[7] = 1;
        }
        return 1;
    }

    if (KeAreAllApcsDisabled())
        return 0;                       /* PASSIVE only: npt remap */

    if (!yghv_view_init())
        return 0;

    /* Same ceiling as yghv_avic_alloc_page (main.c): a frame below 4GB is what
     * the rest of this driver allocates, so one more cannot fail differently. */
    hi.QuadPart = 0xFFFFFFFFULL;
    real_va  = MmAllocateContiguousMemory(HV_PAGE_SIZE, hi);
    decoy_va = MmAllocateContiguousMemory(HV_PAGE_SIZE, hi);
    if (!real_va || !decoy_va) {
        if (real_va)
            MmFreeContiguousMemory(real_va);
        if (decoy_va)
            MmFreeContiguousMemory(decoy_va);
        return 0;
    }

    vp_fill((uint64_t)(uintptr_t)real_va,  VP_REAL_MAGIC);
    vp_fill((uint64_t)(uintptr_t)decoy_va, VP_DECOY_MAGIC);

    gpa = (uint64_t)MmGetPhysicalAddress(real_va).QuadPart;
    VP.decoy_pa = (uint64_t)MmGetPhysicalAddress(decoy_va).QuadPart;
    VP.real_pa  = gpa & ~(uint64_t)0xFFFULL;

    if (!VP.real_pa || !VP.decoy_pa || VP.real_pa == VP.decoy_pa) {
        MmFreeContiguousMemory(real_va);
        MmFreeContiguousMemory(decoy_va);
        return 0;
    }

    /*
     * 9.637 (P0-a): BOTH FRAMES ARE OURS AND SAY SO.
     *
     * The view layer now refuses a decoy it does not know we allocated, so the
     * registration is part of setup, not an afterthought: a frame that is freed
     * while an ALT leaf still points at it is the 0x1C7 mechanism.
     */
    if (!yghv_view_own_frame(VP.real_pa, 'VPRL') ||
        !yghv_view_own_frame(VP.decoy_pa, 'VPDC')) {
        (void)yghv_view_disown_frame(VP.real_pa);
        (void)yghv_view_disown_frame(VP.decoy_pa);
        MmFreeContiguousMemory(real_va);
        MmFreeContiguousMemory(decoy_va);
        return 0;
    }

    if (!yghv_view_add(VP.real_pa, VP.real_pa, VP.decoy_pa)) {
        (void)yghv_view_disown_frame(VP.real_pa);
        (void)yghv_view_disown_frame(VP.decoy_pa);
        MmFreeContiguousMemory(real_va);
        MmFreeContiguousMemory(decoy_va);
        return 0;
    }

    VP.real_va  = (uint64_t)(uintptr_t)real_va;
    VP.decoy_va = (uint64_t)(uintptr_t)decoy_va;
    VP.obs_cr3  = vp_cr3();
    VP.last_flags = 0;
    VP.atl_delta = 0;
    VP.main_delta = 0;
    InterlockedExchange(&VP.obs_on, 0);
    InterlockedExchange(&VP.ab_fail, 0);
    InterlockedExchange(&VP.ab_runs, 0);
    InterlockedExchange(&VP.up, 1);

    if (out) {
        out[0] = 1;
        out[1] = VP.obs_cr3;
        out[2] = VP.real_pa;
        out[3] = VP.decoy_pa;
        out[4] = VP.real_va;
        out[5] = VP.decoy_va;
        out[6] = yghv_view_alt_pa();
        out[7] = yghv_view_ready() ? 1 : 0;
    }
    return 1;
}

static int vp_teardown(uint64_t *out) {
    int unreg = 0, removed = 0, freed = 0;
    uint64_t real_va, decoy_va;

    if (out)
        RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (!InterlockedExchange(&VP.up, 0)) {
        if (out)
            out[0] = 1;
        return 1;
    }
    if (KeAreAllApcsDisabled()) {
        InterlockedExchange(&VP.up, 1);
        return 0;
    }

    if (VP.obs_cr3) {
        unreg = yghv_view_remove_observer(VP.obs_cr3);
        VP.obs_cr3 = 0;
    }
    InterlockedExchange(&VP.obs_on, 0);

    real_va  = VP.real_va;
    decoy_va = VP.decoy_va;

    if (VP.real_pa)
        removed = yghv_view_remove(VP.real_pa);

    /*
     * FREE ONLY IF THE SPLIT IS ACTUALLY GONE.
     *
     * yghv_view_remove restores alt->identity for this GPA. If it refused (the
     * view is already down, or the tables were torn out ahead of us), the ALT
     * leaf still points at the decoy frame: freeing it would hand every
     * observer a leaf into freed pool, which is the 15th crash with a shorter
     * fuse. Leaking 8KB at unload is the cheap side of that trade.
     */
    if (removed && real_va) {
        /* 9.637: drop the ownership claim first -- a frame we no longer hold must
         * not be registerable as a decoy target. */
        (void)yghv_view_disown_frame(VP.real_pa);
        MmFreeContiguousMemory((PVOID)(uintptr_t)real_va);
        freed |= 1;
    }
    if (removed && decoy_va) {
        (void)yghv_view_disown_frame(VP.decoy_pa);
        MmFreeContiguousMemory((PVOID)(uintptr_t)decoy_va);
        freed |= 2;
    }

    VP.real_va = 0;
    VP.real_pa = 0;
    VP.decoy_va = 0;
    VP.decoy_pa = 0;

    if (out) {
        out[0] = 1;
        out[1] = (uint64_t)unreg;
        out[2] = (uint64_t)removed;
        out[3] = (uint64_t)freed;
    }
    return 1;
}

static int vp_obs(int on, uint64_t *out) {
    uint64_t now;
    int ok = 0;

    if (out)
        RtlZeroMemory(out, 8 * sizeof(uint64_t));
    if (!InterlockedCompareExchange(&VP.up, 0, 0))
        return 0;

    /* The IOCTL is authorized against the opener's CR3, so the CR3 that arrives
     * here IS the observing process. Refresh it: a stale registration would
     * make the pick match a process that no longer exists. */
    now = vp_cr3();
    if (VP.obs_cr3 && now && VP.obs_cr3 != now) {
        (void)yghv_view_remove_observer(VP.obs_cr3);
        VP.obs_cr3 = now;
    } else if (!VP.obs_cr3) {
        VP.obs_cr3 = now;
    }

    /*
     * 9.637 (P0-b): REGISTER THE PROCESS, NOT JUST THE NUMBER.
     *
     * Passing the pid is what makes the slot self-cleaning: the exit notify
     * releases it, so an observer cannot outlive the process whose CR3 it names
     * (the 9.636 failure, measured as to_alt climbing to 2400 for a dead pid).
     */
    ok = on ? yghv_view_add_observer_pid(VP.obs_cr3, (uint64_t)(ULONG_PTR)PsGetCurrentProcessId())
            : yghv_view_remove_observer(VP.obs_cr3);
    if (ok)
        InterlockedExchange(&VP.obs_on, on ? 1 : 0);

    if (out) {
        out[0] = ok ? 1 : 0;
        out[1] = VP.obs_cr3;
        out[2] = (uint64_t)InterlockedCompareExchange(&VP.obs_on, 0, 0);

        {
            yghv_view_stats_t vs;
            yghv_view_stats_get(&vs);
            out[3] = vs.pages;
            out[4] = vs.observers;
            out[5] = vs.switches_to_alt;
            out[6] = vs.switches_to_main;
            out[7] = vs.failures;
        }
    }
    return ok;
}

static int vp_abtest(int forced, uint64_t *out) {
    LONG64 force_hits_before = (LONG64)InterlockedCompareExchange64((volatile LONG64 *)&g_vp_force_hits, 0, 0);
    uint64_t flags = 0;
    uint64_t v0 = 0, v1 = 0, v2 = 0, v3 = 0, v4 = 0, v5 = 0;
    uint64_t frame = 0;
    volatile uint64_t *p;
    KAFFINITY orig;
    KIRQL irql;
    ULONG cpu_before = 0, cpu_after = 0;
    yghv_view_stats_t s0, s1;

    if (out)
        RtlZeroMemory(out, 8 * sizeof(uint64_t));
    if (!InterlockedCompareExchange(&VP.up, 0, 0) || !VP.real_va)
        return 0;

    p = (volatile uint64_t *)(void *)(uintptr_t)VP.real_va;
    flags |= YGHV_VPROBE_F_SETUP;

    /*
     * RE-REGISTER THE CALLER BEFORE MEASURING.
     *
     * The client runs every mem-view action as a fresh powershell process, so
     * the CR3 captured by setup() belongs to a process that has already exited.
     * Measuring against it would leave the pick matching nothing and produce a
     * FALSE REAL on s2 -- the one reading that would retire 271 by mistake.
     * The CR3 that matters is the one executing the reads below, so take it
     * again here and hand it to the pick.
     */
    {
        uint64_t now_cr3 = vp_cr3();
        if (now_cr3 && VP.obs_cr3 != now_cr3) {
            if (VP.obs_cr3)
                (void)yghv_view_remove_observer(VP.obs_cr3);
            VP.obs_cr3 = now_cr3;
        }
    }

    {
        uint64_t d[8];
        if (yghv_view_diff(VP.real_pa, d) && d[6])
            flags |= YGHV_VPROBE_F_DIFF;
    }
    yghv_view_stats_get(&s0);

    /*
     * PIN ONE CORE FOR THE WHOLE SEQUENCE.
     *
     * The choice is per-CPU (defence 4.1's documented limit): the pick writes
     * the NCr3 of THIS VCPU's VMCB. Migrating between __cpuidex and the read
     * would measure a different core's last VMRUN and produce a false REAL on
     * s2 -- exactly the reading that would retire 271 by mistake.
     *
     * DISPATCH_LEVEL for the same reason one layer down: a context switch
     * between the two would change Padding1, so the pick would see a CR3 that
     * is not ours. Interrupts do not write CR3; thread switches do, and they
     * cannot happen at DISPATCH.
     */
    orig = KeSetSystemAffinityThreadEx(
        (KAFFINITY)(1ULL << KeGetCurrentProcessorNumber()));
    cpu_before = KeGetCurrentProcessorNumber();
    irql = KeRaiseIrqlToDpcLevel();

    /* s0: no observer, fresh exit, read. Must be the real frame. */
    (void)yghv_view_remove_observer(VP.obs_cr3);
    InterlockedExchange(&VP.obs_on, 0);
    InterlockedExchange((volatile LONG *)&g_vp_force_view, -1);   /* 9.639 */
    vp_exit_trigger();
    v0 = p[0];

    /* s1: observer registered NOW, no exit. This run was selected before the
     * registration existed, so it must STILL see the real frame: proof that the
     * decision is taken at VMRUN and not per access. */
    if (forced) {
        /* 9.639: no observer at all -- the prepare path is told which table to
         * run on. s1 must still be REAL because this run was already picked. */
        InterlockedExchange((volatile LONG *)&g_vp_force_view, 1);
        flags |= YGHV_VPROBE_F_FORCE;
        InterlockedExchange(&VP.obs_on, 1);
    } else {
        /* 9.637: keep the registration verdict. A refused add explains "s2 REAL"
         * without any need to blame the pick. */
        int reg = yghv_view_add_observer_pid(VP.obs_cr3,
                                             (uint64_t)(ULONG_PTR)PsGetCurrentProcessId());
        if (reg)
            flags |= YGHV_VPROBE_F_OBS_REG | YGHV_VPROBE_F_OBS_PID;
        InterlockedExchange(&VP.obs_on, 1);
    }
    KeMemoryBarrier();
    v1 = p[0];

    /* s2: fresh exit -> the next VMRUN picks with this CR3. THE ANSWER. */
    vp_exit_trigger();
    v2 = p[0];

    /* s3: write through the same VA. If s2 was alt, this lands in the DECOY
     * frame -- the half 271 needs just as much as the read. */
    p[1] = VP_WRITE_MAGIC;
    KeMemoryBarrier();
    v3 = p[1];

    /* s4: observer off, no exit -> still decoy: the switch waits for a VMRUN. */
    if (forced)
        InterlockedExchange((volatile LONG *)&g_vp_force_view, -1);
    else
        (void)yghv_view_remove_observer(VP.obs_cr3);
    InterlockedExchange(&VP.obs_on, 0);
    KeMemoryBarrier();
    v4 = p[0];

    /* s5: observer off, fresh exit -> back to the real frame. Reversibility is
     * what makes this usable as a tool and not just a measurement. */
    vp_exit_trigger();
    v5 = p[0];

    cpu_after = KeGetCurrentProcessorNumber();
    KeLowerIrql(irql);
    KeRevertToUserAffinityThreadEx(orig);

    if (cpu_before == cpu_after)
        flags |= YGHV_VPROBE_F_PINNED;

    if (v0 == VP_REAL_MAGIC)   flags |= YGHV_VPROBE_F_S0_REAL;
    if (v1 == VP_REAL_MAGIC)   flags |= YGHV_VPROBE_F_S1_REAL;
    if (v2 == VP_DECOY_MAGIC)  flags |= YGHV_VPROBE_F_S2_DECOY;
    if (v3 == VP_WRITE_MAGIC)  flags |= YGHV_VPROBE_F_S3_WROTE;
    if (v4 == VP_DECOY_MAGIC)  flags |= YGHV_VPROBE_F_S4_DECOY;
    if (v5 == VP_REAL_MAGIC)   flags |= YGHV_VPROBE_F_S5_REAL;

    /* PASSIVE again: ask the FRAMES, not the guest, what happened. */
    if (yghv_pa_read_u64(VP.decoy_pa + 8, &frame) && frame == VP_WRITE_MAGIC)
        flags |= YGHV_VPROBE_F_DECOY_FRAME;
    if (yghv_pa_read_u64(VP.real_pa + 8, &frame) && frame == VP_REAL_MAGIC + 1)
        flags |= YGHV_VPROBE_F_REAL_INTACT;

    InterlockedExchange((volatile LONG *)&g_vp_force_view, -1);   /* 9.639 */
    if (forced &&
        (LONG64)InterlockedCompareExchange64((volatile LONG64 *)&g_vp_force_hits, 0, 0) !=
            force_hits_before)
        flags |= YGHV_VPROBE_F_FORCE_HIT;

    yghv_view_stats_get(&s1);
    VP.atl_delta  = s1.switches_to_alt  - s0.switches_to_alt;
    VP.main_delta = s1.switches_to_main - s0.switches_to_main;
    VP.last_flags = flags;
    InterlockedIncrement(&VP.ab_runs);
    if (!(flags & YGHV_VPROBE_F_S2_DECOY))
        InterlockedIncrement(&VP.ab_fail);

    if (out) {
        out[0] = 1;
        out[1] = flags;
        out[2] = v0;
        out[3] = v1;
        out[4] = v2;
        out[5] = v3;
        out[6] = v4;
        out[7] = v5;
    }
    return 1;
}

static int vp_status(uint64_t *out) {
    if (out)
        RtlZeroMemory(out, 8 * sizeof(uint64_t));
    if (!out)
        return 0;

    out[0] = (uint64_t)(InterlockedCompareExchange(&VP.up, 0, 0) ? 1 : 0);
    out[1] = VP.obs_cr3;
    out[2] = VP.real_pa;
    out[3] = VP.decoy_pa;
    out[4] = VP.atl_delta;
    out[5] = VP.main_delta;
    out[6] = (uint64_t)InterlockedCompareExchange(&VP.ab_runs, 0, 0);
    out[7] = VP.last_flags;
    return 1;
}

/*
 * 9.638: WHERE THE PICK'S CR3 COMES FROM -- read-only, one IOCTL, no experiment.
 *
 * MEASURED on 9.636/9.637 (same box, same VMCB): 3,130,392 picks, observers=0,
 * to_alt=0; and with the observer registered by "mem-view pick 0x12345000" the
 * same pick answered ALT immediately. So the table switch works and the observer
 * table works; what never happens is a match against the value the pick is
 * given. That value is VpData->HostStackLayout.Padding1 since 9.637.
 *
 * This action prints Padding1 and StateSaveArea.Cr3 for one live VPD next to
 * __readcr3() taken in the caller's context. If neither matches the caller's
 * CR3, the pick input is stale whichever field it reads, and the fix is a live
 * source (the CR3 the CPU is about to run with), not a different field.
 *
 * out[0] = CR3 now (caller context)   out[1] = Padding1 of the slot
 * out[2] = StateSaveArea.Cr3          out[3] = live VPD count
 * out[4] = live VPDs whose Padding1 matches   out[5] = ... whose StateSave does
 * out[6] = VPD pointer                out[7] = flags (YGHV_VPROBE_F_SRC_*)
 */
#define VP_CR3_MASK 0x000FFFFFFFFFF000ULL
#define VP_MAX_VPD  64

static uint64_t vp_read_cr3(void) {
    uint64_t v = 0;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(v));
    return v;
}

static int vp_source(uint32_t idx, uint64_t *out) {
    extern int yghv_s206_vpd_cr3_sources(UINT32 idx, UINT64 *vpd, UINT64 *padding1,
                                        UINT64 *state_cr3);
    uint64_t cr3_now, vpd = 0, pad = 0, st = 0;
    uint64_t pad_hits = 0, st_hits = 0, flags = 0;
    uint32_t i, live = 0;

    if (!out)
        return 0;
    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    cr3_now = vp_read_cr3();

    for (i = 0; i < VP_MAX_VPD; i++) {
        uint64_t v = 0, p = 0, s = 0;
        if (!yghv_s206_vpd_cr3_sources(i, &v, &p, &s))
            continue;
        live++;
        if ((p & VP_CR3_MASK) == (cr3_now & VP_CR3_MASK))
            pad_hits++;
        if ((s & VP_CR3_MASK) == (cr3_now & VP_CR3_MASK))
            st_hits++;
        if (i == idx) {
            vpd = v;
            pad = p;
            st  = s;
            flags |= YGHV_VPROBE_F_SRC_LIVE;
        }
    }

    if (flags & YGHV_VPROBE_F_SRC_LIVE) {
        if ((pad & VP_CR3_MASK) == (st & VP_CR3_MASK))
            flags |= YGHV_VPROBE_F_SRC_PAD_EQ_ST;
        if ((pad & VP_CR3_MASK) == (cr3_now & VP_CR3_MASK))
            flags |= YGHV_VPROBE_F_SRC_PAD_SELF;
        if ((st & VP_CR3_MASK) == (cr3_now & VP_CR3_MASK))
            flags |= YGHV_VPROBE_F_SRC_ST_SELF;
    }

    out[0] = cr3_now;
    out[1] = pad;
    out[2] = st;
    out[3] = (uint64_t)live;
    out[4] = pad_hits;
    out[5] = st_hits;
    out[6] = vpd;
    out[7] = flags;
    return 1;
}

/*
 * 9.639: set or release the forced table (see yghv_vprobe.h ACT_FORCE).
 * The selector rides in b, like SOURCE's index, because a is the action.
 */
static int vp_force(uint64_t sel, uint64_t *out) {
    LONG v = (sel == 1) ? 1 : ((sel == 2) ? 0 : -1);

    InterlockedExchange((volatile LONG *)&g_vp_force_view, v);

    if (out) {
        out[0] = 1;
        out[1] = (uint64_t)(LONG64)InterlockedCompareExchange(
                     (volatile LONG *)&g_vp_force_view, 0, 0);
        out[2] = (uint64_t)InterlockedCompareExchange64(
                     (volatile LONG64 *)&g_vp_force_hits, 0, 0);
    }
    return 1;
}

int yghv_vprobe_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out) {

    /*
     * 9.659 -- ARGUMENT MAPPING, the third time this trap fired.
     *
     * control_device.c calls this as
     *     yghv_vprobe_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out)
     * so 'action' is the caller's action, 'a' is the caller's FIRST argument
     * and 'b' is the SECOND. The action is already its own parameter, which
     * means 'a' is free -- and until this fix the three actions that take an
     * argument read 'b', i.e. the caller's second argument, which the client
     * never sets. The comment that used to sit here said "the slot index
     * rides in b, because a already carries the action"; that sentence was
     * the bug written down.
     *
     * Consequence, quietly: 'vprobe force alt' read 0 = release, and
     * 'vprobe abtest force' ran the unforced sequence -- so the 9.639 bypass
     * would have reported "not forced" and been read as "the switch does not
     * work".
     */
    (void)b;
    switch (action) {
    case YGHV_VPROBE_ACT_SETUP:    return vp_setup(out);
    /* 9.639: a != 0 runs the sequence with the table forced, not observed. */
    case YGHV_VPROBE_ACT_ABTEST:   return vp_abtest((int)(a != 0), out);
    case YGHV_VPROBE_ACT_OBS_ON:   return vp_obs(1, out);
    case YGHV_VPROBE_ACT_OBS_OFF:  return vp_obs(0, out);
    case YGHV_VPROBE_ACT_TEARDOWN: return vp_teardown(out);
    case YGHV_VPROBE_ACT_STATUS:   return vp_status(out);
    /* 9.638: the slot index is the caller's first argument. */
    case YGHV_VPROBE_ACT_SOURCE:   return vp_source((uint32_t)(a < VP_MAX_VPD ? a : 0), out);
    case YGHV_VPROBE_ACT_FORCE:    return vp_force(a, out);
    default:
        return 0;
    }
}

void yghv_vprobe_unload(void) {
    (void)vp_teardown(NULL);
}
