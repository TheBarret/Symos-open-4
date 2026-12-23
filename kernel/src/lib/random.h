#ifndef LIB_RANDOM_H
#define LIB_RANDOM_H

#include <stddef.h>
#include <stdint.h>

/* random.h, closed state-machine PRNGs, one per width */

/* codebase: 0.4.0 */


#define RANDOM_RING_SIZE 32

void     rnd16_init(uint16_t seed);
void     rnd16_reset(void);
uint16_t rnd16_next(void);
uint8_t  rnd16_ring_byte(uint32_t off);
uint64_t rnd16_count(void);

void     rnd32_init(uint32_t seed);
void     rnd32_reset(void);
uint32_t rnd32_next(void);
uint8_t  rnd32_ring_byte(uint32_t off);
uint64_t rnd32_count(void);

void     rnd64_fill(void *out, size_t n);

#endif /* LIB_RANDOM_H */
