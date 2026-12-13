/*
 * yghv_channel.c - 9.375 (Tier 9.1). See common/yghv_channel.h for the design.
 *
 * ISLAND-SAFE BY CONTRACT
 *
 * This runs from the CPUID exit: DISPATCH_LEVEL, GIF=0, no thread context of our
 * own. So:
 *   - no ExAllocatePool, no KeWait, no lock acquisition
 *   - guest memory is read with MmCopyMemory(PHYSICAL), which is the one
 *     physical-access primitive this tree already verified at DISPATCH
 *     (mem_pa.c §3)
 *   - counters are plain interlocked increments
 *   - 9.650: NO MEMORY-MANAGER CALL. A write is published into a ring here and
 *     performed by a PASSIVE thread; 9.595 had it call yghv_pa_write_u64()
 *     (MDL + MmMapLockedPagesSpecifyCache) from this context, which is the
 *     exact call 9.373 measured as a reboot at 20 Hz (mem_bp.c "WHY THIS
 *     EXISTS"). Reads were always fine; only the writes were the defect.
 *
 * The one call that is NOT obviously island-safe is
 * yghv_protect_guest_va_to_pa(), which walks the guest's page tables. It is pure
 * memory reads through a mapped NPT table and the INT3 path already calls it from
 * an exit - but it is the reason this file is written to fail CLOSED: if the
 * translation fails, the request is refused rather than retried or guessed.
 */

#include "yghv_channel.h"
/* yghv_channel.h deliberately does not include this (it pulls <ntddk.h>, which
 * collides with the <ntifs.h> in yghv_hv.cpp). This translation unit has
 * no <ntifs.h>, so it may. */
#include "yghv_auth.h"
#include "yghv_crypto.h"
#include "mem_pa.h"
/*
 * 9.375i: WALK THE PAGE TABLES THE WAY THIS TREE ALREADY LEARNED TO.
 *
 * The first version called yghv_protect_guest_va_to_pa(), whose entry reader is
 * MmGetVirtualForPhysical(). mem_pa.c's header says exactly why that is wrong:
 * "MmGetVirtualForPhysical is not reliable for arbitrary physical pages" - a user
 * process's page-table pages are not guaranteed to be direct-mapped, and it
 * returns a pointer for some and NULL for others. mem_pte.c was written to fix
 * this and uses MmCopyMemory(PHYSICAL) instead (9.299 FIX-2).
 *
 * Running the UNRELIABLE walk from a CPUID exit at DISPATCH with GIF=0 is worse
 * than running it from PASSIVE, because a failed lookup there is not a wrong
 * answer - it can be a mapping call that cannot complete while interrupts are
 * disabled. That is the shape of the 11:50 machine loss (unexpected shutdown, no
 * dump, no bugcheck: 6008 with nothing to analyse).
 *
 * So this file uses the verified walker, not the legacy one.
 */
#include "mem_pte.h"
#include "cpuid.h"

/* the duplicated tag length must match the real one */
_Static_assert(YGHV_CH_TAG_LEN == YGHV_AUTH_TAG,
               "channel tag length drifted from YGHV_AUTH_TAG");

/*
 * PAGE-EXACT STATE (9.348 rule): the counters live in a union that is exactly one
 * page, so the linker cannot place anything else on them and a later lesson about
 * page-sharing cannot bite here.
 */
/*
 * 9.650: one queued physical write. The exit writes dst_pa/value, then publishes
 * seq LAST (with a barrier) so the drain thread can never see a half-filled
 * request; done is the drain thread's answer (0 pending, 1 written, 2 failed).
 */
typedef struct {
    volatile LONG64 seq;      /* 0 = empty; else the request sequence number */
    volatile LONG64 dst_pa;
    volatile LONG64 value;
    volatile LONG   done;     /* 0 pending, 1 written, 2 failed */
    volatile LONG   spare;
} yghv_ch_qent_t;

typedef struct {
    volatile LONG64 calls;
    volatile LONG64 ok;
    volatile LONG64 bad_magic;
    volatile LONG64 bad_op;
    volatile LONG64 fault;
    volatile LONG64 auth_fail;
    volatile LONG64 last_seq;
    /* 9.650: the write queue. req_seq is the source of sequence numbers. */
    volatile LONG64 req_seq;
    volatile LONG64 queued;
    volatile LONG64 drained;
    volatile LONG64 drain_fail;
    volatile LONG64 queue_wrap;
    volatile LONG64 no_thread;
    yghv_ch_qent_t ring[YGHV_CH_QUEUE];
} yghv_channel_state_t;

typedef union {
    yghv_channel_state_t s;
    uint8_t page[4096];
} yghv_channel_region_t;

DECLSPEC_ALIGN(4096) static yghv_channel_region_t g_ch;
DECLSPEC_ALIGN(4096) static yghv_channel_region_t g_ch_pad;   /* separation */

_Static_assert(sizeof(yghv_channel_state_t) <= 4096, "channel state fits a page");
_Static_assert(sizeof(yghv_channel_region_t) == 4096, "channel region is exactly one page");

/*
 * 9.650: THE PASSIVE SIDE.
 *
 * The event and the thread handle are created by yghv_channel_init() at load,
 * PASSIVE. The exit path only ever calls KeSetEvent (legal at DISPATCH) - it
 * never allocates, waits or maps anything.
 */
static KEVENT         g_ch_ev;
static HANDLE         g_ch_thread;
static volatile LONG  g_ch_up;
static volatile LONG  g_ch_stop;

static yghv_ch_qent_t *ch_slot(uint64_t seq) {
    return &g_ch.s.ring[seq & (uint64_t)(YGHV_CH_QUEUE - 1)];
}

/*
 * Publish one write request. ISLAND: interlocked ops plus KeSetEvent only.
 * Returns the sequence number to hand back, or 0 when there is no drain thread
 * (in which case nothing was queued and the caller is told FAULT, not PENDING:
 * a promise nobody can keep is worse than a refusal).
 */
static uint64_t ch_enqueue(uint64_t dst_pa, uint64_t val) {
    uint64_t seq;
    yghv_ch_qent_t *e;

    if (!InterlockedCompareExchange(&g_ch_up, 1, 1)) {
        InterlockedIncrement64(&g_ch.s.no_thread);
        return 0;
    }
    seq = (uint64_t)InterlockedIncrement64(&g_ch.s.req_seq);
    e = ch_slot(seq);
    /* Overwriting a slot whose request has not been drained yet loses that
     * request. Count it rather than hide it; the depth is 32 for that reason. */
    if (InterlockedCompareExchange64(&e->seq, 0, 0) != 0 &&
        InterlockedCompareExchange(&e->done, 0, 0) == 0)
        InterlockedIncrement64(&g_ch.s.queue_wrap);
    e->dst_pa = (LONG64)dst_pa;
    e->value  = (LONG64)val;
    InterlockedExchange(&e->done, 0);
    KeMemoryBarrier();
    InterlockedExchange64(&e->seq, (LONG64)seq);    /* publish LAST */
    InterlockedIncrement64(&g_ch.s.queued);
    KeSetEvent(&g_ch_ev, IO_NO_INCREMENT, FALSE);
    return seq;
}

/*
 * Perform every request nobody has answered yet. PASSIVE ONLY: this is the
 * memory-manager path (yghv_pa_write_u64 -> MDL -> MmMapLockedPagesSpecifyCache)
 * that must never run inside an exit.
 */
static volatile LONG g_ch_draining;

int yghv_channel_drain(void) {
    int i, n = 0;

    /*
     * 9.650: single flight. Today only the drain thread and the unload path call
     * this, and the unload path runs after the thread is joined - but the function
     * is exported, and two concurrent drains would each claim a slot: the frame
     * gets written twice and one request is counted twice. Cheap, so it is not
     * left to a comment saying "callers do not overlap".
     */
    if (InterlockedCompareExchange(&g_ch_draining, 1, 0) != 0)
        return 0;

    for (i = 0; i < YGHV_CH_QUEUE; i++) {
        yghv_ch_qent_t *e = &g_ch.s.ring[i];
        LONG64 seq = InterlockedCompareExchange64(&e->seq, 0, 0);

        if (!seq)
            continue;
        if (InterlockedCompareExchange(&e->done, 0, 0) != 0)
            continue;
        if (yghv_pa_write_u64((uint64_t)e->dst_pa, (uint64_t)e->value)) {
            InterlockedExchange(&e->done, 1);
            InterlockedIncrement64(&g_ch.s.drained);
        } else {
            InterlockedExchange(&e->done, 2);
            InterlockedIncrement64(&g_ch.s.drain_fail);
        }
        n++;
    }
    InterlockedExchange(&g_ch_draining, 0);
    return n;
}

static VOID ch_drain_thread(PVOID ctx) {
    UNREFERENCED_PARAMETER(ctx);

    for (;;) {
        (void)KeWaitForSingleObject(&g_ch_ev, Executive, KernelMode, FALSE, NULL);
        (void)KeResetEvent(&g_ch_ev);
        if (InterlockedCompareExchange(&g_ch_stop, 1, 1))
            break;
        (void)yghv_channel_drain();
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

int yghv_channel_init(void) {
    NTSTATUS st;

    if (InterlockedCompareExchange(&g_ch_up, 1, 1))
        return 1;
    InterlockedExchange(&g_ch_stop, 0);
    KeInitializeEvent(&g_ch_ev, NotificationEvent, FALSE);
    g_ch_thread = NULL;
    st = PsCreateSystemThread(&g_ch_thread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                              ch_drain_thread, NULL);
    if (!NT_SUCCESS(st)) {
        g_ch_thread = NULL;
        return 0;
    }
    InterlockedExchange(&g_ch_up, 1);
    return 1;
}

void yghv_channel_stop(void) {
    if (!InterlockedCompareExchange(&g_ch_up, 1, 1))
        return;
    InterlockedExchange(&g_ch_stop, 1);
    KeSetEvent(&g_ch_ev, IO_NO_INCREMENT, FALSE);
    if (g_ch_thread) {
        /*
         * Wait on the OBJECT, never on the raw handle (main.c 9.598 says why:
         * a handle is not an object pointer). Same shape as the sync guard join
         * in protect.c, which is the pattern this tree already measured.
         */
        PVOID obj = NULL;
        if (NT_SUCCESS(ObReferenceObjectByHandle(g_ch_thread, THREAD_ALL_ACCESS,
                                                 *PsThreadType, KernelMode,
                                                 &obj, NULL))) {
            (void)KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject(obj);
        }
        ZwClose(g_ch_thread);
        g_ch_thread = NULL;
    }
    InterlockedExchange(&g_ch_up, 0);
    /* Anything still queued is performed here, at PASSIVE, rather than dropped
     * because the thread is gone. */
    (void)yghv_channel_drain();
}

/* Read a little-endian u32 out of a byte buffer without alignment assumptions:
 * the caller's header is untrusted memory and may sit at any offset. */
static uint32_t ch_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Write the ACK plus a status. Kept in one place so no exit path can forget the
 * ack - that omission is exactly what made two callers dead code in 9.370. */
static void ch_ack(uint32_t status, uint32_t op,
                   uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    *ecx = YGHV_CHANNEL_ACK;
    *eax = status;
    *ebx = op;
    *edx = 0;
}

void yghv_channel_doorbell(uint64_t guest_cr3, uint64_t req_va,
                           uint32_t op_hint, uint32_t seq_hint,
                           uint32_t *out_eax, uint32_t *out_ebx,
                           uint32_t *out_ecx, uint32_t *out_edx) {
    uint8_t hdr[YGHV_CH_REQ_SIZE];
    uint64_t req_pa;
    uint32_t magic, op, seq, status;
    uint64_t value = 0;

    InterlockedIncrement64(&g_ch.s.calls);

    /* The VA must resolve before anything else is believed. A caller that passes
     * a wild pointer gets FAULT, not a read of unrelated physical memory. */
    /*
     * 9.375c: A FAULT MUST SAY WHY. The first two runs of G43 returned status=4
     * for every opcode with no way to tell "the VA was 0" from "the VA did not
     * translate" from "the frame read failed" - three completely different bugs
     * behind one number. EDX now carries a diagnostic code on FAULT:
     *   1 = no VA supplied, 2 = no CR3, 3 = VA did not translate, 4 = frame read failed
     */
    if (!req_va) {
        InterlockedIncrement64(&g_ch.s.fault);
        ch_ack(YGHV_CH_STATUS_FAULT, op_hint, out_eax, out_ebx, out_ecx, out_edx);
        *out_edx = 1;
        return;
    }
    if (!guest_cr3) {
        InterlockedIncrement64(&g_ch.s.fault);
        ch_ack(YGHV_CH_STATUS_FAULT, op_hint, out_eax, out_ebx, out_ecx, out_edx);
        *out_edx = 2;
        return;
    }
    req_pa = yghv_pte_va_to_pa(guest_cr3, req_va);
    if (!req_pa) {
        InterlockedIncrement64(&g_ch.s.fault);
        ch_ack(YGHV_CH_STATUS_FAULT, op_hint, out_eax, out_ebx, out_ecx, out_edx);
        *out_edx = 3;
        /* also surface the VA and CR3 that were tried, in EBX and ECX-tagged form */
        *out_ebx = (uint32_t)(req_va & 0xFFFFFFFFULL);
        return;
    }
    if (!yghv_pa_read(req_pa, hdr, sizeof(hdr))) {
        InterlockedIncrement64(&g_ch.s.fault);
        ch_ack(YGHV_CH_STATUS_FAULT, op_hint, out_eax, out_ebx, out_ecx, out_edx);
        *out_edx = 4;
        *out_ebx = (uint32_t)(req_pa & 0xFFFFFFFFULL);
        return;
    }

    magic = ch_rd32(hdr + YGHV_CH_REQ_MAGIC);
    op    = ch_rd32(hdr + YGHV_CH_REQ_OP);
    seq   = ch_rd32(hdr + YGHV_CH_REQ_SEQ);

    if (magic != YGHV_CHANNEL_MAGIC) {
        InterlockedIncrement64(&g_ch.s.bad_magic);
        ch_ack(YGHV_CH_STATUS_BADMAGIC, op, out_eax, out_ebx, out_ecx, out_edx);
        return;
    }

    /*
     * Authenticate BEFORE acting, and reuse 9.371's checker rather than a second
     * implementation. The tag lives in the request buffer right after the header,
     * so the caller does not have to pass it in registers (it would not fit).
     *
     * mode OFF (the default) accepts everything, which keeps bring-up usable; the
     * device channel and this one share the key and the sequence counter, so a
     * caller who enabled enforcement gets it here too.
     */
    {
        uint8_t tag[YGHV_CH_TAG_LEN];
        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_SIZE, tag, sizeof(tag))) {
            InterlockedIncrement64(&g_ch.s.auth_fail);
            ch_ack(YGHV_CH_STATUS_AUTH, op, out_eax, out_ebx, out_ecx, out_edx);
            return;
        }
        if (yghv_auth_check((uint64_t)seq, op, hdr, YGHV_CH_REQ_SIZE, tag) == 0) {
            InterlockedIncrement64(&g_ch.s.auth_fail);
            ch_ack(YGHV_CH_STATUS_AUTH, op, out_eax, out_ebx, out_ecx, out_edx);
            return;
        }
    }

    switch (op) {
    case YGHV_CH_OP_PING:
        /* The cheapest possible proof that the channel works: it answers at all.
         * A caller who cannot get PING is not talking to the hypervisor. */
        value = 0x504F4E47ULL;   /* 'GNOP' */
        status = YGHV_CH_STATUS_OK;
        break;

    case YGHV_CH_OP_HEALTH:
        /*
         * Report the crypto and auth self-tests, because they are the two things
         * that fail SILENTLY: a wrong SHA-256 reports "unchanged" forever and a
         * wrong MAC accepts every command. Both are cached at first call.
         */
        value = (uint64_t)(yghv_crypto_selftest_cached() ? 1 : 0)
              | ((uint64_t)(yghv_hmac_selftest_cached() ? 1 : 0) << 8)
              | ((uint64_t)(yghv_auth_get_mode() & 0xFF) << 16);
        status = YGHV_CH_STATUS_OK;
        break;

    case YGHV_CH_OP_READ: {
        /*
         * Read the caller's own frame back to them, at the offset they named.
         * Deliberately limited to the same frame the REQUEST lives in: that keeps
         * this a channel test rather than an arbitrary physical-memory reader,
         * which the device path already is and which this channel must not become
         * by accident.
         */
        uint32_t off = 0;
        uint64_t pa;

        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &pa, sizeof(pa)) ||
            pa < (req_pa & ~(uint64_t)0xFFFULL) ||
            pa >= ((req_pa & ~(uint64_t)0xFFFULL) + 0x1000)) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        (void)off;
        if (!yghv_pa_read(pa, &value, sizeof(value)))
            status = YGHV_CH_STATUS_FAULT;
        else
            status = YGHV_CH_STATUS_OK;
        break;
    }

    case YGHV_CH_OP_STATS:
        value = (uint64_t)InterlockedCompareExchange64(&g_ch.s.calls, 0, 0);
        status = YGHV_CH_STATUS_OK;
        break;

    case YGHV_CH_OP_MEM_READ: {
        uint64_t src_va, phys;
        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &src_va, sizeof(src_va)) || !src_va) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        phys = yghv_pte_va_to_pa(guest_cr3, src_va);
        if (!phys || !yghv_pa_read_u64(phys, &value)) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        status = YGHV_CH_STATUS_OK;
        break;
    }

    case YGHV_CH_OP_MEM_WRITE: {
        uint64_t dst_va, phys, wr_val, wseq;
        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &dst_va, sizeof(dst_va)) ||
            !yghv_pa_read(req_pa + YGHV_CH_REQ_ARG1, &wr_val, sizeof(wr_val)) ||
            !dst_va) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        phys = yghv_pte_va_to_pa(guest_cr3, dst_va);
        if (!phys) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        /* 9.650: QUEUED, not written. The frame write needs PASSIVE (see the file
         * header); this context would be a memory-manager call inside an exit. */
        wseq = ch_enqueue(phys, wr_val);
        if (!wseq) {
            status = YGHV_CH_STATUS_FAULT;   /* no drain thread: refused, counted */
            break;
        }
        value = wseq;
        status = YGHV_CH_STATUS_PENDING;
        break;
    }

    case YGHV_CH_OP_PHYS_READ: {
        uint64_t pa_src;
        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &pa_src, sizeof(pa_src)) || !pa_src) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        if (!yghv_pa_read_u64(pa_src, &value)) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        status = YGHV_CH_STATUS_OK;
        break;
    }

    case YGHV_CH_OP_PHYS_WRITE: {
        uint64_t pa_dst, pw_val, pseq;
        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &pa_dst, sizeof(pa_dst)) ||
            !yghv_pa_read(req_pa + YGHV_CH_REQ_ARG1, &pw_val, sizeof(pw_val)) ||
            !pa_dst) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        pseq = ch_enqueue(pa_dst, pw_val);
        if (!pseq) {
            status = YGHV_CH_STATUS_FAULT;
            break;
        }
        value = pseq;
        status = YGHV_CH_STATUS_PENDING;
        break;
    }

    case YGHV_CH_OP_REPLY: {
        /*
         * 9.650: collect a queued write. ARG0 is the sequence number the write
         * returned. Three answers, and they are distinguishable on purpose:
         *   OK      the frame was written (value echoes what was written)
         *   PENDING still queued - ask again
         *   FAULT   that seq is not in the ring (too old, or never existed)
         */
        uint64_t rseq;
        yghv_ch_qent_t *e;
        LONG done;

        if (!yghv_pa_read(req_pa + YGHV_CH_REQ_ARG0, &rseq, sizeof(rseq)) || !rseq) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        e = ch_slot(rseq);
        if ((uint64_t)InterlockedCompareExchange64(&e->seq, 0, 0) != rseq) {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
            break;
        }
        done = InterlockedCompareExchange(&e->done, 0, 0);
        value = (uint64_t)e->value;
        if (done == 0)
            status = YGHV_CH_STATUS_PENDING;
        else if (done == 1)
            status = YGHV_CH_STATUS_OK;
        else {
            status = YGHV_CH_STATUS_FAULT;
            InterlockedIncrement64(&g_ch.s.fault);
        }
        break;
    }

    default:
        InterlockedIncrement64(&g_ch.s.bad_op);
        ch_ack(YGHV_CH_STATUS_BADOP, op, out_eax, out_ebx, out_ecx, out_edx);
        return;
    }

    if (status == YGHV_CH_STATUS_OK) {
        InterlockedIncrement64(&g_ch.s.ok);
        InterlockedExchange64(&g_ch.s.last_seq, (LONG64)seq);
    }

    ch_ack(status, op, out_eax, out_ebx, out_ecx, out_edx);
    /* The value rides in EDX:EBX, which is why EBX is reused as high half - the
     * status stays in EAX so a caller can check success without masking. */
    *out_ebx = (uint32_t)(value >> 32);
    *out_edx = (uint32_t)(value & 0xFFFFFFFFULL);
}

void yghv_channel_stats_get(yghv_channel_stats_t *out) {
    if (!out)
        return;
    out->calls      = (uint64_t)InterlockedCompareExchange64(&g_ch.s.calls, 0, 0);
    out->ok         = (uint64_t)InterlockedCompareExchange64(&g_ch.s.ok, 0, 0);
    out->bad_magic  = (uint64_t)InterlockedCompareExchange64(&g_ch.s.bad_magic, 0, 0);
    out->bad_op     = (uint64_t)InterlockedCompareExchange64(&g_ch.s.bad_op, 0, 0);
    out->fault      = (uint64_t)InterlockedCompareExchange64(&g_ch.s.fault, 0, 0);
    out->auth_fail  = (uint64_t)InterlockedCompareExchange64(&g_ch.s.auth_fail, 0, 0);
    out->last_seq   = (uint64_t)InterlockedCompareExchange64(&g_ch.s.last_seq, 0, 0);
    out->queued     = (uint64_t)InterlockedCompareExchange64(&g_ch.s.queued, 0, 0);
    out->drained    = (uint64_t)InterlockedCompareExchange64(&g_ch.s.drained, 0, 0);
    out->drain_fail = (uint64_t)InterlockedCompareExchange64(&g_ch.s.drain_fail, 0, 0);
    out->queue_wrap = (uint64_t)InterlockedCompareExchange64(&g_ch.s.queue_wrap, 0, 0);
    out->no_thread  = (uint64_t)InterlockedCompareExchange64(&g_ch.s.no_thread, 0, 0);
}

/*
 * 9.652: THE QUEUE, EXERCISED END TO END, WITHOUT A GUEST.
 *
 * Everything 9.650/9.651 added is invisible until something publishes a write
 * request, and the only publisher in the tree is a CPUID doorbell that no client
 * here can raise (a user-mode CPUID needs a native helper, and this repository
 * has none). So "the exit queues and PASSIVE writes the frame" has only ever
 * been READ, never observed - the same shape as 9.644's hash gate and 9.651's
 * counters, one layer down.
 *
 * This runs the two real pieces at PASSIVE over a frame the driver owns:
 *
 *   ch_enqueue(page_pa, MAGIC)      the publisher the exit path calls
 *   yghv_channel_drain()            the worker the drain thread calls
 *   yghv_pa_read_u64(page_pa, ...)  did the FRAME actually change
 *
 * What it does NOT prove: the CPUID interception itself (a real doorbell is
 * still needed), and that the thread wakes on KeSetEvent (the drain here is the
 * explicit call). Both stay recorded as unproven.
 *
 * The page is freed only when the slot is finished. If the request is still
 * undrained after a bounded wait, the page is LEAKED on purpose: freeing a frame
 * a queued write may still target is exactly the 9.373 class of bug.
 *
 *   out[0] 1 = the frame holds the queued value, 2 = queued but never drained
 *   out[1] sequence the publisher returned (0 = refused: no drain thread)
 *   out[2] the frame's physical address
 *   out[3] what the frame reads back
 *   out[4] requests the last drain handled
 *   out[5] g_ch_up at call time
 *   out[6] queued delta      out[7] drain_fail delta
 */
#define YGHV_CH_SELFTEST_MAGIC 0x53454C4654455354ULL   /* 'SELFTEST' */

int yghv_channel_selftest(uint64_t *out) {
    PHYSICAL_ADDRESS high;
    PVOID page;
    uint64_t pa, seq, back = 0, q0, f0;
    LONG64 done = 0;
    int spins, n = 0, ok = 0;

    if (!out)
        return 0;
    out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0;
    out[4] = 0; out[5] = 0; out[6] = 0; out[7] = 0;
    out[5] = InterlockedCompareExchange(&g_ch_up, 1, 1) ? 1 : 0;

    high.QuadPart = 0xFFFFFFFFULL;      /* same ceiling main.c uses for one page */
    page = MmAllocateContiguousMemory((SIZE_T)0x1000, high);
    if (!page)
        return 0;
    RtlZeroMemory(page, 0x1000);
    pa = (uint64_t)MmGetPhysicalAddress(page).QuadPart;
    out[2] = pa;

    q0 = (uint64_t)InterlockedCompareExchange64(&g_ch.s.queued, 0, 0);
    f0 = (uint64_t)InterlockedCompareExchange64(&g_ch.s.drain_fail, 0, 0);

    seq = ch_enqueue(pa, YGHV_CH_SELFTEST_MAGIC);
    out[1] = seq;
    /*
     * 9.783c: A REFUSED ENQUEUE LEAVES NOTHING REFERENCING THIS PAGE.
     *
     * ch_enqueue returns 0 when the drain thread is not up (g_ch_up == 0) or
     * the ring is full. The `if (seq)` below then never runs, so `done` stays 0
     * and the free further down -- gated on `done != 0` -- does not happen
     * either: 4KB of MmAllocateContiguousMemory, the scarcest kind of pool there
     * is, leaked on every call for as long as the channel is down. There is no
     * counter for it, which is why it was invisible.
     *
     * Freeing here is safe precisely because the enqueue was refused: nothing
     * holds `pa`. The `ok = 2` path below is different and deliberately keeps the
     * page -- there the slot owns it and a late drain may still write it.
     */
    if (seq == 0) {
        MmFreeContiguousMemory(page);
        out[0] = 0;
        out[6] = (uint64_t)InterlockedCompareExchange64(&g_ch.s.queued, 0, 0) - q0;
        out[7] = (uint64_t)InterlockedCompareExchange64(&g_ch.s.drain_fail, 0, 0) - f0;
        return 0;
    }
    if (seq) {
        /*
         * 9.652: KeStallExecutionProcessor is NOT in this toolchain's import
         * library (LNK2019 on __imp_KeStallExecutionProcessor). The tree's
         * PASSIVE wait is KeDelayExecutionThread with a negative interval, used
         * by yghv_map.c and yghv_inject.c for the same purpose: give the other
         * side a chance without spinning the core.
         */
        for (spins = 0; spins < 20; spins++) {
            LARGE_INTEGER tick;
            n += yghv_channel_drain();
            done = InterlockedCompareExchange(&ch_slot(seq)->done, 0, 0);
            if (done != 0)
                break;
            tick.QuadPart = -10000;                 /* 1 ms, relative */
            (void)KeDelayExecutionThread(KernelMode, FALSE, &tick);
        }
        out[4] = (uint64_t)n;
        if (done != 0) {
            (void)yghv_pa_read_u64(pa, &back);
            out[3] = back;
            ok = (done == 1 && back == YGHV_CH_SELFTEST_MAGIC) ? 1 : 0;
        } else {
            ok = 2;   /* still in flight: the page stays alive */
        }
    }
    out[6] = (uint64_t)InterlockedCompareExchange64(&g_ch.s.queued, 0, 0) - q0;
    out[7] = (uint64_t)InterlockedCompareExchange64(&g_ch.s.drain_fail, 0, 0) - f0;
    if (done != 0)
        MmFreeContiguousMemory(page);
    out[0] = (uint64_t)ok;
    return ok;
}
