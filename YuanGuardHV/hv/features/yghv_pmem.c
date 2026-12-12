/*
 * yghv_pmem.c -- 9.701
 *
 * Physical-memory reads and the two structure probes that cannot be derived from
 * an export. Lifted verbatim out of yghv_proc.c (sections 319-636, 318 lines).
 *
 * WHY THESE FOUR AND NOT THE REST: they are the only helpers in that file with no
 * dependency on yghv_proc.c's own static state (g_proc_hidden, the ring lock). The
 * rest of the file -- the ring, the hidden list, the operations -- share that state
 * and moving it would mean inventing accessors, which is a different job.
 *
 * The functions lose `static` because they now cross a translation-unit boundary;
 * the prototypes live in common/yghv_pmem.h.
 */

#include <ntifs.h>
#include "common/yghv_pmem.h"
#include "common/yghv_nt.h"
/* 9.774: the one guarded-dereference layer. yghv_p_read64 below is a wrapper on
 * it, not a second implementation of the same idea. */
#include "common/yghv_safe.h"
#include "debug.h"
/* ------------------------------------------------------------------ */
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
 *
 * 9.774: NOINLINE IS NOT A PERFORMANCE OPINION, IT IS THE GUARD.
 *
 * Measured on 2026-12-12 15:53: a 0x50 PAGE_FAULT_IN_NONPAGED_AREA inside
 * yghv_probe_thread_list, faulting instruction `mov rcx,[rcx]` at
 * yghv_pa+0x25F4B. That function contains exactly ONE call instruction; every
 * read it performs is a bare dereference, because this helper had been inlined
 * into it and an inlined __try block's scope is the optimizer's decision. The
 * guard was in the source and absent from the binary.
 *
 * The same rule is already written down in common/yghv_safe.h ("NOINLINE on
 * every function here ... this tree has already paid for that twice"). This
 * file paid for it a third time because the rule lived in that header only.
 * The .map is the test: if these stop appearing in it, the build must not ship.
 */
__declspec(noinline)
int yghv_p_read64(UINT64 va, UINT64 *out)
{
    if (!out) return 0;
    if ((va & 7) != 0) return 0;
    /* Canonicality, page liveness and the __try all live in the one place that
     * owns them (9.774). This wrapper exists only to keep the 24 existing call
     * sites unchanged and to refuse misaligned addresses, which yghv_safe_read64
     * accepts. */
    return yghv_safe_read64((const void *)va, out);
}

__declspec(noinline)
int yghv_p_write64(UINT64 va, UINT64 value)
{
    if ((va & 7) != 0) return 0;
    /* Same delegation as the reader above, and for the same reason: a write
     * through a pointer whose validity is unknown goes through yghv_safe. */
    return yghv_safe_write((void *)va, &value, sizeof(value));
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
int yghv_probe_thread_list(PEPROCESS proc, UINT16 *out_head, UINT16 *out_entry)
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
int yghv_probe_token(PEPROCESS sys, UINT16 *out_off)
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
