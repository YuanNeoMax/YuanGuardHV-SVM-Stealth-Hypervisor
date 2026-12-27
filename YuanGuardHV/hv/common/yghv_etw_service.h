/*
 * yghv_etw_service.h -- ARCH-04 M5 phase-2: typed shared service for ETW.
 *
 * The ETW engine (yghv_etw.c) remains the single owner of the trace-control
 * state. This header only defines the typed request/response the IOCTL and
 * registry adapters share, plus the one dispatcher entry point. Nothing here
 * is a wire format: the adapters keep their existing wire structs, lengths and
 * qword layouts and only translate to/from these internal types.
 */
#ifndef YGHV_ETW_SERVICE_H
#define YGHV_ETW_SERVICE_H

#include <ntddk.h>
#include <stdint.h>
#include "yghv_etw.h"

/* Internal semantic operations. Not channel op numbers. */
typedef enum _YGHV_ETW_SVC_OP {
    YGHV_ETW_SVC_OP_QUERY = 0,  /* read flags, raw reason, last status */
    YGHV_ETW_SVC_OP_APPLY = 1,  /* mode 0 clear / any non-zero restore */
    YGHV_ETW_SVC_OP_STATS = 2   /* counters and last reason */
} yghv_etw_svc_op_t;

typedef struct _YGHV_ETW_SVC_REQ {
    uint32_t op;    /* yghv_etw_svc_op_t */
    int32_t  mode;  /* APPLY only; same int semantics as yghv_etw_apply */
} yghv_etw_svc_req_t;

typedef struct _YGHV_ETW_SVC_RSP {
    int32_t  reason;       /* valid result: yghv_etw_reason_t 0..8 */
    uint32_t reserved;     /* always 0 */
    uint64_t flags;        /* QUERY */
    uint64_t last_status;  /* QUERY */
    uint64_t flags_before; /* APPLY */
    uint64_t flags_after;  /* APPLY */
    uint64_t changed;      /* APPLY */
    uint64_t queries;      /* APPLY / STATS */
    uint64_t updates;      /* APPLY / STATS */
    uint64_t restores;     /* APPLY / STATS */
    uint64_t entry_va;     /* APPLY */
    uint64_t last_reason;  /* STATS */
} yghv_etw_svc_rsp_t;

/*
 * Internal-only fault for a malformed service request (NULL rsp, NULL req or
 * unknown op). Never serialized to either channel; adapters fail closed if
 * they see it.
 */
#define YGHV_ETW_SVC_BAD_REQ ((int)-1)

/* req/rsp non-NULL for valid calls. Returns reason (== rsp->reason) or BAD_REQ. */
int yghv_etw_svc_exec(const yghv_etw_svc_req_t *req, yghv_etw_svc_rsp_t *rsp);

#endif /* YGHV_ETW_SERVICE_H */
