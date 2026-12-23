#include <stdbool.h>
#include <stdint.h>
#include <lib/string.h>
#include <lib/ctable.h>
#include <core/version.h>
#include <core/dev/rtc.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/loop.h>
#include <core/cmd.h>
#include <core/ext.h>
#include <core/services/cronjob.h>
#include <core/services/logger.h>

/* native cronjob servicer */
/* codebase: 0.4.0 */

static bool cron_is_enabled = false;
static uint32_t cron_count;
static struct cronjob_entry cron_table[CRON_MAX];

bool cron_enabled(void) { return cron_is_enabled; }

bool cron_add(const struct cronjob_entry *e) {
    if (!e || !e->action || cron_count >= CRON_MAX) return false;
    cron_table[cron_count++] = *e;
    return true;
}

static bool cron_matches(const struct cronjob_entry *e, const rtc_time_t *t) {
    /* 1970-01-01 was a Thursday */
    unsigned wday = (unsigned)((rtc_to_unix(t) / 86400u + 4u) % 7u);
    bool dom = (e->dom >> t->day) & 1u;
    bool dow = (e->dow >> wday) & 1u;
    bool day = (e->dom_star || e->dow_star) ? (dom && dow) : (dom || dow);

    return ((e->minute >> t->minute) & 1u) && ((e->hour >> t->hour) & 1u) &&
           ((e->month >> t->month) & 1u) && day;
}

uint32_t cron_sweep(uint32_t budget_given) {
    static uint64_t active_minute = UINT64_MAX;
    static uint32_t lastpos = 0;

    rtc_time_t dt;
    if (rtc_gettime(&dt) != 0 || budget_given == 0) return 0;

    uint64_t minute = rtc_to_unix(&dt) / 60u;
    if (minute != active_minute) {
        active_minute = minute;
        lastpos = 0;
    }

    uint32_t count = cron_count;
    if (lastpos >= count) return 0;

    uint32_t fired = 0;
    uint32_t cap = budget_given; /* or min(budget_given, per_tick_job_cap) */

    while (lastpos < count && fired < cap) {
        const struct cronjob_entry *e = &cron_table[lastpos++];
        if (!cron_matches(e, &dt)) continue;
        e->action(e->ctx);
        fired++;
    }
    return fired;
}


static uint32_t run_cron(void *ctx, uint32_t budget) {
    (void)ctx;
    uint32_t n = cron_sweep(budget);
    return n < budget ? 1 : budget;   /* drain or stay ready */
}

/* loop.h back-end */
static struct task g_task_cron = { .name = "Cron", .run = run_cron, .budget = 2048, .period = 10000 };



/* inspection and diagnostics */

static void cron_dow_cell(char *out, size_t cap, const void *row) {
    format_dow(out, cap, ((const struct cronjob_entry *)row)->dow);
}

static const table_col cron_cols[] = {
    COL_INDEX("#"),
    COL_MASK("MIN",    struct cronjob_entry, minute, 0, 59),
    COL_MASK("HOUR",   struct cronjob_entry, hour,   0, 23),
    COL_MASK("DOM",    struct cronjob_entry, dom,    1, 31),
    COL_MASK("MONTH",  struct cronjob_entry, month,  1, 12),
    COL_FN  ("DOW",    cron_dow_cell),
    COL_FLAG("DOM*",   struct cronjob_entry, dom_star),
    COL_FLAG("DOW*",   struct cronjob_entry, dow_star),
    COL_HEX ("ACTION", struct cronjob_entry, action),
};

void cron_display_status(void) {
    rtc_time_t now;
    bool have_rtc = (rtc_gettime(&now) == 0);

    kprintf("Cronjob Status\n");
    kprintf("  Enabled  : %s\n", cron_is_enabled ? "yes" : "no");
    kprintf("  Entries  : %u / %u\n", (unsigned)cron_count, (unsigned)CRON_MAX);
    if (have_rtc) {
        kprintf("  Now      : %04u-%02u-%02u %02u:%02u:%02u  (unix=%lu)\n",
                now.year, now.month, now.day,
                now.hour, now.minute, now.second,
                (unsigned long)rtc_to_unix(&now));
    } else {
        kprintf("  Now      : Error reading CMOS\n");
    }
    kprintf("\n");

    TABLE_PRINT(cron_cols, cron_table, cron_count);
}


int cmd_cron_info_fn(const struct cmd_args *a) {
    (void)a;
    cron_display_status();
    return CMD_OK;
}

/* tail */
bool cron_init(void) {
    rtc_time_t dt;
    if (rtc_gettime(&dt) != 0) {
        klog("• CRONJOB  [FAILED] Error reading CMOS\n");
        log_write("cronjob.h: Error reading CMOS\n");
        return false;
    }
    /* prime cron service */
    if (!loop_add(&g_task_cron)) {
        klog_warning("cronjob.h: loop_add(%s) failed\n", g_task_cron.name);
        log_write("cronjob.h: loop_add(%s) failed\n", g_task_cron.name);
        return false;
    }
    log_write("cronjob.h: success\n", g_task_cron.name);
    klog("• CRONJOB  [OK] chronos scheduler, capacity=%u\n", (unsigned)CRON_MAX);
    cron_is_enabled = true;
    return true;
}
