#ifndef CORE_SERVICES_CRONJOB_H
#define CORE_SERVICES_CRONJOB_H

#include <stdint.h>
#include <core/version.h>
#include <core/cmd.h>
#include <core/ext.h>

/* Cronjob servicer, depends on the CMOS (RTC) driver, uses Linux conventions
 *
 * example for every minute:
 *  struct cronjob_entry e_cron_test = {
 *         .minute = UINT64_MAX, .hour = UINT32_MAX, .dom = UINT32_MAX,
 *         .month = UINT16_MAX, .dow = UINT8_MAX,
 *         .dom_star = true, .dow_star = true,
 *         .action = some_function,
 *  };
 *  if (!cron_add(&e_cron_test)) { error }

 */

/* codebase: 0.4.0 */

struct cronjob_entry {
    uint64_t minute;              /* bits 0..59 */
    uint32_t hour;                /* bits 0..23 */
    uint32_t dom;                 /* bits 1..31 */
    uint16_t month;               /* bits 1..12 */
    uint8_t  dow;                 /* bits 0..6, 0 = Sunday */
    bool     dom_star, dow_star;  /* field was "*" */
    void   (*action)(void *ctx);
    void    *ctx;
};

bool     cron_add(const struct cronjob_entry *e);  /* copies the struct */
uint32_t cron_sweep(uint32_t budget_given);        /* returns entries fired */
bool     cron_init(void);
bool     cron_enabled(void);

/* inspection / diagnostics */
void     cron_display_status(void);
int      cmd_cron_info_fn(const struct cmd_args *a);
#endif
