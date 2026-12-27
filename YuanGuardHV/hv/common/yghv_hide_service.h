/*
 * yghv_hide_service.h -- ARCH-04 M5 phase-2: typed shared service for HIDEPAGE.
 *
 * The hide engine (yghv_hide.c) remains the single owner of the hidden-page
 * records, the zero frame, the counters, the ERESOURCE and the IRQL gate.
 * This header only defines the typed request/response the IOCTL and registry
 * adapters share, plus the one dispatcher entry point. Nothing here is a wire
 * format: the adapters keep their existing wire structs, lengths, qword
 * layouts, NTSTATUS values and rsp->reason mapping and only translate to and
 * from these internal types.
 */
#ifndef YGHV_HIDE_SERVICE_H
#define YGHV_HIDE_SERVICE_H

#include <ntddk.h>
#include <stdint.h>

/* Internal semantic operations. Not channel op numbers. */
typedef enum _YGHV_HIDE_SVC_OP {
    YGHV_HIDE_SVC_OP_HIDE   = 0,  /* gpa/va/pid/decoy -> ok, why, count, zero page, grade, stage */
    YGHV_HIDE_SVC_OP_UNHIDE = 1,  /* gpa -> ok, why, count */
    YGHV_HIDE_SVC_OP_STATS  = 2,  /* -> installs, restores, failures, live */
    YGHV_HIDE_SVC_OP_COUNT  = 3   /* -> count */
} yghv_hide_svc_op_t;

typedef struct _YGHV_HIDE_SVC_REQ {
    uint32_t op;        /* yghv_hide_svc_op_t */
    uint32_t reserved;  /* always 0 */
    uint64_t gpa;       /* HIDE / UNHIDE: guest physical page */
    uint64_t va;        /* HIDE: matching guest VA (0 = not supplied) */
    uint64_t pid;       /* HIDE: owning process (0 = not supplied) */
    uint64_t decoy;     /* HIDE: optional decoy frame hint (0 = own zero page) */
} yghv_hide_svc_req_t;

typedef struct _YGHV_HIDE_SVC_RSP {
    int32_t  ok;               /* HIDE/UNHIDE: engine verdict 1/0; STATS/COUNT: 1; BAD_REQ: 0 */
    int32_t  reserved0;        /* always 0 */
    uint64_t why;              /* HIDE / UNHIDE: raw yghv_hide_reason_t from the engine */
    uint64_t count;            /* HIDE / UNHIDE / COUNT: pages currently hidden */
    uint64_t zero_page;        /* HIDE: zero frame in use (0 before one exists) */
    uint64_t last_risk;        /* HIDE: last executability grade */
    uint64_t xpage_last_stage; /* HIDE: last xpage stage */
    uint64_t installs;         /* STATS */
    uint64_t restores;         /* STATS */
    uint64_t failures;         /* STATS */
    uint64_t live;             /* STATS */
} yghv_hide_svc_rsp_t;

/*
 * Internal-only fault for a malformed service request (NULL rsp, NULL req or
 * unknown op). Never serialized to either channel; adapters fail closed if
 * they see it.
 */
#define YGHV_HIDE_SVC_BAD_REQ ((int)-1)

/* req/rsp non-NULL for valid calls. Returns the engine verdict (HIDE/UNHIDE),
 * 1 (STATS/COUNT) or BAD_REQ (malformed request; rsp was zeroed). */
int yghv_hide_svc_exec(const yghv_hide_svc_req_t *req, yghv_hide_svc_rsp_t *rsp);

#endif /* YGHV_HIDE_SERVICE_H */
