/*
 * yghv_integrity.c -- 9.653: the three tables that decide where the kernel goes.
 *
 * WHY THIS IS NOT ANOTHER SELF-CHECK
 * ----------------------------------
 * yghv_guard.c already hashes pages we OWN (tier 7.3): it answers "did someone
 * scribble on a table of ours". Every protection claim in the tree is written
 * from that side. This file asks the other question, which nothing in the tree
 * has asked: are the tables the KERNEL dispatches through still pointing at
 * code that belongs to a loaded image?
 *
 * The property it tests is narrow on purpose: an address either lies inside a
 * mapped module image (RtlPcToFileHeader can name it) or it does not. A
 * trampoline in pool memory cannot fake that -- it has no PE header, so no
 * loader entry covers it. "In an image" is NOT "unmodified"; a hook that
 * patches bytes inside ntoskrnl passes this test, and that is exactly what the
 * .text page hashes in action 3 are for (on our own pages only, for now).
 *
 * WHAT EACH ACTION ANSWERS
 * ------------------------
 *   STATUS    bitmask of what has been measured, plus the IDT base and the
 *             number of vectors, so a caller can tell "clean" from "never ran"
 *             -- the failure this tree has paid for four times (9.644, 9.648,
 *             9.651, 9.652).
 *   IDT       every gate that has a handler, classified: in an image, or not.
 *             The first three offenders are returned as (vector, handler).
 *   MAJOR     our driver object's MajorFunction entries, same classification,
 *             paginated four slots at a time because 28 slots do not fit in
 *             eight qwords.
 *   SELFTEXT  FNV-1a per 4 KB page of our own executable sections against a
 *             baseline captured in memory. Reports the FIRST differing page,
 *             its address, and both hashes -- a page index alone would not say
 *             whether the change is ours.
 *   BASELINE  capture the page hashes now (PASSIVE, several hundred KB of
 *             reads, so it is an explicit action and not a side effect of
 *             status).
 *
 * WHY THE IDT AND NOT THE SSDT
 * ----------------------------
 * Measured on this build from the on-disk export table: ntoskrnl exports
 * NEITHER KeServiceDescriptorTable NOR KiServiceTable NOR KiFastCallEntry NOR
 * KiSystemCall64 (3070 exports scanned). Roadmap 121/122/125/126/127 need
 * signature work, not a table read, so they are not pretending to be here.
 * The IDT is reachable with one instruction and needs no symbol at all, which
 * makes it the honest first slice of section 10.
 *
 * IRQL: PASSIVE only. The dispatch refuses otherwise and says so through
 * out[0] = 0 (STATUS bitmask empty), rather than returning a clean-looking
 * zero from a context where the reads would be guesses. KeAreAllApcsDisabled()
 * is the test -- KeGetCurrentIrql() does not link on this toolchain.
 */
#include <ntddk.h>
#include <ntimage.h>          /* IMAGE_* and IMAGE_FIRST_SECTION */
#include <stdint.h>
#include "common/debug.h"
#include "common/yghv_safe.h"
#include "common/yghv_sig.h"
#include "common/yghv_nt.h"       /* 9.657: the target's image base slot */
#include "common/mem_engine.h"    /* 9.657: yghv_mem_read(PEPROCESS, va, ...) */
#include "common/yghv_pe.h"
#include "common/yghv_proc.h" /* 9.663: our own callback addresses */       /* 9.657: section table of the target image */
#include "common/yghv_integrity.h"

/* Declared in yghv_sig.c for the same reason: the 10.0.19041 WDK headers do
 * not declare it, and the documented prototype is all we need. */
NTKERNELAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID *BaseOfImage);

/*
 * 9.657: wdm.h leaves the process lookup undeclared for a driver that never
 * pulled in ntifs.h. It has to sit up here, not next to the CI code below --
 * the target-page scan uses it, and that scan is earlier in the file.
 */
NTKERNELAPI NTSTATUS PsLookupProcessByProcessId(HANDLE ProcessId,
                                               PEPROCESS *Process);

/* From control_device.c -- the object whose MajorFunction table action 2 reads. */
extern PDEVICE_OBJECT yghv_control_device_object(void);

typedef struct _yghv_integ_idt_gate {
    uint16_t off_low;
    uint16_t selector;
    uint16_t ist_type;
    uint16_t off_mid;
    uint32_t off_high;
    uint32_t reserved;
} yghv_integ_idt_gate_t;

_Static_assert(sizeof(yghv_integ_idt_gate_t) == 16, "IDT gate is 16 bytes");

#define YGHV_INTEG_IDT_VECTORS 256

/* Last measurement, so STATUS can report it without re-walking everything. */
static struct {
    int      ran;
    uint32_t vectors;        /* gates that carry a handler */
    uint32_t nonimage;       /* how many of those are NOT in a loaded image */
    uint64_t base;
    uint64_t limit;
    uint64_t first_vec;
    uint64_t first_handler;
    uint64_t first_base;     /* image base of the first offender, 0 if none */
} g_integ_idt;

static struct {
    int      ran;
    uint32_t checked;
    uint32_t nonimage;
    uint64_t first_slot;
    uint64_t first_fn;
} g_integ_major;

static struct {
    int      ready;
    uint32_t pages;          /* pages actually hashed */
    uint32_t partial;        /* 1 = .text is bigger than the page table */
    uint64_t base;           /* our image base when the baseline was taken */
    uint64_t size;           /* its SizeOfImage then, so a reload is visible */
    uint64_t addr[YGHV_INTEG_TEXT_PAGES];
    uint64_t crc[YGHV_INTEG_TEXT_PAGES];
} g_integ_text;

/*
 * 9.654: the same measurement for the KERNEL's own executable sections.
 *
 * Separate state, not a parameter of the block above, because the two
 * baselines have different lifetimes and very different sizes: ours is a few
 * hundred KB and is taken by the driver itself, the kernel's is megabytes and
 * only means anything while that exact ntoskrnl is running. Sharing one array
 * would let a capture for one target silently invalidate the other.
 */
static struct {
    int      ready;
    uint32_t pages;
    uint32_t partial;
    uint32_t which;          /* YGHV_INTEG_WHICH_KERNEL when captured */
    uint64_t base;           /* image base the baseline was taken against */
    uint64_t size;           /* its SizeOfImage at capture time */
    uint64_t addr[YGHV_INTEG_SYS_PAGES];
    uint64_t crc[YGHV_INTEG_SYS_PAGES];
} g_integ_sys;

/*
 * FNV-1a, 64 bit. Chosen over a CRC table because it needs no table: the whole
 * state is eight bytes and a multiply, and a page hash is compared against
 * another page hash rather than against a published constant.
 */
static uint64_t integ_hash(const uint8_t *p, uint64_t len)
{
    uint64_t h = 0xCBF29CE484222325ULL;
    uint64_t i;

    for (i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x00000100000001B3ULL;
    }
    return h;
}

/*
 * The one classification everything here rests on.
 *
 * Returns 1 when 'pc' is covered by a loaded module image, and writes that
 * image's base to *base (optional). A zero address is not an image -- an IDT
 * gate with no handler must not be counted as an offender, which is why the
 * caller filters those out BEFORE asking.
 */
static int integ_in_image(uint64_t pc, uint64_t *base)
{
    PVOID image_base = NULL;

    if (pc == 0)
        return 0;

    image_base = RtlPcToFileHeader((PVOID)(ULONG_PTR)pc, &image_base);
    if (image_base == NULL)
        return 0;
    if (base)
        *base = (uint64_t)(ULONG_PTR)image_base;
    return 1;
}

/* ------------------------------------------------- the syscall entry (9.656) */

/*
 * Roadmap 127 ("KiSystemCall64 byte check") and 126/128 ("KiFastCallEntry",
 * "INT 2E path") sound like three symbol hunts. Two of them are not: the CPU
 * itself keeps the entry address in IA32_LSTAR (MSR 0xC0000082) and the legacy
 * path in IDT vector 0x2E. Reading those needs no symbol at all -- which is why
 * this check can be honest about the ONE address the kernel will really jump
 * to on a syscall, while every symbol-based approach would be checking the
 * address the linker put in a table somewhere.
 *
 * What it does NOT claim: a hook that patches bytes INSIDE the prologue but
 * leaves the first 32 bytes alone passes the hash (the baseline is ours, so it
 * sees change relative to capture time, not "unmodified since Microsoft signed
 * it"); and a trampoline that is placed in a loaded image (patched into another
 * module's padding) passes the image test. The E9/FF25 test is a shape test,
 * and it is labelled as such.
 */
#define YGHV_MSR_LSTAR 0xC0000082UL
/* 9.661: the other three MSRs the same instruction is built out of. */
#define YGHV_MSR_STAR   0xC0000081UL   /* the selector pair SYSCALL loads */
#define YGHV_MSR_CSTAR  0xC0000083UL   /* the compat (32-bit) entry point */
#define YGHV_MSR_SFMASK 0xC0000084UL   /* the flags the CPU clears on entry */
#define YGHV_CS_KERNEL64 0x10ULL       /* the documented ring0 code selector */
#define YGHV_SFMASK_IF   0x200ULL      /* interrupts off until the kernel says so */
#define YGHV_SFMASK_DF   0x400ULL      /* string ops never inherit a caller's DF */
#define YGHV_SFMASK_AC   0x40000ULL    /* SMAP is forced on, whatever the caller had */
#define YGHV_SC_PROLOGUE 32

/* integ_read_idtr lives with the IDT scan below; the gate helper needs it. */
static int integ_read_idtr(uint64_t *base, uint16_t *limit);

typedef struct {
    int      ready;
    uint64_t lstar;
    uint64_t crc;
    UCHAR    bytes[YGHV_SC_PROLOGUE];
    /*
     * 9.661: the compat entry and the two MSRs that route it. Same page, same
     * lifetime: they describe one instruction and one boot.
     */
    int      msr_ready;
    uint64_t cstar;
    uint64_t star;
    uint64_t sfmask;
    uint64_t cstar_crc;
} yghv_integ_sc_t;

typedef struct __declspec(align(4096)) {
    yghv_integ_sc_t sc;
    UCHAR pad[4096 - sizeof(yghv_integ_sc_t)];
} yghv_integ_sc_page_t;

static yghv_integ_sc_page_t g_integ_sc_page;

static uint64_t integ_rdmsr(uint32_t msr)
{
    uint32_t lo = 0;
    uint32_t hi = 0;

    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

/* The gate for one vector, or 0 if the gate is absent / unreadable. */
static uint64_t integ_idt_gate(uint64_t vector)
{
    yghv_integ_idt_gate_t gate;
    uint64_t base = 0;
    uint16_t limit = 0;

    RtlZeroMemory(&gate, sizeof(gate));
    integ_read_idtr(&base, &limit);
    if (base == 0 || limit < 16)
        return 0;
    if (vector * sizeof(gate) + sizeof(gate) > (uint64_t)limit + 1)
        return 0;
    if (!yghv_safe_read((const void *)(ULONG_PTR)(base + vector * sizeof(gate)),
                        &gate, sizeof(gate)))
        return 0;
    if ((gate.ist_type & 0x8000u) == 0)
        return 0;

    return (uint64_t)gate.off_low |
           ((uint64_t)gate.off_mid << 16) |
           ((uint64_t)gate.off_high << 32);
}

static int integ_scan_syscall(uint64_t mode, uint64_t *out)
{
    yghv_integ_sc_t *sc = &g_integ_sc_page.sc;
    UCHAR pro[YGHV_SC_PROLOGUE];
    uint64_t lstar;
    uint64_t crc = 0;
    uint64_t gate = 0;
    uint64_t flags = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    RtlZeroMemory(pro, sizeof(pro));

    lstar = integ_rdmsr(YGHV_MSR_LSTAR);
    out[1] = lstar;

    if (lstar != 0 && integ_in_image(lstar, NULL)) {
        flags |= YGHV_INTEG_F_SC_INIMAGE;
        out[2] = 1;
    }

    if (lstar != 0 &&
        yghv_safe_read((const void *)(ULONG_PTR)lstar, pro, sizeof(pro))) {
        uint64_t first8 = 0;
        uint32_t i;

        for (i = 0; i < 8; i++)
            first8 |= (uint64_t)pro[i] << (8 * i);
        out[3] = first8;
        crc = integ_hash(pro, sizeof(pro));
        out[6] = crc;

        if (pro[0] == 0xE9 || (pro[0] == 0xFF && pro[1] == 0x25))
            flags |= YGHV_INTEG_F_SC_HOOKJMP;
    }

    gate = integ_idt_gate(0x2E);
    out[5] = gate;
    if (gate != 0) {
        if (integ_in_image(gate, NULL))
            flags |= YGHV_INTEG_F_SC_GATE2E_OK;
        else
            flags |= YGHV_INTEG_F_SC_GATE2E_BAD;
    }

    if (mode == 1) {
        RtlZeroMemory(sc, sizeof(*sc));
        sc->ready = 1;
        sc->lstar = lstar;
        sc->crc = crc;
        RtlCopyMemory(sc->bytes, pro, sizeof(sc->bytes));
        flags |= YGHV_INTEG_F_SC_BASE;
        LOG_INFO("integrity: syscall baseline lstar=0x%llx crc=0x%llx",
                 (unsigned long long)lstar, (unsigned long long)crc);
    } else if (mode == 2 && sc->ready) {
        out[7] = sc->crc;
        if (sc->lstar != lstar)
            flags |= YGHV_INTEG_F_SC_LSTARMOVED;
        if (crc != 0 && crc == sc->crc)
            flags |= YGHV_INTEG_F_SC_SAME;
        else
            flags |= YGHV_INTEG_F_SC_DIFF;
    } else if (sc->ready) {
        out[7] = sc->crc;
    }

    out[0] = 1;
    out[4] = flags;
    return 1;
}

/* -------------------------------- our notifications (9.663) ------------ */

/*
 * Roadmap 143-147 (callback un-linking). The classic way to switch a notify
 * registration off is not to call PsRemoveCreateProcessNotifyRoutine -- it is
 * to zero the slot in the kernel's own array, so the kernel simply never calls
 * us again and nothing reports an error.
 *
 * We do not have a symbol for that array and never will (ntoskrnl exports no
 * PspCreateProcessNotifyRoutine). What we do have is the one value the array
 * is guaranteed to contain if our registration is live: OUR function address.
 * PsSetCreateProcessNotifyRoutineEx stores it with the low bit set (the "this
 * is the Ex flavour" tag), PsSetCreateThreadNotifyRoutine stores it plain -- so
 * both are found by masking the low bit and comparing 8-byte values.
 *
 * That turns "is our callback still registered" into a memory search over
 * ntoskrnl's writable data, which needs a symbol for nothing. Bounded on
 * purpose: YGHV_INTEG_NFY_PAGES pages (16 MB) of writable non-execute sections,
 * and the flag says so when the cap was hit.
 *
 * What this does NOT claim: that every copy found is the array slot we care
 * about (a pointer can also sit in a pool block or a cached structure). A hit
 * count of ZERO is the finding; a count above zero means "still referenced
 * somewhere in the kernel's data", which is what an un-link would remove.
 */
#define YGHV_INTEG_NFY_PAGES 4096

/* Defined further down with the rest of the image helpers; used here first. */
static int integ_target(uint32_t which, YGHV_SIG_MODULE *mod);

static int integ_collect_data_pages(uint64_t base, uint64_t size, uint32_t max_pages,
                                     uint64_t *addr, uint32_t *count, uint32_t *partial)
{
    PIMAGE_DOS_HEADER dos;
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER sec;
    UCHAR hdr[0x1000];
    uint32_t i;
    uint32_t pages = 0;

    *count = 0;
    *partial = 0;
    if (base == 0 || size < sizeof(IMAGE_DOS_HEADER))
        return 0;
    RtlZeroMemory(hdr, sizeof(hdr));
    if (!yghv_safe_read((const void *)(ULONG_PTR)base, hdr, sizeof(hdr)))
        return 0;
    dos = (PIMAGE_DOS_HEADER)hdr;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    if ((uint64_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > sizeof(hdr))
        return 0;
    nt = (PIMAGE_NT_HEADERS64)(hdr + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return 0;
    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        uint32_t ch = sec[i].Characteristics;
        uint64_t va;
        uint64_t end;

        if ((ch & IMAGE_SCN_MEM_WRITE) == 0 || (ch & IMAGE_SCN_MEM_EXECUTE) != 0)
            continue;
        va = base + sec[i].VirtualAddress;
        end = va + sec[i].Misc.VirtualSize;
        if (sec[i].Misc.VirtualSize == 0)
            continue;
        for (; va + 0x1000 <= end; va += 0x1000) {
            if (pages >= max_pages) {
                *partial = 1;
                break;
            }
            addr[pages++] = va;
        }
        if (*partial)
            break;
    }
    *count = pages;
    return pages > 0;
}

static struct {
    int      ran;
    uint64_t addr[YGHV_INTEG_NFY_PAGES];
} g_integ_nfy;

static UCHAR g_integ_nfy_buf[0x1000];

/*
 * One pass over the pages, three callback addresses tested per qword.
 *
 * 9.664 adds the load-image callback (roadmap 140/144): it is registered the
 * same way and un-linked the same way, so it is found by the same search. The
 * three results are counted in one pass because the cost is the page reads,
 * not the comparisons.
 */
static int integ_notify_pass(uint32_t *ex_hits, uint64_t *ex_first,
                             uint32_t *th_hits, uint64_t *th_first,
                             uint32_t *im_hits, uint64_t *im_first,
                             uint32_t *pages_out, uint32_t *partial_out)
{
    YGHV_SIG_MODULE mod;
    uint32_t pages = 0;
    uint32_t partial = 0;
    uint32_t i;
    uint32_t j;
    uint64_t ex_cb = yghv_proc_notify_ex_addr();
    uint64_t th_cb = yghv_proc_notify_thread_addr();
    uint64_t im_cb = yghv_proc_notify_image_addr();

    *ex_hits = 0; *ex_first = 0;
    *th_hits = 0; *th_first = 0;
    *im_hits = 0; *im_first = 0;
    *pages_out = 0; *partial_out = 0;
    if (ex_cb == 0 && th_cb == 0 && im_cb == 0)
        return 0;
    if (!integ_target(YGHV_INTEG_WHICH_KERNEL, &mod))
        return 0;
    if (!integ_collect_data_pages(mod.base, mod.size, YGHV_INTEG_NFY_PAGES,
                                  g_integ_nfy.addr, &pages, &partial))
        return 0;

    for (i = 0; i < pages; i++) {
        uint64_t *q = (uint64_t *)g_integ_nfy_buf;

        if (!yghv_safe_read((const void *)(ULONG_PTR)g_integ_nfy.addr[i],
                            g_integ_nfy_buf, 0x1000))
            continue;
        for (j = 0; j < 0x1000 / 8; j++) {
            uint64_t v = q[j] & ~1ULL;

            if (v == 0)
                continue;
            if (ex_cb != 0 && v == ex_cb) {
                (*ex_hits)++;
                if (*ex_first == 0)
                    *ex_first = g_integ_nfy.addr[i] + j * 8;
            } else if (th_cb != 0 && v == th_cb) {
                (*th_hits)++;
                if (*th_first == 0)
                    *th_first = g_integ_nfy.addr[i] + j * 8;
            } else if (im_cb != 0 && v == im_cb) {
                (*im_hits)++;
                if (*im_first == 0)
                    *im_first = g_integ_nfy.addr[i] + j * 8;
            }
        }
    }

    *pages_out = pages;
    *partial_out = partial;
    g_integ_nfy.ran = 1;
    return 1;
}

static int integ_scan_notify(uint64_t *out)
{
    uint32_t ex_hits = 0, th_hits = 0, im_hits = 0;
    uint32_t pages = 0, partial = 0;
    uint64_t ex_first = 0, th_first = 0, im_first = 0;
    uint64_t flags = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    out[1] = yghv_proc_notify_ex_addr();
    out[4] = yghv_proc_notify_thread_addr();
    if (!integ_notify_pass(&ex_hits, &ex_first, &th_hits, &th_first,
                           &im_hits, &im_first, &pages, &partial))
        return 0;

    out[0] = 1;
    out[2] = ex_hits;
    out[3] = ex_first;
    out[5] = th_hits;
    out[6] = pages;
    if (ex_hits > 0)
        flags |= YGHV_INTEG_F_NFY_PROC;
    if (th_hits > 0)
        flags |= YGHV_INTEG_F_NFY_THREAD;
    if (im_hits > 0)
        flags |= YGHV_INTEG_F_NFY_IMAGE;
    if (partial)
        flags |= YGHV_INTEG_F_NFY_PARTIAL;
    LOG_INFO("integrity: notify scan pages=%u proc_hits=%u thread_hits=%u image_hits=%u",
             pages, ex_hits, th_hits, im_hits);
    out[7] = flags;
    return 1;
}

/*
 * 9.664 (roadmap 144): the load-image array gets its own entry point rather
 * than a fifth use of the eight reply slots. The proc/thread layout above is
 * already published (client + docs) and stretching it would make one call
 * answer two questions -- which is how the argument shift in 9.657 happened.
 */
static int integ_scan_notify_image(uint64_t *out)
{
    uint32_t ex_hits = 0, th_hits = 0, im_hits = 0;
    uint32_t pages = 0, partial = 0;
    uint64_t ex_first = 0, th_first = 0, im_first = 0;
    uint64_t flags = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    out[1] = yghv_proc_notify_image_addr();
    if (out[1] == 0)
        return 0;
    if (!integ_notify_pass(&ex_hits, &ex_first, &th_hits, &th_first,
                           &im_hits, &im_first, &pages, &partial))
        return 0;

    out[0] = 1;
    out[2] = im_hits;
    out[3] = im_first;
    out[4] = pages;
    if (im_hits > 0)
        flags |= YGHV_INTEG_F_NFY_IMAGE;
    if (partial)
        flags |= YGHV_INTEG_F_NFY_PARTIAL;
    LOG_INFO("integrity: image notify scan pages=%u hits=%u", pages, im_hits);
    out[5] = flags;
    return 1;
}

/* ------------------------------- our own entry points (9.662) --------- */

/*
 * 9.653 asked whether a MajorFunction handler is claimed by SOME image. That
 * passes for a hook written inside our own image -- and a driver is the one
 * place an attacker can put a hook without a new image at all (patch the
 * code, or repoint the table at another function of ours).
 *
 * So this records the pointers themselves at capture time and compares the
 * pointers later. Pointer equality is a weaker-sounding test than a hash and
 * a stronger one in practice: it needs no assumptions about what the bytes
 * mean, and it survives matching against an attacker who moved a page table.
 *
 * What is checked: DriverObject identity, every MajorFunction slot 0..
 * IRP_MJ_MAXIMUM_FUNCTION, DriverUnload, the device object's DriverObject
 * back-pointer, and -- separately flagged -- whether each non-NULL handler is
 * still claimed by a loaded image (a pointer can be ours AND point at pool
 * memory if someone rewrote it after we captured ours).
 *
 * What this does NOT claim: that the code AT those addresses is unmodified.
 * That is TEXT_OK's job (9.653). This one answers a different question -- is
 * the table still the table we installed -- and the two are cheap together.
 */
typedef struct {
    int      ready;
    uint32_t slots;                 /* how many slots were captured */
    uint64_t driver_object;
    uint64_t device_object;
    uint64_t unload;
    uint64_t fn[IRP_MJ_MAXIMUM_FUNCTION + 1];
} yghv_integ_sp_t;

typedef struct __declspec(align(4096)) {
    yghv_integ_sp_t sp;
    UCHAR pad[4096 - sizeof(yghv_integ_sp_t)];
} yghv_integ_sp_page_t;

static yghv_integ_sp_page_t g_integ_sp_page;

static int integ_scan_selfprot(uint64_t mode, uint64_t *out)
{
    yghv_integ_sp_t *sp = &g_integ_sp_page.sp;
    PDEVICE_OBJECT dev = yghv_control_device_object();
    PDRIVER_OBJECT drv;
    uint64_t flags = 0;
    uint32_t slot;
    uint32_t differs = 0;
    uint32_t first = 0xFFFFFFFFu;
    uint64_t first_now = 0;
    uint64_t first_then = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (dev == NULL || dev->DriverObject == NULL) {
        out[0] = 0;
        return 0;
    }
    drv = dev->DriverObject;

    out[6] = (uint64_t)(ULONG_PTR)dev;
    out[7] = (uint64_t)(ULONG_PTR)drv;

    if (mode == 1 || (mode == 0 && !sp->ready)) {
        sp->device_object = (uint64_t)(ULONG_PTR)dev;
        sp->driver_object = (uint64_t)(ULONG_PTR)drv;
        sp->unload = (uint64_t)(ULONG_PTR)drv->DriverUnload;
        sp->slots = 0;
        for (slot = 0; slot <= IRP_MJ_MAXIMUM_FUNCTION; slot++) {
            sp->fn[slot] = (uint64_t)(ULONG_PTR)drv->MajorFunction[slot];
            if (drv->MajorFunction[slot] != NULL)
                sp->slots++;
        }
        sp->ready = 1;
        flags |= YGHV_INTEG_F_SP_BASE;
        LOG_INFO("integrity: self-protection baseline slots=%u unload=0x%llx",
                 sp->slots, (unsigned long long)sp->unload);
    } else if (sp->ready) {
        if (sp->driver_object != (uint64_t)(ULONG_PTR)drv) {
            /* a different driver object means every pointer below is suspect */
            flags |= YGHV_INTEG_F_SP_DIFF;
            differs = 1;
        }
        for (slot = 0; slot <= IRP_MJ_MAXIMUM_FUNCTION; slot++) {
            uint64_t now = (uint64_t)(ULONG_PTR)drv->MajorFunction[slot];

            if (now == sp->fn[slot])
                continue;
            differs++;
            if (first == 0xFFFFFFFFu) {
                first = slot;
                first_now = now;
                first_then = sp->fn[slot];
            }
        }
        if (sp->unload != (uint64_t)(ULONG_PTR)drv->DriverUnload) {
            flags |= YGHV_INTEG_F_SP_UNLOAD;
            differs++;
        }
        if (dev->DriverObject != drv) {
            /* cannot happen in the same breath as the read above, kept as a
             * shape: if it ever fires, the device object is not ours */
            flags |= YGHV_INTEG_F_SP_DEVOBJ;
        }
        for (slot = 0; slot <= IRP_MJ_MAXIMUM_FUNCTION; slot++) {
            PDRIVER_DISPATCH fn = drv->MajorFunction[slot];

            if (fn == NULL)
                continue;
            if (!integ_in_image((uint64_t)(ULONG_PTR)fn, NULL))
                flags |= YGHV_INTEG_F_SP_HANDLER_NOIMG;
        }
        if (differs == 0)
            flags |= YGHV_INTEG_F_SP_SAME;
        else
            flags |= YGHV_INTEG_F_SP_DIFF;
    }

    out[0] = 1;
    out[1] = differs;
    out[2] = first;
    out[3] = first_now;
    out[4] = first_then;
    out[5] = flags;
    return 1;
}

/* ------------------------------- the other three MSRs (9.661) ---------- */

/*
 * 9.656 asked the CPU where it jumps for a 64-bit syscall (LSTAR). This asks
 * the same question for the instruction the CPU was born with -- and about the
 * two MSRs that decide where the "kernel" it lands in actually is:
 *
 *   CSTAR   the entry for `sysenter` from 32-bit compat (WOW64) code. A hook
 *           that only a 32-bit caller reaches is invisible to every 64-bit
 *           check on this machine, and this is where such a hook has to live.
 *   STAR    supplies CS/SS for SYSCALL and SYSRET. The kernel's CS field is the
 *           documented 0x10; anything else means the "kernel" the CPU enters is
 *           another code segment, which is a ring0 hook built out of the GDT
 *           rather than out of a page.
 *   SFMASK  the set of RFLAGS bits the CPU clears on entry. Windows clears
 *           IF, DF and AC (among others) there; if a value is missing from the
 *           mask, that flag is no longer forced at entry -- interrupts on,
 *           direction flag inherited, SMAP not applied.
 *
 * None of these needs a symbol. All of them are read in four instructions.
 *
 * What this does NOT claim: a clean reading means these four MSRs still say
 * what they said when the baseline was taken on THIS boot, and (for the
 * documented selectors) that they match the documented values. It does not
 * prove KiSystemCall32 itself is unmodified -- the prologue hash does that,
 * for the first 32 bytes only.
 */
static int integ_scan_sysmsr(uint64_t mode, uint64_t *out)
{
    yghv_integ_sc_t *sc = &g_integ_sc_page.sc;
    UCHAR pro[YGHV_SC_PROLOGUE];
    uint64_t cstar;
    uint64_t star;
    uint64_t sfmask;
    uint64_t crc = 0;
    uint64_t flags = 0;
    uint64_t need = YGHV_SFMASK_IF | YGHV_SFMASK_DF | YGHV_SFMASK_AC;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    RtlZeroMemory(pro, sizeof(pro));

    cstar  = integ_rdmsr(YGHV_MSR_CSTAR);
    star   = integ_rdmsr(YGHV_MSR_STAR);
    sfmask = integ_rdmsr(YGHV_MSR_SFMASK);

    out[1] = cstar;
    out[3] = star;
    out[4] = sfmask;

    if (cstar != 0 && integ_in_image(cstar, NULL))
        out[2] = 1;
    else if (cstar != 0)
        flags |= YGHV_INTEG_F_MSR_CSTAR_NOIMG;

    if (cstar != 0 &&
        yghv_safe_read((const void *)(ULONG_PTR)cstar, pro, sizeof(pro))) {
        crc = integ_hash(pro, sizeof(pro));
        out[6] = crc;
        if (pro[0] == 0xE9 || (pro[0] == 0xFF && pro[1] == 0x25))
            flags |= YGHV_INTEG_F_MSR_CSTAR_SHAPE;
    }

    if (((star >> 32) & 0xFFFFULL) != YGHV_CS_KERNEL64)
        flags |= YGHV_INTEG_F_MSR_STAR_ODD;

    if ((sfmask & need) != need)
        flags |= YGHV_INTEG_F_MSR_SFMASK_WEAK;

    if (mode == 1) {
        sc->msr_ready = 1;
        sc->cstar = cstar;
        sc->star = star;
        sc->sfmask = sfmask;
        sc->cstar_crc = crc;
        flags |= YGHV_INTEG_F_MSR_BASE;
        LOG_INFO("integrity: msr baseline cstar=0x%llx star=0x%llx sfmask=0x%llx crc=0x%llx",
                 (unsigned long long)cstar, (unsigned long long)star,
                 (unsigned long long)sfmask, (unsigned long long)crc);
    } else if (sc->msr_ready) {
        out[7] = sc->cstar_crc;
        if (sc->cstar != cstar)
            flags |= YGHV_INTEG_F_MSR_CSTARMOVED;
        /*
         * A prologue that could not be read (crc == 0) is reported as such and
         * gets neither SAME nor DIFF. Folding "unreadable" into "changed" is
         * the false-alarm shape; folding it into "same" is the false-clean one.
         */
        if (mode == 2 && crc != 0) {
            if (crc == sc->cstar_crc && sc->star == star && sc->sfmask == sfmask)
                flags |= YGHV_INTEG_F_MSR_SAME;
            else
                flags |= YGHV_INTEG_F_MSR_DIFF;
        }
    }

    out[0] = 1;
    out[5] = flags;
    return 1;
}

/* -------------------------------------------- a target image (9.657) ---- */

/*
 * Roadmap 132 ("a game's .text CRC") generalised to any process: hash the
 * EXECUTE sections of a target's main image and keep the result.
 *
 * The read path is the existing one -- yghv_mem_read(PEPROCESS, va, ...) picks
 * a translation strategy per call -- so this file adds no new way to touch
 * another process's memory. What it adds is the arithmetic that makes a
 * comparison mean something: page count, truncation flag, and the fact that a
 * failed read is reported as "read failed" rather than folded into "changed",
 * which is the shape the 9.644/9.648/9.651/9.652 records all complain about.
 *
 * ONE target at a time, on purpose. A table of eight baselines would need a
 * policy for eviction, and an evicted baseline is indistinguishable from "this
 * process is clean". Capturing a second process replaces the first and says so.
 */
#define YGHV_INTEG_TGT_PAGES 192      /* 768 KB of EXECUTE pages */
#define YGHV_INTEG_TGT_NONE  0xFFFFFFFFu

typedef struct {
    int      ready;
    uint32_t pid;
    uint32_t pages;
    uint32_t partial;         /* 1 = the image has more EXECUTE pages than fit */
    uint64_t image_base;
    uint64_t size;            /* SizeOfImage at capture time */
    uint64_t addr[YGHV_INTEG_TGT_PAGES];
    uint64_t crc[YGHV_INTEG_TGT_PAGES];
} yghv_integ_tgt_t;

typedef struct __declspec(align(4096)) {
    yghv_integ_tgt_t t;
    UCHAR pad[4096 - sizeof(yghv_integ_tgt_t)];
} yghv_integ_tgt_page_t;

static yghv_integ_tgt_page_t g_integ_tgt_page;
static UCHAR g_integ_tgt_page_buf[4096];

/*
 * Status codes for out[0]. Separate values, because "I could not find the
 * image" and "I hashed it and it is different" must never be the same number.
 */
#define YGHV_TGT_OK        1
#define YGHV_TGT_NOPROC    2
#define YGHV_TGT_NOBASE    3
#define YGHV_TGT_NOPE      4
#define YGHV_TGT_NOPAGES   5
#define YGHV_TGT_READFAIL  6

/* out[5] */
#define YGHV_TGT_REPORTED     0      /* nothing was captured or compared */
#define YGHV_TGT_CAPTURED     1
#define YGHV_TGT_SAME         2
#define YGHV_TGT_DIFF         3
#define YGHV_TGT_NOBASELINE   4
#define YGHV_TGT_OTHERIMAGE   5      /* the baseline belongs to another process/image */

static int integ_scan_target(uint32_t pid, uint64_t mode, uint64_t *out)
{
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    yghv_integ_tgt_t *t = &g_integ_tgt_page.t;
    uint64_t addr[YGHV_INTEG_TGT_PAGES];
    uint64_t crc[YGHV_INTEG_TGT_PAGES];
    uint64_t base = 0;
    uint32_t pages = 0;
    uint32_t partial = 0;
    uint32_t i;
    uint32_t first_bad = YGHV_INTEG_TGT_NONE;
    uint64_t status = YGHV_TGT_OK;
    uint64_t verdict = YGHV_TGT_REPORTED;
    NTSTATUS st;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    RtlZeroMemory(&img, sizeof(img));
    RtlZeroMemory(addr, sizeof(addr));
    RtlZeroMemory(crc, sizeof(crc));

    out[1] = (uint64_t)pid;

    if (pid == 0) {
        out[0] = YGHV_TGT_NOPROC;
        return 0;
    }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st) || proc == NULL) {
        out[0] = YGHV_TGT_NOPROC;
        return 0;
    }

    {
        PVOID *slot = yghv_proc_base_slot(proc);
        PVOID v = NULL;

        if (slot && yghv_safe_read(slot, &v, sizeof(v)))
            base = (uint64_t)(ULONG_PTR)v;
    }
    out[2] = base;

    if (base == 0) {
        ObDereferenceObject(proc);
        out[0] = YGHV_TGT_NOBASE;
        return 0;
    }

    if (yghv_pe_parse(proc, base, &img) != YGHV_PE_OK) {
        ObDereferenceObject(proc);
        out[0] = YGHV_TGT_NOPE;
        return 0;
    }

    out[3] = (uint64_t)img.size_of_image;

    for (i = 0; i < img.section_count && pages < YGHV_INTEG_TGT_PAGES; i++) {
        const yghv_pe_section_t *sec = &img.sections[i];
        uint32_t sec_pages;
        uint32_t p;

        if (!sec->executable)
            continue;

        sec_pages = (sec->vsize + 0xFFFu) / 0x1000u;
        for (p = 0; p < sec_pages; p++) {
            uint64_t va = base + (uint64_t)sec->va + (uint64_t)p * 0x1000ull;
            SIZE_T done = 0;

            if (pages >= YGHV_INTEG_TGT_PAGES) {
                partial = 1;
                break;
            }

            if (!NT_SUCCESS(yghv_mem_read(proc, va, g_integ_tgt_page_buf, 0x1000,
                                          &done, NULL)) ||
                done != 0x1000) {
                status = YGHV_TGT_READFAIL;
                break;
            }

            addr[pages] = va;
            crc[pages] = integ_hash(g_integ_tgt_page_buf, 0x1000);
            pages++;
        }
        if (status == YGHV_TGT_READFAIL)
            break;
    }

    ObDereferenceObject(proc);

    if (status == YGHV_TGT_READFAIL) {
        out[0] = YGHV_TGT_READFAIL;
        out[4] = (uint64_t)pages;     /* how many pages WERE read */
        return 0;
    }

    if (pages == 0) {
        out[0] = YGHV_TGT_NOPAGES;
        return 0;
    }

    out[0] = YGHV_TGT_OK;
    out[4] = (uint64_t)pages;

    if (mode == 1) {
        RtlZeroMemory(t, sizeof(*t));
        t->ready = 1;
        t->pid = pid;
        t->pages = pages;
        t->partial = partial;
        t->image_base = base;
        t->size = (uint64_t)img.size_of_image;
        RtlCopyMemory(t->addr, addr, (size_t)pages * sizeof(addr[0]));
        RtlCopyMemory(t->crc, crc, (size_t)pages * sizeof(crc[0]));
        verdict = YGHV_TGT_CAPTURED;
        LOG_INFO("integrity: target baseline pid=%u base=0x%llx pages=%u partial=%u",
                 (unsigned)pid, (unsigned long long)base, (unsigned)pages,
                 (unsigned)partial);
    } else if (mode == 2) {
        if (!t->ready) {
            verdict = YGHV_TGT_NOBASELINE;
        } else if (t->pid != pid || t->image_base != base ||
                   t->size != (uint64_t)img.size_of_image) {
            verdict = YGHV_TGT_OTHERIMAGE;
        } else {
            uint32_t n = pages < t->pages ? pages : t->pages;
            uint32_t k;

            verdict = YGHV_TGT_SAME;
            for (k = 0; k < n; k++) {
                if (crc[k] != t->crc[k]) {
                    verdict = YGHV_TGT_DIFF;
                    first_bad = k;
                    break;
                }
            }
            if (verdict == YGHV_TGT_SAME && pages != t->pages) {
                verdict = YGHV_TGT_DIFF;        /* the page set itself moved */
                first_bad = n < pages ? n : t->pages;
            }
        }
    }

    /*
     * The layout below is fixed and documented in the header, because two of
     * these fields would otherwise fight for the same qword:
     *   [4] pages hashed   [5] verdict (bit 8 set = the page set was truncated)
     *   [6] first differing page index, 0xFFFFFFFF when none
     *   [7] that page's address, 0 when none
     * "Truncated" rides on the verdict as a bit rather than taking [7], so a
     * difference always comes with an address to look at.
     */
    if (partial)
        verdict |= 0x100u;
    out[5] = verdict;
    out[6] = (first_bad == YGHV_INTEG_TGT_NONE) ? (uint64_t)YGHV_INTEG_TGT_NONE
                                                : (uint64_t)first_bad;
    if (first_bad != YGHV_INTEG_TGT_NONE && first_bad < pages)
        out[7] = addr[first_bad];
    return 1;
}

/* ---------------------------------------------------------------- the IDT */

static int integ_read_idtr(uint64_t *base, uint16_t *limit)
{
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) idtr;

    __asm__ volatile("sidt %0" : "=m"(idtr));
    if (base)
        *base = idtr.base;
    if (limit)
        *limit = idtr.limit;
    return 1;
}

/*
 * Walk every gate that has a handler and ask whether its offset triple lands in
 * an image. Reads go through yghv_safe_read so a nonsense IDTR is a counted
 * refusal instead of a page fault -- the tree has two bugchecks from exactly
 * that shape (canonical_deref_check's header).
 */
static int integ_scan_idt(uint64_t *out)
{
    yghv_integ_idt_gate_t gates[YGHV_INTEG_IDT_VECTORS];
    uint64_t base = 0;
    uint16_t limit = 0;
    uint32_t i;
    uint32_t bytes;
    uint32_t vectors = 0;
    uint32_t nonimage = 0;
    uint32_t reported = 0;

    RtlZeroMemory(gates, sizeof(gates));
    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    integ_read_idtr(&base, &limit);
    g_integ_idt.base = base;
    g_integ_idt.limit = (uint64_t)limit;

    if (base == 0 || limit < 16) {
        g_integ_idt.ran = 0;
        out[0] = 0;
        return 0;
    }

    bytes = (uint32_t)limit + 1;
    if (bytes > sizeof(gates))
        bytes = sizeof(gates);

    if (!yghv_safe_read((const void *)(ULONG_PTR)base, gates, bytes)) {
        g_integ_idt.ran = 0;
        out[0] = 0;
        return 0;
    }

    for (i = 0; i < bytes / sizeof(gates[0]); i++) {
        uint64_t handler;
        uint64_t img = 0;

        /* present bit is 0x80 of the type/attribute byte */
        if ((gates[i].ist_type & 0x8000u) == 0)
            continue;

        handler = (uint64_t)gates[i].off_low |
                  ((uint64_t)gates[i].off_mid << 16) |
                  ((uint64_t)gates[i].off_high << 32);
        if (handler == 0)
            continue;

        vectors++;
        if (integ_in_image(handler, &img))
            continue;

        nonimage++;
        if (reported == 0) {
            g_integ_idt.first_vec = (uint64_t)i;
            g_integ_idt.first_handler = handler;
            g_integ_idt.first_base = img;
        }
        if (reported < 3) {
            out[2 + reported * 2] = (uint64_t)i;
            out[3 + reported * 2] = handler;
            reported++;
        }
    }

    g_integ_idt.vectors = vectors;
    g_integ_idt.nonimage = nonimage;
    g_integ_idt.ran = 1;

    out[0] = (uint64_t)vectors;
    out[1] = (uint64_t)nonimage;
    return 1;
}

/* ------------------------------------------------------- MajorFunction table */

/*
 * Two offenders per call, and the reason is arithmetic, not taste:
 * IRP_MJ_MAXIMUM_FUNCTION is 0x1b (28 slots) and eight qwords must also carry
 * the start index, the counts and the resume point. With three pairs the third
 * would write out[7] and out[8] -- the latter one qword PAST the reply buffer,
 * which is exactly the kind of off-by-one that the 9.643 record is about
 * (payload vs reply header in one buffer). Two pairs, and the layout is:
 *
 *   out[0] start slot   out[1] offenders   out[2] slots checked
 *   out[3] resume slot (0 = the table ends here)
 *   out[4],[5] first offender   out[6],[7] second offender
 */
#define YGHV_INTEG_MAJOR_CHUNK 2

static int integ_scan_major(uint64_t start, uint64_t *out)
{
    PDEVICE_OBJECT dev = yghv_control_device_object();
    PDRIVER_OBJECT drv;
    uint32_t slot;
    uint32_t checked = 0;
    uint32_t nonimage = 0;
    uint32_t reported = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (dev == NULL || dev->DriverObject == NULL) {
        g_integ_major.ran = 0;
        out[0] = start;
        return 0;
    }
    drv = dev->DriverObject;

    if (start > IRP_MJ_MAXIMUM_FUNCTION) {
        out[0] = start;
        out[7] = 1;         /* past the end: this is the last chunk */
        return 1;
    }

    for (slot = (uint32_t)start; slot <= IRP_MJ_MAXIMUM_FUNCTION; slot++) {
        PDRIVER_DISPATCH fn = drv->MajorFunction[slot];

        if (fn == NULL)
            continue;
        checked++;
        if (integ_in_image((uint64_t)(ULONG_PTR)fn, NULL))
            continue;

        nonimage++;
        if (reported == 0) {
            g_integ_major.first_slot = (uint64_t)slot;
            g_integ_major.first_fn = (uint64_t)(ULONG_PTR)fn;
        }
        if (reported < YGHV_INTEG_MAJOR_CHUNK) {
            out[4 + reported * 2] = (uint64_t)slot;
            out[5 + reported * 2] = (uint64_t)(ULONG_PTR)fn;
            reported++;
        }
        if (reported == YGHV_INTEG_MAJOR_CHUNK) {
            /*
             * Two offenders fill the pairs. Stop HERE and let the caller
             * resume from the next slot: truncating silently would make a
             * partially scanned table read like a fully scanned one, which is
             * the exact shape this tree keeps writing records about.
             */
            out[0] = start;
            out[1] = (uint64_t)nonimage;
            out[2] = (uint64_t)checked;
            out[3] = (uint64_t)(slot + 1);
            out[7] = 0;
            g_integ_major.ran = 1;
            g_integ_major.checked = checked;
            g_integ_major.nonimage = nonimage;
            return 1;
        }
    }

    out[0] = start;
    out[1] = (uint64_t)nonimage;
    out[2] = (uint64_t)checked;
    out[3] = 0;                 /* no resume: the table ends here */
    out[7] = 1;
    g_integ_major.ran = 1;
    g_integ_major.checked = checked;
    g_integ_major.nonimage = nonimage;
    return 1;
}

/* ------------------------------------------------- executable section pages */

/*
 * Executable sections of an image, listed as 4 KB pages. The headers are read
 * through the safe layer as well: this runs after a load, but "the image that
 * contains us" is still a pointer arithmetic chain, and the tree has paid twice
 * for trusting one of those.
 *
 * 9.654 generalised this from "our image" to "any image", because the kernel's
 * executable sections are the same question with a bigger answer. The caller
 * supplies the module and the table's own bound, so the two targets cannot
 * share one silent truncation.
 */
static int integ_collect_pages(uint64_t base, uint64_t size, uint32_t max_pages,
                               uint64_t *addr, uint32_t *count, uint32_t *partial)
{
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS64 *nt;
    IMAGE_SECTION_HEADER *sec;
    uint8_t hdr[0x1000];
    uint32_t i;
    uint32_t pages = 0;
    uint32_t nsec;
    uint32_t hdr_bytes;

    if (base == 0 || size == 0 || max_pages == 0)
        return 0;

    hdr_bytes = sizeof(hdr);
    if (hdr_bytes > size)
        hdr_bytes = (uint32_t)size;
    RtlZeroMemory(hdr, sizeof(hdr));
    if (!yghv_safe_read((const void *)(ULONG_PTR)base, hdr, hdr_bytes))
        return 0;

    dos = (IMAGE_DOS_HEADER *)hdr;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    if (dos->e_lfanew <= 0 || (uint32_t)dos->e_lfanew + 0x108 > hdr_bytes)
        return 0;

    nt = (IMAGE_NT_HEADERS64 *)(hdr + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return 0;

    nsec = nt->FileHeader.NumberOfSections;
    sec = IMAGE_FIRST_SECTION(nt);
    if ((uint32_t)((uint8_t *)sec - hdr) + nsec * sizeof(*sec) > hdr_bytes)
        return 0;

    *partial = 0;
    for (i = 0; i < nsec; i++) {
        uint64_t va;
        uint64_t vsize;
        uint32_t npages;
        uint32_t p;

        if ((sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0)
            continue;

        va = base + sec[i].VirtualAddress;
        vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                        : sec[i].SizeOfRawData;
        if (vsize == 0)
            continue;
        npages = (uint32_t)((vsize + 0xFFF) / 0x1000);

        for (p = 0; p < npages; p++) {
            uint64_t pa = va + (uint64_t)p * 0x1000;

            /* the last page of a section may be shorter; hash what exists */
            if (pa + 0x1000 > base + size)
                break;
            if (pages >= max_pages) {
                *partial = 1;
                break;
            }
            if (addr)
                addr[pages] = pa;
            pages++;
        }
    }

    *count = pages;
    return pages != 0;
}

/*
 * Hash the pages in addr[0..pages).
 *
 * baseline == NULL  -> STORE the hashes into crc[] (this is the capture)
 * baseline != NULL  -> COMPARE against it, and report the first page that differs
 *
 * 9.654: addr/crc are arguments now instead of being read out of the module's
 * own static block. The old shape meant the kernel's pages had to be written
 * into OUR table to be hashed, which is the same defect as a check that can
 * only be pointed at one fixture: it looks general and is not testable.
 *
 * Returns 0 when a page cannot be read at all; a caller must not turn that into
 * "unchanged".
 */
static int integ_hash_pages(const uint64_t *addr, uint64_t *crc,
                            const uint64_t *baseline, uint32_t pages,
                            uint32_t max_pages, uint64_t *first_bad,
                            uint64_t *crc_now, uint64_t *crc_then)
{
    uint8_t page[0x1000];
    uint32_t i;
    uint64_t bad = ~0ULL;

    if (addr == NULL || pages > max_pages)
        return 0;

    for (i = 0; i < pages; i++) {
        uint64_t h;
        uint64_t pa = addr[i];

        RtlZeroMemory(page, sizeof(page));
        if (!yghv_safe_read((const void *)(ULONG_PTR)pa, page, sizeof(page)))
            return 0;
        h = integ_hash(page, sizeof(page));

        if (baseline == NULL) {
            if (crc)
                crc[i] = h;
        } else if (h != baseline[i] && bad == ~0ULL) {
            bad = (uint64_t)i;
            if (crc_now)
                *crc_now = h;
            if (crc_then)
                *crc_then = baseline[i];
        }
    }

    if (first_bad)
        *first_bad = bad;
    return 1;
}

/* ---------------------------------------------------------------- dispatch */

/*
 * 9.654: resolve the image a baseline is about.
 *
 * SELF comes from yghv_sig_module_self (the image that contains this driver).
 * KERNEL is resolved by NAME through the loader list, which is the route that
 * keeps working when the export table does not help: ntoskrnl exports no symbol
 * for "the kernel image", so "ntoskrnl.exe" as a BaseDllName is the only handle
 * there is. by_name validates the entry it reads, so a failed match is a zero,
 * not a dereference.
 */
/*
 * 9.655: the state of the box, not the state of a table.
 *
 * Roadmap 135/136 are "test signing detected" and "g_CiOptions verified". The
 * honest half of that is a QUERY, not a table read: the kernel will tell any
 * caller its code-integrity options in four words, and those options ARE what
 * g_CiOptions mirrors. Reading the variable itself needs its address, and
 * ntoskrnl exports no such symbol (measured in 9.653), so this reports what is
 * provable and says nothing about the variable.
 *
 * It also reports the one state that makes every other guarantee on this page
 * meaningless: a kernel debugger attached can patch anything at any time.
 */
#define YGHV_CI_CLASS 103       /* SystemCodeIntegrityInformation */

typedef struct _YGHV_CI_INFO {
    ULONG Length;
    ULONG Options;
} YGHV_CI_INFO;

/* KUSER_SHARED_DATA.KdDebuggerEnabled -- mapped in every process, no symbol. */
#define YGHV_KUSER_BASE   0xFFFFF78000000000ULL
#define YGHV_KUSER_DBG    0x2A

#define YGHV_CI_OPT_ENABLED  0x00000001UL
#define YGHV_CI_OPT_TESTSIGN 0x00000002UL
#define YGHV_CI_OPT_UMCI     0x00000004UL
#define YGHV_CI_OPT_HVCI     0x00000100UL

typedef struct {
    int    ran;
    ULONG  options;
    ULONG  status;
    ULONG  length;
    UCHAR  debugger;
} yghv_integ_ci_t;

/* Page-exact: the 9.637/9.638 lesson about a hot struct sharing a page. */
typedef struct __declspec(align(4096)) {
    yghv_integ_ci_t ci;
    UCHAR pad[4096 - sizeof(yghv_integ_ci_t)];
} yghv_integ_ci_page_t;

/* wdm.h does not declare it for kernel callers on this WDK. */
NTKERNELAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG, PVOID, ULONG,
                                                    PULONG);


static yghv_integ_ci_page_t g_integ_ci_page;

static int integ_scan_ci(uint64_t *out)
{
    yghv_integ_ci_t *ci = &g_integ_ci_page.ci;
    YGHV_CI_INFO info;
    UCHAR dbg = 0;
    NTSTATUS st;
    uint64_t loosened = 0;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    RtlZeroMemory(&info, sizeof(info));
    info.Length = (ULONG)sizeof(info);

    st = ZwQuerySystemInformation(YGHV_CI_CLASS, &info, (ULONG)sizeof(info),
                                 NULL);

    RtlZeroMemory(ci, sizeof(*ci));
    ci->status = (ULONG)st;
    ci->length = info.Length;

    if (!NT_SUCCESS(st))
        return 0;               /* out[0] stays 0: nothing was measured */

    ci->ran = 1;
    ci->options = info.Options;

    /*
     * The shared page is read through the guarded reader rather than
     * dereferenced: it is a fixed address, and 9.649's rule is that a kernel
     * read of a fixed address must go through the one helper that can fail.
     */
    if (yghv_safe_read((const void *)(YGHV_KUSER_BASE + YGHV_KUSER_DBG), &dbg,
                       1))
        ci->debugger = dbg;
    else
        ci->debugger = 0xFF;    /* could not read: not the same as "off" */

    if (!(info.Options & YGHV_CI_OPT_ENABLED))
        loosened++;
    if (info.Options & YGHV_CI_OPT_TESTSIGN)
        loosened++;
    if (ci->debugger == 1)
        loosened++;

    LOG_INFO("integrity: ci options=0x%08X status=0x%08X debugger=%u",
             info.Options, (unsigned)st, (unsigned)ci->debugger);

    out[0] = 1;
    out[1] = (uint64_t)info.Options;
    out[2] = (uint64_t)(ULONG)st;
    out[3] = (uint64_t)info.Length;
    out[4] = (ci->debugger == 1) ? 1 : 0;
    out[5] = loosened;
    out[6] = (ci->debugger == 0xFF) ? 1 : 0;   /* the read failed, say so */
    return 1;
}

static int integ_target(uint32_t which, YGHV_SIG_MODULE *mod)
{
    RtlZeroMemory(mod, sizeof(*mod));

    if (which == YGHV_INTEG_WHICH_SELF)
        return yghv_sig_module_self(mod);

    if (which == YGHV_INTEG_WHICH_KERNEL)
        return yghv_sig_module_by_name(L"ntoskrnl.exe", mod);

    return 0;
}

/*
 * 9.654: is the baseline still ABOUT the image that is loaded now?
 *
 * A stored address array is only meaningful for the image it was taken from.
 * A driver reload moves our own base; a kernel update or hotpatch moves the
 * kernel's. Hashing the old addresses against a new image would produce a
 * "difference" that says nothing, and hashing them against a freed image is
 * worse. So the caller asks this first: 1 = same image, 0 = replaced,
 * -1 = could not resolve (which is not the same as "same").
 */
static int integ_same_image(uint32_t which, YGHV_SIG_MODULE *mod)
{
    uint64_t base;
    uint64_t size;

    if (!integ_target(which, mod) || mod->base == 0 || mod->size == 0)
        return -1;

    if (which == YGHV_INTEG_WHICH_SELF) {
        base = g_integ_text.base;
        size = g_integ_text.size;
    } else {
        base = g_integ_sys.base;
        size = g_integ_sys.size;
    }

    if (base == 0)
        return -1;              /* nothing was ever captured */

    return (mod->base == base && mod->size == size) ? 1 : 0;
}

static int integ_capture_baseline(uint64_t which, uint64_t *out)
{
    YGHV_SIG_MODULE mod;
    uint32_t pages = 0;
    uint32_t partial = 0;
    uint32_t max_pages;
    int ok;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (!integ_target((uint32_t)which, &mod) || mod.base == 0 || mod.size == 0) {
        out[7] = 1;             /* resolved nothing: say so, do not touch state */
        return 0;
    }

    if (which == YGHV_INTEG_WHICH_SELF) {
        max_pages = YGHV_INTEG_TEXT_PAGES;
        RtlZeroMemory(&g_integ_text, sizeof(g_integ_text));
        if (!integ_collect_pages(mod.base, mod.size, max_pages,
                                 g_integ_text.addr, &pages, &partial) ||
            pages == 0)
            return 0;
        g_integ_text.base = mod.base;
        g_integ_text.size = mod.size;
        g_integ_text.pages = pages;
        g_integ_text.partial = partial;
        ok = integ_hash_pages(g_integ_text.addr, g_integ_text.crc, NULL, pages,
                              max_pages, NULL, NULL, NULL);
        if (!ok) {
            RtlZeroMemory(&g_integ_text, sizeof(g_integ_text));
            return 0;
        }
        g_integ_text.ready = 1;
    } else {
        max_pages = YGHV_INTEG_SYS_PAGES;
        RtlZeroMemory(&g_integ_sys, sizeof(g_integ_sys));
        if (!integ_collect_pages(mod.base, mod.size, max_pages,
                                 g_integ_sys.addr, &pages, &partial) ||
            pages == 0)
            return 0;
        g_integ_sys.base = mod.base;
        g_integ_sys.size = mod.size;
        g_integ_sys.pages = pages;
        g_integ_sys.partial = partial;
        g_integ_sys.which = YGHV_INTEG_WHICH_KERNEL;
        ok = integ_hash_pages(g_integ_sys.addr, g_integ_sys.crc, NULL, pages,
                              max_pages, NULL, NULL, NULL);
        if (!ok) {
            RtlZeroMemory(&g_integ_sys, sizeof(g_integ_sys));
            return 0;
        }
        g_integ_sys.ready = 1;
    }

    LOG_INFO("integrity: baseline captured which=%u pages=%u partial=%u",
             (unsigned)which, pages, partial);

    out[0] = 1;
    out[1] = 1;
    out[2] = (uint64_t)pages;
    out[3] = partial ? 1 : 0;
    out[4] = mod.base;
    out[5] = mod.size;
    return 1;
}

static int integ_selft_text(uint64_t which, uint64_t *out)
{
    uint64_t first_bad = ~0ULL;
    uint64_t crc_now = 0;
    uint64_t crc_then = 0;
    const uint64_t *addr;
    const uint64_t *baseline;
    uint32_t pages;
    uint32_t partial;
    uint32_t max_pages;

    RtlZeroMemory(out, 8 * sizeof(uint64_t));

    if (which == YGHV_INTEG_WHICH_SELF) {
        addr = g_integ_text.addr;
        baseline = g_integ_text.crc;
        pages = g_integ_text.pages;
        partial = g_integ_text.partial;
        max_pages = YGHV_INTEG_TEXT_PAGES;
        if (!g_integ_text.ready)
            pages = 0;
    } else {
        addr = g_integ_sys.addr;
        baseline = g_integ_sys.crc;
        pages = g_integ_sys.pages;
        partial = g_integ_sys.partial;
        max_pages = YGHV_INTEG_SYS_PAGES;
        if (!g_integ_sys.ready)
            pages = 0;
    }

    if (pages == 0) {
        out[0] = 0;             /* no baseline: a clean reading would be a lie */
        return 0;
    }

    {
        YGHV_SIG_MODULE mod;
        int same = integ_same_image((uint32_t)which, &mod);

        if (same < 0) {
            out[0] = 4;         /* the image we measured is not there any more */
            return 0;
        }
        if (same == 0) {
            /*
             * 9.654: the baseline belongs to a different image. Reporting
             * "identical" here would be the worst answer in this file: the
             * pages it compared are not the pages anyone cares about.
             */
            out[0] = 3;
            out[1] = mod.base;
            out[2] = mod.size;
            return 0;
        }
    }

    if (!integ_hash_pages(addr, NULL, baseline, pages, max_pages,
                          &first_bad, &crc_now, &crc_then)) {
        out[0] = 2;             /* could not read the pages */
        return 0;
    }

    out[0] = 1;
    out[1] = (first_bad == ~0ULL) ? 1 : 0;
    out[2] = (uint64_t)pages;
    out[3] = partial ? 1 : 0;
    if (first_bad != ~0ULL) {
        out[4] = first_bad;
        out[5] = addr[first_bad];
        out[6] = crc_now;
        out[7] = crc_then;
    }
    return 1;
}

int yghv_integrity_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out)
{
    if (out == NULL)
        return 0;

    /*
     * PASSIVE only, and it is REFUSED rather than approximated. Every read in
     * this file walks the loader list or hashes hundreds of KB; at DISPATCH the
     * answers would be incomplete and would look like "clean".
     *
     * The test is KeAreAllApcsDisabled() and NOT KeGetCurrentIrql(): this
     * toolchain lowers the latter to __readcr8, which ntoskrnl.lib does not
     * export. Measured in this build as
     * "yghv_integrity.obj : error LNK2019: unresolved external symbol __readcr8".
     * mem_engine.c carries the same note; the substitute is equivalent for this
     * purpose: TRUE at APC_LEVEL and above, false at PASSIVE.
     */
    if (KeAreAllApcsDisabled()) {
        RtlZeroMemory(out, 8 * sizeof(uint64_t));
        return 0;
    }

    switch (action) {
    case YGHV_INTEG_ACT_STATUS: {
        uint64_t flags = 0;
        uint64_t idt_base = 0;
        uint16_t idt_limit = 0;

        RtlZeroMemory(out, 8 * sizeof(uint64_t));
        integ_read_idtr(&idt_base, &idt_limit);

        if (g_integ_idt.ran) {
            flags |= YGHV_INTEG_F_IDT_RAN;
            if (g_integ_idt.nonimage == 0)
                flags |= YGHV_INTEG_F_IDT_OK;
        }
        if (g_integ_major.ran) {
            flags |= YGHV_INTEG_F_MAJOR_RAN;
            if (g_integ_major.nonimage == 0)
                flags |= YGHV_INTEG_F_MAJOR_OK;
        }
        if (g_integ_text.ready) {
            flags |= YGHV_INTEG_F_TEXT_BASE;
            if (g_integ_text.partial)
                flags |= YGHV_INTEG_F_TEXT_PARTIAL;
            {
                YGHV_SIG_MODULE mod;
                uint64_t bad = ~0ULL;
                if (integ_same_image(YGHV_INTEG_WHICH_SELF, &mod) == 1 &&
                    integ_hash_pages(g_integ_text.addr, NULL, g_integ_text.crc,
                                     g_integ_text.pages, YGHV_INTEG_TEXT_PAGES,
                                     &bad, NULL, NULL) && bad == ~0ULL)
                    flags |= YGHV_INTEG_F_TEXT_OK;
            }
        }
        if (g_integ_sys.ready) {
            flags |= YGHV_INTEG_F_SYS_BASE;
            if (g_integ_sys.partial)
                flags |= YGHV_INTEG_F_SYS_PARTIAL;
            {
                YGHV_SIG_MODULE mod;
                uint64_t bad = ~0ULL;
                if (integ_same_image(YGHV_INTEG_WHICH_KERNEL, &mod) == 1 &&
                    integ_hash_pages(g_integ_sys.addr, NULL, g_integ_sys.crc,
                                     g_integ_sys.pages, YGHV_INTEG_SYS_PAGES,
                                     &bad, NULL, NULL) && bad == ~0ULL)
                    flags |= YGHV_INTEG_F_SYS_OK;
            }
        }
        if (g_integ_ci_page.ci.ran) {
            flags |= YGHV_INTEG_F_CI_RAN;
            if (g_integ_ci_page.ci.options & YGHV_CI_OPT_ENABLED)
                flags |= YGHV_INTEG_F_CI_ENABLED;
            if (g_integ_ci_page.ci.options & YGHV_CI_OPT_TESTSIGN)
                flags |= YGHV_INTEG_F_CI_TESTSIGN;
            if (g_integ_ci_page.ci.options & YGHV_CI_OPT_UMCI)
                flags |= YGHV_INTEG_F_CI_UMCI;
            if (g_integ_ci_page.ci.options & YGHV_CI_OPT_HVCI)
                flags |= YGHV_INTEG_F_CI_HVCI;
            if (g_integ_ci_page.ci.debugger == 1)
                flags |= YGHV_INTEG_F_CI_DEBUGGER;
        }
        if (g_integ_sc_page.sc.ready)
            flags |= YGHV_INTEG_F_SC_BASE;
        if (g_integ_sc_page.sc.msr_ready)
            flags |= YGHV_INTEG_F_MSR_BASE;
        if (g_integ_sp_page.sp.ready)
            flags |= YGHV_INTEG_F_SP_BASE;
        if (g_integ_nfy.ran)
            flags |= YGHV_INTEG_F_NFY_RAN;
        if (flags & (YGHV_INTEG_F_IDT_RAN | YGHV_INTEG_F_MAJOR_RAN |
                     YGHV_INTEG_F_TEXT_BASE | YGHV_INTEG_F_SYS_BASE |
                     YGHV_INTEG_F_CI_RAN | YGHV_INTEG_F_SC_BASE |
                     YGHV_INTEG_F_MSR_BASE |
                     YGHV_INTEG_F_SP_BASE | YGHV_INTEG_F_NFY_RAN))
            flags |= YGHV_INTEG_F_READY;

        /*
         * 9.654: b selects WHICH block the eight qwords describe. Three tables
         * plus two page-hash tables do not fit, and silently dropping the
         * kernel's counts would make "never captured" and "captured and clean"
         * print the same line -- the exact defect this module exists to avoid.
         */
        if (b == YGHV_INTEG_WHICH_KERNEL) {
            uint64_t first_bad = ~0ULL;
            uint64_t crc_now = 0;
            uint64_t crc_then = 0;
            int hres = 0;

            if (g_integ_sys.ready) {
                YGHV_SIG_MODULE mod;
                int same = integ_same_image(YGHV_INTEG_WHICH_KERNEL, &mod);

                if (same == 0)
                    hres = 3;   /* the baseline is about a different image */
                else if (same < 0)
                    hres = 2;   /* cannot resolve it: not a clean reading */
                else
                    hres = integ_hash_pages(g_integ_sys.addr, NULL,
                                            g_integ_sys.crc, g_integ_sys.pages,
                                            YGHV_INTEG_SYS_PAGES, &first_bad,
                                            &crc_now, &crc_then) ? 1 : 2;
                /* page differences are reported through out[5..7], not here */
            }
            out[0] = flags;
            out[1] = g_integ_sys.base;
            out[2] = (uint64_t)g_integ_sys.pages;
            out[3] = g_integ_sys.partial ? 1 : 0;
            /* 1 = re-hashed OK, 2 = could not read, 3 = baseline is a
             * different image (9.654), 0 = no baseline at all. */
            out[4] = g_integ_sys.ready ? (uint64_t)(hres ? hres : 2) : 0;
            if (first_bad != ~0ULL) {
                out[5] = first_bad;
                out[6] = crc_now;
                out[7] = crc_then;
            }
            return 1;
        }

        out[0] = flags;
        out[1] = idt_base;
        out[2] = (uint64_t)idt_limit;
        out[3] = (uint64_t)g_integ_idt.vectors;
        out[4] = (uint64_t)g_integ_idt.nonimage;
        out[5] = (uint64_t)g_integ_major.checked;
        out[6] = (uint64_t)g_integ_major.nonimage;
        out[7] = (uint64_t)g_integ_text.pages;
        return 1;
    }
    case YGHV_INTEG_ACT_IDT:
        return integ_scan_idt(out);
    case YGHV_INTEG_ACT_MAJOR:
        return integ_scan_major(a, out);
    /*
     * 9.657 -- argument mapping, written down because it was wrong for two
     * releases and nobody could see it: control_device passes
     * (action, client_b, client_c) into (action, a, b) here. So the client's
     * FIRST argument after the action is this function's 'a', and its second
     * is 'b'. Before this fix BASELINE/SELFTEXT read 'b' (always 0 from the
     * client) and therefore always measured SELF -- "baseline sys" would have
     * captured our own driver and reported a clean comparison against the
     * wrong image.
     */
    case YGHV_INTEG_ACT_SELFTEXT:
        return integ_selft_text(a, out);
    case YGHV_INTEG_ACT_BASELINE:
        return integ_capture_baseline(a, out);
    case YGHV_INTEG_ACT_CI:
        return integ_scan_ci(out);
    case YGHV_INTEG_ACT_SYSCALL:
        return integ_scan_syscall(a, out);
    case YGHV_INTEG_ACT_IMAGE:
        return integ_scan_target((uint32_t)a, b, out);
    case YGHV_INTEG_ACT_SYSMSR:
        return integ_scan_sysmsr(a, out);
    case YGHV_INTEG_ACT_SELFPROT:
        return integ_scan_selfprot(a, out);
    case YGHV_INTEG_ACT_NOTIFY:
        return integ_scan_notify(out);
    /*
     * 9.664: the load-image registration. Separate action rather than a mode
     * of NOTIFY, because NOTIFY's eight reply slots are already published and
     * adding a fifth use would make one call answer two questions -- the shape
     * of mistake that cost 9.657 a debugging round.
     */
    case YGHV_INTEG_ACT_NFYIMAGE:
        return integ_scan_notify_image(out);
    default:
        RtlZeroMemory(out, 8 * sizeof(uint64_t));
        return 0;
    }
}
