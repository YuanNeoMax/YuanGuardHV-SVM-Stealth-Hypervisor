/*
 * yghv_pe.c -- the PE side of manual mapping (9.632).
 *
 * WHAT THIS FILE IS ALLOWED TO ASSUME, AND WHAT IT MUST NOT
 *
 *   It may assume it is running at PASSIVE_LEVEL with a PEPROCESS it holds a
 *   reference to. It may NOT assume that any address inside the target is
 *   readable: a partially-mapped image, a torn-down process, or a hostile
 *   "module" all look like numbers that pass every cheap test.
 *
 *   So there is exactly one way bytes leave the target -- pe_read() below --
 *   and it goes through yghv_mem_read(), which does the page-table
 *   translation and returns a status. Every caller checks the status.
 *
 * ONE EXTRACTOR, TWO READERS
 *
 *   The header fields are decoded in exactly one place, pe_extract(). It
 *   takes a contiguous block of bytes and does no I/O at all, so it can be
 *   driven either from the target process (yghv_pe_parse) or from a file
 *   buffer already in this driver's memory (yghv_pe_parse_buffer).
 *
 *   Two separate parsers would be two chances to disagree about where
 *   NumberOfRvaAndSizes lives, and the disagreement would be invisible: the
 *   offsets differ between PE32 and PE32+ and a wrong one yields a plausible
 *   number. Manual mapping parses the SAME file twice, once from the buffer
 *   to lay it out and once from the target to verify the layout, so a drift
 *   between the two would show up as a mapping that contradicts itself.
 *
 * BOUNDS DISCIPLINE
 *
 *   A header read is followed by arithmetic on values that came out of the
 *   target. Each one is checked against SizeOfImage before it is used as an
 *   offset, and each loop that walks a target array has a ceiling that does
 *   not come from that array. The ceilings are deliberately small: a real
 *   import table has tens of entries, not millions, and a driver that will
 *   chase 4 GB of descriptors on request is a driver that hangs the machine
 *   on a malformed file.
 */

#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>

#include "common/yghv_pe.h"
#include "common/yghv_nt.h"
#include "common/mem_engine.h"
#include "debug.h"

/* ---- ceilings that do not come from the image ---- */

/* A real x64 DLL has 3-8 sections. 16 is generous; 96 would not be a limit. */
#define PE_MAX_SECTIONS     YGHV_PE_MAX_SECTIONS

/* One relocation block can be large, but the directory is walked in 16 KiB
 * windows so the pool allocation never depends on the image. */
#define PE_RELOC_CHUNK      (16u * 1024u)

/* The header block: lfanew is bounded to 1 MB by the format in practice, and
 * 16 sections cost 640 bytes, so 16 KiB covers every legitimate image. */
#define PE_HDR_BLOCK_MAX    (16u * 1024u)

/* Import descriptors: a terminator entry of 20 zero bytes ends the array, so
 * this is a guard against a table with no terminator at all. */
#define PE_MAX_IMPORTS      256u

/* Thunks per descriptor. 65536 exports in one DLL is already absurd. */
#define PE_MAX_THUNKS       8192u

/* TLS callbacks: the loader caps these at 1024; 64 is more than enough. */
#define PE_MAX_TLS_CB       64u

/* Module list walk ceiling. A target with more than 512 loaded modules is
 * either not a normal process or the list is hostile. */
#define PE_MAX_MODULES      512u

#define PE_MAX_EXPORT_NAMES 8192u

/* Name buffers for an import: IMAGE_IMPORT_BY_NAME is Hint + ASCII name. */
#define PE_MAX_IMPORT_NAME  256u

/* ---- little-endian field readers, alignment-safe ---- */

static uint16_t rd16(const uint8_t *b)
{
    uint16_t v;
    RtlCopyMemory(&v, b, sizeof(v));
    return v;
}

static uint32_t rd32(const uint8_t *b)
{
    uint32_t v;
    RtlCopyMemory(&v, b, sizeof(v));
    return v;
}

static uint64_t rd64(const uint8_t *b)
{
    uint64_t v;
    RtlCopyMemory(&v, b, sizeof(v));
    return v;
}

/* ---- the target's memory, the only way bytes leave it ---- */

static int pe_read(PEPROCESS proc, uint64_t va, void *buf, uint32_t len)
{
    SIZE_T done = 0;
    NTSTATUS st;

    if (!proc || !buf || len == 0) return YGHV_PE_E_READ;
    /* A va of 0 in a user process is a null dereference waiting to be
     * requested; refuse before the engine has to. */
    if (va == 0) return YGHV_PE_E_READ;

    st = yghv_mem_read(proc, va, buf, (SIZE_T)len, &done, NULL);
    if (!NT_SUCCESS(st) || done != (SIZE_T)len) return YGHV_PE_E_READ;
    return YGHV_PE_OK;
}

static int pe_write(PEPROCESS proc, uint64_t va, const void *buf, uint32_t len)
{
    SIZE_T done = 0;
    NTSTATUS st;

    if (!proc || !buf || len == 0) return YGHV_PE_E_READ;
    if (va == 0) return YGHV_PE_E_READ;

    st = yghv_mem_write(proc, va, buf, (SIZE_T)len, &done, NULL);
    if (!NT_SUCCESS(st) || done != (SIZE_T)len) return YGHV_PE_E_READ;
    return YGHV_PE_OK;
}

/* Is [rva, rva+len) inside SizeOfImage? The single question that makes every
 * directory pointer safe to use. */
static int pe_rva_ok(const yghv_pe_image_t *img, uint32_t rva, uint32_t len)
{
    uint64_t end;

    if (!img) return 0;
    if (rva == 0) return 0;
    end = (uint64_t)rva + (uint64_t)len;
    if (end > (uint64_t)img->size_of_image) return 0;
    return 1;
}

/* ---- header extraction: pure, no I/O ---- */

/*
 * Decode an image whose first byte (the 'M') is blk[0].
 *
 * blk must cover at least lfanew + 24 + SizeOfOptionalHeader + 40*NumberOf-
 * Sections; when it does not, YGHV_PE_E_READ is returned so the caller can
 * retry with a bigger window instead of reporting a corrupt image.
 *
 * Returns OK, or the first field that is not usable.
 */
static int pe_extract(const uint8_t *blk, uint32_t blk_len, yghv_pe_image_t *out)
{
    uint32_t lfanew, opt_off, dir_off, ndirs, i, nsec, needed;
    uint32_t size_of_image, size_of_headers;
    uint16_t opt_size, magic;

    if (!blk || !out) return YGHV_PE_E_BOUNDS;
    RtlZeroMemory(out, sizeof(*out));

    if (blk_len < 64) return YGHV_PE_E_READ;
    if (rd16(blk) != 0x5A4D) return YGHV_PE_E_MAGIC;      /* 'MZ' */

    lfanew = rd32(blk + 0x3C);
    /* e_lfanew must be readable and must not be absurd before it is used as
     * an offset into the target in yet another read. */
    if (lfanew < 64 || lfanew > 0x1000000u) return YGHV_PE_E_BOUNDS;

    if (lfanew + 24 > blk_len) return YGHV_PE_E_READ;
    if (rd32(blk + lfanew) != 0x00004550u) return YGHV_PE_E_MAGIC;   /* 'PE\0\0' */

    /* FILE_HEADER sits at lfanew + 4 */
    out->machine         = rd16(blk + lfanew + 4 + 0);
    nsec                 = rd16(blk + lfanew + 4 + 2);
    opt_size             = rd16(blk + lfanew + 4 + 16);
    out->characteristics = rd16(blk + lfanew + 4 + 18);

    if (opt_size < 2 || opt_size > 240) return YGHV_PE_E_BOUNDS;
    if (nsec > PE_MAX_SECTIONS) return YGHV_PE_E_TOO_MANY_SEC;

    needed = lfanew + 4u + 20u + (uint32_t)opt_size + (uint32_t)nsec * 40u;
    if (needed > PE_HDR_BLOCK_MAX) return YGHV_PE_E_BOUNDS;
    if (needed > blk_len) return YGHV_PE_E_READ;

    opt_off = lfanew + 4 + 20;
    magic = rd16(blk + opt_off);
    if (magic != 0x20B && magic != 0x10B) return YGHV_PE_E_MAGIC;
    out->pe32plus = (magic == 0x20B) ? 1 : 0;

    /*
     * The two optional headers differ in width for ImageBase and the stack and
     * heap fields, so NumberOfRvaAndSizes is NOT at the same offset: 0x6C for
     * PE32+ and 0x5C for PE32. The directory array follows it.
     */
    if (out->pe32plus) {
        out->image_base        = rd64(blk + opt_off + 0x18);
        out->entry_rva         = rd32(blk + opt_off + 0x10);
        out->section_alignment = rd32(blk + opt_off + 0x20);
        out->file_alignment    = rd32(blk + opt_off + 0x24);
        size_of_image          = rd32(blk + opt_off + 0x38);
        size_of_headers        = rd32(blk + opt_off + 0x3C);
        ndirs                  = rd32(blk + opt_off + 0x6C);
        dir_off                = opt_off + 0x70;
    } else {
        out->image_base        = (uint64_t)rd32(blk + opt_off + 0x1C);
        out->entry_rva         = rd32(blk + opt_off + 0x10);
        out->section_alignment = rd32(blk + opt_off + 0x20);
        out->file_alignment    = rd32(blk + opt_off + 0x24);
        size_of_image          = rd32(blk + opt_off + 0x38);
        size_of_headers        = rd32(blk + opt_off + 0x3C);
        ndirs                  = rd32(blk + opt_off + 0x5C);
        dir_off                = opt_off + 0x60;
    }

    /*
     * SizeOfImage is the number every other check is measured against, so a
     * zero or absurd one stops the parse here rather than producing an image
     * that accepts nothing or everything.
     */
    if (size_of_image == 0 || size_of_image > 0x40000000u) return YGHV_PE_E_BOUNDS;
    if (size_of_headers == 0 || size_of_headers > size_of_image)
        size_of_headers = (size_of_image < 0x1000u) ? size_of_image : 0x1000u;

    out->size_of_image   = size_of_image;
    out->size_of_headers = size_of_headers;

    /*
     * NumberOfRvaAndSizes is the count of 8-byte entries that follow. Clamp it
     * to the 16 the format defines AND to what fits between dir_off and the end
     * of the optional header -- those are two different limits, and a value
     * that passes the first can still describe entries the image does not have.
     */
    if (ndirs > 16) ndirs = 16;
    {
        uint32_t dir_end = opt_off + (uint32_t)opt_size;
        uint32_t fits;

        if (dir_off >= dir_end) {
            ndirs = 0;
        } else {
            fits = (dir_end - dir_off) / 8u;
            if (ndirs > fits) ndirs = fits;
        }
    }

    /* each directory entry is RVA (4) + Size (4) */
    if (ndirs > 1)  { out->import_rva  = rd32(blk + dir_off + 1 * 8);
                      out->import_size = rd32(blk + dir_off + 1 * 8 + 4); }
    if (ndirs > 5)  { out->reloc_rva   = rd32(blk + dir_off + 5 * 8);
                      out->reloc_size  = rd32(blk + dir_off + 5 * 8 + 4); }
    if (ndirs > 9)  { out->tls_rva     = rd32(blk + dir_off + 9 * 8);
                      out->tls_size    = rd32(blk + dir_off + 9 * 8 + 4); }
    if (ndirs > 12) { out->iat_rva     = rd32(blk + dir_off + 12 * 8);
                      out->iat_size    = rd32(blk + dir_off + 12 * 8 + 4); }

    out->has_relocs = (out->reloc_rva != 0 && out->reloc_size != 0) ? 1 : 0;

    /* ---- section table ---- */

    {
        uint32_t sec_off = lfanew + 4 + 20 + (uint32_t)opt_size;

        for (i = 0; i < nsec; i++) {
            yghv_pe_section_t *s = &out->sections[i];
            const uint8_t *sh = blk + sec_off + i * 40u;

            RtlCopyMemory(s->name, sh, 8);
            s->name[8] = 0;
            s->vsize           = rd32(sh + 8);
            s->va              = rd32(sh + 12);
            s->raw_size        = rd32(sh + 16);
            s->raw_ptr         = rd32(sh + 20);
            s->characteristics = rd32(sh + 36);
            if (s->vsize == 0) s->vsize = s->raw_size;
            s->executable = (s->characteristics & 0x20000000u) ? 1 : 0;
            s->writable   = (s->characteristics & 0x80000000u) ? 1 : 0;

            /* A section that starts outside the image is not a section. */
            if (s->va >= out->size_of_image) return YGHV_PE_E_BOUNDS;
            if ((uint64_t)s->va + s->vsize > (uint64_t)out->size_of_image)
                s->vsize = out->size_of_image - s->va;
        }
        out->section_count = nsec;
    }

    /*
     * Directory RVAs are only usable if they are inside the image. Clearing a
     * bad one is better than failing the whole parse: an image with a corrupt
     * security directory is still injection-worthy, and the caller can see
     * from has_relocs what actually survived.
     */
    if (out->reloc_rva && !pe_rva_ok(out, out->reloc_rva, out->reloc_size)) {
        out->reloc_rva = 0; out->reloc_size = 0; out->has_relocs = 0;
    }
    if (out->import_rva && !pe_rva_ok(out, out->import_rva, 20)) {
        out->import_rva = 0; out->import_size = 0;
    }
    if (out->tls_rva && !pe_rva_ok(out, out->tls_rva, out->pe32plus ? 40u : 24u)) {
        out->tls_rva = 0; out->tls_size = 0;
    }

    return YGHV_PE_OK;
}

/*
 * Read the header block out of the target and extract it.
 *
 * The window grows on YGHV_PE_E_READ because a small image legitimately has
 * its section table beyond 1 KiB, and the size is not known before the DOS
 * header has been read. Four attempts is the whole cost of a malformed image.
 */
int yghv_pe_parse(PEPROCESS proc, uint64_t base, yghv_pe_image_t *out)
{
    static const uint32_t k_win[] = { 0x400u, 0x1000u, 0x4000u };
    uint8_t *blk;
    uint32_t i;
    int rc = YGHV_PE_E_READ;

    if (!proc || !out) return YGHV_PE_E_BOUNDS;

    blk = (uint8_t *)ExAllocatePoolWithTag(NonPagedPool, PE_HDR_BLOCK_MAX, 'vPEr');
    if (!blk) return YGHV_PE_E_READ;

    for (i = 0; i < sizeof(k_win) / sizeof(k_win[0]); i++) {
        rc = pe_read(proc, base, blk, k_win[i]);
        if (rc != YGHV_PE_OK) break;
        rc = pe_extract(blk, k_win[i], out);
        if (rc != YGHV_PE_E_READ) break;   /* resolved, or genuinely bad */
    }

    ExFreePoolWithTag(blk, 'vPEr');
    return rc;
}

/*
 * The same extraction against a file image already in this driver's memory.
 * Manual mapping lays the image out from this one before a single byte has
 * been written to the target.
 */
int yghv_pe_parse_buffer(const void *buf, uint32_t size, yghv_pe_image_t *out)
{
    if (!buf || !out || size == 0) return YGHV_PE_E_BOUNDS;
    return pe_extract((const uint8_t *)buf, size, out);
}

/* ---- relocations ---- */

/*
 * Walk the relocation directory and apply every entry.
 *
 * The block directory is read in 16 KiB windows: VirtualAddress + SizeOfBlock
 * come out of the image, and a fixed window means the pool request never
 * depends on a number the target chose. Entries are decoded out of the window
 * with a 12-bit offset and a 4-bit type.
 *
 * Only two types can legitimately appear in a 64-bit image: DIR64 (10) and
 * ABSOLUTE (0, padding, skipped rather than treated as an error). Anything
 * else is E_RELOC -- a 32-bit relocation in an x64 image means the header lied
 * about its machine type, and pretending to apply it writes a truncated value
 * that looks like a resolved pointer.
 */
int yghv_pe_apply_relocs(PEPROCESS proc, uint64_t base, uint64_t preferred_base,
                         const yghv_pe_image_t *img, yghv_pe_stats_t *stats)
{
    int64_t delta;
    uint32_t off;
    uint8_t *win;

    if (!proc || !img) return YGHV_PE_E_BOUNDS;
    if (!img->has_relocs) return YGHV_PE_OK;   /* nothing to do, not an error */

    if (!img->pe32plus)
        return YGHV_PE_E_RELOC;   /* 32-bit would need HIGHLOW at a different width */

    delta = (int64_t)(base - preferred_base);
    if (delta == 0) {
        /* Already where the linker assumed it would be: every DIR64 entry
         * would write back the value it already holds. Report "nothing to
         * apply" rather than a count that suggests work was done. */
        return YGHV_PE_OK;
    }

    win = (uint8_t *)ExAllocatePoolWithTag(NonPagedPool, PE_RELOC_CHUNK, 'vPEr');
    if (!win) return YGHV_PE_E_RELOC;

    off = 0;
    while (off + 8 <= img->reloc_size) {
        uint8_t hdr[8];
        uint32_t page_rva, block_size, nent, e;
        int rc;

        rc = pe_read(proc, base + img->reloc_rva + off, hdr, sizeof(hdr));
        if (rc != YGHV_PE_OK) { ExFreePoolWithTag(win, 'vPEr'); return rc; }

        page_rva   = rd32(hdr);
        block_size = rd32(hdr + 4);

        if (block_size < 8) break;                      /* malformed: stop */
        if (off + block_size > img->reloc_size) break;  /* overruns: stop */

        nent = (block_size - 8) / 2;
        if (nent == 0) { off += block_size; continue; }
        if (nent * 2u > PE_RELOC_CHUNK) nent = PE_RELOC_CHUNK / 2u;

        rc = pe_read(proc, base + img->reloc_rva + off + 8, win, nent * 2u);
        if (rc != YGHV_PE_OK) { ExFreePoolWithTag(win, 'vPEr'); return rc; }

        for (e = 0; e < nent; e++) {
            uint16_t ent = rd16(win + e * 2u);
            uint32_t type = (uint32_t)(ent >> 12);
            uint32_t roff = (uint32_t)(ent & 0x0FFFu);
            uint64_t target_va, cur;

            if (type == 0) {                 /* IMAGE_REL_BASED_ABSOLUTE */
                if (stats) stats->relocs_skipped++;
                continue;
            }
            if (type != 10) {                /* only DIR64 in x64 */
                ExFreePoolWithTag(win, 'vPEr');
                return YGHV_PE_E_RELOC;
            }

            target_va = base + (uint64_t)page_rva + (uint64_t)roff;

            /* The write must land inside the image we are fixing up. */
            if (target_va < base ||
                target_va + 8 > base + (uint64_t)img->size_of_image) {
                continue;
            }

            rc = pe_read(proc, target_va, &cur, 8);
            if (rc != YGHV_PE_OK) { ExFreePoolWithTag(win, 'vPEr'); return rc; }

            cur = (uint64_t)((int64_t)cur + delta);

            rc = pe_write(proc, target_va, &cur, 8);
            if (rc != YGHV_PE_OK) { ExFreePoolWithTag(win, 'vPEr'); return rc; }
            if (stats) stats->relocs_applied++;
        }

        off += block_size;
    }

    ExFreePoolWithTag(win, 'vPEr');
    return YGHV_PE_OK;
}

/* ---- imports ---- */

/*
 * API Set detection and host selection.
 *
 * The alias form is "api-ms-win-<component>-<api>-<l1>-<l2>-<ver>.dll". Only the
 * component matters for picking a host, and in practice the split is: the
 * "core" family lives in KERNELBASE (it IS the user-mode kernel32 body since
 * Windows 7), and the rest -- security, sync, file, registry, console -- are
 * exported from KERNEL32 and forwarded on. Getting this wrong is not silent:
 * the export lookup fails and the import reports the function name.
 *
 * A case-insensitive prefix test, because an import descriptor could be spelled
 * either way and the loader itself is case-insensitive.
 */
static int pe_is_api_set(const char *name)
{
    static const char k_prefix[] = "api-ms-win-";
    uint32_t i;

    if (!name) return 0;
    for (i = 0; k_prefix[i]; i++) {
        char a = name[i];
        char b = k_prefix[i];
        if (a >= (char)0x41 && a <= (char)0x5A) a = (char)(a + 32);
        if (a != b) return 0;
        if (a == 0) return 0;
    }
    return 1;
}

static const char *pe_api_set_host(const char *name)
{
    /* api-ms-win-core-* -> kernelbase; everything else -> kernel32 */
    const char *p = name + 11;   /* past "api-ms-win-" */

    if (p[0] == (char)0x63 && p[1] == (char)0x6F && p[2] == (char)0x72 &&
        p[3] == (char)0x65) {   /* "core" */
        return "kernelbase.dll";
    }
    return "kernel32.dll";
}

/* Read a NUL-terminated ASCII name out of the target, bounded. */
static int pe_read_cstr(PEPROCESS proc, uint64_t va, char *out, uint32_t cap,
                        uint32_t *len_out)
{
    uint32_t i;
    int rc;

    if (!out || cap < 2) return YGHV_PE_E_BOUNDS;
    out[0] = 0;
    if (len_out) *len_out = 0;

    /*
     * 9.632d: READ IN SMALL PIECES, NOT ONE WINDOW.
     *
     * The single 256-byte read looked correct and failed on every export name
     * of a large module. Measured on KERNELBASE (1914 named exports): the name
     * count came back right, the tables passed their bounds check, and the loop
     * still resolved nothing -- because a name table entry sits anywhere in a
     * page and a 256-byte window regularly CROSSES a page boundary into a page
     * the target has not faulted in yet. yghv_mem_read answers E_READ for the
     * whole request, this function returned it, and the caller skipped the name
     * with "continue" -- 1914 skips look exactly like "no such export".
     *
     * Reading a page at a time cannot cross into a page the target has not
     * backed: the first byte of a name is always in a mapped page (the table
     * pointer itself came out of one), so a short read either delivers the name
     * or hits the terminator.
     */
    {
        uint32_t off = 0;

        out[0] = 0;
        while (off < cap - 1u) {
            uint64_t at = va + off;
            uint32_t to_page = 0x1000u - (uint32_t)(at & 0xFFFu);
            uint32_t chunk = cap - 1u - off;

            if (chunk > to_page) chunk = to_page;
            if (chunk > 64u) chunk = 64u;   /* a PE name is short; 64 is generous */

            rc = pe_read(proc, at, out + off, chunk);
            if (rc != YGHV_PE_OK) {
                out[off] = 0;
                if (off == 0) return rc;
                break;      /* partial name: the caller compares what it has */
            }

            for (i = 0; i < chunk; i++) {
                if (out[off + i] == 0) {
                    if (len_out) *len_out = off + i;
                    return YGHV_PE_OK;
                }
            }
            off += chunk;
        }
        out[cap - 1] = 0;
        if (len_out) *len_out = off;
        return (off > 0) ? YGHV_PE_OK : YGHV_PE_E_BOUNDS;
    }
}

int yghv_pe_fill_imports(PEPROCESS proc, uint64_t base, const yghv_pe_image_t *img,
                         yghv_pe_load_module_fn load_module,
                         yghv_pe_resolve_fn resolve,
                         void *ctx, yghv_pe_stats_t *stats)
{
    uint32_t d;

    if (!proc || !img) return YGHV_PE_E_BOUNDS;
    if (!img->import_rva) return YGHV_PE_OK;    /* no imports is legal */
    if (!resolve) return YGHV_PE_E_BOUNDS;

    for (d = 0; d < PE_MAX_IMPORTS; d++) {
        uint8_t desc[20];
        uint32_t name_rva, first_thunk, orig_thunk;
        char module_name[PE_MAX_IMPORT_NAME];
        uint64_t module_base;
        uint32_t t;
        int rc;

        rc = pe_read(proc, base + img->import_rva + d * 20u, desc, sizeof(desc));
        if (rc != YGHV_PE_OK) return rc;

        name_rva    = rd32(desc + 12);
        first_thunk = rd32(desc + 16);
        orig_thunk  = rd32(desc + 0);     /* union with Characteristics */

        if (name_rva == 0 && first_thunk == 0) break;   /* terminator */
        if (name_rva == 0 || first_thunk == 0) return YGHV_PE_E_BOUNDS;

        rc = pe_read_cstr(proc, base + name_rva, module_name, sizeof(module_name), NULL);
        if (rc != YGHV_PE_OK) return rc;

        module_base = yghv_pe_find_module(proc, module_name, &rc);
        if (!module_base && load_module) {
            module_base = load_module(ctx, module_name);
            if (module_base && stats) stats->modules_loaded++;
        }

        /*
         * 9.632c: AN API SET IS NOT A MODULE, AND ASKING FOR ONE BY NAME CAN
         * NEVER SUCCEED.
         *
         * "api-ms-win-core-libraryloader-l1-2-0.dll" appears in the import table
         * of most modern system DLLs, and no such file exists. The loader
         * resolves it through the API Set schema (a table inside ntdll that maps
         * the alias to the real host, normally KERNELBASE or KERNEL32), and it
         * does so WITHOUT creating a module: the mapped name never appears in
         * the target PEB.
         *
         * Measured: `inject manual <notepad> msimg32.dll` walked headers,
         * sections and relocations cleanly, then answered E_IMPORT with
         * first_missing = api-ms-win-core-libraryloader-l1-2-0.dll. The image
         * was fine; the question was wrong.
         *
         * Copying the schema table out of the target would be the complete
         * answer and it is a lot of parsing for a name that every one of these
         * aliases ultimately lands on one of two hosts. So: strip the
         * "api-ms-win-" prefix down to the part that names the ORIGINAL system
         * DLL (core -> kernelbase, and everything else -> kernel32), and retry.
         * If neither host has the export the import fails honestly, with the
         * real name in the log.
         */
        if (!module_base && pe_is_api_set(module_name)) {
            const char *host = pe_api_set_host(module_name);

            yghv_trace(module_name);
            yghv_trace("map: api set above, resolving through its host");

            module_base = yghv_pe_find_module(proc, host, &rc);
            if (!module_base && load_module) {
                module_base = load_module(ctx, host);
                if (module_base && stats) stats->modules_loaded++;
            }
        }

        if (!module_base) {
            if (stats) {
                stats->imports_failed++;
                if (stats->first_missing[0] == 0) {
                    RtlStringCbCopyA(stats->first_missing,
                                     sizeof(stats->first_missing), module_name);
                }
            }
            /* LOG_ERROR needs a debugger; this one has to reach progress.log or
             * the answer to "which dependency" is only in the source. */
            yghv_trace(module_name);
            yghv_trace("map: module above was NOT found in the target");
            return YGHV_PE_E_LOADER;
        }

        /*
         * The thunk array that CARRIES names is OriginalFirstThunk when it is
         * present; FirstThunk holds the bound addresses after a loader has run
         * and, in a file image, both point at the same data. Reading names from
         * OFT is what lets an already-rebased image be fixed up.
         */
        for (t = 0; t < PE_MAX_THUNKS; t++) {
            uint64_t entry = 0, value = 0;
            uint32_t src_rva, dst_rva;
            uint16_t ordinal = 0;
            uint8_t by_ordinal = 0;
            char func_name[PE_MAX_IMPORT_NAME];

            src_rva = (orig_thunk ? orig_thunk : first_thunk) + t * 8u;
            dst_rva = first_thunk + t * 8u;

            /*
             * 9.783i: THE COMMENT CLAIMED A CHECK THE CODE DID NOT MAKE.
             *
             * It said src is checked too, because a hostile image can point it
             * anywhere -- and then only dst_rva was validated. src_rva is
             * orig_thunk + t*8 with orig_thunk taken straight from the mapped
             * headers, so it can point outside SizeOfImage; pe_read then reads
             * whichever VA that is in the target process and the result is
             * parsed as a hint or an ordinal. src == dst is the normal case when
             * the image has no OriginalFirstThunk, which is why the dst test
             * covered it only by coincidence.
             */
            if (!pe_rva_ok(img, dst_rva, 8)) return YGHV_PE_E_BOUNDS;
            if (!pe_rva_ok(img, src_rva, 8)) return YGHV_PE_E_BOUNDS;

            rc = pe_read(proc, base + src_rva, &entry, 8);
            if (rc != YGHV_PE_OK) return rc;
            if (entry == 0) break;                 /* end of this descriptor */

            if (entry & 0x8000000000000000ull) {
                by_ordinal = 1;                    /* ordinal in the low 16 bits */
                ordinal = (uint16_t)(entry & 0xFFFFu);
                func_name[0] = 0;
            } else {
                uint32_t hint_rva = (uint32_t)(entry & 0x7FFFFFFFu);

                if (!pe_rva_ok(img, hint_rva, 2)) return YGHV_PE_E_BOUNDS;
                /* IMAGE_IMPORT_BY_NAME: 2-byte hint, then the name. */
                rc = pe_read_cstr(proc, base + hint_rva + 2, func_name,
                                  sizeof(func_name), NULL);
                if (rc != YGHV_PE_OK) return rc;
            }

            value = resolve(ctx, module_base, func_name, ordinal, by_ordinal);
            if (!value) {
                if (stats) {
                    stats->imports_failed++;
                    if (stats->first_missing[0] == 0) {
                        RtlStringCbCopyA(stats->first_missing,
                                         sizeof(stats->first_missing), func_name);
                    }
                }
                return YGHV_PE_E_EXPORT;
            }

            rc = pe_write(proc, base + dst_rva, &value, 8);
            if (rc != YGHV_PE_OK) return rc;
            if (stats) stats->imports_resolved++;
        }
    }

    return YGHV_PE_OK;
}

/* ---- TLS ---- */

/*
 * The TLS directory in a 64-bit image is 40 bytes:
 *   +0x00 StartAddressOfRawData  (VA)
 *   +0x08 EndAddressOfRawData    (VA)
 *   +0x10 AddressOfIndex         (VA)
 *   +0x18 AddressOfCallBacks     (VA) -> array of function VAs, NUL-ended
 *   +0x20 SizeOfZeroFill
 *   +0x24 Characteristics
 *
 * AddressOfCallBacks is an ABSOLUTE VA computed for the preferred base, so
 * after a rebase both it and every entry it points at move by the same delta.
 * That is why this reads the field and applies delta rather than trusting a
 * value the relocated image no longer agrees with.
 */
uint32_t yghv_pe_tls_callbacks(PEPROCESS proc, uint64_t base,
                               const yghv_pe_image_t *img,
                               uint64_t *out, uint32_t max, uint8_t *truncated,
                               int *err)
{
    uint8_t tls[40];
    uint64_t cb_va, delta;
    uint32_t i, n = 0;
    int rc;

    if (err) *err = YGHV_PE_OK;
    if (truncated) *truncated = 0;
    if (!proc || !img || !out) { if (err) *err = YGHV_PE_E_BOUNDS; return 0; }
    if (!img->tls_rva) return 0;               /* no TLS is the common case */
    if (!img->pe32plus) { if (err) *err = YGHV_PE_E_TLS; return 0; }

    rc = pe_read(proc, base + img->tls_rva, tls, sizeof(tls));
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    cb_va = rd64(tls + 0x18);
    if (cb_va == 0) return 0;                  /* directory but no callbacks */

    delta = base - img->image_base;
    cb_va = (uint64_t)((int64_t)cb_va + (int64_t)delta);

    for (i = 0; i < PE_MAX_TLS_CB; i++) {
        uint64_t fn = 0;

        rc = pe_read(proc, cb_va + i * 8u, &fn, 8);
        if (rc != YGHV_PE_OK) { if (err) *err = rc; return n; }
        if (fn == 0) break;                     /* NUL terminator */

        fn = (uint64_t)((int64_t)fn + (int64_t)delta);

        if (n < max) out[n++] = fn;
        else { if (truncated) *truncated = 1; break; }
    }

    return n;
}

/* ---- module list (PEB walk) ---- */

/*
 * x64 layout, fixed by the ABI rather than by a build:
 *
 *   PEB                    +0x18  Ldr                     (PPEB_LDR_DATA)
 *   PEB_LDR_DATA           +0x10  InLoadOrderModuleList   (LIST_ENTRY)
 *   LDR_DATA_TABLE_ENTRY   +0x00  InLoadOrderLinks
 *                          +0x30  DllBase
 *                          +0x40  SizeOfImage
 *                          +0x48  FullDllName   (UNICODE_STRING, 16 bytes)
 *                          +0x58  BaseDllName   (UNICODE_STRING, 16 bytes)
 *
 * The list is circular and its head lives inside PEB_LDR_DATA, so the walk
 * stops when it returns to the head -- and also at PE_MAX_MODULES, because a
 * hostile list can point at itself in a way the identity test does not catch.
 *
 * The OFFSETS above are the ABI's, not the offset table's: unlike EPROCESS,
 * these structures are not build-specific and are not in g_yghv_off.
 */
#define PEB_LDR_OFFSET        0x18u
#define LDR_INLOAD_OFFSET     0x10u
#define LDT_DLLBASE_OFFSET    0x30u
/* 9.779: SizeOfImage, 4 bytes. The range test needs the size, and reading it
 * from the LDR entry is what keeps this module list walk free of a second
 * header parse per candidate. */
#define LDT_SIZEOFIMAGE_OFF   0x40u
#define LDT_BASEDLLNAME_OFF   0x58u

static int pe_name_matches(const char *loaded, const char *want)
{
    uint32_t i;

    if (!loaded || !want) return 0;
    for (i = 0; ; i++) {
        char a = loaded[i];
        char b = want[i];

        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
        if (a == 0) return 1;
    }
}

/*
 * Compare a loaded base name against a requested one with ".dll" optional on
 * either side: an import descriptor says "KERNEL32.dll", a caller often says
 * "kernel32", and both mean the same module.
 */
static int pe_module_name_eq(const char *loaded, const char *want)
{
    char a[64], b[64];
    uint32_t i, la, lb;

    if (!loaded || !want) return 0;

    for (i = 0; i < 63 && loaded[i]; i++) a[i] = loaded[i];
    a[i] = 0; la = i;
    for (i = 0; i < 63 && want[i]; i++) b[i] = want[i];
    b[i] = 0; lb = i;

    if (la > 4 && a[la - 4] == '.' &&
        (a[la-3]=='d'||a[la-3]=='D') && (a[la-2]=='l'||a[la-2]=='L') &&
        (a[la-1]=='l'||a[la-1]=='L')) {
        a[la - 4] = 0; la -= 4;
    }
    if (lb > 4 && b[lb - 4] == '.' &&
        (b[lb-3]=='d'||b[lb-3]=='D') && (b[lb-2]=='l'||b[lb-2]=='L') &&
        (b[lb-1]=='l'||b[lb-1]=='L')) {
        b[lb - 4] = 0; lb -= 4;
    }

    return pe_name_matches(a, b);
}

uint64_t yghv_pe_find_module(PEPROCESS proc, const char *name, int *err)
{
    PVOID *peb_slot;
    uint64_t peb, ldr, head, cur;
    uint32_t i;
    int rc;

    if (err) *err = YGHV_PE_OK;
    if (!proc || !name) { if (err) *err = YGHV_PE_E_BOUNDS; return 0; }

    peb_slot = yghv_proc_peb_slot(proc);
    if (!peb_slot || !*peb_slot) { if (err) *err = YGHV_PE_E_NO_PEB; return 0; }
    peb = (uint64_t)(ULONG_PTR)*peb_slot;

    rc = pe_read(proc, peb + PEB_LDR_OFFSET, &ldr, 8);
    if (rc != YGHV_PE_OK || ldr == 0) { if (err) *err = YGHV_PE_E_NO_PEB; return 0; }

    head = ldr + LDR_INLOAD_OFFSET;
    rc = pe_read(proc, head, &cur, 8);           /* Flink of the head */
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    for (i = 0; i < PE_MAX_MODULES; i++) {
        uint64_t dll_base = 0;
        uint8_t uni[16];
        uint16_t name_len;
        uint64_t name_va;
        uint8_t wide[64];
        char narrow[64];
        uint32_t k;

        if (cur == head || cur == 0) break;

        /* cur points at InLoadOrderLinks, which is at offset 0 of the entry,
         * so the entry address is cur on x64. */
        rc = pe_read(proc, cur + LDT_DLLBASE_OFFSET, &dll_base, 8);
        if (rc != YGHV_PE_OK) break;

        rc = pe_read(proc, cur + LDT_BASEDLLNAME_OFF, uni, sizeof(uni));
        if (rc == YGHV_PE_OK) {
            name_len = rd16(uni);            /* Length, in bytes */
            name_va  = rd64(uni + 8);        /* Buffer */

            if (name_va && name_len >= 2 && name_len <= 60) {
                rc = pe_read(proc, name_va, wide, name_len);
                if (rc == YGHV_PE_OK) {
                    for (k = 0; k < (uint32_t)(name_len / 2) && k < 63; k++)
                        narrow[k] = (char)wide[k * 2];   /* ASCII half of UTF-16 */
                    narrow[(k < 63) ? k : 63] = 0;

                    if (pe_module_name_eq(narrow, name)) return dll_base;
                }
            }
        }

        rc = pe_read(proc, cur, &cur, 8);          /* next Flink */
        if (rc != YGHV_PE_OK) break;
    }

    if (err) *err = YGHV_PE_E_LOADER;
    return 0;
}

/* ---- 9.779: which loaded module CONTAINS a VA ---- */

/*
 * 9.779: "IS THIS VA INSIDE ANY LOADED MODULE", NOT "INSIDE THE MAIN IMAGE".
 *
 * WHY THIS EXISTS
 *   yghv_xp_va_executable (9.765, corrected in 9.777) consults exactly one
 *   image: EPROCESS.SectionBase plus yghv_pe_parse. A VA below that base takes
 *   the "outside the image" branch and comes back 0 = not executable, which the
 *   grader turns into SAFE.
 *
 *   That answer is right for a private page and wrong for every DLL. A VA
 *   inside kernel32!BaseThreadInitThunk is below the main image's base, so it is
 *   "outside the image", so it is SAFE, so it may be blanked -- and it is an
 *   IMAGE PAGE, one copy of which is mapped by every process that loads
 *   kernel32. 9.777 measured what that costs at the scale of one file's code
 *   page: every powershell.exe on the machine failed with "Exec format error"
 *   and stopping the driver fixed it. The same mistake aimed at kernel32 has a
 *   wider blast radius, which is why this is worth fixing before the sharing
 *   walk is revisited.
 *
 * WHAT THIS ANSWERS, AND WHAT IT DOES NOT
 *   This is a RANGE test over the loaded module list: does [va] fall inside
 *   [DllBase, DllBase + SizeOfImage) for any module this process has loaded.
 *   It says "image-backed", which is enough to refuse: image pages are shared
 *   by construction, because the loader maps one copy per file and every process
 *   points at the same frames.
 *
 *   It does NOT answer "is this frame mapped by more than one address space".
 *   A private page copied by fork-like duplication, and a shared data section,
 *   are both invisible here -- 9.778 recorded that gap and this does not close
 *   it. What this closes is the cheap, exact half.
 *
 * WHY THE MODULE LIST AND NOT A NEW STRUCTURE WALK
 *   The list is already walked in this file (PEB+0x18 Ldr, +0x10 InLoadOrder,
 *   LDT+0x30 DllBase, LDT+0x40 SizeOfImage) and those offsets are the ABI's,
 *   not the build's -- they are deliberately absent from g_yghv_off. So this
 *   adds NO build-dependent offset, which is precisely the condition 9.778 set
 *   for a sharing guard that could actually be wired in.
 *
 * RETURNS -- THREE VALUES, and the third is the one that gets collapsed by
 * accident everywhere else in this tree (9.776 was that bug in a reason code):
 *
 *    1  covered by a loaded module; the three out parameters describe it
 *    0  the walk FINISHED and no module covers this VA -- a private VA
 *   -1  the walk did NOT finish (no PEB, unreadable entry, list longer than
 *       PE_MAX_MODULES). The caller must NOT read this as "private": an
 *       unfinished scan is not an answer.
 */
int yghv_pe_module_containing(PEPROCESS proc, uint64_t va,
                              uint64_t *out_base, uint64_t *out_size,
                              char *out_name, uint32_t name_cap)
{
    PVOID *peb_slot;
    uint64_t peb, ldr, head, cur;
    uint32_t i;
    int rc;

    if (out_base) *out_base = 0;
    if (out_size) *out_size = 0;
    if (out_name && name_cap) out_name[0] = 0;

    if (!proc || va == 0)
        return -1;

    peb_slot = yghv_proc_peb_slot(proc);
    if (!peb_slot || !*peb_slot) return -1;
    peb = (uint64_t)(ULONG_PTR)*peb_slot;

    rc = pe_read(proc, peb + PEB_LDR_OFFSET, &ldr, 8);
    if (rc != YGHV_PE_OK || ldr == 0) return -1;

    head = ldr + LDR_INLOAD_OFFSET;
    rc = pe_read(proc, head, &cur, 8);
    if (rc != YGHV_PE_OK) return -1;

    for (i = 0; i < PE_MAX_MODULES; i++) {
        uint64_t dll_base = 0;
        uint32_t size_of_image = 0;
        uint8_t uni[16];
        uint16_t name_len = 0;
        uint64_t name_va = 0;

        if (cur == head || cur == 0)
            return 0;               /* walk finished: nothing covers it */

        rc = pe_read(proc, cur + LDT_DLLBASE_OFFSET, &dll_base, 8);
        if (rc != YGHV_PE_OK) return -1;
        rc = pe_read(proc, cur + LDT_SIZEOFIMAGE_OFF, &size_of_image, 4);
        if (rc != YGHV_PE_OK) return -1;

        /* A zero SizeOfImage cannot bound a range. Skipping it is the only
         * honest option: treating it as "covers nothing" would silently turn
         * an unreadable entry into a private-page verdict. */
        if (dll_base != 0 && size_of_image != 0 &&
            va >= dll_base &&
            va < dll_base + (uint64_t)size_of_image) {

            if (out_base) *out_base = dll_base;
            if (out_size) *out_size = (uint64_t)size_of_image;

            if (out_name && name_cap > 1) {
                rc = pe_read(proc, cur + LDT_BASEDLLNAME_OFF, uni, sizeof(uni));
                if (rc == YGHV_PE_OK) {
                    uint32_t k;

                    name_len = rd16(uni);       /* Length, in bytes */
                    name_va  = rd64(uni + 8);   /* Buffer */
                    if (name_va && name_len >= 2 && name_len <= 60) {
                        uint8_t wide[64];

                        rc = pe_read(proc, name_va, wide, name_len);
                        if (rc == YGHV_PE_OK) {
                            for (k = 0; k < (uint32_t)(name_len / 2) &&
                                        k < name_cap - 1u; k++)
                                out_name[k] = (char)wide[k * 2];
                            out_name[k] = 0;
                        }
                    }
                }
                /* A name we could not read does not invalidate the range
                 * answer: the caller already knows the VA is image-backed,
                 * and the name is for the report, not for the decision. */
                if (out_name[0] == 0 && name_cap > 8) {
                    out_name[0] = '?'; out_name[1] = 0;
                }
            }
            return 1;
        }

        rc = pe_read(proc, cur, &cur, 8);   /* next Flink */
        if (rc != YGHV_PE_OK) return -1;
    }

    /* Ceiling hit without returning to the head: an unterminated or hostile
     * list. Not an answer. */
    return -1;
}

/* ---- exports ---- */

/*
 * Export directory, 40 bytes: Name, Base, NumberOfFunctions, NumberOfNames,
 * AddressOfFunctions, AddressOfNames, AddressOfNameOrdinals.
 *
 * AddressOfNameOrdinals holds the INDEX into AddressOfFunctions, not the
 * ordinal itself. Reading it as the ordinal resolves the wrong function, and
 * the wrong function is usually a plausible one -- so the index is what is
 * used below.
 */
static int pe_export_dir(PEPROCESS proc, uint64_t module_base,
                         const yghv_pe_image_t *img, uint8_t dir[40],
                         uint32_t *rva_out, uint32_t *size_out)
{
    uint8_t blk[0x400];
    uint32_t lfanew, exp_rva, exp_size;
    int rc;

    rc = pe_read(proc, module_base, blk, sizeof(blk));
    if (rc != YGHV_PE_OK) return rc;

    lfanew = rd32(blk + 0x3C);
    if (lfanew + 24 + 0x70 > sizeof(blk)) return YGHV_PE_E_BOUNDS;

    {
        uint32_t opt_off = lfanew + 4 + 20;
        uint32_t dir_off = img->pe32plus ? (opt_off + 0x70) : (opt_off + 0x60);

        if (dir_off + 8 > sizeof(blk)) return YGHV_PE_E_BOUNDS;
        exp_rva  = rd32(blk + dir_off + 0);
        exp_size = rd32(blk + dir_off + 4);
    }

    if (!pe_rva_ok(img, exp_rva, 40)) return YGHV_PE_E_EXPORT;

    rc = pe_read(proc, module_base + exp_rva, dir, 40);
    if (rc != YGHV_PE_OK) return rc;

    if (rva_out) *rva_out = exp_rva;
    if (size_out) *size_out = exp_size;
    return YGHV_PE_OK;
}

uint64_t yghv_pe_resolve_export(PEPROCESS proc, uint64_t module_base,
                                const char *name, int *err)
{
    yghv_pe_image_t img;
    uint8_t dir[40];
    uint32_t exp_rva = 0, exp_size = 0;
    uint32_t n_names, aof, aon, aoo, i;
    int rc;

    if (err) *err = YGHV_PE_OK;
    if (!proc || !module_base || !name) { if (err) *err = YGHV_PE_E_BOUNDS; return 0; }

    rc = yghv_pe_parse(proc, module_base, &img);
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    rc = pe_export_dir(proc, module_base, &img, dir, &exp_rva, &exp_size);
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    n_names = rd32(dir + 24);
    aof     = rd32(dir + 28);
    aon     = rd32(dir + 32);
    aoo     = rd32(dir + 36);

    if (n_names == 0 || n_names > PE_MAX_EXPORT_NAMES) {
        yghv_trace_u64("map: export n_names unusable", n_names);
        if (err) *err = YGHV_PE_E_EXPORT; return 0;
    }
    if (!pe_rva_ok(&img, aon, n_names * 4u) || !pe_rva_ok(&img, aoo, n_names * 2u)) {
        /*
         * A name table outside SizeOfImage. This is the check that rejects a
         * forwarder-heavy export directory without ever reading it, and it is
         * silent by construction -- the caller only sees E_EXPORT, the same code
         * a genuinely absent name produces.
         */
        yghv_trace_u64("map: export tables outside image, aon", aon);
        if (err) *err = YGHV_PE_E_EXPORT; return 0;
    }

    yghv_trace_u64("map: export name count", n_names);

    {
        uint32_t read_fail = 0;
        uint32_t rva_bad = 0;
        uint32_t read_ok = 0;

    for (i = 0; i < n_names; i++) {
        uint32_t name_rva = 0;
        char cand[PE_MAX_IMPORT_NAME];
        uint16_t ord_index = 0;
        uint32_t func_rva = 0;

        rc = pe_read(proc, module_base + aon + i * 4u, &name_rva, 4);
        if (rc != YGHV_PE_OK) { read_fail++; continue; }
        if (!pe_rva_ok(&img, name_rva, 2)) { rva_bad++; continue; }

        rc = pe_read_cstr(proc, module_base + name_rva, cand, sizeof(cand), NULL);
        if (rc != YGHV_PE_OK) { read_fail++; continue; }
        read_ok++;
        if (!pe_name_matches(cand, name)) continue;

        rc = pe_read(proc, module_base + aoo + i * 2u, &ord_index, 2);
        if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

        rc = pe_read(proc, module_base + aof + (uint32_t)ord_index * 4u,
                     &func_rva, 4);
        if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

        if (func_rva == 0) {
            yghv_trace_u64("map: export rva is zero for", (uint64_t)i);
            if (err) *err = YGHV_PE_E_EXPORT; return 0;
        }

        /*
         * 9.632e: A FORWARDER IS A RESULT, NOT A FAILURE.
         *
         * A function entry whose RVA lands inside the export directory is a
         * FORWARDER: the entry is the text "OTHERDLL.Function", and the loader
         * resolves it by loading (or finding) OTHERDLL and looking the name up
         * there. KERNELBASE forwards a large share of its own exports to
         * KERNEL32 exactly this way, and every api-ms-win-* alias ends in one.
         *
         * The first version treated that as an error and returned 0. Measured:
         * an import of LoadLibraryW through KERNELBASE answered "not found"
         * while the name was there at index 1000 -- the entry was a forwarder,
         * and refusing it made a present function look absent. The 31-second
         * runs were 1914 name reads spent to reach a refusal.
         *
         * So the forwarder text is parsed and the lookup continues in the named
         * module, once. One hop is the whole mechanism: a forwarder that points
         * at another forwarder is a loop the loader itself refuses.
         */
        if (func_rva >= exp_rva && func_rva < exp_rva + exp_size) {
            char fwd[PE_MAX_IMPORT_NAME];
            char host[PE_MAX_IMPORT_NAME];
            char func[PE_MAX_IMPORT_NAME];
            uint64_t host_base;
            uint32_t k;

            rc = pe_read_cstr(proc, module_base + func_rva, fwd, sizeof(fwd), NULL);
            if (rc != YGHV_PE_OK) {
                if (err) *err = YGHV_PE_E_EXPORT; return 0;
            }

            /* "HOST.Function" -- split on the first dot */
            for (k = 0; k < sizeof(fwd) && fwd[k] && fwd[k] != (char)0x2E; k++) {
                host[k] = fwd[k];
            }
            host[k] = 0;
            if (fwd[k] != (char)0x2E) { if (err) *err = YGHV_PE_E_EXPORT; return 0; }

            {
                uint32_t j = 0;
                k++;
                while (fwd[k] && j < sizeof(func) - 1u) { func[j++] = fwd[k++]; }
                func[j] = 0;
            }

            yghv_trace(host);
            yghv_trace("map: forwarding to the module above");

            host_base = yghv_pe_find_module(proc, host, &rc);
            if (!host_base) {
                if (err) *err = YGHV_PE_E_EXPORT; return 0;
            }
            return yghv_pe_resolve_export(proc, host_base, func, err);
        }

        return module_base + func_rva;
    }

    /* Nothing matched. Report WHY, because "not found" has three very different
     * causes here and the caller sees one code for all of them. */
    yghv_trace_u64("map: export names unreadable", read_fail);
    yghv_trace_u64("map: export names bad rva", rva_bad);
    yghv_trace_u64("map: export names read ok", read_ok);
    yghv_trace(name);
    yghv_trace("map: name above was not among the exports");
    }

    if (err) *err = YGHV_PE_E_EXPORT;
    return 0;
}

uint64_t yghv_pe_resolve_export_ordinal(PEPROCESS proc, uint64_t module_base,
                                        uint16_t ordinal, int *err)
{
    yghv_pe_image_t img;
    uint8_t dir[40];
    uint32_t exp_rva = 0, exp_size = 0;
    uint32_t base_ord, n_funcs, aof, idx, func_rva = 0;
    int rc;

    if (err) *err = YGHV_PE_OK;
    if (!proc || !module_base) { if (err) *err = YGHV_PE_E_BOUNDS; return 0; }

    rc = yghv_pe_parse(proc, module_base, &img);
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    rc = pe_export_dir(proc, module_base, &img, dir, &exp_rva, &exp_size);
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }

    base_ord = rd32(dir + 16);
    n_funcs  = rd32(dir + 20);
    aof      = rd32(dir + 28);

    if (n_funcs == 0 || n_funcs > PE_MAX_EXPORT_NAMES) {
        if (err) *err = YGHV_PE_E_EXPORT; return 0;
    }
    if ((uint32_t)ordinal < base_ord) { if (err) *err = YGHV_PE_E_EXPORT; return 0; }

    idx = (uint32_t)ordinal - base_ord;
    if (idx >= n_funcs) { if (err) *err = YGHV_PE_E_EXPORT; return 0; }
    if (!pe_rva_ok(&img, aof + idx * 4u, 4)) { if (err) *err = YGHV_PE_E_EXPORT; return 0; }

    rc = pe_read(proc, module_base + aof + idx * 4u, &func_rva, 4);
    if (rc != YGHV_PE_OK) { if (err) *err = rc; return 0; }
    if (func_rva == 0) { if (err) *err = YGHV_PE_E_EXPORT; return 0; }
    if (func_rva >= exp_rva && func_rva < exp_rva + exp_size) {
        if (err) *err = YGHV_PE_E_EXPORT; return 0;   /* forwarder */
    }

    return module_base + func_rva;
}
