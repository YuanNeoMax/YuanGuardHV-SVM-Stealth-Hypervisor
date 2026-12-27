/*
 * yghv_capability.h -- U-03 (U03-a): the capability registry behind YGHV_RC_PING.
 *
 * WHY THIS FILE EXISTS
 *
 *   Until now the ping arm of the registry channel answered two numbers: the
 *   protocol version and the op count. A client could learn HOW MANY commands
 *   this driver takes and nothing else -- not WHICH commands, and not whether an
 *   optional compile-time feature (GNPT, the ARCH-01c reader epoch) is in this
 *   image. Six ops is the same answer for an image with ETW control and for one
 *   built without it, so the only question a client actually has -- can I use
 *   this? -- had no answer at all.
 *
 *   So the ping answer gains two bitmaps. The two legacy slots keep their
 *   meaning exactly (that is the v1 contract and out[0]/out[1] do not move);
 *   the bitmaps are APPENDED after them, which is v1.1.
 *
 * THREE RULES THIS FILE EXISTS TO KEEP
 *
 *   1. NO BITMAP IS A LITERAL. Bit N of the op word means 'op N is handled',
 *      and it is computed from the op enum itself with YGHV_CAP_OP_BIT(). A
 *      handwritten 0x3F would be correct today and silently wrong the first
 *      time an op is added -- and it would still answer 0x3F, denying a feature
 *      that exists. A literal cannot be kept in sync by anything.
 *
 *   2. EVERY FEATURE BIT COMES FROM THE SWITCH THAT BUILDS THE FEATURE.
 *      YGHV_CAP_FLAG_GNPT is '#if defined(YGHV_206B_GNPT)', the same macro the
 *      hypervisor's nested-page-table seam is compiled under; the ETW/hide/APC
 *      bits come from the include guards of the typed service headers those
 *      arms call. A capability word that describes an image other than the one
 *      it is linked into is worse than no capability word, because a client
 *      will believe it.
 *
 *   3. THE WIDTH IS STATED, NOT ASSUMED. The ping arm reports both word widths
 *      next to the bitmaps. A client that predates this extension, or one built
 *      for a wider word later, reads the width instead of guessing 64.
 *
 * WHAT IT DOES NOT DO
 *
 *   It tests nothing at run time. A set bit says the code is COMPILED IN, not
 *   that the feature currently does something: the hidden-page set is empty
 *   until somebody hides a page, and the ETW flags are untouched until somebody
 *   asks for them. A client that needs 'works right now' asks the op and reads
 *   its reply, not the capability word.
 *
 *   The op word is also a statement about the DISPATCHER this file is compiled
 *   beside, not a promise about the caller's rights: the registry channel is
 *   authorized by key-write ACL alone (see yghv_regchan.h), so 'op 3 is
 *   supported' means the arm exists, never that this caller may use it.
 */
#ifndef YGHV_CAPABILITY_H
#define YGHV_CAPABILITY_H

#include <stdint.h>

/* The op enum the bitmaps are derived from -- never a copy of its values. */
#include "common/yghv_regchan.h"

/* YGHV_NPT_READER_SLOTS: whether the ARCH-01c reader epoch is part of this
 * build. Included for that one macro; nothing here defines storage, so this
 * header adds no BSS to any translation unit that includes it. It is also
 * where the MSVC/clang _Static_assert compatibility shim comes from. */
#include "common/npt.h"

/* -------------------------------------------------------------------------
 * 1. the op word: bit N = op N is handled
 * ------------------------------------------------------------------------- */

#define YGHV_CAP_OP_BIT(cmd)  (1ULL << (unsigned)(cmd))

/* How many ops the dispatcher handles. YGHV_RC_APC_RUN is the last op and the
 * numbers are append-only, so last + 1 is the count. This is the SAME
 * derivation the ping arm has always used for its op-count slot, kept here as
 * one name so the count and the bitmap cannot answer differently. */
#define YGHV_CAPABILITY_OP_COUNT  ((unsigned)YGHV_RC_APC_RUN + 1u)

/* Every op, named once. The bit position is the op NUMBER, so renumbering an op
 * moves its bit with it and the two answers stay consistent by construction. */
#define YGHV_CAPABILITY_OPS_MAP                                        \
    ( YGHV_CAP_OP_BIT(YGHV_RC_PING)                                    \
    | YGHV_CAP_OP_BIT(YGHV_RC_ETW_QUERY)                               \
    | YGHV_CAP_OP_BIT(YGHV_RC_ETW_APPLY)                               \
    | YGHV_CAP_OP_BIT(YGHV_RC_HIDE_PAGE)                               \
    | YGHV_CAP_OP_BIT(YGHV_RC_UNHIDE)                                  \
    | YGHV_CAP_OP_BIT(YGHV_RC_APC_RUN) )

/* -------------------------------------------------------------------------
 * 2. the capability word: bit N = the entry at index N is in this image
 * -------------------------------------------------------------------------
 *
 * THE INDEX IS THE INTERFACE. out[3] bit N is the entry at index N, so an index
 * is never reused and never renumbered -- the same append-only rule the op
 * numbers follow. New capabilities are added at YGHV_CAP_IDX_LAST.
 */
#define YGHV_CAP_IDX_ETW           0u   /* ETW trace control: QUERY and APPLY */
#define YGHV_CAP_IDX_HIDE          1u   /* hidden guest page: HIDE and UNHIDE  */
#define YGHV_CAP_IDX_APC           2u   /* user APC delivery: APC_RUN          */
#define YGHV_CAP_IDX_GNPT          3u   /* nested page tables owned by g_npt   */
#define YGHV_CAP_IDX_READER_EPOCH  4u   /* ARCH-01c reader epoch gates frees   */
#define YGHV_CAP_IDX_TYPED_SVC     5u   /* all three families via typed service*/
#define YGHV_CAP_IDX_LAST          YGHV_CAP_IDX_TYPED_SVC
#define YGHV_CAPABILITY_CAP_COUNT  ((unsigned)YGHV_CAP_IDX_LAST + 1u)

#define YGHV_CAP_BIT(idx)      (1ULL << (unsigned)(idx))
#define YGHV_CAP_FOLD(flag, idx)  ((flag) ? YGHV_CAP_BIT(idx) : 0ULL)

/* ---- the switches, each read from the thing that actually builds it ---- */

/* ETW / HIDE / APC: the typed shared service headers. Those guards are defined
 * exactly when the service exists in this translation unit, and the arms this
 * file describes call that service and nothing else (ARCH-04 M5 phase-2). */
#if defined(YGHV_ETW_SERVICE_H)
#define YGHV_CAP_FLAG_ETW 1
#else
#define YGHV_CAP_FLAG_ETW 0
#endif

#if defined(YGHV_HIDE_SERVICE_H)
#define YGHV_CAP_FLAG_HIDE 1
#else
#define YGHV_CAP_FLAG_HIDE 0
#endif

#if defined(YGHV_APC_SERVICE_H)
#define YGHV_CAP_FLAG_APC 1
#else
#define YGHV_CAP_FLAG_APC 0
#endif

/* GNPT: the hypervisor's own nested-page-table seam. YGHV_206B_GNPT is the
 * switch yghv_hv.cpp is compiled under, so this bit cannot claim a seam the
 * hypervisor did not build. */
#if defined(YGHV_206B_GNPT)
#define YGHV_CAP_FLAG_GNPT 1
#else
#define YGHV_CAP_FLAG_GNPT 0
#endif

/* Reader epoch: the ARCH-01c slot array is sized by YGHV_NPT_READER_SLOTS. A
 * zero/absent slot width means no epoch to gate a retire with. */
#if defined(YGHV_NPT_READER_SLOTS) && (YGHV_NPT_READER_SLOTS > 0)
#define YGHV_CAP_FLAG_READER_EPOCH 1
#else
#define YGHV_CAP_FLAG_READER_EPOCH 0
#endif

/* Typed service: all three families are reached through the shared typed
 * services rather than through engine calls made by each adapter. True exactly
 * when all three service headers are present. */
#if YGHV_CAP_FLAG_ETW && YGHV_CAP_FLAG_HIDE && YGHV_CAP_FLAG_APC
#define YGHV_CAP_FLAG_TYPED_SVC 1
#else
#define YGHV_CAP_FLAG_TYPED_SVC 0
#endif

/* ---- the word, folded from the flags ---- */
#define YGHV_CAPABILITY_MAP                                              \
    ( YGHV_CAP_FOLD(YGHV_CAP_FLAG_ETW,          YGHV_CAP_IDX_ETW)        \
    | YGHV_CAP_FOLD(YGHV_CAP_FLAG_HIDE,         YGHV_CAP_IDX_HIDE)       \
    | YGHV_CAP_FOLD(YGHV_CAP_FLAG_APC,          YGHV_CAP_IDX_APC)        \
    | YGHV_CAP_FOLD(YGHV_CAP_FLAG_GNPT,         YGHV_CAP_IDX_GNPT)       \
    | YGHV_CAP_FOLD(YGHV_CAP_FLAG_READER_EPOCH, YGHV_CAP_IDX_READER_EPOCH) \
    | YGHV_CAP_FOLD(YGHV_CAP_FLAG_TYPED_SVC,    YGHV_CAP_IDX_TYPED_SVC) )

/* -------------------------------------------------------------------------
 * 3. the widths, pinned
 * -------------------------------------------------------------------------
 * Each word is one 64-bit slot of the response, so an op number or a capability
 * index of 64 or more is not 'a bit further along' -- it is a number this
 * protocol cannot carry, and it must fail to compile instead of being truncated
 * at the shift.
 */
#define YGHV_CAPABILITY_WORD_BITS 64u

/* Which extension this response layout is. The protocol MAJOR version in out[0]
 * stays 1 -- the two legacy slots did not move -- and this is the minor that
 * says how far past them the answer goes. A client that predates the extension
 * never reads this slot and is unaffected; a client that does read it can tell
 * v1.1 from a v1.0 image that happens to leave the slot zero. */
#define YGHV_CAPABILITY_PROTOCOL_MINOR 1u

_Static_assert(sizeof(uint64_t) * 8u == YGHV_CAPABILITY_WORD_BITS,
               "yghv_capability.h: the words are uint64_t, so the stated width must be 64");
_Static_assert(YGHV_CAPABILITY_OP_COUNT <= YGHV_CAPABILITY_WORD_BITS,
               "the op word is one 64-bit slot: op numbers past 63 need a second word and a protocol minor bump, not a truncating shift");
_Static_assert((unsigned)YGHV_CAP_IDX_LAST < YGHV_CAPABILITY_WORD_BITS,
               "the capability word is one 64-bit slot: a new index past 63 needs a second word, not a truncating shift");

/* The family bits and the op word must agree. A capability that claims a family
 * whose ops are not in the bitmap is the exact drift this header exists to stop,
 * and it is checkable at compile time because both sides are macros. */
_Static_assert((YGHV_CAP_FLAG_ETW != 0) ==
               (((YGHV_CAPABILITY_OPS_MAP & YGHV_CAP_OP_BIT(YGHV_RC_ETW_QUERY)) != 0) &&
                ((YGHV_CAPABILITY_OPS_MAP & YGHV_CAP_OP_BIT(YGHV_RC_ETW_APPLY)) != 0)),
               "has_etw disagrees with the op word: the ETW service is linked in but its ops are not both in the bitmap");
_Static_assert((YGHV_CAP_FLAG_HIDE != 0) ==
               (((YGHV_CAPABILITY_OPS_MAP & YGHV_CAP_OP_BIT(YGHV_RC_HIDE_PAGE)) != 0) &&
                ((YGHV_CAPABILITY_OPS_MAP & YGHV_CAP_OP_BIT(YGHV_RC_UNHIDE)) != 0)),
               "has_hide disagrees with the op word: the hide service is linked in but its ops are not both in the bitmap");
_Static_assert((YGHV_CAP_FLAG_APC != 0) ==
               ((YGHV_CAPABILITY_OPS_MAP & YGHV_CAP_OP_BIT(YGHV_RC_APC_RUN)) != 0),
               "has_apc disagrees with the op word: the APC service is linked in but its op is not in the bitmap");

/* The ping arm reports a protocol version of 1 next to these words. If the
 * version and the capability WORD BITS are ever supposed to mean different
 * things, this assertion is where that decision has to be written down. */
_Static_assert(YGHV_CAPABILITY_WORD_BITS / 8u == sizeof(uint64_t),
               "a word must be exactly one response slot");

#endif /* YGHV_CAPABILITY_H */
