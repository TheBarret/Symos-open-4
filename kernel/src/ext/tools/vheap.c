#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <lib/string.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/arch/heap.h>
#include <core/kprintf.h>
#include <core/cmd.h>
#include <core/ext.h>

/* codebase: 0.4.0 */

#define VHEAP_MAX_CHUNKS 32
#define VHEAP_BAR_W      24
#define VHEAP_MAX_CELLS  256

struct chunk_view_state {
    bool     seen;
    bool     corrupt;
    uint64_t phys;
    size_t   size;
    size_t   used;
    size_t   free;
    size_t   blocks;
    size_t   free_blocks;
    char     cells[VHEAP_MAX_CELLS];
    size_t   cell_count;
};

struct walk_ctx {
    struct chunk_view_state *chunks;
    size_t                   max_chunks;
    size_t                   max_index_seen;
};

static char pick_bar_glyph(const struct chunk_view_state *c, size_t col, size_t cols) {
    if (c->corrupt) return '!';
    if (c->size == 0 || cols == 0) return '?';

    /* Map column center to byte offset inside the chunk */
    size_t offset = ((col * 2 + 1) * c->size) / (cols * 2);
    if (offset >= c->size) offset = c->size - 1;

    if (c->cell_count > 0) {
        size_t idx = (offset * c->cell_count) / c->size;
        if (idx >= c->cell_count) idx = c->cell_count - 1;
        return c->cells[idx];
    }

    return (offset < c->used) ? '#' : '.';
}

static void format_kib(char *buf, size_t cap, size_t bytes) {
    if (bytes >= 1024 * 1024) {
        ksnprintf(buf, cap, "%zu.%zu MiB",
                  bytes / (1024 * 1024),
                  ((bytes % (1024 * 1024)) * 10) / (1024 * 1024));
    } else {
        ksnprintf(buf, cap, "%zu KiB", bytes / 1024);
    }
}

static int vheap_visitor(const struct heap_block_view *v, void *ctx) {
    struct walk_ctx *w = ctx;
    if (!v || !w || !w->chunks) return 2;

    if (v->chunk_index >= w->max_chunks) {
        return 0;
    }

    struct chunk_view_state *c = &w->chunks[v->chunk_index];
    c->seen = true;
    if (v->chunk_index >= w->max_index_seen) {
        w->max_index_seen = v->chunk_index + 1;
    }

    if (v->chunk_phys != 0) c->phys = v->chunk_phys;
    if (v->chunk_size != 0) c->size = v->chunk_size;

    /* heap_walk signals a cycle by stopping the chunk with block_size == 0 / NULL-like view */
    if (v->block_size == 0 && !v->sentinel) {
        c->corrupt = true;
        return 1;
    }

    if (v->sentinel) {
        return 0;
    }

    c->blocks++;
    if (v->free) {
        c->free += v->block_size;
        c->free_blocks++;
    } else {
        c->used += v->block_size;
    }

    if (c->cell_count < VHEAP_MAX_CELLS) {
        c->cells[c->cell_count++] = v->free ? '-' : '+';
    }

    return 0;
}

static void draw_chunk_row(const struct chunk_view_state *c, size_t idx, size_t cols) {
    (void)idx;
    char size_str[24];
    char used_str[24];
    format_kib(size_str, sizeof(size_str), c->size);
    format_kib(used_str, sizeof(used_str), c->used);

    size_t pct = 0;
    if (c->size > 0) {
        pct = (c->used * 100) / c->size;
        if (pct > 100) pct = 100;
    }

    kprintf("  └─[0x%012llx] %8s %3zu%% [",
            (unsigned long long)c->phys,
            size_str,
            pct);

    for (size_t col = 0; col < cols; col++) {
        kprintf("%c", pick_bar_glyph(c, col, cols));
    }

    kprintf("] %s used (%zu/%zu free)\n",
            used_str,c->free_blocks,c->blocks);
}

int cmd_heapmap_fn(const struct cmd_args *a) {
    (void)a;

    struct chunk_view_state chunks[VHEAP_MAX_CHUNKS];
    memset(chunks, 0, sizeof(chunks));

    struct walk_ctx w = {
        .chunks = chunks,
        .max_chunks = VHEAP_MAX_CHUNKS,
        .max_index_seen = 0,
    };

    size_t visited_chunks = heap_walk(vheap_visitor, &w);
    struct heap_stats st = heap_get_stats();

    char total_used[24];
    char total_free[24];
    char largest_free[24];
    format_kib(total_used, sizeof(total_used), st.bytes_used);
    format_kib(total_free, sizeof(total_free), st.bytes_free);
    format_kib(largest_free, sizeof(largest_free), st.largest_free);

    kprintf("Extended Memory Status\n");
    kprintf("  ┐ Chunks: %zu/%zu, Used: %s, Free: %s, Largest: %s\n",
            st.chunks, visited_chunks, total_used, total_free, largest_free);
    kprintf("  └────────────────────────────────────────────────────────────────────────────────────┐\n");


    //kprintf("  Legend: '#' = allocated block   '.' = free block   '!' = walk/cycle fault\n\n");

    if (w.max_index_seen == 0) {
        kprintf("  (heap has no active chunks)\n\n");
        return CMD_OK;
    }

    for (size_t i = 0; i < w.max_index_seen; i++) {
        if (chunks[i].seen) {
            draw_chunk_row(&chunks[i], i, VHEAP_BAR_W);
        }
    }

    kprintf("\n");
    return CMD_OK;
}
