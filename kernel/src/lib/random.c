#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <lib/mem.h>
#include <lib/seed.h>
#include <lib/random.h>
#include <core/version.h>
#include <core/klog.h>
#include <core/services/logger.h>

/* random.c, 16/32-bit xorshift PRNGs, deterministic, non-cryptographic.*/

/* codebase: 0.4.0 */



/* 16-bit tier */
#define RANDOM_FALLBACK_16 0xCAFEu

static uint16_t g_state16;
static uint8_t  g_ring16[RANDOM_RING_SIZE];
static uint32_t g_head16;
static uint64_t g_count16;

void rnd16_init(uint16_t seed) {
    if (seed == 0) {
        klog_error("random.h: rnd16 seed cannot be zero, using fallback...\n");
        seed = RANDOM_FALLBACK_16;
    }
    g_state16 = seed;
    memset(g_ring16, 0, sizeof g_ring16);
    g_head16  = 0;
    g_count16 = 0;
    log_write("random.h: seed16=0x%04x\n", (unsigned)seed);
}

void rnd16_reset(void) {
    uint64_t s = seed_pop(SEED_TAG_RND16);
    s ^= s >> 32;
    s ^= s >> 16;
    uint16_t seed = (uint16_t)s;
    if (seed == 0) seed = RANDOM_FALLBACK_16;
    rnd16_init(seed);
}

uint16_t rnd16_next(void) {
    uint16_t x = g_state16;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    g_state16 = x;

    g_ring16[g_head16] = (uint8_t)(x & 0xFFu);
    if (++g_head16 == RANDOM_RING_SIZE) g_head16 = 0;
    g_count16++;
    return x;
}

uint8_t rnd16_ring_byte(uint32_t off) {
    if (off >= RANDOM_RING_SIZE) return 0;
    return g_ring16[off];
}
uint64_t rnd16_count(void) { return g_count16; }

/* 32-bit tier */

#define RANDOM_FALLBACK_32 0xCAFEBEEFu

static uint32_t g_state32;
static uint8_t  g_ring32[RANDOM_RING_SIZE];
static uint32_t g_head32;
static uint64_t g_count32;

void rnd32_init(uint32_t seed) {
    if (seed == 0) {
        klog_error("random.h: rnd32 seed cannot be zero, using fallback...\n");
        seed = RANDOM_FALLBACK_32;
    }
    g_state32 = seed;
    memset(g_ring32, 0, sizeof g_ring32);
    g_head32  = 0;
    g_count32 = 0;
    log_write("random.h: seed32=0x%08x\n", (unsigned)seed);
}

void rnd32_reset(void) {
    uint64_t s = seed_pop(SEED_TAG_RND32);
    /* Fold 64 -> 32. XOR of the two halves keeps both halves of the
     * derivation in play; truncation would drop the high 32 bits. */
    uint32_t seed = (uint32_t)(s ^ (s >> 32));
    if (seed == 0) seed = RANDOM_FALLBACK_32;
    rnd32_init(seed);
}

uint32_t rnd32_next(void) {
    uint32_t x = g_state32;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_state32 = x;

    g_ring32[g_head32] = (uint8_t)(x & 0xFFu);
    if (++g_head32 == RANDOM_RING_SIZE) g_head32 = 0;
    g_count32++;
    return x;
}

uint8_t  rnd32_ring_byte(uint32_t off) {
    if (off >= RANDOM_RING_SIZE) return 0;
    return g_ring32[off];
}
uint64_t rnd32_count(void) { return g_count32; }

void rnd64_fill(void *out, size_t n) {
    uint8_t *p = (uint8_t *)out;
    while (n >= 4) {
        uint32_t w = rnd32_next();
        p[0] = (uint8_t)(w      );
        p[1] = (uint8_t)(w >>  8);
        p[2] = (uint8_t)(w >> 16);
        p[3] = (uint8_t)(w >> 24);
        p += 4; n -= 4;
    }
    if (n) {
        uint32_t w = rnd32_next();
        for (size_t i = 0; i < n; i++)
            p[i] = (uint8_t)(w >> (8 * i));
    }
}
