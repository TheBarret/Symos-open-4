#include <stdbool.h>
#include <stdint.h>
#include <lib/string.h>

#include <core/dev/rtc.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/loop.h>
#include <core/cmd.h>
#include <core/ext.h>

#include <core/services/cronjob.h>
#include <core/services/logger.h>

/* cronjob servicer */
/* codebase: 0.4.0 */

static bool cron_is_enabled = false;
static uint32_t cron_count;
static struct cronjob_entry cron_table[CRON_MAX];

bool cron_enabled(void) { return cron_is_enabled; }

bool cron_add(const struct cronjob_entry *e) {
    if (!e || !e->action || cron_count >= CRON_MAX) {
        klog_warning("conjob.h: cron_add() failed, capacity reached\n");
        log_write("conjob.h: cron_add() failed, service disabled\n");
        return false;
    }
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
static struct task g_task_cron = { .name = "Cronjobs", .run = run_cron, .budget = 256, .period = 1000 };

/* inspection and diagnostics */

void cron_display_status(void) {
    rtc_time_t now;
    bool have_rtc = (rtc_gettime(&now) == 0);
    kprintf("Cronjob Status\n");
    kprintf("  State    : %s\n", cron_is_enabled ? "enabled" : "disabled");
    if (cron_is_enabled) {
        kprintf("  Entries  : %u / %u\n", (unsigned)cron_count, (unsigned)CRON_MAX);
        if (have_rtc) {
            kprintf("  Now      : %04u-%02u-%02u %02u:%02u:%02u, unix epoch %lu\n",
                    now.year, now.month, now.day,
                    now.hour, now.minute, now.second,
                    (unsigned long)rtc_to_unix(&now));
        /* rtc failed */
            //size_t total = sizeof cron_table / sizeof cron_table[0];
            for (size_t i = 0; i < cron_count; i++) {
                const struct cronjob_entry *e = &cron_table[i];
                kprintf("  └═[%i] %s\n", (signed)i, e->name);
            }
        } else {
            kprintf("  Now      : Error reading CMOS\n");
            return;
        }
    }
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
