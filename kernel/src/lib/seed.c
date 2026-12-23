#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include <lib/seed.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/klog.h>
#include <core/config.h>
#include <core/dev/timer.h>
#include <core/arch/cpu.h>
#include <core/services/logger.h>

/* codebase: 0.4.0 */


/* pool */

static uint64_t g_pool[SEED_RING_SIZE];
static uint32_t g_tail;              /* next word to pop, 0..SEED_RING_SIZE-1 */
static uint32_t g_have;              /* how many words are ready */
static bool     g_seed_is_ready;
static const char *g_source = "fallback";

/* internal mix */

static inline uint64_t mix64(uint64_t x) {
    x ^= x >> 30; x *= SEED_MIX64_HIGH;
    x ^= x >> 27; x *= SEED_MIX64_LOW;
    x ^= x >> 31;
    return x;
}

static inline uint64_t derive(uint64_t raw, uint64_t tag) {
    return mix64(raw ^ (tag * SEED_DERIVATIVE));
}

/* hardware / timer acquisition */

uint64_t seed_next(void) {
    uint64_t hw = 0;
    if (cpu_rdseed64(&hw)) { g_source = "rdseed"; return hw; }
    if (cpu_rdrand64(&hw)) { g_source = "rdrand"; return hw; }

    /* TSC jitter: two reads with work between them. The delta is the point. */
    uint64_t t1 = rdtsc();
    uint64_t acc = t1;
    acc ^= rdtsc() - t1;
    acc ^= timer_ticks();
    acc ^= (uint64_t)timer_hz() << 32;
    acc  = mix64(acc);

    if (acc != 0) { g_source = "tsc"; return acc; }
    g_source = "fallback";
    return (uint64_t)SEED_FALLBACK;
}

/* pool ops */

static void pool_push(uint64_t v) {
    /* Fill from the tail forward; once full, seed_next on pop refills. */
    uint32_t idx = (g_tail + g_have) % SEED_RING_SIZE;
    g_pool[idx] = v;
    if (g_have < SEED_RING_SIZE) g_have++;
}

static void pool_stir(void) {
    /* mix every word, rotate positions by one, mix again.
     * Position rotation preserves distinguishability (unlike a sort,
     * which collapses duplicates); the splitmix passes re-inject the
     * rotation into the word values. */
    for (uint32_t i = 0; i < SEED_RING_SIZE; i++)
        g_pool[i] = mix64(g_pool[i]);

    uint64_t last = g_pool[SEED_RING_SIZE - 1];
    for (uint32_t i = SEED_RING_SIZE - 1; i > 0; i--)
        g_pool[i] = g_pool[i - 1];
    g_pool[0] = last;

    for (uint32_t i = 0; i < SEED_RING_SIZE; i++)
        g_pool[i] = mix64(g_pool[i]);
}

/* public API */

bool seed_init(void) {
    if (g_seed_is_ready) return false;

    memset(g_pool, 0, sizeof g_pool);
    g_tail = 0;
    g_have = 0;

    /* Fill the pool with one seed_next per slot. Under -cpu max (RDRAND)
     * this is ~8 RDRAND ops; under qemu64 (TSC) it's 8 TSC reads with
     * interleaved work, which is exactly the jitter we want. */
    for (uint32_t i = 0; i < SEED_RING_SIZE; i++)
        pool_push(seed_next());

    /* First stir: separate the words and drop any structure from the
     * source (especially the TSC path, where consecutive reads drift). */
    pool_stir();

    g_seed_is_ready = true;
    log_write("seed.h: source=%s, pool=%u\n", g_source, (unsigned)g_have);
    return g_seed_is_ready;
}

void seed_refresh(enum seed_cmode kind) {
    if (kind == SEED_Q_STIR) {
        log_write("seed.h: stirring seed pool\n");
        pool_stir();
        return;
    }
    /* HW: replace the pool contents with fresh acquisitions. */
    for (uint32_t i = 0; i < SEED_RING_SIZE; i++)
        g_pool[i] = seed_next();
    g_tail = 0;
    g_have = SEED_RING_SIZE;
    pool_stir();
    log_write("seed.h: generating new pool\n");
}

void seed_stir(void) { seed_refresh(SEED_Q_STIR); }

uint64_t seed_pop(enum seed_tag tag) {
    if (!g_seed_is_ready) seed_init();

    if (g_have == 0) {
        /* Pool dry — refill on demand. Still init-time in practice. */
        for (uint32_t i = 0; i < SEED_RING_SIZE; i++)
            pool_push(seed_next());
        pool_stir();
    }

    uint64_t raw = g_pool[g_tail];
    g_tail = (g_tail + 1u) % SEED_RING_SIZE;
    g_have--;

    return derive(raw, (uint64_t)tag);
}

const char *seed_source_name(void) { return g_source; }

size_t seed_pool_available(void) { return g_have; }
size_t seed_pool_capacity(void)  { return SEED_RING_SIZE; }
