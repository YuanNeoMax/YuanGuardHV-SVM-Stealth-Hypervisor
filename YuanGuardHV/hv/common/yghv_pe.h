/*
 * yghv_pe.h -- PE image work performed AGAINST ANOTHER PROCESS's address space
 * (9.632).
 *
 * WHY THIS IS A SEPARATE FILE FROM yghv_inject.c
 *
 *   yghv_inject.c owns "put bytes somewhere and start a thread". That is five
 *   primitives and it stays five primitives. Manual mapping is a different
 *   job: read a header, decide where the image wants to live, walk a
 *   relocation block, resolve an export out of a module that is already loaded
 *   in the TARGET, and build a TLS callback array. Every one of those is a
 *   parser reading attacker-controlled bytes from a memory space this driver
 *   does not own -- the single place in this tree where a bad bound check
 *   corrupts a process instead of returning an error.
 *
 *   Putting the parsers in their own translation unit means the bounds can be
 *   reviewed as a unit, and the injection layer cannot quietly add a sixth
 *   parser inline because it was convenient.
 *
 * THE RULE THIS FILE FOLLOWS, AND WHY IT IS STATED FIRST
 *
 *   NOTHING HERE DEREFERENCES A POINTER IN THE TARGET DIRECTLY.
 *
 *   A pointer into another process is not a pointer. It is a number that has
 *   to be translated by that process's page tables, and the value can be a
 *   valid KERNEL address that means something entirely different. Every read
 *   goes through yghv_mem_read() with an explicit PEPROCESS, and every length
 *   is checked against the header before the read is issued.
 *
 *   This is the 9.608 lesson (canonical is not mapped) applied to a different
 *   address space: "this VA is non-zero and looks aligned" says nothing about
 *   whether the target can serve it.
 *
 * WHY THE PEB WALK IS HERE RATHER THAN IN yghv_proc.c
 *
 *   yghv_proc.c answers questions about the process OBJECT. This file answers
 *   questions about the process IMAGE -- where its modules are, what its
 *   headers say. The dependency stays one-way: proc knows nothing about PE,
 *   PE knows nothing about proc's policy.
 */
#ifndef YGHV_PE_H
#define YGHV_PE_H

#include <ntddk.h>
#include <stdint.h>

#define YGHV_PE_MAX_SECTIONS 16

/* One section, resolved to the numbers an injector actually needs. */
typedef struct {
    char     name[9];
    uint32_t va;              /* RVA */
    uint32_t vsize;           /* virtual size, raw size when vsize is 0 */
    uint32_t raw_ptr;         /* file offset */
    uint32_t raw_size;
    uint32_t characteristics;
    uint8_t  executable;
    uint8_t  writable;
} yghv_pe_section_t;

/* Everything the loader needs from an image, read out of the TARGET's memory. */
typedef struct {
    uint64_t image_base;          /* as the header claims (preferred base) */
    uint32_t size_of_image;
    uint32_t size_of_headers;
    uint32_t entry_rva;
    uint32_t section_alignment;
    uint32_t file_alignment;

    uint32_t reloc_rva;
    uint32_t reloc_size;
    uint32_t import_rva;
    uint32_t import_size;
    uint32_t tls_rva;
    uint32_t tls_size;
    uint32_t iat_rva;
    uint32_t iat_size;

    uint16_t machine;
    uint16_t characteristics;
    uint8_t  pe32plus;
    uint8_t  has_relocs;          /* a non-empty relocation directory */

    uint32_t section_count;
    yghv_pe_section_t sections[YGHV_PE_MAX_SECTIONS];
} yghv_pe_image_t;

/* Status codes. 0 is success; every other value names one rejected input. */
#define YGHV_PE_OK            0
#define YGHV_PE_E_READ        1   /* the target could not serve the bytes */
#define YGHV_PE_E_MAGIC       2   /* not MZ / not PE / not the right bitness */
#define YGHV_PE_E_BOUNDS      3   /* a header field points outside the image */
#define YGHV_PE_E_TOO_MANY_SEC 4  /* NumberOfSections above the ceiling */
#define YGHV_PE_E_LOADER      5   /* a module that an import needs is absent */
#define YGHV_PE_E_EXPORT      6   /* the named export does not exist */
#define YGHV_PE_E_RELOC       7   /* an unsupported relocation type appeared */
#define YGHV_PE_E_TLS         8   /* the TLS directory is malformed */
#define YGHV_PE_E_NOT_MAPPED  9   /* a VA inside the image has no backing page */
#define YGHV_PE_E_NO_PEB      10  /* the target has no PEB (system process) */

/* Counters the caller reports, so "nothing happened" and "nothing to do" are
 * different answers. */
typedef struct {
    uint32_t imports_resolved;
    uint32_t imports_failed;
    uint32_t modules_loaded;      /* resolved by loading, not from the Ldr list */
    uint32_t relocs_applied;
    uint32_t relocs_skipped;      /* IMAGE_REL_BASED_ABSOLUTE padding entries */
    uint32_t tls_callbacks;
    char     first_missing[64];   /* the first import that could not be resolved */
} yghv_pe_stats_t;

/*
 * Parse the headers of an image that lives at 'base' in 'proc'.
 *
 * Reads only SizeOfHeaders-ish bytes, but validates every RVA it returns
 * against SizeOfImage, so a caller can use the fields without re-checking.
 */
int yghv_pe_parse(PEPROCESS proc, uint64_t base, yghv_pe_image_t *out);

/*
 * Parse the same headers out of a buffer that is already in THIS driver's
 * memory -- a file image, before a single byte has been written to the target.
 *
 * Manual mapping needs both: the layout decision is made from the file, and the
 * result is then verified against the target. Two parsers would be two chances
 * to disagree about where NumberOfRvaAndSizes lives, and the disagreement would
 * be invisible because a wrong offset yields a plausible number. So there is
 * one extractor and these are its two readers.
 *
 * YGHV_PE_E_READ here means "the buffer is shorter than the headers claim",
 * which is a request for a bigger read, not a corrupt image.
 */
int yghv_pe_parse_buffer(const void *buf, uint32_t size, yghv_pe_image_t *out);

/*
 * Apply base relocations to an image mapped at 'base' (the address it actually
 * occupies), using 'preferred_base' as the value the linker assumed.
 * A 64-bit image that already sits at its preferred base is a no-op, and that
 * is reported as such rather than "0 relocations applied, something is wrong".
 */
int yghv_pe_apply_relocs(PEPROCESS proc, uint64_t base, uint64_t preferred_base,
                         const yghv_pe_image_t *img, yghv_pe_stats_t *stats);

/*
 * Fill the import address table.
 *
 * 'load_module' is called for a DLL that is not in the target's module list and
 * must return its base, or 0 when it cannot be loaded. It lives outside this
 * file because loading means creating a thread in the target, which is the
 * injection layer's business.
 *
 * 'resolve' is called for (module_base, function_name) and returns the VA, or 0.
 * Separated for the same reason plus one more: an ordinal import has no name,
 * so the resolution policy for it is visible at the call site instead of buried
 * in a loop here.
 */
typedef uint64_t (*yghv_pe_load_module_fn)(void *ctx, const char *module_name);
typedef uint64_t (*yghv_pe_resolve_fn)(void *ctx, uint64_t module_base,
                                       const char *function_name,
                                       uint16_t ordinal, uint8_t by_ordinal);

int yghv_pe_fill_imports(PEPROCESS proc, uint64_t base, const yghv_pe_image_t *img,
                         yghv_pe_load_module_fn load_module,
                         yghv_pe_resolve_fn resolve,
                         void *ctx, yghv_pe_stats_t *stats);

/*
 * Read the image's TLS callback array into 'out' (VAs, already rebased).
 * Returns the number written; 'truncated' is set when the array held more
 * entries than 'max'. A module with no TLS directory returns 0 and is not an
 * error -- most DLLs have none.
 */
uint32_t yghv_pe_tls_callbacks(PEPROCESS proc, uint64_t base,
                               const yghv_pe_image_t *img,
                               uint64_t *out, uint32_t max, uint8_t *truncated,
                               int *err);

/*
 * Find a module by base name (case-insensitive, ".dll" optional) in the
 * TARGET's module list, walking its PEB. Returns 0 and sets *err on failure.
 */
uint64_t yghv_pe_find_module(PEPROCESS proc, const char *name, int *err);

/*
 * 9.779: does this VA fall inside ANY loaded module of this process?
 *
 *  1  yes; out_base and out_size are filled with the module range and
 *     out_name (optional) receives its base name as ASCII
 *  0  the walk finished and no module covers the VA -- a private VA
 * -1  the walk did NOT finish; the caller must not read this as "private"
 *
 * Range test over [DllBase, DllBase+SizeOfImage), i.e. "image-backed". It does
 * NOT answer "is the frame mapped by more than one address space" -- shared
 * data sections stay outside what this can see (9.778).
 *
 * Uses only ABI-fixed PEB/LDR offsets, so it adds no build-dependent offset.
 */
int yghv_pe_module_containing(PEPROCESS proc, uint64_t va,
                              uint64_t *out_base, uint64_t *out_size,
                              char *out_name, uint32_t name_cap);

/* Resolve one export of an already-loaded module. 0 + *err on failure. */
uint64_t yghv_pe_resolve_export(PEPROCESS proc, uint64_t module_base,
                                const char *name, int *err);

/* Resolve by ordinal, for the import descriptors that carry one. */
uint64_t yghv_pe_resolve_export_ordinal(PEPROCESS proc, uint64_t module_base,
                                        uint16_t ordinal, int *err);

#endif /* YGHV_PE_H */
