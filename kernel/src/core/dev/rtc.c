#include <stdbool.h>
#include <stdint.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/dev/rtc.h>
#include <core/kprintf.h>
#include <core/klog.h>

/* CMOS/RTC (146818-compatible) driver
 *
 * Threading:
 * All functions are assumed to be called from the single kernel thread that owns the CMOS index port
 * (port 0x70 is a shared latch). If a second caller ever appears, wrap the read/write helpers in a lock.
 */

/* codebase: 0.4.0 */

/* CMOS I/O ports */
#define RTC_CMOS_ADDRESS  0x70
#define RTC_CMOS_DATA     0x71

/* CMOS register indices */
#define RTC_SECONDS       0x00
#define RTC_MINUTES       0x02
#define RTC_HOURS         0x04
#define RTC_DAY_OF_MONTH  0x07
#define RTC_MONTH         0x08
#define RTC_YEAR          0x09
#define RTC_CENTURY       0x32

#define RTC_STATUS_A      0x0A
#define RTC_STATUS_B      0x0B
#define RTC_STATUS_C      0x0C

/* Status A bits */
#define RTC_UIP           0x80   /* Update In Progress (Status A only) */

/* Status B bits */
#define RTC_SET           0x80   /* Freeze updates for set (Status B only) */
#define RTC_PIE           0x40   /* Periodic interrupt enable */
#define RTC_BINARY_MODE   0x04
#define RTC_24H_MODE      0x02

/* Hours register, 12-hour mode */
#define RTC_PM_BIT        0x80

/* Bounded retries. Each spin is two port accesses (about a microsecond or
 * more each), so UIP_SPIN covers a few milliseconds, longer than one update
 * window. READ_TRIES is how many snapshot pairs we compare before declaring
 * the clock unstable. */
#define RTC_UIP_SPIN      2000u
#define RTC_READ_TRIES    8u

/* sanity bounds for rtc_gettime() output. */
#define RTC_MIN_YEAR      1970u
#define RTC_MAX_YEAR      2100u

static const uint8_t days_in_month[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

struct raw { uint8_t s, m, h, d, mo, y, c; };

/* helpers: two digits with plain %u, so the log shows 13:05:07 on any kprintf */
#define DIV2(v) (unsigned)((v) / 10u), (unsigned)((v) % 10u)

/* low-level */

static inline uint8_t rtc_readreg(uint8_t reg) {
    outb(RTC_CMOS_ADDRESS, reg);
    return inb(RTC_CMOS_DATA);
}

static inline void rtc_writereg(uint8_t reg, uint8_t value) {
    outb(RTC_CMOS_ADDRESS, reg);
    outb(RTC_CMOS_DATA, value);
}

/* Read Status A. Do NOT set bit 7 (NMI-disable) on port 0x70 here:
 * on real hardware that bit is a sticky latch and stays set for the
 * rest of the kernel's life unless explicitly cleared, silently
 * masking NMIs (watchdogs, memory-error reporting). The origin
 * kernel this file was ported from wanted that; we do not. */
static inline bool rtc_is_updating(void) {
    outb(RTC_CMOS_ADDRESS, RTC_STATUS_A);
    return (inb(RTC_CMOS_DATA) & RTC_UIP) != 0;
}

static void wait_not_updating(void) {
    for (uint32_t spin = 0; spin < RTC_UIP_SPIN; spin++) {
        if (!rtc_is_updating()) break;
    }
}

/* BCD helpers (public) */

uint8_t rtc_bin2bcd(uint8_t binary) {
    /* Caller contract: binary <= 99. Values above 99 produce
     * well-defined but meaningless output. */
    return (uint8_t)(((binary / 10u) << 4) | (binary % 10u));
}

int rtc_bcd2bin(uint8_t bcd) {
    /* Nibbles above 9 are not valid BCD. We still return a value, but
     * mask so a broken byte cannot produce an out-of-range integer.
     * rtc_gettime() checks bcd_valid() first and rejects such bytes. */
    uint8_t lo = (uint8_t)(bcd & 0x0Fu);
    uint8_t hi = (uint8_t)((bcd >> 4) & 0x0Fu);
    if (lo > 9u) lo = 0u;
    if (hi > 9u) hi = 0u;
    return (int)lo + (int)hi * 10;
}

static inline bool bcd_valid(uint8_t v) {
    return (v & 0x0Fu) <= 9u && (v >> 4) <= 9u;
}

/* calendar helpers */

static inline bool is_leap_year(uint16_t year) {
    return ((year % 4u) == 0u && (year % 100u) != 0u) || ((year % 400u) == 0u);
}

static uint8_t month_days(uint16_t year, uint8_t month) {
    uint8_t d = days_in_month[month - 1u];
    if (month == 2u && is_leap_year(year)) d++;
    return d;
}

/* Days since 1970-01-01 for a valid y/m/d (y >= 1970). Constant time. */
static uint64_t days_from_civil(uint16_t y, uint8_t m, uint8_t d) {
    uint32_t yy  = (uint32_t)y - (m <= 2u ? 1u : 0u);
    uint32_t era = yy / 400u;
    uint32_t yoe = yy - era * 400u;
    uint32_t doy = (153u * (m > 2u ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (uint64_t)era * 146097u + doe - 719468u;
}

/* Inverse of days_from_civil. */
static void civil_from_days(uint64_t days, uint16_t *y, uint8_t *m, uint8_t *d) {
    uint64_t z   = days + 719468u;
    uint32_t era = (uint32_t)(z / 146097u);
    uint32_t doe = (uint32_t)(z - (uint64_t)era * 146097u);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp  = (5u * doy + 2u) / 153u;
    uint32_t dd  = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t mm  = mp < 10u ? mp + 3u : mp - 9u;
    *d = (uint8_t)dd;
    *m = (uint8_t)mm;
    *y = (uint16_t)(yoe + era * 400u + (mm <= 2u ? 1u : 0u));
}

/* Century register: returns 19..21, or 0 if the register is absent or
 * garbage (floating bus reads 0xFF, unset NVRAM reads 0). */
static uint16_t decode_century(uint8_t raw, bool bin) {
    if (!bin) {
        if (!bcd_valid(raw)) return 0u;
        raw = (uint8_t)rtc_bcd2bin(raw);
    }
    return (raw >= 19u && raw <= 21u) ? raw : 0u;
}

/* raw snapshot */

static void read_raw(struct raw *r) {
    /* Bounded wait for a non-UIP window. If UIP never clears (wedged
     * or frozen RTC), proceed anyway and let the comparison in
     * rtc_gettime() decide whether the snapshot is consistent. */
    wait_not_updating();
    r->s  = rtc_readreg(RTC_SECONDS);
    r->m  = rtc_readreg(RTC_MINUTES);
    r->h  = rtc_readreg(RTC_HOURS);
    r->d  = rtc_readreg(RTC_DAY_OF_MONTH);
    r->mo = rtc_readreg(RTC_MONTH);
    r->y  = rtc_readreg(RTC_YEAR);
    r->c  = rtc_readreg(RTC_CENTURY);
}

/* get */

int rtc_gettime(rtc_time_t *dt) {
    if (!dt) return -1;
    *dt = (rtc_time_t){0};

    /* Read until two consecutive snapshots agree (whole-struct
     * convergence). Bounded: a wedged RTC that never stabilises
     * must not hang the kernel, and must not be reported as a time. */
    struct raw a, b;
    bool stable = false;
    read_raw(&b);
    for (uint32_t tries = 0; tries < RTC_READ_TRIES; tries++) {
        a = b;
        read_raw(&b);
        if (memcmp(&a, &b, sizeof a) == 0) { stable = true; break; }
    }
    if (!stable) return -1;

    uint8_t sb = rtc_readreg(RTC_STATUS_B);
    bool bin = (sb & RTC_BINARY_MODE) != 0;
    bool h24 = (sb & RTC_24H_MODE) != 0;
    bool pm  = !h24 && ((b.h & RTC_PM_BIT) != 0);

    if (!h24) b.h &= (uint8_t)~RTC_PM_BIT;

    if (!bin) {
        if (!bcd_valid(b.s) || !bcd_valid(b.m) || !bcd_valid(b.h) ||
            !bcd_valid(b.d) || !bcd_valid(b.mo) || !bcd_valid(b.y))
            return -1;
        b.s  = (uint8_t)rtc_bcd2bin(b.s);
        b.m  = (uint8_t)rtc_bcd2bin(b.m);
        b.h  = (uint8_t)rtc_bcd2bin(b.h);
        b.d  = (uint8_t)rtc_bcd2bin(b.d);
        b.mo = (uint8_t)rtc_bcd2bin(b.mo);
        b.y  = (uint8_t)rtc_bcd2bin(b.y);
    }

    if (!h24) {
        if (b.h < 1u || b.h > 12u) return -1;
        if (b.h == 12u) b.h = pm ? 12u : 0u;
        else if (pm)    b.h = (uint8_t)(b.h + 12u);
    }

    /* Century: use the register only if it holds 19..21, otherwise apply
     * the POSIX-era rule (year < 70 -> 20xx, else 19xx). */
    uint16_t cent = decode_century(b.c, bin);
    if (cent == 0u) cent = (b.y < 70u) ? 20u : 19u;
    uint16_t year = (uint16_t)(cent * 100u + b.y);

    /* Reject, don't clamp: a clamped value looks like a working clock. */
    if (year < RTC_MIN_YEAR || year > RTC_MAX_YEAR) return -1;
    if (b.mo < 1u || b.mo > 12u) return -1;
    if (b.d < 1u || b.d > month_days(year, b.mo)) return -1;
    if (b.h > 23u || b.m > 59u || b.s > 59u) return -1;

    dt->second  = b.s;
    dt->minute  = b.m;
    dt->hour    = b.h;
    dt->day     = b.d;
    dt->month   = b.mo;
    dt->year    = year;
    dt->century = (uint16_t)(year / 100u);
    return 0;
}

/* set */

int rtc_settime(const rtc_time_t *dt) {
    if (!dt) return -1;

    /* Validate before touching the RTC. */
    uint16_t year = dt->year;
    if (year < RTC_MIN_YEAR || year > RTC_MAX_YEAR) return -1;
    if (dt->month < 1u || dt->month > 12u) return -1;
    if (dt->day < 1u || dt->day > month_days(year, dt->month)) return -1;
    if (dt->hour > 23u || dt->minute > 59u || dt->second > 59u) return -1;

    wait_not_updating();

    uint8_t sb_orig = rtc_readreg(RTC_STATUS_B);
    bool bin = (sb_orig & RTC_BINARY_MODE) != 0;

    /* Only write the century if the register is really one. On firmware
     * where 0x32 is something else, writing it would corrupt NVRAM. */
    bool has_century = decode_century(rtc_readreg(RTC_CENTURY), bin) != 0u;

    /* Freeze updates (SET=1), force 24h mode and mask the periodic IRQ while
     * frozen. Every other bit (DM, SQWE, UI/alarm IE) is preserved. */
    rtc_writereg(RTC_STATUS_B,
                 (uint8_t)((sb_orig | RTC_SET | RTC_24H_MODE) & ~RTC_PIE));

    uint8_t s  = dt->second;
    uint8_t m  = dt->minute;
    uint8_t h  = dt->hour;
    uint8_t d  = dt->day;
    uint8_t mo = dt->month;
    uint8_t y  = (uint8_t)(year % 100u);
    uint8_t c  = (uint8_t)(year / 100u);

    if (!bin) {
        s  = rtc_bin2bcd(s);
        m  = rtc_bin2bcd(m);
        h  = rtc_bin2bcd(h);
        d  = rtc_bin2bcd(d);
        mo = rtc_bin2bcd(mo);
        y  = rtc_bin2bcd(y);
        c  = rtc_bin2bcd(c);
    }

    rtc_writereg(RTC_SECONDS,      s);
    rtc_writereg(RTC_MINUTES,      m);
    rtc_writereg(RTC_HOURS,        h);
    rtc_writereg(RTC_DAY_OF_MONTH, d);
    rtc_writereg(RTC_MONTH,        mo);
    rtc_writereg(RTC_YEAR,         y);
    if (has_century)
        rtc_writereg(RTC_CENTURY,  c);

    /* Restore the original Status B (PIE included), but stay in 24h:
     * the hours we just wrote are 24h, so flipping back to 12h would
     * reinterpret them. SET is cleared, which restarts the clock. */
    rtc_writereg(RTC_STATUS_B, (uint8_t)((sb_orig | RTC_24H_MODE) & ~RTC_SET));

    /* Reading Status C clears any pending update/alarm/periodic IRQ
     * flags that the SET freeze may have latched. Required. */
    (void)rtc_readreg(RTC_STATUS_C);
    return 0;
}

/* unix time */

uint64_t rtc_to_unix(const rtc_time_t *dt) {
    if (!dt || dt->year < RTC_MIN_YEAR || dt->month < 1u || dt->month > 12u || dt->day < 1u)
        return 0;
    return days_from_civil(dt->year, dt->month, dt->day) * 86400ULL +
           (uint64_t)dt->hour * 3600ULL +
           (uint64_t)dt->minute * 60ULL +
           (uint64_t)dt->second;
}

uint64_t rtc_get_unixtime(void) {
    rtc_time_t dt;
    if (rtc_gettime(&dt) != 0) return 0;
    return rtc_to_unix(&dt);
}

int rtc_set_unixtime(uint64_t unix_time) {
    uint64_t days = unix_time / 86400ULL;
    if (days > days_from_civil(RTC_MAX_YEAR, 12u, 31u)) return -1;

    uint32_t rem = (uint32_t)(unix_time % 86400ULL);
    rtc_time_t dt = {0};
    civil_from_days(days, &dt.year, &dt.month, &dt.day);
    dt.hour    = (uint8_t)(rem / 3600u);
    dt.minute  = (uint8_t)((rem / 60u) % 60u);
    dt.second  = (uint8_t)(rem % 60u);
    dt.century = (uint16_t)(dt.year / 100u);

    return rtc_settime(&dt);
}

/* tail */

void rtc_init(void) {
    rtc_time_t dt;
    if (rtc_gettime(&dt) != 0) {
        klog("• RTC      [FAILED] Error reading CMOS\n");
        return;
    }
    klog("• RTC      [OK] time=%u%u:%u%u:%u%u, date=%u%u.%u%u.%u, unix=%llu\n",
         DIV2(dt.hour), DIV2(dt.minute), DIV2(dt.second),
         DIV2(dt.day), DIV2(dt.month), (unsigned)dt.year,
         (unsigned long long)rtc_to_unix(&dt));
}
