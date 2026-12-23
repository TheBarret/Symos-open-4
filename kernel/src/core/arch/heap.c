#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/arch/pmm.h>
#include <core/arch/heap.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/ext.h>
#include <core/cmd.h>
#include <core/klog.h>
#include <core/panic.h>

/* codebase: 0.4.0 */

/* Reentrancy tripwire: single-threaded kernel, so this only fires if an ISR
 * or a callee (klog, panic path) allocates while the heap is mid-operation.
 * Set and cleared only in the kmalloc()/kfree() wrappers: one exit each.
 */
static bool g_busy;

#ifdef SYM_MEMDEBUG
    #define BLOCK_MAGIC     0xC0FFEE5Aull
    #define POISON_FREE     0xDD
    #define POISON_ALLOC    0xAA
#else
    #define BLOCK_MAGIC     0ull
#endif

struct block_header {
    size_t size;                /* whole block, header included; 0 = chunk sentinel */
    bool   free;
    uint32_t magic;
#ifdef SYM_MEMDEBUG
    const char *owner;
#endif
} __attribute__((aligned(HEAP_ALIGN)));

struct chunk {
    struct chunk *next;
    uint64_t base_phys;
    size_t   size;
};

/* Both headers are rounded to HEAP_ALIGN so payload and sentinel stay aligned. */
#define HDR_SIZE        ((sizeof(struct block_header) + HEAP_ALIGN - 1) & ~(size_t)(HEAP_ALIGN - 1))
#define CHUNK_HDR_SIZE  ((sizeof(struct chunk) + HEAP_ALIGN - 1) & ~(size_t)(HEAP_ALIGN - 1))
#define BLOCK_PAYLOAD(b)       ((uint8_t *)(b) + HDR_SIZE)
#define BLOCK_PAYLOAD_SIZE(b)  ((b)->size - HDR_SIZE)

/* upper bound on blocks in a chunk, used as a cycle guard */
#define CHUNK_BLOCK_LIMIT(c)   ((c)->size / (HDR_SIZE + HEAP_MIN_BLOCK_SIZE))

static struct chunk *chunks_head;

static void header_check(struct block_header *b, const char *where) {
#ifdef SYM_MEMDEBUG
    if (b->magic != (uint32_t)BLOCK_MAGIC) {
        klog_warning("bad magic 0x%x at %p (%s)\n", b->magic, (void *)b, where);
        PANIC("heap: header corruption");
    }
#else
    (void)b; (void)where;
#endif
}

/* block_bytes: size of the first block the caller needs (header included).
 * The chunk also reserves its own header and the trailing sentinel header.
 */
static struct chunk *chunk_create(size_t block_bytes) {
    if (block_bytes > SIZE_MAX - HDR_SIZE - CHUNK_HDR_SIZE - HEAP_ALIGN - PMM_PAGE_SIZE)
        return NULL;

    size_t need  = block_bytes + HDR_SIZE + CHUNK_HDR_SIZE;   /* block + sentinel + chunk header */
    size_t total = HEAP_CHUNK_SIZE;
    if (need > total)
        total = need + HEAP_ALIGN;

    size_t frames = (total + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    uint64_t phys = pmm_alloc_contig(frames);
    if (phys == 0)
        return NULL;

    uint8_t *base = (uint8_t *)pmm_phys_to_virt(phys);

    struct chunk *c = (struct chunk *)base;
    c->base_phys = phys;
    c->size = frames * PMM_PAGE_SIZE;
    c->next = NULL;

    struct block_header *first = (struct block_header *)(base + CHUNK_HDR_SIZE);
    /* reserve HDR_SIZE for the sentinel so first + first_size + HDR_SIZE == chunk end */
    size_t first_size = (c->size - CHUNK_HDR_SIZE - HDR_SIZE) & ~(size_t)(HEAP_ALIGN - 1);

    first->size = first_size;
    first->free = true;
#ifdef SYM_MEMDEBUG
    first->magic = (uint32_t)BLOCK_MAGIC;
    first->owner = NULL;
#endif

    struct block_header *sent = (struct block_header *)((uint8_t *)first + first_size);
    sent->size = 0;
    sent->free = false;
#ifdef SYM_MEMDEBUG
    sent->magic = (uint32_t)BLOCK_MAGIC;
    sent->owner = NULL;
#endif

    c->next = chunks_head;
    chunks_head = c;

    return c;
}

static void block_split(struct block_header *b, size_t wanted) {
    size_t min_total = wanted + HDR_SIZE;
    if (b->size < min_total + HDR_SIZE + HEAP_MIN_BLOCK_SIZE)
        return;

    size_t new_size = b->size - min_total;
    struct block_header *rest = (struct block_header *)((uint8_t *)b + min_total);
    rest->size = new_size;
    rest->free = true;
#ifdef SYM_MEMDEBUG
    rest->magic = (uint32_t)BLOCK_MAGIC;
    rest->owner = NULL;
#endif
    b->size = min_total;
}

static struct block_header *block_coalesce_next(struct block_header *b) {
    struct block_header *next = (struct block_header *)((uint8_t *)b + b->size);
    if (next->size == 0 || !next->free)
        return b;
    b->size += next->size;
    return b;
}

/* claim a free block: split, mark used, tag and poison in debug builds */
static void *block_claim(struct block_header *b, size_t payload) {
    block_split(b, payload);
    b->free = false;
#ifdef SYM_MEMDEBUG
    b->owner = ext_current();
    memset(BLOCK_PAYLOAD(b), POISON_ALLOC, BLOCK_PAYLOAD_SIZE(b));
#endif
    return BLOCK_PAYLOAD(b);
}

/* kmalloc body: may return from anywhere, g_busy is handled by the wrapper */
static void *kmalloc_locked(size_t size) {
    if (size == 0)
        size = 1;
    if (size > SIZE_MAX - (HEAP_ALIGN - 1))
        return NULL;

    size_t payload = (size + HEAP_ALIGN - 1) & ~(size_t)(HEAP_ALIGN - 1);
    if (payload > SIZE_MAX - HDR_SIZE - CHUNK_HDR_SIZE)
        return NULL;
    size_t total = payload + HDR_SIZE;

    for (struct chunk *c = chunks_head; c; c = c->next) {
        struct block_header *b = (struct block_header *)((uint8_t *)c + CHUNK_HDR_SIZE);
#ifdef SYM_MEMDEBUG
        size_t seen = 0;
#endif
        while (b->size != 0) {
            header_check(b, "kmalloc scan");
            if (b->free && b->size >= total)
                return block_claim(b, payload);
            b = (struct block_header *)((uint8_t *)b + b->size);
#ifdef SYM_MEMDEBUG
            if (++seen > CHUNK_BLOCK_LIMIT(c))
                PANIC("heap: kmalloc scan cycle");
#endif
        }
    }

    struct chunk *c = chunk_create(total);
    if (c == NULL)
        return NULL;

    struct block_header *b = (struct block_header *)((uint8_t *)c + CHUNK_HDR_SIZE);
    if (b->size < total)
        PANIC("heap: new chunk too small");
    return block_claim(b, payload);
}

void *kmalloc(size_t size) {
    if (g_busy) PANIC("heap: kmalloc() reentered");
    g_busy = true;
    void *p = kmalloc_locked(size);
    g_busy = false;
    return p;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (p)
        memset(p, 0, size);
    return p;
}

/* kfree body: panics on misuse, otherwise falls off the end */
static void kfree_locked(void *ptr) {
    struct block_header *b = (struct block_header *)((uint8_t *)ptr - HDR_SIZE);

    /* Locate: find the owning chunk and the block's predecessor,
     * and confirm b is a real block boundary. No writes yet. */
    struct block_header *prev = NULL;
    bool found = false;

    for (struct chunk *c = chunks_head; c && !found; c = c->next) {
        uint8_t *start = (uint8_t *)c + CHUNK_HDR_SIZE;
        uint8_t *limit = (uint8_t *)c + c->size - HDR_SIZE;   /* sentinel */
        if ((uint8_t *)b < start || (uint8_t *)b >= limit)
            continue;

        struct block_header *w = (struct block_header *)start;
        prev = NULL;
        while ((uint8_t *)w < (uint8_t *)b) {
            if (w->size == 0)
                PANIC("heap: kfree walk hit sentinel");
            prev = w;
            w = (struct block_header *)((uint8_t *)w + w->size);
        }
        if (w != b)
            PANIC("heap: kfree of a pointer that is not a block");
        found = true;
    }
    if (!found)
        PANIC("heap: kfree of a pointer not in any chunk");

    /* validate the header. */
    header_check(b, "kfree");
    if (b->free) {
        klog_error("heap: double free of %p\n", ptr);
        PANIC("heap: double free");
    }

    /* mutate. */
#ifdef SYM_MEMDEBUG
    memset(ptr, POISON_FREE, BLOCK_PAYLOAD_SIZE(b));
    b->owner = NULL;
#endif
    b->free = true;
    block_coalesce_next(b);
    if (prev && prev->free)
        block_coalesce_next(prev);
}

void kfree(void *ptr) {
    if (ptr == NULL)
        return;
    if (g_busy) PANIC("heap: kfree() reentered");
    g_busy = true;
    kfree_locked(ptr);
    g_busy = false;
}

void *krealloc(void *ptr, size_t new_size) {
    if (ptr == NULL)
        return kmalloc(new_size);
    if (new_size == 0) {
        kfree(ptr);
        return NULL;
    }

    struct block_header *b = (struct block_header *)((uint8_t *)ptr - HDR_SIZE);
    header_check(b, "krealloc");

    size_t old_payload = BLOCK_PAYLOAD_SIZE(b);

    if (new_size > SIZE_MAX - (HEAP_ALIGN - 1))
        return NULL;
    size_t new_payload = (new_size + HEAP_ALIGN - 1) & ~(size_t)(HEAP_ALIGN - 1);

    /* Shrink that fits: return same pointer; do not shrink the block. */
    if (new_payload <= old_payload)
        return ptr;

    void *fresh = kmalloc(new_size);
    if (fresh == NULL)
        return NULL;
    memcpy(fresh, ptr, old_payload);
    kfree(ptr);
    return fresh;
}

/* testers */

void heapcheck(void) {
#ifdef SYM_MEMDEBUG
    klog("Running heap check...\n");
    for (struct chunk *c = chunks_head; c; c = c->next) {
        uint8_t *chunk_start = (uint8_t *)c;
        uint8_t *chunk_limit = chunk_start + c->size;
        struct block_header *b = (struct block_header *)(chunk_start + CHUNK_HDR_SIZE);
        size_t seen = 0;

        while (b->size != 0) {
            if ((uint8_t *)b < chunk_start || (uint8_t *)b >= chunk_limit)
                PANIC("heapcheck: block outside chunk");
            header_check(b, "heapcheck");
            if ((b->size & (HEAP_ALIGN - 1)) != 0)
                PANIC("heapcheck: block size misaligned");
            if (b->size < HDR_SIZE + HEAP_MIN_BLOCK_SIZE)
                PANIC("heapcheck: block below minimum");
            b = (struct block_header *)((uint8_t *)b + b->size);
            if (++seen > CHUNK_BLOCK_LIMIT(c))
                PANIC("heapcheck: block chain cycle");
        }
        header_check(b, "heapcheck sentinel");
    }
    klog("success\n");
#endif
}

int cmd_heap_hc_fn(const struct cmd_args *a) {
    (void)a;
    heapcheck();
    return CMD_OK;
}

/* Read-only API */
static int stats_visitor(const struct heap_block_view *v, void *ctx) {
    struct heap_stats *s = ctx;
    if (v->sentinel || v->block_size == 0) return 0;

    s->blocks++;
    size_t ps = v->block_size - HDR_SIZE;
    if (v->free) {
        s->blocks_free++;
        s->bytes_free += ps;
        if (ps > s->largest_free) s->largest_free = ps;
    } else {
        s->bytes_used += ps;
    }
    return 0;
}

struct heap_stats heap_get_stats(void) {
    struct heap_stats s = {0};
    s.chunks = heap_walk(stats_visitor, &s);
    return s;
}

size_t heap_walk(heap_block_visitor fn, void *ctx) {
    size_t chunk_index = 0;
    for (struct chunk *c = chunks_head; c; c = c->next, chunk_index++) {
        struct block_header *b = (struct block_header *)((uint8_t *)c + CHUNK_HDR_SIZE);
        size_t seen = 0;
        bool cycle = false;

        while (b->size != 0) {
            struct heap_block_view v = {
                .chunk_index  = chunk_index,
                .chunk_phys   = c->base_phys,
                .chunk_size   = c->size,
                .block_offset = (size_t)((uint8_t *)b - (uint8_t *)c),
                .block_size   = b->size,
                .free         = b->free,
                .sentinel     = false,
#ifdef SYM_MEMDEBUG
                .owner        = b->owner,
#else
                .owner        = NULL,
#endif
            };
            int r = fn(&v, ctx);
            if (r == 2) return chunk_index + 1;
            if (r == 1) { cycle = true; break; }   /* visitor asked to skip rest of chunk */

            b = (struct block_header *)((uint8_t *)b + b->size);
            if (++seen > CHUNK_BLOCK_LIMIT(c)) { cycle = true; break; }
        }

        /* Emit the sentinel (or a corruption marker) as a final view. */
        struct heap_block_view end = {
            .chunk_index  = chunk_index,
            .chunk_phys   = c->base_phys,
            .chunk_size   = c->size,
            .block_offset = (size_t)((uint8_t *)b - (uint8_t *)c),
            .block_size   = 0,
            .free         = false,
            .sentinel     = !cycle,
            .owner        = NULL,
        };
        fn(&end, ctx);
    }
    return chunk_index;
}

/* init */

void heap_init(void) {
    if (chunks_head != NULL) {
        klog_warning("heap_init called twice\n");
        return;
    }
    if (chunk_create(0) == NULL)
        PANIC("heap: cannot allocate initial chunk");

    struct heap_stats s = heap_get_stats();
    klog("• HEAP     [OK] heap chunk=%u KiB, chunks=%zu, free=%u KiB\n",
            (unsigned)(HEAP_CHUNK_SIZE / 1024),
            s.chunks, (unsigned)(s.bytes_free / 1024));
}
