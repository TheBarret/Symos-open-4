#include <lib/measure.h>
#include <core/kprintf.h>
/* codebase: 0.4.0 */

const msr_fmt_t msr_fmt_default = {
    .decimals = 1, .trim_trailing_0 = false, .append_unit = false,
    .base = MSR_BASE_DECIMAL
};

const msr_fmt_t msr_fmt_compact = {
    .decimals = 0, .trim_trailing_0 = false, .append_unit = false,
    .base = MSR_BASE_DECIMAL
};

/* Bounded-buffer helpers */

static void buf_putc(char *buf, size_t cap, size_t *pos, char c)
{
    if (cap > 0 && *pos + 1 < cap) {
        buf[*pos] = c;
    }
    (*pos)++;
}

static void buf_puts(char *buf, size_t cap, size_t *pos, const char *s)
{
    while (s != NULL && *s != '\0') {
        buf_putc(buf, cap, pos, *s++);
    }
}

static void buf_put_u64(char *buf, size_t cap, size_t *pos, uint64_t val)
{
    char tmp[20];
    size_t idx = 0;

    if (val == 0) {
        buf_putc(buf, cap, pos, '0');
        return;
    }
    while (val > 0 && idx < sizeof(tmp)) {
        tmp[idx++] = (char)('0' + (val % 10ULL));
        val /= 10ULL;
    }
    while (idx > 0) {
        buf_putc(buf, cap, pos, tmp[--idx]);
    }
}

/* Write `width` zero-padded digits of `frac` taken from its most significant
 * decimal position downward. `frac` must be < 10^width. */
static void buf_put_frac(char *buf, size_t cap, size_t *pos, uint64_t frac, uint8_t width)
{
    uint64_t p = 1ULL;
    for (uint8_t i = 1; i < width; i++) {
        p *= 10ULL;
    }
    for (uint8_t i = 0; i < width; i++) {
        uint64_t digit = (frac / p) % 10ULL;
        buf_putc(buf, cap, pos, (char)('0' + digit));
        if (p > 1ULL) {
            p /= 10ULL;
        }
    }
}

static uint64_t pow10_u8(uint8_t exp)
{
    uint64_t r = 1ULL;
    while (exp-- > 0) {
        r *= 10ULL;
    }
    return r;
}

/*
 * 128-bit intermediate: (rem * factor + scale/2) / scale, overflow-safe on
 * 64-bit hosts (rem < scale <= 10^18, factor <= 10^3).
 *  */

#if defined(__SIZEOF_INT128__)
typedef unsigned __int128 msr_u128;
#else
/* Portable fallback: split the multiplicand into high/low 32-bit halves.
 * Good for all values that fit in uint64_t. */
typedef struct { uint64_t hi, lo; } msr_u128;
static msr_u128 msr_mul_u64(uint64_t a, uint64_t b)
{
    msr_u128 r;
    uint64_t a_lo = a & 0xffffffffULL, a_hi = a >> 32;
    uint64_t b_lo = b & 0xffffffffULL, b_hi = b >> 32;

    uint64_t ll = a_lo * b_lo;
    uint64_t lh = a_lo * b_hi;
    uint64_t hl = a_hi * b_lo;
    uint64_t hh = a_hi * b_hi;

    uint64_t mid = (ll >> 32) + (lh & 0xffffffffULL) + (hl & 0xffffffffULL);
    r.lo = (mid << 32) | (ll & 0xffffffffULL);
    r.hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
    return r;
}
static msr_u128 msr_add_u64(msr_u128 a, uint64_t b)
{
    a.lo += b;
    if (a.lo < b) a.hi++;
    return a;
}
static uint64_t msr_div_u64(msr_u128 n, uint64_t d)
{
    /* Only used where quotient fits in 64 bits; long division on halves. */
    uint64_t rem = 0, q = 0;
    for (int i = 127; i >= 0; i--) {
        uint64_t bit = (i >= 64) ? ((n.hi >> (i - 64)) & 1ULL)
                                 : ((n.lo >> i) & 1ULL);
        /* rem = rem * 2 + bit; detect carry-out (can't happen for our sizes,
         * but keep the shift well-defined). */
        uint64_t carry = rem >> 63;
        rem = (rem << 1) | bit;
        if (carry || rem >= d) {
            rem -= d;
            if (i < 64) q |= (1ULL << i);
            /* if i >= 64 the quotient bit would overflow uint64_t, which
             * cannot happen given our < 10^21 inputs / >= 10^3 divisor. */
        }
    }
    return q;
}
static inline msr_u128 msr_mul(uint64_t a, uint64_t b) { return msr_mul_u64(a, b); }
static inline msr_u128 msr_add(msr_u128 a, uint64_t b) { return msr_add_u64(a, b); }
static inline uint64_t msr_div(msr_u128 n, uint64_t d) { return msr_div_u64(n, d); }
#endif

#if defined(__SIZEOF_INT128__)
static inline msr_u128 msr_mul(uint64_t a, uint64_t b) { return (msr_u128)a * (msr_u128)b; }
static inline msr_u128 msr_add(msr_u128 a, uint64_t b) { return a + (msr_u128)b; }
static inline uint64_t msr_div(msr_u128 n, uint64_t d) { return (uint64_t)(n / (msr_u128)d); }
#endif

/*
 * Scale tables
 *  */

typedef struct {
    uint64_t    scale;
    const char *suffix; /* e.g. "k", "Ki", "kHz" -> only the SI part here */
} msr_scale_t;

/* Highest step first. Max uint64_t ~1.844e19 => 10^18 (E) is the top. */
static const msr_scale_t SI_SCALES[] = {
    { 1000000000000000000ULL, "E" },
    { 1000000000000000ULL,    "P" },
    { 1000000000000ULL,       "T" },
    { 1000000000ULL,          "G" },
    { 1000000ULL,             "M" },
    { 1000ULL,                "k" },
};
#define SI_NUM_SCALED (sizeof(SI_SCALES) / sizeof(SI_SCALES[0]))

/* 1024-based. Top full step that keeps whole < 1024 in uint64_t: 2^60 (Ei). */
static const msr_scale_t IEC_SCALES[] = {
    { 1152921504606846976ULL, "Ei" }, /* 2^60 */
    { 1125899906842624ULL,    "Pi" }, /* 2^50 */
    { 1099511627776ULL,       "Ti" }, /* 2^40 */
    { 1073741824ULL,          "Gi" }, /* 2^30 */
    { 1048576ULL,             "Mi" }, /* 2^20 */
    { 1024ULL,                "Ki" }, /* 2^10 */
};
#define IEC_NUM_SCALED (sizeof(IEC_SCALES) / sizeof(IEC_SCALES[0]))

/* Core */

/* Format `value` with `scales`/`n_scales` (descending). `unit_singular`/
 * `unit_plural` are appended only when fmt->append_unit is true; they may be
 * NULL to suppress. `base_suffix` is appended unconditionally after the scale
 * suffix ("B", "Hz", or "" for ticks). */
static size_t msr_format_core(char *buf, size_t cap,
                              uint64_t value,
                              const msr_scale_t *scales, size_t n_scales,
                              const char *base_suffix,
                              const char *unit_singular,
                              const char *unit_plural,
                              const msr_fmt_t *fmt_in)
{
    msr_fmt_t fmt = (fmt_in != NULL) ? *fmt_in : msr_fmt_default;
    if (fmt.decimals > 3) fmt.decimals = 3;

    size_t pos = 0;

    /* Below the first scale: exact integer, optional singular/plural. */
    if (n_scales == 0 || value < scales[n_scales - 1].scale) {
        buf_put_u64(buf, cap, &pos, value);
        if (base_suffix != NULL && base_suffix[0] != '\0') {
            buf_puts(buf, cap, &pos, base_suffix);
        }
        if (fmt.append_unit && unit_singular != NULL && unit_plural != NULL) {
            buf_puts(buf, cap, &pos, (value == 1ULL) ? unit_singular : unit_plural);
        }
        if (cap > 0) {
            size_t end = (pos < cap) ? pos : (cap - 1);
            buf[end] = '\0';
        }
        return pos;
    }

    /* Pick the largest applicable scale. */
    size_t idx = n_scales - 1;
    for (size_t i = 0; i < n_scales; i++) {
        if (value >= scales[i].scale) { idx = i; break; }
    }

    uint64_t scale    = scales[idx].scale;
    const char *ssfx  = scales[idx].suffix;

    uint64_t whole = value / scale;
    uint64_t rem   = value % scale;
    uint64_t frac  = 0;

    if (fmt.decimals > 0) {
        uint64_t factor = pow10_u8(fmt.decimals);
        /* frac = round(rem * factor / scale), computed in 128 bits. */
        msr_u128 num = msr_add(msr_mul(rem, factor), scale / 2ULL);
        frac = msr_div(num, scale);
        /* At most one carry because rem < scale => frac <= factor. */
        if (frac >= factor) {
            frac -= factor;
            whole += 1ULL;
        }
    } else {
        if (rem >= (scale / 2ULL)) {
            whole += 1ULL;
        }
    }

    /* Rounding may promote us one scale step (e.g. 999.95k -> 1.0M).
     * Guarded by idx > 0; for idx == 0 the input can't overflow (uint64_t). */
    if (whole >= 1000ULL && idx > 0) {
        idx--;
        scale = scales[idx].scale;
        ssfx  = scales[idx].suffix;
        whole = 1ULL;
        frac  = 0ULL;
    }

    buf_put_u64(buf, cap, &pos, whole);

    if (fmt.decimals > 0) {
        uint64_t factor = pow10_u8(fmt.decimals);
        (void)factor;
        uint8_t shown_decimals = fmt.decimals;
        uint64_t shown_frac    = frac;

        if (fmt.trim_trailing_0) {
            while (shown_decimals > 0 && (shown_frac % 10ULL) == 0ULL) {
                shown_frac /= 10ULL;
                shown_decimals--;
            }
        }
        if (shown_decimals > 0) {
            buf_putc(buf, cap, &pos, '.');
            buf_put_frac(buf, cap, &pos, shown_frac, shown_decimals);
        }
    }

    buf_puts(buf, cap, &pos, ssfx);
    if (base_suffix != NULL) {
        buf_puts(buf, cap, &pos, base_suffix);
    }

    if (fmt.append_unit && unit_plural != NULL) {
        /* Anything with a scale suffix is plural: "1.5k ticks". */
        buf_puts(buf, cap, &pos, unit_plural);
    }

    if (cap > 0) {
        size_t end = (pos < cap) ? pos : (cap - 1);
        buf[end] = '\0';
    }
    return pos;
}

/* ticks */

size_t ticks_format(char *buf, size_t cap, uint64_t ticks, const msr_fmt_t *fmt)
{
    return msr_format_core(buf, cap, ticks,
                           SI_SCALES, SI_NUM_SCALED,
                           "", " tick", " ticks",
                           fmt);
}

size_t ticks_format_i64(char *buf, size_t cap, int64_t ticks, const msr_fmt_t *fmt)
{
    if (ticks >= 0) {
        return ticks_format(buf, cap, (uint64_t)ticks, fmt);
    }

    size_t pos = 0;
    buf_putc(buf, cap, &pos, '-');
    uint64_t mag = (ticks == INT64_MIN)
        ? ((uint64_t)INT64_MAX + 1ULL)
        : (uint64_t)(-ticks);

    size_t rem_cap = (cap > pos) ? (cap - pos) : 0;
    size_t written = ticks_format((cap > pos) ? (buf + pos) : NULL, rem_cap, mag, fmt);
    return pos + written;
}

/* bytes */

size_t bytes_format(char *buf, size_t cap, uint64_t bytes, const msr_fmt_t *fmt_in)
{
    msr_fmt_t fmt = (fmt_in != NULL) ? *fmt_in : msr_fmt_default;
    const msr_scale_t *scales;
    size_t n;

    if (fmt.base == MSR_BASE_BINARY) {
        scales = IEC_SCALES;
        n = IEC_NUM_SCALED;
    } else {
        scales = SI_SCALES;
        n = SI_NUM_SCALED;
    }
    return msr_format_core(buf, cap, bytes, scales, n,
                           "B", NULL, NULL, &fmt);
}

size_t bytes_format_i64(char *buf, size_t cap, int64_t bytes, const msr_fmt_t *fmt)
{
    if (bytes >= 0) {
        return bytes_format(buf, cap, (uint64_t)bytes, fmt);
    }
    size_t pos = 0;
    buf_putc(buf, cap, &pos, '-');
    uint64_t mag = (bytes == INT64_MIN)
        ? ((uint64_t)INT64_MAX + 1ULL)
        : (uint64_t)(-bytes);
    size_t rem_cap = (cap > pos) ? (cap - pos) : 0;
    size_t written = bytes_format((cap > pos) ? (buf + pos) : NULL, rem_cap, mag, fmt);
    return pos + written;
}

/* frequency */

size_t hz_format(char *buf, size_t cap, uint64_t hz, const msr_fmt_t *fmt)
{
    return msr_format_core(buf, cap, hz,
                           SI_SCALES, SI_NUM_SCALED,
                           "Hz", NULL, NULL,
                           fmt);
}

/*
 * time spans (ns / us / ms / s)
 *
 * Non-power-of-1000 steps: we never need sub-integer precision beyond one
 * decimal, and only at a boundary. Layout:
 *   [ 0,          1000) ns  -> "<n>ns"
 *   [1000,   1_000_000) ns  -> "<n>us"   (integer)
 *   [1e6,    1_000_000_000) ns -> "<n>ms" (integer)
 *   [1e9,    60_000_000_000) ns -> "<n>s", or "<n>.<d>s" at the ms boundary
 *   [60e9,   ...)            -> "<n>s" (plain; caller can split into m/h)
 *
 * We deliberately keep m/h out of ns_format so it stays a pure base-1000-
 * free routine; callers who need minutes/hours layer that on top.
 *  */

size_t ns_format(char *buf, size_t cap, uint64_t ns, const msr_fmt_t *fmt_in)
{
    msr_fmt_t fmt = (fmt_in != NULL) ? *fmt_in : msr_fmt_default;
    if (fmt.decimals > 3) fmt.decimals = 3;

    size_t pos = 0;

    if (ns < 1000ULL) {
        buf_put_u64(buf, cap, &pos, ns);
        buf_puts(buf, cap, &pos, "ns");
        goto done;
    }
    if (ns < 1000000ULL) {
        buf_put_u64(buf, cap, &pos, ns / 1000ULL);
        buf_puts(buf, cap, &pos, "us");
        goto done;
    }
    if (ns < 1000000000ULL) {
        buf_put_u64(buf, cap, &pos, ns / 1000000ULL);
        buf_puts(buf, cap, &pos, "ms");
        goto done;
    }

    /* Seconds. If the value has a nonzero remainder below 1ms *and* decimals
     * are requested, show one fractional digit of a sub-second value;
     * otherwise stay integer. */
    uint64_t whole = ns / 1000000000ULL;
    uint64_t rem   = ns % 1000000000ULL;
    if (fmt.decimals > 0 && rem != 0) {
        /* Round (rem * 10 + 5e8) / 1e9 into a single decimal place. */
        msr_u128 num = msr_add(msr_mul(rem, 10ULL), 500000000ULL);
        uint64_t d = msr_div(num, 1000000000ULL);
        if (d >= 10ULL) { whole += 1ULL; d = 0; }
        buf_put_u64(buf, cap, &pos, whole);
        if (!(fmt.trim_trailing_0 && d == 0)) {
            buf_putc(buf, cap, &pos, '.');
            buf_putc(buf, cap, &pos, (char)('0' + d));
        }
    } else {
        buf_put_u64(buf, cap, &pos, whole);
    }
    buf_puts(buf, cap, &pos, "s");

done:
    if (cap > 0) {
        size_t end = (pos < cap) ? pos : (cap - 1);
        buf[end] = '\0';
    }
    return pos;
}

/* duration (milliseconds) */

/* Renders e.g.
 *   0            -> "0s"
 *   999          -> "999ms"
 *   1500         -> "1s 500ms"      (or "1.5s" with decimals>0)
 *   90000        -> "1m 30s"
 *   3661000      -> "1h 1m 1s"
 *   90061000     -> "1d 1h 1m 1s"
 *
 * Rules:
 *   - Only the two most-significant non-zero fields are emitted, so the
 *     output stays short: "1d 1h", "1h 1m", "1m 30s", "1s 500ms".
 *   - Sub-second values render in ms (no fractional seconds) unless
 *     fmt->decimals > 0, in which case we emit "<n>.<d>s".
 *   - Zero-padding between fields only applies to the trailing field when
 *     it is numerically smaller than its unit would suggest? No -- we keep
 *     it plain ("1m 5s", not "1m 05s") because this is prose, not a clock.
 */
size_t duration_format_ms(char *buf, size_t cap, uint64_t ms,
                          const msr_fmt_t *fmt_in)
{
    msr_fmt_t fmt = (fmt_in != NULL) ? *fmt_in : msr_fmt_default;
    if (fmt.decimals > 3) fmt.decimals = 3;

    size_t pos = 0;

    /* Sub-second: either "<n>ms" or "<n>.<d>s" when decimals requested. */
    if (ms < 1000ULL) {
        if (fmt.decimals > 0 && ms != 0) {
            uint64_t d = (ms * pow10_u8(fmt.decimals) + 500ULL) / 1000ULL;
            uint64_t p = pow10_u8(fmt.decimals);
            if (d >= p) { d -= p; buf_putc(buf, cap, &pos, '1'); }
            else        { buf_putc(buf, cap, &pos, '0'); }
            buf_putc(buf, cap, &pos, '.');
            buf_put_frac(buf, cap, &pos, d, fmt.decimals);
            buf_putc(buf, cap, &pos, 's');
        } else {
            buf_put_u64(buf, cap, &pos, ms);
            buf_puts(buf, cap, &pos, "ms");
        }
        goto done;
    }

    uint64_t s   = ms / 1000ULL;
    uint64_t rem = ms % 1000ULL;

    uint64_t d = s / 86400ULL; s %= 86400ULL;
    uint64_t h = s / 3600ULL;  s %= 3600ULL;
    uint64_t m = s / 60ULL;    s %= 60ULL;

    /* Build the field list, then emit the first two non-zero ones. */
    struct { uint64_t v; const char *u; } fields[4];
    size_t n = 0;

    if (d) fields[n++] = (typeof(fields[0])){ d, "d" };
    if (h) fields[n++] = (typeof(fields[0])){ h, "h" };
    if (m) fields[n++] = (typeof(fields[0])){ m, "m" };
    if (s) fields[n++] = (typeof(fields[0])){ s, "s" };

    /* If seconds is the last whole unit and we have sub-second remainder,
     * attach it to the seconds field as "<n>.<d>s" when decimals > 0. */
    if (s == 0 && rem != 0) {
        /* Nothing in seconds, but there's a sub-second remainder. Only
         * surface it if it's the most-significant nonzero thing or if
         * the caller asked for it. We emit it only when nothing above. */
        if (n == 0) {
            buf_put_u64(buf, cap, &pos, rem);
            buf_puts(buf, cap, &pos, "ms");
            goto done;
        }
    }

    /* Show at most the two most-significant fields. */
    size_t show = (n > 2) ? 2 : n;
    for (size_t i = 0; i < show; i++) {
        if (i > 0) buf_putc(buf, cap, &pos, ' ');
        buf_put_u64(buf, cap, &pos, fields[i].v);
        buf_puts(buf, cap, &pos, fields[i].u);
    }

    /* Attach sub-second remainder to the seconds field if seconds was shown
     * and decimals requested. */
    if (show > 0 && fields[show - 1].u[0] == 's' &&
        rem != 0 && fmt.decimals > 0) {
        /* We already emitted "Ns"; rewrite the trailing part with a decimal.
         * Simplest: recompute. */
        uint64_t d2 = (rem * pow10_u8(fmt.decimals) + 500ULL) / 1000ULL;
        uint64_t p  = pow10_u8(fmt.decimals);
        if (d2 >= p) { d2 -= p; fields[show - 1].v += 1; }
        /* Truncate pos back to before the "s" unit. */
        pos -= 1; /* remove 's' */
        buf_putc(buf, cap, &pos, '.');
        buf_put_frac(buf, cap, &pos, d2, fmt.decimals);
        buf_putc(buf, cap, &pos, 's');
    }

done:
    if (cap > 0) {
        size_t end = (pos < cap) ? pos : (cap - 1);
        buf[end] = '\0';
    }
    return pos;
}

size_t duration_format_ms_i64(char *buf, size_t cap, int64_t ms,
                              const msr_fmt_t *fmt)
{
    if (ms >= 0) return duration_format_ms(buf, cap, (uint64_t)ms, fmt);
    size_t pos = 0;
    buf_putc(buf, cap, &pos, '-');
    uint64_t mag = (ms == INT64_MIN)
        ? ((uint64_t)INT64_MAX + 1ULL)
        : (uint64_t)(-ms);
    size_t rem_cap = (cap > pos) ? (cap - pos) : 0;
    size_t written = duration_format_ms(
        (cap > pos) ? (buf + pos) : NULL, rem_cap, mag, fmt);
    return pos + written;
}

/* others discrete helpers */

void format_u64_compact(char *buf, size_t cap, uint64_t val) {
    if (val >= 1000000ULL) {
        ksnprintf(buf, cap, "%llu.%lluM",
                  (unsigned long long)(val / 1000000ULL),
                  (unsigned long long)(((val % 1000000ULL) * 10ULL) / 1000000ULL));
    } else if (val >= 1000ULL) {
        ksnprintf(buf, cap, "%llu.%lluK",
                  (unsigned long long)(val / 1000ULL),
                  (unsigned long long)(((val % 1000ULL) * 10ULL) / 1000ULL));
    } else {
        ksnprintf(buf, cap, "%llu", (unsigned long long)val);
    }
}
