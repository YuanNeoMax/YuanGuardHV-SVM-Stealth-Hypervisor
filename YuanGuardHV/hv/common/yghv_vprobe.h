/*
 * yghv_vprobe.h — 9.636: the experiment that decides 271-274's premise.
 *
 * WHAT IS BEING TESTED
 * --------------------
 * mem_view picks the NPT base for the NEXT run from the guest CR3 (VMRUN-time,
 * common/mem_view.h). Every claim about "the observer sees a filtered list"
 * rests on one unmeasured link: does a KERNEL-MODE read executed while the
 * observer's CR3 is current actually land on the ALT table?
 *
 * 9.635 concluded NO, on the grounds that a kernel enumeration walks with
 * kernel addresses inside kernel code and therefore cannot be steered by CR3.
 * That reasoning is wrong on this box: KVA shadow is off (FeatureSettingsOverride
 * = 3, no MitigationOptions), so the kernel half of every process page table is
 * the same physical frame, and the GPA a kernel read produces is identical
 * whichever process is running. What distinguishes observers is therefore not
 * the ADDRESS but the TABLE the VCPU is running on, and that is chosen per-CR3.
 *
 * This probe measures that directly, with no enumeration in the way:
 *
 *   s0  observer off  + CPUID exit -> read probe VA -> must be REAL
 *   s1  observer on,  no exit      -> read probe VA -> must STILL be REAL
 *       (the choice was made at the VMRUN that started this run)
 *   s2  observer on   + CPUID exit -> read probe VA -> DECOY is the answer
 *   s3  write through the VA, read back            -> the write must land in
 *       the decoy FRAME, not in the real one
 *   s4  observer off, no exit      -> still DECOY (the switch is at VMRUN)
 *   s5  observer off  + CPUID exit -> REAL again
 *
 * s2 is the whole question. s3 is what makes it usable for 271: a filtered
 * view nobody can WRITE is a view the observer immediately re-reads as stale.
 *
 * HOW THE TRIGGER WORKS
 * ---------------------
 * The pick happens in the exit path before VMRUN (svm_simplevm206.cpp:5527),
 * so any VMEXIT re-selects. CPUID is intercepted unconditionally (SVM
 * InterceptMisc1 bit 10), so __cpuidex() from driver code is a guaranteed,
 * side-effect-free exit. Writing CR3 was rejected: that path fully emulates
 * MOV CR3 and the KiSwapContext PCIDE sequence already produced a triple fault.
 *
 * WHY THE PICK INPUT MATTERS HERE
 * -------------------------------
 * The pick site read VpData->GuestVmcb.StateSaveArea.Cr3. Per the 9.250 comment
 * at svm_simplevm206.cpp:3975-3979 that field is the STALE prepare-time value
 * (VMEXIT does not save CR3); the live value is HostStackLayout.Padding1,
 * maintained by the CR3-write exit. 9.636 changes the pick to Padding1, so this
 * probe measures the mechanism AND the fix together: if s2 still reads REAL,
 * the failure is either in the pick input or in the VMRUN-time switch, and the
 * status action keeps the registered CR3 next to the one read now so the two
 * can be compared.
 */
#ifndef YGHV_VPROBE_H
#define YGHV_VPROBE_H

#include "svm_defs.h"
#include <ntddk.h>

/* Rides on IOCTL_YGHV_VIEW op 9, a = action. */
#define YGHV_VPROBE_ACT_SETUP     0
#define YGHV_VPROBE_ACT_ABTEST    1
#define YGHV_VPROBE_ACT_OBS_ON    2
#define YGHV_VPROBE_ACT_OBS_OFF   3
#define YGHV_VPROBE_ACT_TEARDOWN  4
#define YGHV_VPROBE_ACT_STATUS    5
/*
 * 9.638: WHERE THE PICK'S CR3 ACTUALLY COMES FROM.
 *
 * 9.637 moved the pick input from StateSaveArea.Cr3 to HostStackLayout.Padding1
 * on the strength of the 9.250 comment, and then measured 3.13 million picks
 * with NOT ONE alt selection while the observer CR3 was demonstrably registered
 * (mem-view pick with the same value answered alt). A registered observer that
 * is never matched means the value the pick compares is not the CR3 of the
 * process actually running -- i.e. neither field is being maintained the way
 * the comment says.
 *
 * This action answers that with one IOCTL, no experiment and no reboot:
 *   a = live-VPD index (0..63), out reports that core's Padding1 and
 *   StateSaveArea.Cr3 next to __readcr3() taken in the caller's context, plus
 *   how many live VPDs match the caller's CR3 in either field.
 */
#define YGHV_VPROBE_ACT_SOURCE    6

/*
 * 9.639: FORCE THE TABLE, so "the pick never chose ALT" and "ALT is never
 * visible" stop being the same reading.
 *
 * 9.636's abtest asked both questions at once: s2 only sees the decoy if the
 * pick selects ALT, so a REAL there could mean the pick input is wrong OR the
 * table switch is not visible. The two have opposite fixes. This action sets a
 * flag the prepare path honours INSTEAD of the pick, so the same six-step
 * sequence can be run with the table chosen unconditionally:
 *
 *   mem-view vprobe abtest force   -> s0/s1 REAL, s2/s4 DECOY, s5 REAL
 *
 * and the reading becomes a single statement:
 *   s2 DECOY  -> table switch + TLB behaviour are fine; the pick input is the bug
 *   s2 REAL   -> the switch itself is not visible; the pick is irrelevant
 *
 *   a = 1 force ALT, 2 force MAIN, 0 release. out[1] = current, out[2] = hits.
 */
#define YGHV_VPROBE_ACT_FORCE     7

/* abtest verdict bits, reported in out[1]. */
#define YGHV_VPROBE_F_SETUP       (1ULL << 0)
#define YGHV_VPROBE_F_PINNED      (1ULL << 1)
#define YGHV_VPROBE_F_S0_REAL     (1ULL << 2)
#define YGHV_VPROBE_F_S1_REAL     (1ULL << 3)
#define YGHV_VPROBE_F_S2_DECOY    (1ULL << 4)   /* <<< the answer */
#define YGHV_VPROBE_F_S3_WROTE    (1ULL << 5)
#define YGHV_VPROBE_F_S4_DECOY    (1ULL << 6)
#define YGHV_VPROBE_F_S5_REAL     (1ULL << 7)
#define YGHV_VPROBE_F_DECOY_FRAME (1ULL << 8)   /* decoy frame did receive the write */
#define YGHV_VPROBE_F_REAL_INTACT (1ULL << 9)   /* real frame never saw it */
#define YGHV_VPROBE_F_DIFF        (1ULL << 10)  /* the two NPT leaves disagree */
/*
 * 9.637: two facts the 9.636 client could not read because the driver never put
 * them in a flag:
 *   bit 11 -- the observer registration the abtest used was ACCEPTED by the view
 *             table (slot free, entry written). Without it a "s2 still REAL"
 *             reading cannot be told apart from "the pick never had an observer
 *             to match", which is a different bug with a different fix.
 *   bit 12 -- the observer slot was accepted WITH a pid, i.e. the entry is now
 *             subject to the exit-notify cleanup.
 */
#define YGHV_VPROBE_F_OBS_REG     (1ULL << 11)
#define YGHV_VPROBE_F_OBS_PID     (1ULL << 12)
/* 9.638 source action: what the slot says about the CR3 the pick would use. */
#define YGHV_VPROBE_F_SRC_LIVE       (1ULL << 13)  /* the requested index has a VPD */
#define YGHV_VPROBE_F_SRC_PAD_EQ_ST  (1ULL << 14)  /* Padding1 == StateSaveArea.Cr3 */
#define YGHV_VPROBE_F_SRC_PAD_SELF   (1ULL << 15)  /* Padding1 matches __readcr3() */
#define YGHV_VPROBE_F_SRC_ST_SELF    (1ULL << 16)  /* StateSaveArea.Cr3 does */
/* 9.639: this abtest run forced the table instead of registering an observer. */
#define YGHV_VPROBE_F_FORCE       (1ULL << 17)
#define YGHV_VPROBE_F_FORCE_HIT   (1ULL << 18)  /* the prepare path actually honoured it */

/* -1 released, 0 force MAIN, 1 force ALT; read by the prepare path every exit. */
extern volatile LONG   g_vp_force_view;
extern volatile LONG64 g_vp_force_hits;

/* Frame markers. The client compares against these instead of hard-coding. */
#define YGHV_VPROBE_REAL_MAGIC   0x5245414C5F4D4147ULL  /* "REAL_MAG" */
#define YGHV_VPROBE_DECOY_MAGIC  0x4445434F595F4D41ULL  /* "DECOY_MA" */
#define YGHV_VPROBE_WRITE_MAGIC  0x57524954455F4D41ULL  /* "WRITE_MA" */

/*
 * Run one probe action. Fills up to 8 qwords in out; out[0] always holds this
 * action's verdict, because op 9 is exempt from the dispatch's ok-overwrite
 * (control_device.c, the 9.634 lesson).
 *
 * PASSIVE_LEVEL for setup/teardown; abtest raises to DISPATCH internally for
 * the measurement window and drops back before returning.
 */
int yghv_vprobe_op(uint32_t action, uint64_t a, uint64_t b, uint64_t *out);

/* DriverUnload: unregister the observer, unsplit, free both frames. PASSIVE. */
void yghv_vprobe_unload(void);

#endif /* YGHV_VPROBE_H */
