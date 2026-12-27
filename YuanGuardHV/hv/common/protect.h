#ifndef YGHV_PROTECT_H
#define YGHV_PROTECT_H
#include <ntddk.h>
#include "npt.h"
#include "svm_vcpu.h"

#define YGHV_PROTECT_MAX_PAGES 64
#define YGHV_PROTECT_MAX_HOOKS 4
#define YGHV_PROTECT_MAX_TARGETS 4
#define YGHV_PROTECT_PATCH_LEN 16
#define YGHV_PROTECT_PATCH_MIN 12

typedef enum {
    YGHV_PROTECT_MEM     = 0x1,
    YGHV_PROTECT_TERM    = 0x2,
    YGHV_PROTECT_HANDLE  = 0x4,
} yghv_protect_flags_t;

typedef struct {
    uint64_t gpa;
    uint64_t target_va;
    uint8_t  flags;
    uint8_t  armed;
} yghv_protect_page_t;

typedef struct {
    ULONG auto_disarm;
    ULONG deny_status;
    /* 9.303: the sync guard's settings live in the config so they can be set
     * once alongside the other options and read back in the same call, rather
     * than needing a separate config-sync round trip before arming. */
    ULONG sync_enable;        /* 0 = off (default), 1 = on */
    ULONG sync_interval_ms;   /* poll period; clamped to [1, 5000] */
} yghv_protect_config_t;

typedef struct {
    uint32_t pid;
    uint32_t flags;
    uint64_t cr3;
    uint32_t page_count;
    yghv_protect_page_t pages[YGHV_PROTECT_MAX_PAGES];
    PEPROCESS process;
} yghv_protect_target_t;

typedef struct {
    uint32_t target_count;
    yghv_protect_target_t targets[YGHV_PROTECT_MAX_TARGETS];
    yghv_protect_config_t config;
    volatile BOOLEAN active;
} yghv_protect_state_t;

typedef struct {
    uint64_t func_va;
    uint64_t func_pa;
    uint8_t  original[YGHV_PROTECT_PATCH_LEN];
    uint8_t  patch_len;
    uint8_t  installed;
    uint8_t  hook_id;
} yghv_protect_hook_t;

typedef struct {
    ULONG active;
    ULONG pid;
    ULONG page_count;
    ULONG hook_count;
    ULONG_PTR cr3;
} yghv_protect_target_info_t;

typedef struct {
    ULONG count;
    ULONG returned;
    yghv_protect_target_info_t targets[YGHV_PROTECT_MAX_TARGETS];
} yghv_protect_targets_info_t;

typedef struct {
    uint64_t gpa;
    uint64_t target_va;
    uint8_t  flags;
    uint8_t  armed;
    uint8_t  reserved[6];
} yghv_protect_page_info_t;

typedef struct {
    ULONG count;      /* on entry: how many rows the caller's buffer can take.
                       * on return: the TRUE number of registered pages, which can
                       * exceed what fitted -- see 9.748 below. */
    ULONG returned;   /* rows actually written by this call */
    yghv_protect_page_info_t pages[YGHV_PROTECT_MAX_PAGES];
    /*
     * 9.748 -- THE ARMED MIRROR, APPENDED (never renumbered).
     *
     * The table can hold YGHV_PROTECT_MAX_TARGETS * YGHV_PROTECT_MAX_PAGES rows
     * (256) while this reply carries YGHV_PROTECT_MAX_PAGES (64). Before this,
     * count and returned both capped at 64 and nothing said the list had been
     * cut -- a caller reading 64 rows had no way to know whether 64 existed.
     *
     * These three fields answer the questions the reply could not:
     *   armed_mirror_listed  = entries the write path can actually see
     *   armed_mirror_cap     = how many that list can hold
     *   armed_mirror_refused = arms REFUSED because it was full (cumulative)
     *
     * A non-zero refused means a protection request did not take effect. That is
     * the reading 9.748 exists to make impossible to miss.
     *
     * A client that sends the old, shorter form still works:
     * the driver only fills these when out_len proves the room exists.
     */
    ULONG armed_mirror_listed;
    ULONG armed_mirror_cap;
    ULONG armed_mirror_refused_lo;
    ULONG armed_mirror_refused_hi;
} yghv_protect_pages_info_t;

/*
 * 9.748: the prefix every reply must carry -- everything up to and including the
 * pages[] array. Named so the driver and any checker can refer to "the old
 * size" without re-deriving the arithmetic, and so the two cannot drift.
 */
#define YGHV_PROTECT_PAGES_INFO_V1_BYTES \
    (sizeof(ULONG) * 2 + sizeof(yghv_protect_page_info_t) * YGHV_PROTECT_MAX_PAGES)

typedef struct {
    uint64_t func_va;
    uint32_t hook_id;
    uint32_t installed;
    uint32_t patch_len;
    uint32_t reserved;
} yghv_protect_hook_info_t;

typedef struct {
    ULONG count;
    ULONG returned;
    yghv_protect_hook_info_t hooks[YGHV_PROTECT_MAX_HOOKS];
} yghv_protect_hooks_info_t;

typedef struct {
    ULONG hook_id;
    ULONG flags;
    ULONG_PTR func_va;
    WCHAR name[64];
} yghv_protect_install_hook_info_t;

typedef struct {
    ULONG hook_id;
    ULONG reserved;
} yghv_protect_remove_hook_info_t;

typedef enum {
    YGHV_NPF_NONE = 0,
    YGHV_NPF_ALLOW,
    YGHV_NPF_DENY,
    YGHV_NPF_FAKE = 3,   /* 9.275 C6: shadow fake-write (foreign cpl=0 write
                            redirected to a scratch page; vr ring shows 3) */
} yghv_npf_result_t;

NTSTATUS yghv_protect_init(void);
void yghv_protect_cleanup(void);
NTSTATUS yghv_protect_set_target(uint32_t pid);
BOOLEAN yghv_protect_is_target_cr3(uint64_t cr3);
NTSTATUS yghv_protect_add_page(uint64_t target_va);
NTSTATUS yghv_protect_remove_page(uint64_t target_va);
NTSTATUS yghv_protect_add_page_for(uint64_t cr3, uint64_t target_va);
NTSTATUS yghv_protect_remove_page_for(uint64_t cr3, uint64_t target_va);
NTSTATUS yghv_protect_add_page_for_pid(uint32_t pid, uint64_t target_va);
NTSTATUS yghv_protect_remove_page_for_pid(uint32_t pid, uint64_t target_va);
yghv_protect_page_t *yghv_protect_find_page(uint64_t gpa);
yghv_protect_page_t *yghv_protect_find_page_bare(uint64_t gpa);   /* 9.282: lock-free, island-safe */
int yghv_protect_arm_page(yghv_protect_page_t *p);
int yghv_protect_disarm_page(yghv_protect_page_t *p);
uint64_t yghv_protect_guest_va_to_pa(uint64_t cr3, uint64_t va);
NTSTATUS yghv_protect_start(void);
NTSTATUS yghv_protect_stop(void);
NTSTATUS yghv_protect_install_hook(uint8_t hook_id, uint64_t func_va);
NTSTATUS yghv_protect_remove_hook(uint8_t hook_id);
uint64_t yghv_protect_on_hook_query(uint8_t hook_id, uint64_t accessor_cr3);
uint64_t yghv_protect_find_func_pattern(PCWSTR name_hint, uint8_t *pat, SIZE_T pat_len);
uint64_t yghv_protect_get_hook_stub_va(uint8_t hook_id);
yghv_npf_result_t yghv_protect_on_npf_write(svm_vcpu_t *vcpu, uint64_t gpa);
yghv_npf_result_t yghv_protect_on_npf_write_bare(uint64_t guest_cr3, uint32_t cpl, uint64_t gpa, uint64_t *rearm_gpa_out, int *flip_out);
int yghv_protect_arm_page_bare(uint64_t gpa);
void yghv_protect_reopen_page_bare(uint64_t gpa);
/* 9.673: the exit-safe heal - no subsystem precondition, only the NPT. */
void yghv_protect_heal_page_bare(uint64_t gpa);
void yghv_protect_fake_init(void);
int  yghv_protect_fake_mode_get(void);
void yghv_protect_fake_mode_set(int on);
int  yghv_protect_fake_bare(uint64_t gpa, uint64_t *rearm_out);
void yghv_protect_fake_restore(uint64_t gpa);
LONG yghv_protect_fake_alt_active(void);
void yghv_protect_fake_ncr3_resync(void);
void yghv_protect_fake_invpga_all(UINT32 asid);   /* 9.289 C6.1 */
void yghv_protect_fake_diag(UINT64 out[5]);
/* 9.297 (A'): runtime TLB-flush strategy for the fake-write path. */
int  yghv_protect_fake_tlb_get(void);
void yghv_protect_fake_tlb_set(int mode);
LONG yghv_protect_fake_tlb_seen(void);
int  yghv_protect_fake_tlb_plan(int *use_invlpga);
int  yghv_protect_fake_reopen_main(uint64_t gpa);
/* 9.299 (C line): snapshot + poll guard — no NPT permission flip. */
int  yghv_protect_sync_mode_get(void);
void yghv_protect_sync_mode_set(int on);
void yghv_protect_sync_diag(UINT64 out[8]);
void yghv_protect_sync_set_interval(int ms);
int  yghv_protect_sync_interval_get(void);
void yghv_protect_set_registry_path(PUNICODE_STRING registry_path);
void yghv_protect_config_save(void);
void yghv_protect_config_load(void);
int  yghv_protect_sync_arm(uint64_t gpa);
/* 9.711: arm_page_locked and disarm_page_locked in protect.c call the locked form, and
 * the guard that implements it now lives in features/yghv_sync.c. The caller must hold
 * g_protect_lock, same contract as before the move. */
int  yghv_protect_sync_arm_locked(uint64_t gpa);
void yghv_protect_sync_disarm(uint64_t gpa);
int  yghv_protect_sync_resnapshot(uint64_t gpa);   /* Phase 7: cooperative write */
int  yghv_protect_sync_is_guarded(uint64_t gpa);   /* Phase 7: guard query */
/* Tier 4 prerequisite: remap one GPA to a different SPA (returns 1 on ok). */
/* NPT table bases (0 when the table is not built). Used by the split-view
   module to program VMCB ControlArea.NCr3. */
UINT64 yghv_protect_fake_main_pa(void);
/* Tier 4.6: change one page's NPT permission (PASSIVE only). */
int yghv_protect_npt_split_4k(uint64_t gpa);
/* 2026-12-26: split the ALT table through the PASSIVE (alloc-origin) path. */
int yghv_protect_npt_split_4k_alt(uint64_t gpa);
/* 2026-12-26: collapse a split region back to a 2MB entry and drain the retire
 * record (returns the PT page / reserve handle). PASSIVE only; best effort. */
int yghv_protect_npt_try_merge_2mb(uint64_t gpa, int use_alt);
/* 2026-12-26: island-safe (DISPATCH, GIF=0) main-table leaf map with explicit
 * flags -- used by the hide module's NPF/#DB write-redirect helpers. */
int yghv_protect_npt_map_bare(uint64_t gpa, uint64_t spa, uint64_t flags);
/* 9.329: read one NPT leaf entry back (verifies a change landed). */
int yghv_protect_npt_get_entry(uint64_t gpa, uint64_t *entry);
/* 9.633: the same read against either table (use_alt != 0 -> ALT). */
int yghv_protect_npt_get_entry_ex(uint64_t gpa, int use_alt, uint64_t *entry);
/* 9.330: remap with caller-supplied NPT flags (cache attributes). */
int yghv_protect_npt_remap_flags(uint64_t gpa, uint64_t spa, int use_alt, uint64_t flags);
/* 9.766: drop every cached translation after a mapping change. The request goes
 * into each VMCB's TlbControl and takes effect at that core's next VMRUN. */
void yghv_protect_tlb_flush_all(void);
/* 9.336 (Tier 7.1): remove one page from the guest identity map. */
int yghv_protect_npt_unmap_page(uint64_t gpa);
/*
 * 9.361: asks "does this page hold g_npt or g_npt_alt?" — both objects are static
 * in protect.c, so this is how the guard learns whether a page is one of them.
 * A page holding an NPT manager is read by the fault path and must never be a
 * hide target (Rule 2 of page_layout_check found one unnamed).
 */
int yghv_protect_page_is_npt(uint64_t page);
int yghv_protect_npt_set_perm(uint64_t gpa, uint64_t perm);
/* Tier 4.4: re-arm an instruction-level breakpoint page (PASSIVE). */
int yghv_bp_rearm_bare(uint64_t gpa);
UINT64 yghv_protect_fake_alt_pa(void);
/* 9.690: the clone table is built on every load; free it on the way out. */
void yghv_protect_alt_cleanup(void);

int  yghv_protect_npt_remap(uint64_t gpa, uint64_t spa, int use_alt,
                            uint64_t *prev_spa);
/*
 * 9.765: read one leaf back out of either NPT table.
 *
 * The alt table is a static inside protect.c, so a feature that needs to VERIFY
 * what it just programmed cannot reach it without either duplicating the table
 * (two tables that disagree is the failure mode) or exporting the static (which
 * invites writes from anywhere). This reads; it does not write. Writes keep
 * going through yghv_protect_npt_remap so all the invariants stay in one file.
 */
uint64_t yghv_protect_npt_read_entry(uint64_t gpa, int use_alt);
void yghv_protect_sync_init(void);
void yghv_protect_sync_stop(void);
uint64_t yghv_protect_control_walk_gpa(void);
void yghv_protect_on_process_exit(uint32_t pid);
void yghv_protect_rearm(svm_vcpu_t *vcpu);
void yghv_protect_get_state(ULONG *active, ULONG *pid, ULONG *page_count);
void yghv_protect_get_heartbeat(uint64_t *page_va, uint64_t *hook_va);
void yghv_protect_get_target(ULONG *active, ULONG *pid, ULONG_PTR *cr3,
    ULONG *page_count, ULONG *hook_count);
void yghv_protect_get_targets_info(yghv_protect_targets_info_t *info);
void yghv_protect_get_pages_info(yghv_protect_pages_info_t *info);
void yghv_protect_get_hooks_info(yghv_protect_hooks_info_t *info);
NTSTATUS yghv_protect_clear(void);
NTSTATUS yghv_protect_set_config(const yghv_protect_config_t *cfg);
void yghv_protect_get_config(yghv_protect_config_t *out);
BOOLEAN yghv_protect_check_target_exited(void);
BOOLEAN yghv_protect_on_target_exit(ULONG pid);
int yghv_protect_validate_hook_target(uint64_t func_va);

/*
 * 9.368: does this PHYSICAL page carry any byte of the protection state?
 *
 * The owner of g_protect answers this, so no other module has to hold its own
 * copy of the address-and-size arithmetic. ISLAND-SAFE (software page-table walk
 * only), so the NPF handler may call it.
 */
int yghv_protect_state_page(uint64_t gpa);
/* 9.719: answered from a standalone mirror, safe to call from the write path. */
int yghv_protect_pa_is_armed(uint64_t pa);
/*
 * 9.748: the armed mirror's own state, so "the guest lost a protection because
 * the list was full" is a number instead of an inference.
 *
 * listed   = entries currently in the mirror (high-water index; holes below it
 *            are slots a clean disarm zeroed and a later arm may reuse)
 * cap      = how many the mirror can hold (targets x pages = 256)
 * refused  = arms rejected because there was no room, cumulative
 *
 * refused > 0 means an arm the guest asked for did NOT take effect. Before this
 * reading existed that loss was invisible: the arm reported success, the mirror
 * quietly lacked the page, and the write path then allowed a store into it.
 */
void yghv_protect_armed_mirror_stats(uint32_t *listed, uint32_t *cap,
                                     uint64_t *refused);

extern yghv_protect_state_t g_protect;
/* 9.711: the sync guard lives in features/yghv_sync.c and takes this lock. */
extern FAST_MUTEX g_protect_lock;
/* 9.783c: free the per-page alt-NPT scratch buffers (fake mode). Called from
 * yghv_protect_cleanup; exposed so the unload path can assert it ran. */
void yghv_protect_fake_scratch_release_all(void);
extern yghv_protect_hook_t g_protect_hooks[YGHV_PROTECT_MAX_HOOKS];

#endif
