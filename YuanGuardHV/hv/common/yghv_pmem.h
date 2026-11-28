/*
 * yghv_pmem.h -- 9.701
 *
 * The four functions that used to live at the top of yghv_proc.c and cross a
 * translation unit now. Nothing here owns state: every call is a read of memory
 * someone else allocated, and each one can fail instead of faulting.
 */
#ifndef YGHV_PMEM_H
#define YGHV_PMEM_H

#include <ntddk.h>

/* Read / write one 64-bit word at a virtual address. Return 1 on success. */
int yghv_p_read64(UINT64 va, UINT64 *out);
int yghv_p_write64(UINT64 va, UINT64 value);

/* Walk the thread list and report the offsets the callers need. 0 on failure. */
int yghv_probe_thread_list(PEPROCESS proc, UINT16 *out_head, UINT16 *out_entry);

/* Probe the token field layout for one process. 0 on failure. */
int yghv_probe_token(PEPROCESS sys, UINT16 *out_off);

#endif /* YGHV_PMEM_H */
