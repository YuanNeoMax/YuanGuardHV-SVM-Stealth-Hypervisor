/*
 * yghv_hide.h -- 9.765: make a whole physical page disappear from the guest.
 *
 * WHAT WAS ALREADY HERE, AND WHAT WAS MISSING
 *
 *   9.666 proved the mechanism on hardware: the same physical page reads DECOY
 *   under one CR3 and REAL under another. That is a VIEW -- two tables, two
 *   answers -- and it is implemented by yghv_view_add_ex(), which programs the
 *   main table with the real frame and the alt table with the decoy.
 *
 *   A view is not a hide. A view changes WHO sees what; a hide removes the data
 *   from EVERY view. For the debugger half of this project an "unauthorized
 *   reader gets a decoy" is enough. For the anti-cheat half -- and for P0-5 in
 *   the handoff -- the requirement is that a page carrying something we own
 *   reads as nothing at all, whoever asks.
 *
 *   So this module does the simpler and stronger thing: it points EVERY table
 *   at the same page. The guest sees a page of zeroes, its own page tables and
 *   our tables agree, and there is no "which CR3 are you" question left to
 *   answer inconsistently.
 *
 * WHAT MAKES THIS NON-TRIVIAL (AND IS DONE HERE RATHER THAN ASSUMED)
 *
 *   1. The replacement frame must be a frame WE OWN. A live NPT leaf pointing
 *      at memory somebody else frees is the 0x1C7 mechanism; yghv_view_add_ex
 *      already enforces that rule and this module reuses the same registry.
 *   2. Both tables must be programmed, in that order, and a failure on the
 *      second must put the first back. A half-programmed hide is worse than no
 *      hide: it is an inconsistency between two tables that the guest can
 *      observe by having two CR3s.
 *   3. The original frame and attributes must be RECORDED, because "unhide" is
 *      the operation that has to give the page back exactly as it was. Without
 *      the record, unhide would have to guess, and a guessed NPT entry is a
 *      bugcheck (9.311).
 *   4. Large pages must be split first. npt_set_page_perm / npt_map_page act on
 *      2MB granularity when the entry is large, so hiding "one page" inside a
 *      2MB region would blank the whole region. yghv_protect_npt_split_4k does
 *      the split and is already on the unload-safe path.
 */
#ifndef YGHV_HIDE_H
#define YGHV_HIDE_H

#include <ntddk.h>
#include <stdint.h>

#define YGHV_HIDE_MAX_PAGES 32

/* Why a hide or an unhide ended the way it did. 0 = success. */
typedef enum _YGHV_HIDE_REASON {
    YGHV_HIDE_OK            = 0,
    YGHV_HIDE_IRQL          = 1,  /* PASSIVE-only: allocations and splits */
    YGHV_HIDE_BAD_ARG       = 2,  /* gpa not page aligned, or null */
    YGHV_HIDE_FULL          = 3,  /* the record table is full */
    YGHV_HIDE_NOT_FOUND     = 4,  /* unhide asked about a page we never hid */
    YGHV_HIDE_SPLIT_FAIL    = 5,  /* the 2MB entry could not be split */
    YGHV_HIDE_MAIN_FAIL     = 6,  /* main table programming failed */
    YGHV_HIDE_ALT_FAIL      = 7,  /* alt table programming failed; main restored */
    YGHV_HIDE_VERIFY_FAIL   = 8,  /* wrote both, read back something else */
    YGHV_HIDE_ZERO_FAIL     = 9,  /* the zero page could not be obtained */
    /*
     * 10: a core could fetch from this page, or from the last 15 bytes of the one
     * below it. Blanking it would replace an instruction with zeroes, and this
     * tree has no ALLOW loop to serve such a fetch (9.450b). See yghv_xpage.h.
     */
    YGHV_HIDE_EXEC_RISK     = 10,
    /*
     * 11: the module lock was never initialised, so the call was refused instead
     * of touching it. Not the same as a bad argument: the request was fine, the
     * module was not ready for it (9.774).
     */
    YGHV_HIDE_NOT_READY     = 11,
    /*
     * 12: the process that owned this page has exited, so there is nothing left
     * to hide. Distinct from 10 (EXEC_RISK): that one says "do not blank this
     * page", this one says "there is no page to blank any more". The distinction
     * matters because 10 is a safety refusal the caller should respect and 12 is
     * a finished situation the caller should stop retrying (9.776).
     */
    YGHV_HIDE_OWNER_GONE    = 12,
    /*
     * 13: the page belongs to a loaded image. Image pages are shared by every
     * process that maps the same file, so blanking one is not a per-process act
     * -- it blanks the code for all of them (9.777: measured, it took every
     * powershell.exe on the machine down with "Exec format error").
     *
     * 9.779: THIS CODE IS NOW REACHABLE, AND IT ASKS A BIGGER QUESTION.
     *
     * Until 9.779 no run had ever produced it (HANDOFF carried zero readings):
     * the check sat inside the locked body and tested the MAIN image range,
     * which the grader had already excluded by the time it ran. It now runs
     * before the lock, against EVERY loaded module -- so a VA inside kernel32
     * or ntdll is refused too, not just one inside the process's own image.
     *
     * Measured after the move: kernel32 .text -> ok=0 reason=13; a private heap
     * page -> ok=1 reason=0, byte 0x00 while hidden and 0x5A after unhide.
     */
    YGHV_HIDE_IMAGE_PAGE    = 13,
    /*
     * 14: another address space maps the same physical frame. Distinct from 13
     * (image page): that one is knowable from the image range, this one needs a
     * reverse walk and covers shared data -- section objects, shared mappings,
     * any frame the memory manager handed to two processes (9.778).
     */
    YGHV_HIDE_SHARED_PAGE   = 14
} yghv_hide_reason_t;

/* One hidden page, as recorded at hide time. */
typedef struct _YGHV_HIDE_REC {
    uint64_t gpa;        /* the guest page we blanked */
    uint64_t had_page;   /* 1 = this slot is in use */
    uint64_t orig_spa;   /* what the main table pointed at before */
    uint64_t orig_entry; /* the raw entry before, for the record */
    uint64_t orig_alt_entry; /* 2026-12-26: alt-table raw entry at hide time */
    /*
     * 9.767: WHOSE page it is, and why that is not bookkeeping.
     *
     * Hiding a live page is only safe while the frame still belongs to that
     * process. The moment the owner exits, the memory manager is free to hand
     * the physical page to somebody else -- and our NPT leaf would still point
     * at the zero page, so the new owner reads and writes zeroes where its data
     * should be. That is memory corruption caused by us, at a distance, with no
     * frame of ours on the stack.
     *
     * The pid is recorded so the process-exit callback can undo exactly these
     * pages. Without it, the only way to find them would be to guess.
     */
    uint64_t pid;
} yghv_hide_rec_t;

/*
 * Hide one 4K guest page: every table points at a private zero page.
 *
 * va/pid are not optional decoration. The executability verdict this module must
 * make cannot come from the NPT entry (see yghv_xpage.h), so the page has to be
 * named in the address space that owns it. Passing 0 for either makes the verdict
 * UNKNOWN and the call is refused.
 *
 * Returns 1 on success, 0 on refusal; *why receives a yghv_hide_reason_t.
 */
int yghv_hide_page(uint64_t gpa, uint64_t va, uint64_t pid, uint64_t decoy_spa_hint,
                   uint64_t *why);

/* Give the page back exactly as it was. Returns 1 on success. */
int yghv_unhide_page(uint64_t gpa, uint64_t *why);

/* How many pages are currently hidden. */
uint64_t yghv_hide_count(void);

/* The address of the zero page used, once one exists (0 before that). */
uint64_t yghv_hide_zero_page(void);

/*
 * Unload path: restore every hidden page, then give the zero frame back.
 *
 * ORDER IS THE POINT and it lives here rather than in DriverUnload so it cannot
 * be reordered by somebody editing the unload routine. An NPT leaf still
 * pointing at the zero page after that frame is freed is a live leaf into
 * released memory -- the 0x1C7 mechanism -- reached by the guest long after the
 * driver is gone.
 */
void yghv_hide_release_all(void);

void yghv_hide_stats(uint64_t *installs, uint64_t *restores,
                     uint64_t *failures, uint64_t *live);

/* The last executability grade (0 safe / 1 neighbour / 2 executable / 3 unknown),
 * or 0xFFFFFFFF when no page has been graded yet. */
uint64_t yghv_hide_last_risk(void);

/* 9.774: initialise the module lock. Called from DriverEntry before the device
 * or the registry channel can be reached; until it runs the entry points refuse
 * rather than use an uninitialised mutex. */
void yghv_hide_init(void);

/* 9.775: release the module lock itself. Called from DriverUnload after
 * yghv_hide_release_all(); an ERESOURCE lives on a system list and must be
 * deleted before the image goes away. */
void yghv_hide_teardown(void);

/* 9.767: give back every page hidden on behalf of this process. Called from the
 * process-exit notify path; returns how many pages were restored. */
int yghv_hide_release_for_pid(uint64_t pid);

/* 2026-12-26: island-safe (DISPATCH, GIF=0, lock-free) helpers for the #NPF and
 * #DB paths. A guest WRITE to a hidden page must not heal the leaf back to the
 * shared zero frame (writable): redirect the store to a private sink for one
 * instruction (write_fault_bare) and let #DB zero the sink and put the
 * read-only zero-page leaf back (rehide_bare). Reads stay zeroes; writes are
 * discarded; the shared zero frame is never written. */
int yghv_hide_write_fault_bare(uint64_t gpa);
int yghv_hide_rehide_bare(uint64_t gpa);

#endif /* YGHV_HIDE_H */
