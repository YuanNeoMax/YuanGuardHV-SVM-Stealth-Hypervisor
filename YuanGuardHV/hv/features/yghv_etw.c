/*
 * yghv_etw.c -- 9.765. See common/yghv_etw.h for what this does and why it is
 * a field write instead of a code patch.
 *
 * THE ONE THING TO KNOW BEFORE READING THE BODY
 *
 *   Windows' system-call tracing (the stream that reveals every function call a
 *   process makes) is produced by ONE logger session -- the Circular Kernel
 *   Context Logger -- and whether system calls are recorded is a flag in that
 *   session's configuration, not a code path. Clearing the flag stops the events
 *   where they are produced. No code page is touched, so none of the failure
 *   modes this tree recorded for patches (0x139 / 0x7F at a hot asm site, INT3
 *   slot ownership, shadow-frame release on unload) apply.
 *
 * WHY EVERY STEP IS MEASURED TWICE
 *
 *   "Asked the kernel to change a flag" and "the flag changed" are different
 *   facts, and this project has paid for the confusion repeatedly: 9.761's fix
 *   sat after an early return and the readout (0xc) is what proved it never ran.
 *   So the sequence here is read -> write -> read again, and the answer is the
 *   DIFFERENCE between the two reads. If the update call reports success and the
 *   flag is unchanged, that is VERIFY_FAIL, not OK.
 *
 * WHY THE BASELINE IS SAVED
 *
 *   Clearing a system-wide flag is a machine-state change that must be
 *   reversible. The baseline is what the session reported before the first
 *   write; restore puts exactly that back. If no baseline was ever taken,
 *   restore refuses (NO_BASELINE) rather than writing a guess -- a guessed
 *   restore is how a "suppression" becomes a permanent crippling of the
 *   machine's diagnostics.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_etw.h"
#include "debug.h"

/* ------------------------------------------------------------------ */
/* The structures.                                                     */
/*                                                                     */
/* Declared here, not pulled from a WDK header: EVENT_TRACE_PROPERTIES */
/* is a user-mode/tracing API structure and the kernel-mode build of    */
/* this tree does not have it. The layout below is the documented one  */
/* and the static asserts are what keeps that claim honest.            */
/* ------------------------------------------------------------------ */
/*
 * 9.360's compile-time assert, local to this TU for the same reason mem_bp.c
 * keeps its own: the structures below are the module's central claim, and a
 * wrong size must fail the BUILD with a line and a number rather than turn into
 * a query that silently answers zero.
 */
#define YGHV_STATIC_ASSERT_ETW(cond, tag) \
    typedef char yghv_etw_assert_##tag[(cond) ? 1 : -1]

/*
 * WNODE_HEADER, corrected.
 *
 * 9.765 FIRST ATTEMPT WAS WRONG AND THE FIRST ON-MACHINE CALL PROVED IT: the
 * query came back reason=4 (QUERY_FAIL) with every flag zero, which is what a
 * structurally wrong buffer looks like from the outside.
 *
 * What I had written, and why each field was wrong:
 *
 *   ULONG_PTR BufferSize     -- it is a ULONG. Making it a pointer-width value
 *                               shifted ProviderId, and therefore every field
 *                               after it, by four bytes.
 *   ULONG_PTR ProviderId     -- same.
 *   (no TimeStamp)           -- WNODE_HEADER has a LARGE_INTEGER TimeStamp
 *                               between the handle union and Guid. Without it the
 *                               Guid/ClientContext/Flags trio sat eight bytes
 *                               early.
 *   ULONG64 Guid             -- Guid is NOT the GUID's value. It is the OFFSET,
 *                               inside this buffer, at which the GUID is stored.
 *                               Treating it as an 8-byte value put the GUID's
 *                               first two words where the offset belongs.
 *
 * The layout below is the documented one, and the static asserts are what keep
 * the claim honest -- a wrong WNODE_HEADER fails structurally, not loudly.
 */
typedef struct _YGHV_ETW_WNODE {
    uint32_t BufferSize;        /* 0x00  total size of the properties buffer */
    uint32_t ProviderId;        /* 0x04 */
    uint64_t HistoricalContext; /* 0x08  (or Version+Linkage) */
    uint64_t KernelHandle;      /* 0x10  (or CountLost, or a GUID pointer) */
    uint64_t TimeStamp;         /* 0x18 */
    uint32_t Guid;              /* 0x20  OFFSET of the GUID inside this buffer */
    uint32_t ClientContext;     /* 0x24 */
    uint32_t Flags;             /* 0x28 */
    uint32_t Pad;               /* 0x2C  keeps the whole thing 8-aligned */
} YGHV_ETW_WNODE;

YGHV_STATIC_ASSERT_ETW(sizeof(YGHV_ETW_WNODE) == 0x30, wnode_is_48_bytes);

typedef struct _YGHV_ETW_PROPS {
    YGHV_ETW_WNODE Wnode;       /* 0x00 */
    uint32_t BufferSize;        /* 0x30 */
    uint32_t MinimumBuffers;    /* 0x34 */
    uint32_t MaximumBuffers;    /* 0x38 */
    uint32_t MaximumFileSize;   /* 0x3C */
    uint32_t LogFileMode;       /* 0x40 */
    uint32_t FlushTimer;        /* 0x44 */
    uint32_t EnableFlags;       /* 0x48  <- the field this whole module edits */
    int32_t  AgeLimit;          /* 0x4C */
    uint32_t NumberOfBuffers;   /* 0x50 */
    uint32_t FreeBuffers;       /* 0x54 */
    uint32_t EventsLost;        /* 0x58 */
    uint32_t BuffersWritten;    /* 0x5C */
    uint32_t LogBuffersLost;    /* 0x60 */
    uint32_t RealTimeBuffersLost;/*0x64 */
    uint64_t LoggerThreadId;    /* 0x68 */
    uint32_t LogFileNameOffset; /* 0x70 */
    uint32_t LoggerNameOffset;  /* 0x74 */
} YGHV_ETW_PROPS;

YGHV_STATIC_ASSERT_ETW(sizeof(YGHV_ETW_PROPS) == 0x78, props_is_120_bytes);

/*
 * The CKCL flavour: three extra qwords and a provider name after the documented
 * structure. The GUID the WNODE points at lives after that, at a fixed offset
 * this module computes rather than guesses.
 */
typedef struct _YGHV_ETW_CKCL_PROPS {
    YGHV_ETW_PROPS Base;        /* 0x00 .. 0x77 */
    uint64_t Unknown[3];        /* 0x78 */
    UNICODE_STRING ProviderName;/* 0x90 */
    uint8_t  Guid[16];          /* 0xA0 */
    uint8_t  Name[128];         /* 0xB0  the logger name, UTF-16 */
} YGHV_ETW_CKCL_PROPS;

#define YGHV_ETW_GUID_OFFSET  ((uint32_t)FIELD_OFFSET(YGHV_ETW_CKCL_PROPS, Guid))
#define YGHV_ETW_NAME_OFFSET  ((uint32_t)FIELD_OFFSET(YGHV_ETW_CKCL_PROPS, Name))
#define YGHV_ETW_NAME_CHARS   30   /* "Circular Kernel Context Logger" is 30 */

YGHV_STATIC_ASSERT_ETW(YGHV_ETW_GUID_OFFSET == 0xA0, guid_offset_is_a0);
YGHV_STATIC_ASSERT_ETW(YGHV_ETW_NAME_OFFSET == 0xB0, name_offset_is_b0);

/* One page for every trace-control buffer: what the driver allocates, what the
 * header must declare, and what the call must be told. All three agree or the
 * call is refused (measured: 0xC000000D). */
#define YGHV_ETW_BUF_SIZE 4096u

/* The command numbers the trace-control entry point takes. */
#define YGHV_ETW_CMD_QUERY  3
#define YGHV_ETW_CMD_UPDATE 4

/* EVENT_TRACE_FLAG_SYSTEMCALL -- the one bit that decides whether the kernel
 * records every system call. Cleared means "not recorded". */
#define YGHV_ETW_FLAG_SYSTEMCALL 0x00000010u

/* WNODE_FLAG_TRACED_GUID */
#define YGHV_ETW_WNODE_FLAG_TRACED_GUID 0x00020000u
/* EVENT_TRACE_BUFFERING_MODE */
#define YGHV_ETW_LOGFILE_BUFFERING 0x40000000u

/*
 * The session's identity: {54dea73a-ed1f-42a4-af71-3e63d056f174}.
 *
 * STORED AS 16 BYTES, IN GUID MEMORY ORDER, and that is the second thing the
 * first version got wrong: a GUID is {Data1:dword LE, Data2:word LE, Data3:word
 * LE, Data4:8 bytes}. Writing it as four dwords collapses Data4 into one word
 * and drops the rest, so the kernel compares a 16-byte pattern that only matches
 * for the first 14 bytes -- i.e. never.
 */
static const uint8_t g_etw_ckcl_guid[16] = {
    0x3a, 0xa7, 0xde, 0x54,     /* Data1 = 0x54dea73a, little-endian */
    0x1f, 0xed,                 /* Data2 = 0xed1f,      little-endian */
    0xa4, 0x42,                 /* Data3 = 0x42a4,      little-endian */
    0xaf, 0x71, 0x3e, 0x63, 0xd0, 0x56, 0xf1, 0x74   /* Data4, as-is */
};

/*
 * THE SIGNATURE, AND THE MISTAKE THAT COST THREE BUILDS.
 *
 *   NTSTATUS NtTraceControl(ULONG  RequestCode,
 *                           PVOID  InputBuffer,
 *                           ULONG  InputBufferLen,
 *                           PVOID  OutputBuffer,
 *                           PULONG ReturnLength);      <- FIVE arguments
 *
 * The first version declared SIX -- it had an extra ULONG before ReturnLength,
 * copied from a user-mode prototype that takes a separate output length. On x64
 * the sixth argument does not appear from nowhere: every argument after the
 * fourth shifted, so the kernel read our BUFFER SIZE (0x1000) as the address of
 * the return-length variable and tried to write there.
 *
 * Measured consequence, three builds in a row: every call answered
 * 0xC000000D (STATUS_INVALID_PARAMETER) with all flags zero. Structural reviews
 * of WNODE_HEADER, the CKCL extension and ProviderName all followed, and none of
 * them was the defect -- the ARITY was. A wrong arity is invisible to the
 * compiler because the call goes through a function pointer.
 */
typedef NTSTATUS (*YGHV_ETW_CONTROL_FN)(uint32_t, void *, uint32_t, void *,
                                        uint32_t *);

static YGHV_ETW_CONTROL_FN g_etw_control;
static uint64_t g_etw_entry_va;
static uint64_t g_etw_flags_baseline;
static int      g_etw_have_baseline;
static uint64_t g_etw_updates;
static uint64_t g_etw_queries;
static uint64_t g_etw_restores;
static uint64_t g_etw_last_reason;
static uint64_t g_etw_last_status;     /* raw NTSTATUS of the last control call */
static uint64_t g_etw_changed_total;

/*
 * Resolution. The entry point is not in any WDK header and is not something a
 * driver links against. MmGetSystemRoutineAddress is the tree's established
 * route for exactly this case (it resolves by exported name), and the negative
 * answer is remembered so a machine without it does not pay for the lookup on
 * every call.
 */
int yghv_etw_init(void) {
    if (g_etw_control != NULL)
        return 1;

    {
        UNICODE_STRING name;
        PVOID found;

        RtlInitUnicodeString(&name, L"ZwTraceControl");
        found = MmGetSystemRoutineAddress(&name);
        if (found == NULL) {
            /* Not fatal: an IOCTL arriving before a successful resolve answers
             * NO_ENTRY, which the client can print. */
            g_etw_entry_va = 0;
            return 0;
        }
        g_etw_control = (YGHV_ETW_CONTROL_FN)found;
        g_etw_entry_va = (uint64_t)(ULONG_PTR)found;
    }
    return 1;
}

/*
 * One query, one page of scratch, freed on every path.
 *
 * The session properties buffer must be one page: the kernel writes back the
 * full structure for a query answer and a smaller buffer is an error it does
 * not always report as one.
 */
/*
 * Fill one request/response buffer.
 *
 * THE GUID IS AN OFFSET, NOT A VALUE. Wnode.Guid says "the 16 bytes at this
 * offset in this buffer are the session's GUID"; the GUID itself is copied into
 * the buffer at that offset. Setting Wnode.Guid to the GUID's first eight bytes
 * -- which the first version did -- leaves the kernel reading an offset of
 * 0x54DEA73A and refusing the call.
 */
static void yghv_etw_fill_props(YGHV_ETW_CKCL_PROPS *p) {
    RtlZeroMemory(p, sizeof(*p));

    /*
     * BufferSize is THE BUFFER THIS CALL PASSES, not the size of the structure
     * declared here: the call below hands the kernel PAGE_SIZE bytes, and the
     * kernel insists the header agrees. Measured: with sizeof(*p) in this field
     * the query came back 0xC000000D (STATUS_INVALID_PARAMETER) with every flag
     * zero -- a refusal, not an empty answer.
     */
    p->Base.Wnode.BufferSize = YGHV_ETW_BUF_SIZE;
    p->Base.Wnode.Flags = YGHV_ETW_WNODE_FLAG_TRACED_GUID;
    p->Base.Wnode.Guid = YGHV_ETW_GUID_OFFSET;     /* the offset, not the value */
    p->Base.Wnode.ClientContext = 3;               /* QPC */
    RtlCopyMemory(p->Guid, g_etw_ckcl_guid, sizeof(g_etw_ckcl_guid));

    p->Base.BufferSize = sizeof(uint32_t);
    p->Base.MinimumBuffers = 2;
    p->Base.MaximumBuffers = 2;
    p->Base.LogFileMode = YGHV_ETW_LOGFILE_BUFFERING;
    p->Base.LoggerNameOffset = YGHV_ETW_NAME_OFFSET;

    /*
     * The session's own name, and a POINTER to it.
     *
     * The first version filled the Name bytes and left ProviderName as a zeroed
     * UNICODE_STRING. That is a string with Length 0 and a NULL Buffer, and the
     * control routine asks for the logger BY NAME when the GUID alone does not
     * identify it -- so it received an empty name and refused the whole call
     * with 0xC000000D. Measured twice: once with the wrong WNODE_HEADER, once
     * with this, and both times the only symptom was that same status.
     */
    {
        static const WCHAR name[] = L"Circular Kernel Context Logger";
        RtlCopyMemory(p->Name, name, sizeof(name));
        p->ProviderName.Length = (USHORT)(sizeof(name) - sizeof(WCHAR));
        p->ProviderName.MaximumLength = (USHORT)sizeof(name);
        p->ProviderName.Buffer = (PWSTR)p->Name;
    }
}

int yghv_etw_query(uint64_t *flags_out) {
    YGHV_ETW_CKCL_PROPS *p;
    uint32_t returned = 0;
    NTSTATUS st;

    if (flags_out == NULL)
        return YGHV_ETW_BAD_ARG;
    if (KeAreAllApcsDisabled())
        return YGHV_ETW_IRQL;
    if (!yghv_etw_init())
        return YGHV_ETW_NO_ENTRY;

    p = (YGHV_ETW_CKCL_PROPS *)ExAllocatePoolWithTag(NonPagedPool, YGHV_ETW_BUF_SIZE, 'wteY');
    if (p == NULL)
        return YGHV_ETW_QUERY_FAIL;

    yghv_etw_fill_props(p);

    st = g_etw_control(YGHV_ETW_CMD_QUERY, p, YGHV_ETW_BUF_SIZE, p, &returned);
    InterlockedIncrement64((volatile LONG64 *)&g_etw_queries);
    InterlockedExchange64((volatile LONG64 *)&g_etw_last_status, (LONG64)(ULONG)st);

    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(p, 'wteY');
        return YGHV_ETW_QUERY_FAIL;
    }

    *flags_out = p->Base.EnableFlags;

    /*
     * A query that answers zero for every field is the shape of "the session is
     * not running", and it must not be reported as "flags are 0" -- those two
     * facts lead to opposite conclusions about whether a suppression worked.
     */
    if (p->Base.EnableFlags == 0 && p->Base.BufferSize == 0 &&
        p->Base.NumberOfBuffers == 0) {
        ExFreePoolWithTag(p, 'wteY');
        return YGHV_ETW_NO_SESSION;
    }

    ExFreePoolWithTag(p, 'wteY');
    return YGHV_ETW_OK;
}

/*
 * Set or clear the system-call bit. ONE field write, through the control entry
 * point -- no code, no IDT, no hook.
 */
static int yghv_etw_update(uint32_t enable_flags) {
    YGHV_ETW_CKCL_PROPS *p;
    uint32_t returned = 0;
    NTSTATUS st;
    int reason;

    p = (YGHV_ETW_CKCL_PROPS *)ExAllocatePoolWithTag(NonPagedPool, YGHV_ETW_BUF_SIZE, 'wteY');
    if (p == NULL)
        return YGHV_ETW_UPDATE_FAIL;

    yghv_etw_fill_props(p);
    p->Base.EnableFlags = enable_flags;

    st = g_etw_control(YGHV_ETW_CMD_UPDATE, p, YGHV_ETW_BUF_SIZE, p, &returned);
    InterlockedIncrement64((volatile LONG64 *)&g_etw_updates);
    InterlockedExchange64((volatile LONG64 *)&g_etw_last_status, (LONG64)(ULONG)st);
    ExFreePoolWithTag(p, 'wteY');

    reason = NT_SUCCESS(st) ? YGHV_ETW_OK : YGHV_ETW_UPDATE_FAIL;
    return reason;
}

int yghv_etw_apply(int mode, yghv_etw_state_t *state) {
    uint64_t before = 0;
    uint64_t after = 0;
    uint32_t wanted_flags;
    int reason;

    if (state == NULL)
        return YGHV_ETW_BAD_ARG;
    RtlZeroMemory(state, sizeof(*state));

    if (KeAreAllApcsDisabled()) {
        reason = YGHV_ETW_IRQL;
        goto out;
    }
    if (!yghv_etw_init()) {
        reason = YGHV_ETW_NO_ENTRY;
        goto out;
    }

    /* ---- 1. baseline read ---- */
    reason = yghv_etw_query(&before);
    if (reason != YGHV_ETW_OK)
        goto out;

    if (mode == 0) {
        /*
         * Clear ONLY the system-call bit and keep every other flag: the other
         * bits describe what else the session records, and clearing them would
         * be a much larger change than the one this feature is for.
         */
        wanted_flags = (uint32_t)before & ~(uint32_t)YGHV_ETW_FLAG_SYSTEMCALL;

        /* Remember the baseline the FIRST time, not the last time: restore must
         * go back to what the machine looked like before this module ran. */
        if (!g_etw_have_baseline) {
            g_etw_flags_baseline = before;
            g_etw_have_baseline = 1;
        }
    } else {
        if (!g_etw_have_baseline) {
            reason = YGHV_ETW_NO_BASELINE;
            goto out;
        }
        wanted_flags = (uint32_t)g_etw_flags_baseline;
    }

    /* ---- 2. the write ---- */
    reason = yghv_etw_update(wanted_flags);
    if (reason != YGHV_ETW_OK)
        goto out;

    /* ---- 3. read it back. This is the measurement, not the status code. ---- */
    reason = yghv_etw_query(&after);
    if (reason != YGHV_ETW_OK)
        goto out;

    state->flags_before = before;
    state->flags_after = after;
    state->changed = (before ^ after);

    if (mode == 0) {
        if ((after & YGHV_ETW_FLAG_SYSTEMCALL) != 0) {
            reason = YGHV_ETW_VERIFY_FAIL;
            goto out;
        }
    } else {
        InterlockedIncrement64((volatile LONG64 *)&g_etw_restores);
        if ((after & YGHV_ETW_FLAG_SYSTEMCALL) !=
            (g_etw_flags_baseline & YGHV_ETW_FLAG_SYSTEMCALL)) {
            reason = YGHV_ETW_VERIFY_FAIL;
            goto out;
        }
    }

    InterlockedExchangeAdd64((volatile LONG64 *)&g_etw_changed_total,
                             (LONG64)state->changed);
    reason = YGHV_ETW_OK;

out:
    state->reason = (uint64_t)reason;
    state->updates = g_etw_updates;
    state->queries = g_etw_queries;
    state->restores = g_etw_restores;
    state->entry_va = g_etw_entry_va;
    InterlockedExchange64((volatile LONG64 *)&g_etw_last_reason, (LONG64)reason);
    return reason;
}

uint64_t yghv_etw_last_status(void) {
    return g_etw_last_status;
}

void yghv_etw_stats(uint64_t *updates, uint64_t *queries, uint64_t *restores,
                    uint64_t *last_reason) {
    if (updates)     *updates = g_etw_updates;
    if (queries)     *queries = g_etw_queries;
    if (restores)    *restores = g_etw_restores;
    if (last_reason) *last_reason = g_etw_last_reason;
}
