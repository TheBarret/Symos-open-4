#ifndef CORE_HEAP_H
#define CORE_HEAP_H

#include <stddef.h>
#include <core/ext.h>
#include <core/cmd.h>

/* codebase: 0.4.0 */

/* Kernel heap: chunked free list, block headers, immediate coalescing.
 * Chunks from pmm_alloc_contig, reached via HHDM, never returned to PMM.
 * First-fit, 16-byte aligned, no locking (single-threaded boot only).
 * -DSYM_MEMDEBUG adds magic, poison, owner tagging, heapcheck.

 revisions:
 - struct block_header uses __attribute__((aligned(HEAP_ALIGN))); block_header_padded is gone.
   HDR_SIZE is now align_up(sizeof(header), 16) — 16 in fast build, 32 in debug.
 - New CHUNK_HDR_SIZE, used everywhere sizeof(struct chunk) was used in layout math. Fixes the 8-aligned first-block bug.
 - chunk_create rejects payload_bytes > SIZE_MAX - HDR_SIZE - CHUNK_HDR_SIZE.
   kmalloc guards the same expression before calling it.
 - kfree uses c->size for the bound check instead of walking to the sentinel. One walk instead of two.
 - kmalloc's scan has a seen cycle guard (debug builds only).
 - krealloc overflow check simplified; the ? SIZE_MAX trick is gone.
 - heap_get_stats uses a local ps to avoid recomputing BLOCK_PAYLOAD_SIZE(b) three times.
 - refactor heap.c and update codebase version to 0.2.0
 - updated codebase version and refactored memory allocation functions to improve clarity and maintainability.
 * */


void heap_init(void);                        /* panics if PMM has no frames; double-call is warn-no-op */
void *kmalloc(size_t size);                  /* 16-aligned, NULL on fail, undefined contents */
void *kzalloc(size_t size);                  /* zeroed, NULL on fail */
void kfree(void *ptr);                       /* NULL is no-op; double-free is detected and panics in all builds (b->free check); header corruption only under -DSYM_MEMDEBUG */
void *krealloc(void *ptr, size_t new_size);  /* NULL->kmalloc, 0->kfree+NULL, on failure the original block remains allocated and unmodified; a shrink that fits returns the same pointer and does not shrink the block */

struct heap_stats {
    size_t chunks;
    size_t blocks;
    size_t blocks_free;
    size_t bytes_used;
    size_t bytes_free;
    size_t largest_free;
};
struct heap_stats heap_get_stats(void);

void heapcheck(void);                        /* no-op in fast build */

/* Read-only API */
/* heap walk for diagnostics (visualizers, heapcheck, stats).
 * The visitor is called once per block, in address order within each chunk,
 * chunks in creation order (newest first, matching chunks_head).
 *
 * Return values:
 *   0  continue
 *   1  stop this chunk (skip to next chunk)
 *   2  stop the whole walk
 *
 * The visitor must not call kmalloc/kfree/krealloc; the heap is mid-walk.
 * On a cycle, the walk stops the chunk and calls the visitor once with
 * block=NULL to signal "corruption here" (the visitor should render a '?').
 */
struct heap_block_view {
    size_t        chunk_index;
    uint64_t      chunk_phys;
    size_t        chunk_size;
    size_t        block_offset;   /* bytes from chunk base, header included */
    size_t        block_size;     /* whole block, header included */
    bool          free;
    bool          sentinel;       /* true => this is the trailing sentinel */
    const char   *owner;          /* SYM_MEMDEBUG only; NULL otherwise */
};

typedef int (*heap_block_visitor)(const struct heap_block_view *v, void *ctx);

/* Returns number of chunks visited, or 0 if the heap is empty. */
size_t heap_walk(heap_block_visitor fn, void *ctx);

/* command front-end */
int cmd_heap_hc_fn(const struct cmd_args *a);

#endif
