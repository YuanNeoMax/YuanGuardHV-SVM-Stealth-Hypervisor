#include <ntddk.h>

/* 9.381b: how often a PT lookup missed the registry. This used to be silent
 * because the fallback returned something (possibly garbage); now it is a number
 * a test can read. */
static volatile LONG64 g_npt_pt_miss;

#include "npt.h"
#include "debug.h"
/* YGHV_DEBUG_LOG is provided by build.bat; do not redefine locally. */

/* 9.280 (C6 v2): every table this mgr allocates keeps its DIRECT VA recorded
 * (pdpt_va/pd_va for the identity map's p4==0 layout, pt_reg for split PTs).
 * Table access NEVER goes through MmGetVirtualForPhysical (selectively broken
 * on this build: 9.271-9.273). MmAllocateContiguousMemory keeps table PAs
 * under 4GB; the direct-map-free design makes the alt-NPT clone safe. */

/*
 * 9.384: RECORD EVERY NPT PAGE'S PHYSICAL ADDRESS, SO A CRASH ADDRESS CAN BE
 * ANSWERED WITHOUT SYMBOLS.
 *
 * Fifteen restarts, and the last three ended with the same signature: a 0xD1
 * whose faulting addresses were two ADJACENT pages (0x194bfd000/0x194bfe000, then
 * 0x2187f6000/0x2187f7000). Those look like NPT tables, but "look like" is not a
 * measurement, and the .map could not name the crashing instruction reliably
 * (import thunk table around 0x24120 makes any offset in that range ambiguous).
 *
 * This table turns the question into arithmetic: is the faulting address inside
 * the range this driver allocated? Recorded at the ONE place NPT pages are
 * allocated, so it cannot miss a page.
 */
#define YGHV_NPT_PA_MAX 512
static volatile LONG64 g_npt_pa_count;
static DECLSPEC_ALIGN(8) uint64_t g_npt_pa[YGHV_NPT_PA_MAX];

void yghv_npt_note_pa(uint64_t pa) {
    LONG i = InterlockedIncrement64(&g_npt_pa_count) - 1;
    if (i >= 0 && i < YGHV_NPT_PA_MAX)
        g_npt_pa[i] = pa;
}

int yghv_npt_is_our_page(uint64_t pa) {
    uint64_t page = pa & ~(uint64_t)0xFFFULL;
    LONG n = (LONG)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
    LONG i;
    if (n > YGHV_NPT_PA_MAX) n = YGHV_NPT_PA_MAX;
    for (i = 0; i < n; i++)
        if (g_npt_pa[i] == page) return 1;
    return 0;
}

uint64_t yghv_npt_alloc_count(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
}

void yghv_npt_pa_range(uint64_t *lo, uint64_t *hi) {
    uint64_t l = ~(uint64_t)0, h = 0;
    LONG n = (LONG)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
    LONG i;
    if (n > YGHV_NPT_PA_MAX) n = YGHV_NPT_PA_MAX;
    for (i = 0; i < n; i++) {
        if (g_npt_pa[i] < l) l = g_npt_pa[i];
        if (g_npt_pa[i] > h) h = g_npt_pa[i];
    }
    if (lo) *lo = (n > 0) ? l : 0;
    if (hi) *hi = (n > 0) ? h : 0;
}

static npt_entry_t *npt_alloc_table(void) {
    npt_entry_t*t=(npt_entry_t*)MmAllocateContiguousMemory(HV_PAGE_SIZE,(PHYSICAL_ADDRESS){.QuadPart=0xFFFFFFFF});
    if(t){
        RtlZeroMemory(t,HV_PAGE_SIZE);
        /* 9.384: note the physical address of every NPT page, so a bugcheck's
         * faulting address can be checked against them arithmetically instead of
         * being guessed from a symbol table that cannot name it. */
        yghv_npt_note_pa(MmGetPhysicalAddress(t).QuadPart);
    }
    return t;
}
static uint64_t npt_va_to_pa(void*va){return MmGetPhysicalAddress(va).QuadPart;}

static npt_entry_t *npt_get_pdpt(npt_mgr_t *m, uint32_t p4) {
    if (!m || !m->pml4_va || !m->pml4_va[p4].present) return NULL;
    if (p4 < 512 && m->pdpt_va[p4]) return m->pdpt_va[p4];
    return (npt_entry_t*)MmGetVirtualForPhysical(
        (PHYSICAL_ADDRESS){ .QuadPart = (uint64_t)m->pml4_va[p4].pfn << 12 });
}

static npt_entry_t *npt_get_pd(npt_mgr_t *m, uint32_t p4, uint32_t p2) {
    npt_entry_t *pdpt = npt_get_pdpt(m, p4);
    if (!pdpt || !pdpt[p2].present) return NULL;
    if (p4 == 0 && p2 < 512 && m->pd_va[p2]) return m->pd_va[p2];
    return (npt_entry_t*)MmGetVirtualForPhysical(
        (PHYSICAL_ADDRESS){ .QuadPart = (uint64_t)pdpt[p2].pfn << 12 });
}

static npt_entry_t *npt_get_pt(npt_mgr_t *m, uint32_t p4, uint32_t p2, uint32_t p1) {
    npt_entry_t *pd = npt_get_pd(m, p4, p2);
    uint32_t i;
    uint64_t pt_pa;
    if (!pd || !pd[p1].present || pd[p1].large_page) return NULL;
    pt_pa = (uint64_t)pd[p1].pfn << 12;
    for (i = 0; i < m->pt_reg_count; i++)
        if (m->pt_reg[i].pa == pt_pa) return m->pt_reg[i].va;
    /*
     * 9.381b: NO MmGetVirtualForPhysical FALLBACK.
     *
     * The registry is supposed to hold every split PT, so a miss means either the
     * registry is full or the entry was invalidated - and in both cases the honest
     * answer is "I do not know where this page is", not a translation attempt.
     *
     * mem_pa.c's header states why: "MmGetVirtualForPhysical is not reliable for
     * arbitrary physical pages" - it returns a pointer for some and NULL for
     * others, and a lookup that succeeds at PML4 can silently read garbage deeper
     * down (that is the 9.299 FIX-2 lesson, and it is why mem_pte.c exists).
     *
     * After 9.381 the invalidated slots are reused, so a miss is now genuinely
     * exceptional rather than routine. Returning NULL makes it visible instead of
     * turning it into a bogus pointer.
     */
    InterlockedIncrement64(&g_npt_pt_miss);
    return NULL;
}

/*
 * 9.381: THE REGISTRY REUSES SLOTS, AND THE CLEANUP MUST INVALIDATE THEM.
 *
 * Measured (11th restart, 0xD1 at DISPATCH writing 8 bytes to 0x180e31000 - two
 * adjacent NPT pages): npt_cleanup freed each split PT with
 * MmFreeContiguousMemory(pt) and left pt_reg[r].pa / .va untouched. The registry
 * is PA -> VA memory, so after that free any later lookup for the same PA hands
 * back a VIRTUAL ADDRESS THAT NO LONGER EXISTS.
 *
 * 9.283 (the note at the end of npt_cleanup) fixed DOUBLE FREE. That is a
 * different failure from USE AFTER FREE, and it is the second one that fired:
 *
 *   same VA freed twice                        -> fixed by 9.283
 *   VA taken from pt_reg after its page is gone -> NOT fixed, this is 9.381
 *
 * Two changes, and they have to be made together: invalidating without slot
 * reuse leaves pt_reg_count climbing until the table is full and every lookup
 * falls through to MmGetVirtualForPhysical; reusing without invalidating keeps
 * handing out dead VAs.
 */
static void npt_reg_pt(npt_mgr_t *m, uint64_t pa, npt_entry_t *va) {
    uint32_t i;

    /* Reuse a slot that was invalidated by npt_cleanup (S9.381) before growing.
     * Without this, a load/unload cycle leaks one slot per split PT and after 256
     * of them every PT lookup takes the MmGetVirtualForPhysical fallback. */
    for (i = 0; i < m->pt_reg_count; i++) {
        if (m->pt_reg[i].pa == 0 && m->pt_reg[i].va == NULL) {
            m->pt_reg[i].pa = pa;
            m->pt_reg[i].va = va;
            return;
        }
    }
    if (m->pt_reg_count < 256) {
        m->pt_reg[m->pt_reg_count].pa = pa;
        m->pt_reg[m->pt_reg_count].va = va;
        m->pt_reg_count++;
    }
}

int npt_init(npt_mgr_t*m,uint64_t mp){
    RtlZeroMemory(m,sizeof(*m));
    m->pml4_va=npt_alloc_table();
    if(!m->pml4_va)return STATUS_INSUFFICIENT_RESOURCES;
    m->pml4_pa=npt_va_to_pa(m->pml4_va);
    if(mp)return npt_identity_map_range(m,0,mp);
    return STATUS_SUCCESS;
}

int npt_identity_map_range(npt_mgr_t*m,uint64_t s,uint64_t e){
    uint64_t pa=s&~(HV_LARGE_PAGE_SIZE-1);
    uint64_t ae=(e+HV_LARGE_PAGE_SIZE-1)&~(HV_LARGE_PAGE_SIZE-1);
    /*
     * 9.489: REFUSE A RANGE THAT LEAVES PML4[0], BECAUSE CLEANUP CANNOT FREE IT.
     *
     * `m->pd_va[]` records a PD page VA ONLY for p4==0 and p2<512 (see the store
     * below and the note in npt.h: "the identity map (0..512GB) only uses p4==0").
     * `npt_cleanup` walks with `pd = m->pd_va[j]` and does `continue` when that is
     * NULL - so every PD allocated under p4 > 0 is UNREACHABLE AT TEARDOWN and is
     * never freed, along with every split PT hanging under it.
     *
     * Measured: the current call site maps 0 .. 0x8000000000 = 512GB, exactly one
     * PML4 entry, so p4 stays 0 and nothing leaks today. The hazard is that the
     * signature invites any end address: this project's own notes describe GNPT as
     * covering 0..1TB, and mapping that would build p4=1, silently leak ~512 PD
     * pages plus their PTs on EVERY unload, and present as "non-paged pool slowly
     * grows" with no error anywhere.
     *
     * Refusing is the honest answer. A caller that genuinely needs >512GB must
     * teach npt_cleanup and the pd_va recording about p4>0 - a deliberate change,
     * not something to discover through a leak.
     */
    if(ae > (uint64_t)NPT_PML4_ENTRY_SPAN)
        return STATUS_INVALID_PARAMETER;

    for(;pa<ae;pa+=HV_LARGE_PAGE_SIZE){
        uint32_t p4=(uint32_t)NPT_PML4_INDEX(pa),p2=(uint32_t)NPT_PDPT_INDEX(pa),p1=(uint32_t)NPT_PD_INDEX(pa);
        if(!m->pml4_va[p4].present){
            npt_entry_t*d=npt_alloc_table();
            if(!d)return STATUS_INSUFFICIENT_RESOURCES;
            m->pml4_va[p4].all=npt_va_to_pa(d)|NPT_4K_PAGE_FLAGS;
            if(p4<512)m->pdpt_va[p4]=d;
        }
        npt_entry_t*d=(p4<512)?m->pdpt_va[p4]:NULL;
        if(!d){
            d=(npt_entry_t*)MmGetVirtualForPhysical((PHYSICAL_ADDRESS){.QuadPart=(uint64_t)m->pml4_va[p4].pfn<<12});
            if(!d)continue;
        }
        if(!d[p2].present){
            npt_entry_t*e2=npt_alloc_table();
            if(!e2)return STATUS_INSUFFICIENT_RESOURCES;
            d[p2].all=npt_va_to_pa(e2)|NPT_4K_PAGE_FLAGS;
            if(p4==0&&p2<512)m->pd_va[p2]=e2;
        }
        npt_entry_t*e2=(p4==0&&p2<512)?m->pd_va[p2]:NULL;
        if(!e2){
            e2=(npt_entry_t*)MmGetVirtualForPhysical((PHYSICAL_ADDRESS){.QuadPart=d[p2].pfn<<12});
            if(!e2)continue;
        }
        e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS;
        m->total_mapped_2mb_pages++;
    }
    m->total_mapped_pages=m->total_mapped_2mb_pages*(HV_LARGE_PAGE_SIZE/HV_PAGE_SIZE);
    return STATUS_SUCCESS;
}

int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);
    uint64_t base_pa, common;
    uint32_t i;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    if(!pd[p1].large_page)return STATUS_SUCCESS;

    pt=npt_alloc_table();
    if(!pt)return STATUS_INSUFFICIENT_RESOURCES;

    base_pa=NPT_PFN_2MB(pd[p1].all)<<21;
    common=pd[p1].all & ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<3)|
                          (1ULL<<4)|(1ULL<<5)|(1ULL<<6)|(1ULL<<8)|(1ULL<<63));
    for(i=0;i<512;i++){
        pt[i].all=(base_pa+((uint64_t)i<<12))|common;
    }
    pd[p1].all=npt_va_to_pa(pt)|NPT_4K_PAGE_FLAGS;
    npt_reg_pt(m,pd[p1].pfn<<12,pt);
    return STATUS_SUCCESS;
}

/*
 * 9.676: granularity only -- no split, no allocation, safe with GIF=0.
 * Returns 1 when the containing entry is a 2MB page (so npt_map_page would
 * allocate), 0 when a 4KB leaf already exists or no page table is present yet.
 */
int npt_page_is_large(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);

    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd||!pd[p1].present)return 0;
    return pd[p1].large_page?1:0;
}

int npt_map_page(npt_mgr_t*m,uint64_t g,uint64_t spa,uint64_t flags){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    int st;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    st=npt_split_2mb_to_4kb(m,g);
    if(!NT_SUCCESS(st))return st;
    pd=npt_get_pd(m,p4,p2);
    if(!pd||!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    pt[p0].all=(spa&~0xFFFULL)|(flags&0xFFFULL)|(flags&(1ULL<<63));
    return STATUS_SUCCESS;
}

int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    npt_entry_t *e;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page){
        e=&pd[p1];
    }else if(pd[p1].present){
        pt=npt_get_pt(m,p4,p2,p1);
        if(!pt)return STATUS_NOT_FOUND;
        e=&pt[p0];
    }else{
        return STATUS_NOT_FOUND;
    }

    if(f&NPT_PERM_PRESENT)e->all|=1;else e->all&=~1ULL;
    if(f&NPT_PERM_WRITABLE)e->all|=(1ULL<<1);else e->all&=~(1ULL<<1);
    if(f&NPT_PERM_NX)e->all|=(1ULL<<63);else e->all&=~(1ULL<<63);
    return STATUS_SUCCESS;
}

int npt_set_page_perm_range(npt_mgr_t*m,uint64_t g,uint64_t s,uint64_t f){
    uint64_t start=g&~(HV_PAGE_SIZE-1);
    uint64_t end=g+s;
    uint64_t pa;
    /* Iterate per 4K page so a split (4K) region is fully covered and a large
       page is not over-applied beyond the requested range. */
    for(pa=start;pa<end;pa+=HV_PAGE_SIZE){
        int st=npt_split_2mb_to_4kb(m,pa);
        if(st)return st;
        st=npt_set_page_perm(m,pa,f);
        if(st)return st;
    }
    return STATUS_SUCCESS;
}

uint64_t npt_translate(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return 0;
    /* Present must be checked before the large-page branch: a non-present
       large page must not return a translation. */
    if(!pd[p1].present)return 0;
    if(pd[p1].large_page){
        return (NPT_PFN_2MB(pd[p1].all)<<21)|(g&(HV_LARGE_PAGE_SIZE-1));
    }
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt||!pt[p0].present)return 0;
    return ((uint64_t)pt[p0].pfn<<12)|(g&0xFFF);
}

/* 9.275: raw-entry writeback (C6 fake-write shadow restore). Armed pages are
 * always 4K (split before arm), so a large-page PDE here is an error. */
int npt_write_entry(npt_mgr_t*m,uint64_t g,uint64_t v){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    pt[p0].all=v;
    return STATUS_SUCCESS;
}

uint64_t npt_read_entry(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return 0;
    if(pd[p1].large_page)return pd[p1].all;
    if(!pd[p1].present)return 0;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return 0;
    return pt[p0].all;
}

int npt_exclude_pa(npt_mgr_t*m,uint64_t g){
    int st=npt_split_2mb_to_4kb(m,g);
    if(st)return st;
    return npt_set_page_perm(m,g,0);
}

int npt_exclude_range(npt_mgr_t*m,uint64_t g,uint64_t s){
    uint64_t end=g+s;
    uint64_t pa=g&~(HV_PAGE_SIZE-1);
    for(;pa<end;pa+=HV_PAGE_SIZE){
        int st=npt_exclude_pa(m,pa);
        if(st&&st!=STATUS_SUCCESS)return st;
    }
    return STATUS_SUCCESS;
}

int npt_exclude_self(npt_mgr_t*m){
    uint32_t p4,p2,p1;
    npt_entry_t *pdpt,*pd,*pt;
    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    npt_exclude_pa(m,m->pml4_pa);
    for(p4=0;p4<512;p4++){
        if(!m->pml4_va[p4].present)continue;
        pdpt=npt_get_pdpt(m,p4);
        if(!pdpt)continue;
        npt_exclude_pa(m,(uint64_t)m->pml4_va[p4].pfn<<12);
        for(p2=0;p2<512;p2++){
            if(!pdpt[p2].present)continue;
            pd=npt_get_pd(m,p4,p2);
            if(!pd)continue;
            npt_exclude_pa(m,(uint64_t)pdpt[p2].pfn<<12);
            for(p1=0;p1<512;p1++){
                if(!pd[p1].present)continue;
                if(!pd[p1].large_page){
                    pt=npt_get_pt(m,p4,p2,p1);
                    if(pt)npt_exclude_pa(m,(uint64_t)pd[p1].pfn<<12);
                }
            }
        }
    }
    return STATUS_SUCCESS;
}

int npt_cleanup(npt_mgr_t*m){
    /* 9.280: free via the recorded direct VAs (no MmGetVirtualForPhysical). */
    uint32_t i;
    if(m->pml4_va){
        for(i=0;i<512;i++){
            npt_entry_t *pdpt=(i<512)?m->pdpt_va[i]:NULL;
            uint32_t j;
            if(!pdpt)continue;
            for(j=0;j<512;j++){
                if(pdpt[j].present&&!pdpt[j].large_page){
                    uint32_t k;
                    /* PD VAs: recorded only for p4==0 (identity map scope) */
                    npt_entry_t *pd=m->pd_va[j];
                    if(!pd)continue;
                    for(k=0;k<512;k++){
                        if(pd[k].present&&!pd[k].large_page){
                            uint32_t r;
                            npt_entry_t *pt=NULL;
                            uint32_t pt_slot = 0;
                            uint64_t pt_pa=(uint64_t)pd[k].pfn<<12;
                            for(r=0;r<m->pt_reg_count;r++)
                                if(m->pt_reg[r].pa==pt_pa){pt=m->pt_reg[r].va;pt_slot=r;break;}
                            if(pt){
                                MmFreeContiguousMemory(pt);
                                /*
                                 * 9.381: INVALIDATE THE SLOT, or the registry keeps
                                 * handing this dead VA out. Measured consequence:
                                 * 0xD1 writing 8 bytes at DISPATCH to 0x180e31000.
                                 */
                                m->pt_reg[pt_slot].pa = 0;
                                m->pt_reg[pt_slot].va = NULL;
                            }
                        }
                    }
                    MmFreeContiguousMemory(pd);
                }
            }
            MmFreeContiguousMemory(pdpt);
        }
        /* 9.283: do NOT free pt_reg here — every split PT is reachable from
         * its PD and was already freed by the PD walk above; freeing them
         * again is a double free (0x19/0x22 in ExRemovePoolTag at unload,
         * dump 101126-35203-01). pt_reg exists for VA lookup only. */
    }
    if(m->pml4_va)MmFreeContiguousMemory(m->pml4_va);
    RtlZeroMemory(m,sizeof(*m));
    return STATUS_SUCCESS;
}

/*
 * 9.329: read one leaf entry back.
 *
 * npt_set_page_perm() changes bits and returns only a status, so nothing
 * verified that a permission or cache-attribute change actually landed in the
 * table. Tier 4.7 (PWT/PCD) was written exactly that way and never observed —
 * "the call returned success" was the whole evidence. This exposes the entry so
 * a test can assert on the bits themselves.
 *
 * For a 2MB large page the PDE is returned (large_page set), which is the entry
 * a permission change would have hit.
 */
int npt_get_entry(npt_mgr_t*m,uint64_t g,uint64_t*out){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);

    if(!m||!m->pml4_va||!out)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page){ *out=pd[p1].all; return STATUS_SUCCESS; }
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    *out=pt[p0].all;
    return STATUS_SUCCESS;
}