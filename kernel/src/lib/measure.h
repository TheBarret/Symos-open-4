#ifndef LIB_MEASURE_H
#define LIB_MEASURE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* codebase: 0.4.0 */


/* Unit Formatter
 *
 * One formatting engine, several unit families:
 *   ticks  - base-1000 suffixes k M G T P E, unit "tick(s)"
 *   bytes  - base-1000 (kB) or base-1024 (KiB) suffixes, unit "B"
 *   Hz     - base-1000 suffixes, unit "Hz"
 *   ns     - ns / us / ms / s, exact integer where possible
 *
 * All *_format() functions return the number of characters that would have been written (excluding the NUL),
 * matching snprintf conventions, and always NUL-terminate when cap > 0.
 */

typedef enum {
    MSR_BASE_DECIMAL = 0, /* 1000-based: k M G T P E  */
    MSR_BASE_BINARY  = 1  /* 1024-based: Ki Mi Gi ... */
} msr_base_t;

typedef struct {
    uint8_t    decimals;         /* 0..3 decimal places below the unit */
    bool       trim_trailing_0;  /* "1.0k" -> "1k" */
    bool       append_unit;      /* append the unit word (" ticks", "B", "Hz") */
    msr_base_t base;             /* only affects bytes_format today */
} msr_fmt_t;

/* Default: 1 decimal place, e.g. "950", "1.5k", "12.0M". */
extern const msr_fmt_t msr_fmt_default;
/* Compact: no decimals, e.g. "950", "1k", "12M". */
extern const msr_fmt_t msr_fmt_compact;

/*  ticks */
size_t ticks_format(char *buf, size_t cap, uint64_t ticks, const msr_fmt_t *fmt);
size_t ticks_format_i64(char *buf, size_t cap, int64_t ticks, const msr_fmt_t *fmt);

/* bytes
 * fmt->base selects 1000 ("kB","MB",...) vs 1024 ("KiB","MiB",...).
 * Suffix is always "B"; append_unit only controls whether it is printed. */
size_t bytes_format(char *buf, size_t cap, uint64_t bytes, const msr_fmt_t *fmt);
size_t bytes_format_i64(char *buf, size_t cap, int64_t bytes, const msr_fmt_t *fmt);

/*  frequency
 * Always base-1000; suffix is "Hz", "kHz", "MHz", "GHz", ... */
size_t hz_format(char *buf, size_t cap, uint64_t hz, const msr_fmt_t *fmt);

/* time spans
 * 999 -> "999ns", 1500 -> "1.5us", 1200000000 -> "1.2s".
 * Exact units up to 1s; fractional only at the boundary (one decimal max). */
size_t ns_format(char *buf, size_t cap, uint64_t ns, const msr_fmt_t *fmt);

/* duration: decompose a millisecond count into d/h/m/s (and ms if < 1s) */
size_t duration_format_ms(char *buf, size_t cap, uint64_t ms, const msr_fmt_t *fmt);
size_t duration_format_ms_i64(char *buf, size_t cap, int64_t ms, const msr_fmt_t *fmt);

/* others */
void format_u64_compact(char *buf, size_t cap, uint64_t val);
#endif /* LIB_MEASURE_H */
