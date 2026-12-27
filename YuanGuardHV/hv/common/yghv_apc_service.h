/*
 * yghv_apc_service.h -- ARCH-04 M5 phase-2: typed shared service for APC.
 *
 * The APC engine (yghv_apc.c) remains the single owner of thread selection,
 * the frame write, the reason codes, the counters, the references and the
 * freeze/resume sequence. This header only defines the typed request/response
 * the IOCTL and registry adapters share, plus the one dispatcher entry point.
 * Nothing here is a wire format: the adapters keep their existing wire structs,
 * lengths, qword layouts, NTSTATUS values and rsp->reason mapping and only
 * translate to and from these internal types.
 */
#ifndef YGHV_APC_SERVICE_H
#define YGHV_APC_SERVICE_H

#include <stdint.h>

/* Internal semantic operations. Not channel op numbers. */
typedef enum _YGHV_APC_SVC_OP {
    YGHV_APC_SVC_OP_RUN_FULL   = 0, /* yghv_apc_run: full state + raw reason */
    YGHV_APC_SVC_OP_RUN_SIMPLE = 1, /* yghv_apc_run_simple: pid32 -> 1/0 + tid + why */
    YGHV_APC_SVC_OP_STATS      = 2  /* yghv_apc_stats: attempts, ok, no_gui, frame_fail */
} yghv_apc_svc_op_t;

typedef struct _YGHV_APC_SVC_REQ {
    uint32_t op;        /* yghv_apc_svc_op_t */
    uint32_t reserved;  /* always 0; not validated */
    uint32_t pid32;     /* RUN_SIMPLE only: already-truncated low 32-bit pid (ULONG semantics) */
    uint32_t reserved1; /* always 0; not validated */
    uint64_t pid;       /* RUN_FULL only: the full 64-bit pid */
    uint64_t rip;       /* RUN_FULL / RUN_SIMPLE: the full 64-bit user RIP */
} yghv_apc_svc_req_t;

typedef struct _YGHV_APC_SVC_RSP {
    int32_t  reason;         /* valid result: FULL=raw engine reason; SIMPLE=1/0; STATS=YGHV_APC_OK */
    int32_t  reserved0;      /* always 0 */
    uint64_t why;            /* RUN_SIMPLE only: raw engine reason (0..10) */
    uint64_t tid_chosen;     /* FULL=st.tid_chosen; SIMPLE=simple's tid */
    uint64_t rip_after;      /* RUN_FULL only */
    uint64_t threads_seen;   /* RUN_FULL only */
    uint64_t gui_threads;    /* RUN_FULL only */
    uint64_t frozen_skipped; /* RUN_FULL only */
    uint64_t attempts;       /* STATS only */
    uint64_t ok;             /* STATS only */
    uint64_t no_gui;         /* STATS only */
    uint64_t frame_fail;     /* STATS only */
} yghv_apc_svc_rsp_t;

/*
 * Internal-only fault for a malformed service request (NULL rsp, NULL req or
 * unknown op). Never serialized to either channel; adapters fail closed if
 * they see it.
 */
#define YGHV_APC_SVC_BAD_REQ ((int)-1)

/* req/rsp non-NULL for valid calls. Returns the engine verdict (FULL), the
 * simple 1/0 (SIMPLE), YGHV_APC_OK (STATS) or BAD_REQ (malformed; rsp zeroed). */
int yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp);

#endif /* YGHV_APC_SERVICE_H */
