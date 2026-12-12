/*
 * yghv_regchan.h -- 9.765: a command channel that has no device object.
 *
 * WHY THIS EXISTS AT ALL
 *
 *   Everything this driver can do today is reached through one device:
 *   \Device\YuanGuardHV_<8 hex> plus a symbolic link. That is convenient and it
 *   is also the single largest thing a detector can enumerate: the object
 *   manager lists the device, the link is nameable, and the driver writes its
 *   own random suffix into a log file on every load. A capability set that is
 *   meant to be invisible should not announce a door.
 *
 *   This module adds a second, narrower way in: the caller writes one registry
 *   value under a key the driver owns, the driver acts on it, and writes the
 *   answer back to a second value. No device, no symbolic link, no IRP.
 *
 * THE DESIGN PROBLEM, AND WHY THE OBVIOUS SHAPE IS WRONG
 *
 *   The obvious shape -- and the one every public example uses -- is to pass
 *   user-mode POINTERS in the value data and have the driver read and write
 *   through them:
 *
 *       struct { u64 cmd; void *in; void *out; }   <-- DO NOT DO THIS
 *
 *   That is not a channel, it is an arbitrary kernel read/write primitive with
 *   a field named "command" in front of it. Nothing about a registry value
 *   proves the caller intended to hand over an address; the driver would be
 *   trusting a number. And the registry value is writable by anything that can
 *   write the key, so the set of callers is exactly the set of principals with
 *   write access -- which is not an authorization decision, it is an accident.
 *
 *   So this channel carries DATA, never addresses:
 *
 *       request  = fixed-size struct of integers (no pointers, ever)
 *       response = fixed-size struct of integers (no pointers, ever)
 *
 *   The response is written back into the registry by the driver itself, which
 *   means the caller never has to nominate a destination address at all. There
 *   is no pointer in the protocol to misuse.
 *
 * WHY THE CALLBACK RUNS AT POST, NOT PRE
 *
 *   The PRE notification (RegNtPreSetValueKey) runs with the registry's own
 *   locks held. Writing a value from inside it -- which is what producing a
 *   response requires -- takes the same locks again: a self-deadlock that would
 *   present as a hung machine with no bugcheck, the exact shape this project
 *   already paid for with the frozen-TSC hang.
 *
 *   The POST notification (RegNtPostSetValueKey) runs after the operation has
 *   completed and its locks are released, which is why every write this module
 *   performs happens there.
 *
 * AND WHY THERE IS A RE-ENTRY GUARD
 *
 *   Writing the response is itself a registry write, which would notify this
 *   very callback. The guard is not "assume it cannot happen": the response is
 *   written to a DIFFERENT value name than the request, the callback only acts
 *   on the request name, and a per-CPU depth counter makes a nested entry
 *   visible (and counted) instead of silently recursing.
 */
#ifndef YGHV_REGCHAN_H
#define YGHV_REGCHAN_H

#include <ntddk.h>
#include <stdint.h>

/*
 * The key the driver owns. Creating it is the driver's job; a caller only ever
 * writes values under it.
 */
#define YGHV_REGCHAN_KEY      L"\\Registry\\Machine\\Software\\YuanGuardHV"
#define YGHV_REGCHAN_VAL_REQ  L"cmd"
#define YGHV_REGCHAN_VAL_RSP  L"rsp"

/* Magic word so a stray write to a same-named key is ignored instead of parsed. */
#define YGHV_REGCHAN_MAGIC    0x59474331u   /* 'YGC1' */

/* What a request looks like. Integers only -- see the header comment. */
typedef struct _YGHV_REGCHAN_REQ {
    uint32_t magic;      /* YGHV_REGCHAN_MAGIC, or the request is ignored */
    uint32_t op;         /* command number, see yghv_regchan_cmd_t */
    uint64_t arg0;
    uint64_t arg1;
    uint64_t arg2;
    uint64_t arg3;
} YGHV_REGCHAN_REQ;

typedef struct _YGHV_REGCHAN_RSP {
    uint32_t magic;
    uint32_t reason;     /* YGHV_REGCHAN_OK or the refusal */
    uint64_t out[6];     /* op-specific readings */
} YGHV_REGCHAN_RSP;

typedef enum _YGHV_REGCHAN_CMD {
    YGHV_RC_PING       = 0,  /* out[0] = protocol version, out[1] = ops handled */
    YGHV_RC_ETW_QUERY  = 1,  /* out[0] = flags, out[1] = reason code */
    YGHV_RC_ETW_APPLY  = 2,  /* arg0 = 0 clear / 1 restore; out[0..5] = state */
    YGHV_RC_HIDE_PAGE  = 3,  /* arg0=gpa arg1=va arg2=pid arg3=decoy */
    YGHV_RC_UNHIDE     = 4,  /* arg0 = gpa */
    YGHV_RC_APC_RUN    = 5   /* arg0 = pid, arg1 = RIP to run; see yghv_apc.h */
} yghv_regchan_cmd_t;

typedef enum _YGHV_REGCHAN_REASON {
    YGHV_REGCHAN_OK          = 0,
    YGHV_REGCHAN_NOT_STARTED = 1,
    YGHV_REGCHAN_BAD_MAGIC   = 2,
    YGHV_REGCHAN_BAD_SIZE    = 3,
    YGHV_REGCHAN_BAD_OP      = 4,
    YGHV_REGCHAN_IRQL        = 5,
    YGHV_REGCHAN_CALL_FAILED = 6,
    YGHV_REGCHAN_NO_REPLY    = 7,
    YGHV_REGCHAN_REENTRANT   = 8
} yghv_regchan_reason_t;

/* Register the callback and create the key. PASSIVE. Returns 1 on success. */
/*
 * 9.772: TAKES THE DRIVER OBJECT, BECAUSE CmRegisterCallbackEx REQUIRES IT.
 *
 * The first version passed NULL for the DriverObject argument. That call returns
 * STATUS_INVALID_PARAMETER, so the callback was never registered -- and the
 * failure was invisible because the message went to LOG_ERROR, which in a
 * release build reaches DbgPrint and nothing else.
 *
 * Measured consequence: a well-formed PING written to the key left
 * requests/handled/replies/reenters/rejects all zero.
 */
int yghv_regchan_start(PDRIVER_OBJECT driver);

/* The NTSTATUS the registration call returned (0 = registered). */
uint64_t yghv_regchan_last_status(void);

/* Unregister and delete nothing (the key stays; its values are the reply channel). */
void yghv_regchan_stop(void);

/*
 * Readings for the unload report. Every counter here is a fact about what this
 * channel DID, not about what it was asked to do:
 *   requests   callbacks that carried our magic and a valid size
 *   handled    requests that reached the dispatcher
 *   replies    responses successfully written back
 *   reenters   nested entries the guard caught
 *   rejects    requests refused before dispatch, with the reason
 */
void yghv_regchan_stats(uint64_t *requests, uint64_t *handled,
                        uint64_t *replies, uint64_t *reenters,
                        uint64_t *rejects);

#endif /* YGHV_REGCHAN_H */
