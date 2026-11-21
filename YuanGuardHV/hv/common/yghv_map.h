/*
 * yghv_map.h -- the six injection-depth operations (9.632).
 *
 * WHAT CHANGES BETWEEN 9.592 AND THIS
 *
 *   9.592 shipped five primitives that move bytes: alloc, write, free, thread,
 *   apc. With those, "inject a DLL" means the CLIENT reads the file, writes
 *   every byte through WRITE, and calls LoadLibraryW as a thread -- which
 *   leaves the whole image on the heap, with a header, at an address the
 *   process's own module list does not know about, and with PAGE_READWRITE
 *   until someone protects it.
 *
 *   These six are the operations a loader performs and a byte-copier does not:
 *
 *     23 section  map a file as an image section straight into the target
 *     24 manual   read the file here, lay the image out at a chosen base
 *     25 relocs   fix up DIR64 entries after the image moved
 *     26 imports  resolve the import table against the target's real modules
 *     27 tls      run the TLS callbacks the image declares
 *     28 entry    call DllMain with DLL_PROCESS_ATTACH
 *
 *   Each is a separate operation on purpose. A single "manual map" verb would
 *   be six steps behind one exit code, and when it failed the operator would
 *   have to guess which of the six was wrong. 24 composes 25-28 internally,
 *   but 25-28 are also reachable alone, against an image that is already
 *   there -- so each of them can be proven on a machine by itself.
 *
 * WHAT IS DELIBERATELY NOT HERE
 *
 *   Loading a module that the target does not already have. Resolving an
 *   import needs the dependency present; a driver has no LoadLibrary, and
 *   recursively image-mapping dependencies would produce a graph whose second
 *   level also cannot be resolved. A missing dependency is reported by name
 *   (first_missing) and the operation fails closed.
 *
 * IRQL: PASSIVE_LEVEL. Files, sections, process handles and thread creation
 * all require it.
 */

#ifndef YGHV_MAP_H
#define YGHV_MAP_H

#include <ntddk.h>
#include <stdint.h>

#include "yghv_pe.h"

/*
 * Status codes. They continue the YGHV_INJ_E_* sequence from yghv_inject.h
 * (0..10) rather than starting a new table, because the client has one error
 * translator and one IOCTL -- two numbering schemes would be two places to
 * get the same wrong message.
 */
#define YGHV_MAP_E_PATH     11   /* path empty, too long, or not openable */
#define YGHV_MAP_E_SECTION  12   /* the image section could not be created */
#define YGHV_MAP_E_VIEW     13   /* the section could not be mapped into the target */
#define YGHV_MAP_E_PARSE    14   /* the image is not a usable PE */
#define YGHV_MAP_E_RELOC    15   /* a relocation could not be applied */
#define YGHV_MAP_E_IMPORT   16   /* an import could not be resolved */
#define YGHV_MAP_E_TLS      17   /* the TLS directory could not be handled */
#define YGHV_MAP_E_ENTRY    18   /* DllMain did not run, or did not return */
/* 19 was E_STUB in an earlier draft and is not used now; the number is left
 * out rather than reused, so an old client's message stays true. */
#define YGHV_MAP_E_SPACE    20   /* file or image above the ceiling */
#define YGHV_MAP_E_ACCESS   21   /* the target could not be opened with the rights needed */

/* Ceilings. Same reasoning as YGHV_INJ_MAX_ALLOC: policy, not a technical
 * limit -- a driver that will map any size on request is a different tool. */
#define YGHV_MAP_MAX_FILE   (16u * 1024u * 1024u)   /* raw file bytes read */
#define YGHV_MAP_MAX_IMAGE  (64u * 1024u * 1024u)   /* SizeOfImage allocated */
#define YGHV_MAP_MAX_PATH   512u
#define YGHV_MAP_MAX_TLS    32u                     /* callbacks reported */

/* ---- 24: manual map flags, and the stage bits it reports ---- */

#define YGHV_MAP_F_RUN_TLS   0x1u   /* run TLS callbacks after imports */
#define YGHV_MAP_F_CALL_ENTRY 0x2u  /* call DllMain after TLS */

#define YGHV_MAP_STAGE_HEADERS 0x001u
#define YGHV_MAP_STAGE_SECTIONS 0x002u
#define YGHV_MAP_STAGE_RELOCS  0x004u
#define YGHV_MAP_STAGE_IMPORTS 0x008u
#define YGHV_MAP_STAGE_PROTECT 0x010u
#define YGHV_MAP_STAGE_TLS     0x020u
#define YGHV_MAP_STAGE_ENTRY   0x040u

/*
 * The reply layout is fixed for all six so the client has one reader. A
 * field an operation does not fill is left zero -- zero is what a caller
 * reads as "not reached", which is also what the stage bits say.
 */
#define YGHV_MAP_Q_BASE        0
#define YGHV_MAP_Q_SIZE        1
#define YGHV_MAP_Q_SECTIONS    2
#define YGHV_MAP_Q_ENTRY_VA    3
#define YGHV_MAP_Q_RELOC_OK    4
#define YGHV_MAP_Q_RELOC_SKIP  5
#define YGHV_MAP_Q_IMPORT_OK   6
#define YGHV_MAP_Q_IMPORT_BAD  7
#define YGHV_MAP_Q_TLS_COUNT   8
#define YGHV_MAP_Q_TLS_STARTED 9
#define YGHV_MAP_Q_ENTRY_RET   10
#define YGHV_MAP_Q_STAGE       11
#define YGHV_MAP_Q_OUT_USED    12   /* how many qwords below are meaningful */
#define YGHV_MAP_Q_STATUS      13   /* the operation's own status code */

/*
 * WHY THE STATUS CODE HAS ITS OWN SLOT INSTEAD OF OUT[0]
 *
 *   Ops 0..5 answer with success in out[0] and their code in out[1]. These six
 *   cannot: out[0] is the mapped base, and a successful map at a base of zero
 *   would be indistinguishable from a failure. So out[13] carries the code and
 *   every other slot carries data, zero meaning "this operation did not reach
 *   that field". The stage mask says the same thing in more detail, which is
 *   why a caller that reads only the stage bits still cannot mistake a stop
 *   halfway for a success.
 */

/* TLS callback addresses are reported from here up, YGHV_MAP_MAX_TLS of them. */
#define YGHV_MAP_Q_TLS_FIRST   16

/* ---- the six sub-operations, as they arrive in an INJECT request ---- */

#define YGHV_MAP_OP_SECTION    6
#define YGHV_MAP_OP_MANUAL     7
#define YGHV_MAP_OP_RELOC      8
#define YGHV_MAP_OP_IMPORT     9
#define YGHV_MAP_OP_TLS        10
#define YGHV_MAP_OP_ENTRY      11

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 23 -- map the file as an image section into the target.
 *
 * This is the operation the memory manager performs for a real LoadLibrary:
 * the file becomes a section object and its views are backed by the file, not
 * by committed pages, so the mapped image shares its physical pages with
 * every other process that mapped the same file.
 *
 * WHAT THIS DOES NOT DO, AND WHY SAYING SO MATTERS
 *
 *   The import table is NOT resolved. The memory manager relocates an image
 *   section but nothing calls the loader's import fixup, so a mapped module
 *   that calls through its IAT jumps through zero. That is why op 26 exists
 *   and why op 23 returning "success" is not the same as "runnable".
 *
 *   DllMain is NOT called and TLS callbacks do NOT run -- same reason.
 */
int yghv_map_section(unsigned long pid, const char *path, uint64_t *out);

/*
 * 24 -- read the file here, then build the image in the target.
 *
 * want_base of 0 means "anywhere"; anything else is a demand, and an
 * occupied range is reported as E_SECTION/allocation failure rather than
 * silently relocated, because the caller may have picked that base on
 * purpose (a module stomp).
 *
 * flags: YGHV_MAP_F_RUN_TLS / YGHV_MAP_F_CALL_ENTRY. Without them the image
 * is laid out, relocated and imported, and left not running -- which is what
 * a caller who wants to patch it first needs.
 */
int yghv_map_manual(unsigned long pid, const char *path, uint64_t want_base,
                    unsigned long flags, uint64_t *out);

/* 25 -- apply the relocation directory of an image already at base. */
int yghv_map_relocs(unsigned long pid, uint64_t base, uint64_t preferred_base,
                    uint64_t *out);

/* 26 -- resolve the import table of an image already at base. */
int yghv_map_imports(unsigned long pid, uint64_t base, uint64_t *out);

/*
 * 27 -- enumerate the TLS callbacks of an image already at base.
 *
 * flags bit0 tells it to actually run them: each callback is started as a
 * thread through a stub that supplies the three arguments a TLS callback
 * takes. Enumerating without running is the useful default -- a caller
 * wants to see the list before it executes an image's arbitrary code.
 */
int yghv_map_tls(unsigned long pid, uint64_t base, unsigned long flags,
                 uint64_t *out);

/*
 * 28 -- call the entry point with (base, DLL_PROCESS_ATTACH, NULL).
 *
 * entry_va of 0 means "use the image's AddressOfEntryPoint", which is the
 * normal case; a nonzero value is for an image whose entry the caller has
 * already rewritten.
 *
 * A call is not a fire-and-forget: the stub writes RAX to a mailbox page
 * this operation allocated, and the wait is bounded. A DllMain that blocks
 * is reported as E_ENTRY with the stub's address in the reply rather than
 * left as a silently running thread -- the caller can free it or not, but it
 * is not told the call succeeded.
 */
int yghv_map_entry(unsigned long pid, uint64_t base, uint64_t entry_va,
                   unsigned long flags, uint64_t *out);

/*
 * The single entry point the INJECT dispatch calls for op 6..11.
 *
 * It is here rather than in yghv_inject.c so that everything above one
 * paragraph of dispatch logic lives in one translation unit: the injection
 * layer learns one function name and one reply layout, and cannot grow a
 * seventh mapping step inline because it was convenient.
 *
 * 'payload' is the byte run that follows the 40-byte request -- the file path
 * for ops 6 and 7, nothing for the rest. 'out_qwords' is the caller's reply
 * capacity in qwords; below YGHV_MAP_Q_STATUS + 1 the call is refused rather
 * than truncated, because a truncated reply would report a base with no stage.
 */
int yghv_map_dispatch(uint32_t op, uint32_t pid, uint64_t va, uint64_t arg0,
                      uint64_t arg1, uint32_t flags, const void *payload,
                      uint32_t payload_len, uint64_t *out, uint32_t out_qwords);

#ifdef __cplusplus
}
#endif

#endif /* YGHV_MAP_H */
