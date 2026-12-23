#ifndef LIB_SEED_H
#define LIB_SEED_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* seed.h, entropy acquisition and pool.
 *
 *   seed_init()         boot-time. Probe CPU, fills pool or uses fallback (RND_SEED_FB64) if needed.
 *   seed_next()         Cycle fresh 64-bit draw from the cpu platform, conservative use only.
 *                       called by seed_init(), seed_refresh(HW), and by seed_pop() only if the pool is dry.
 *                       Never from a per-draw path.
 *   seed_refresh(kind)  Cycle new entropy
 *   seed_stir()         shorthand for seed_refresh(SEED_REFRESH_STIR).
 *   seed_pop(tag)       hand out a per-tag derivation of the next pool word, init-time only.
 *                       Tagged derivations keep consumers independent even when they share a pool word.
 */
/* codebase: 0.4.0 */

enum seed_cmode {
    SEED_Q_HW,     /* pull new entropy from cpu.h and timer.h */
    SEED_Q_STIR,   /* internal permutation, pseudo entropy */
};

//uint64_t new_seed = seed_pop(SEED_TAG_*);
enum seed_tag {
    SEED_TAG_RND8       = 0x08,
    SEED_TAG_RND16      = 0x16,
    SEED_TAG_RND32      = 0x32,
    SEED_TAG_RND64      = 0x64,
    SEED_TAG_ASLR       = 0xA5,
    SEED_TAG_HASHSALT   = 0xC3,
    SEED_TAG_GENERIC    = 0xF0,
};

/* Idempotent. Safe to call more than once (subsequent calls are no-ops). */
bool        seed_init(void);

/* One fresh 64-bit draw from the platform (RDRAND/RDSEED, then TSC+timer,
 * then RND_FALLBACK_MASTER). EXPENSIVE, do not call from a per-draw path. */
uint64_t    seed_next(void);

/* HW: refill the pool with fresh entropy. STIR: permute the pool only.
 * Both are safe to call at runtime; HW is slow, STIR is ~40 instructions. */
void        seed_refresh(enum seed_cmode kind);

/* Shorthand for seed_refresh(SEED_REFRESH_STIR). */
void        seed_stir(void);

/* Pop a per-tag derivation of the next pool word. Init-time only.
 * Refills from seed_next() if the pool is dry. */
uint64_t    seed_pop(enum seed_tag tag);

/* Where the last seed_next() got its value. For logs / introspection. */
const char *seed_source_name(void);   /* "rdseed"|"rdrand"|"tsc"|"fallback" */

/* Pool introspection (metrics.c / tests). */
size_t      seed_pool_available(void); /* words ready to pop */
size_t      seed_pool_capacity(void);  /* SEED_RING_SIZE */

#endif /* LIB_SEED_H */
