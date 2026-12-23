#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <float.h>
#include <lib/measure.h>
#include <core/arch/isr.h>
#include <core/arch/pic.h>
#include <core/arch/cpu.h>
#include <core/dev/timer.h>
#include <core/klog.h>
#include <core/kprintf.h>
#include <core/loop.h>
#include <core/services/logger.h>

/* Run Loop
 * - Event-driven partitioning of the single thread
 * - Not a scheduler: no preemption, no yield, no threads
 *
 * A task runs only when its ready bit is set.
 * Bits are set by loop_wake() (ISR-safe), by the task's own period,
 * or by the loop itself when a task consumed its whole budget.
 * The CPU halts only when no bit is set.
 *
 * run(ctx, budget) contract:
 *   - do at most `budget` units of work, in thread context, never block;
 *   - return units consumed; < budget means drained (task goes to sleep),
 *     >= budget means cut off (task stays ready).
 *
 * Registration order is priority order (first added runs first).
 *
 */

/* codebase: 0.4.0 */

static struct task *g_tasks[LOOP_MAX_TASKS];
static uint32_t g_count;
static volatile uint32_t g_ready;     /* written by ISRs: atomics only */
static uint64_t g_passes, g_halts;

/* Load accounting, in TSC cycles. Only the ratio matters, so the TSC frequency is not needed.
 * g_start_tsc: when loop_run() began. g_idle_tsc: total time spent inside idle_fn() (halted). */
static uint64_t g_start_tsc, g_idle_tsc;
static inline uint64_t tsc_now(void) { return rdtsc(); }

/* inspection */
#define VIRQ_COUNT 16
#define VIRQ_BAR_W 24
struct irq_view_row {
    int             irq;
    struct irq_info info;
};


void loop_wake(struct task *t) {
    if (t == NULL || t->bit == 0) return;
    __atomic_fetch_or(&g_ready, t->bit, __ATOMIC_RELEASE);
}

bool loop_add(struct task *t) {
    if (t == NULL || t->run == NULL || t->name == NULL || t->budget == 0) return false;
    if (g_count >= LOOP_MAX_TASKS) return false;
    t->bit      = 1u << g_count;
    t->next_due = timer_ticks() + t->period;
    g_tasks[g_count++] = t;
    loop_wake(t);                     /* first run doubles as warm-up */
    log_write("loop.h: loop_add(name=%s,period=%u,budget=%u) success\n",
              t->name, (unsigned)t->period, (unsigned)t->budget);
    return true;
}

static void arm_periodic(uint64_t now) {
    for (uint32_t i = 0; i < g_count; i++) {
        struct task *t = g_tasks[i];
        if (t->period != 0 && now >= t->next_due) {
            t->next_due = now + t->period;
            loop_wake(t);
        }
    }
}

static void run_task(struct task *t) {
    /* clear BEFORE running so a wake during run() is not lost */
    __atomic_fetch_and(&g_ready, ~t->bit, __ATOMIC_ACQ_REL);

    uint64_t t0   = timer_ticks();
    uint32_t used = t->run(t->ctx, t->budget);
    uint64_t dt   = timer_ticks() - t0;

    t->runs++;
    t->units += used;
    if (used > t->max_units) t->max_units = used;
    if (dt > t->max_ticks)   t->max_ticks = dt;
    if (t->limit_ticks != 0 && dt > t->limit_ticks) t->slow++;

    if (used >= t->budget) loop_wake(t);   /* cut off: still has work */
}

__attribute__((noreturn))
void loop_run(void (*idle_fn)(void)) {
    g_start_tsc = tsc_now();
    log_write("loop.h: loop_run(tsc=%lu)\n", (unsigned long)g_start_tsc);
    for (;;) {
        arm_periodic(timer_ticks());

        uint32_t pass = __atomic_load_n(&g_ready, __ATOMIC_ACQUIRE);
        while (pass != 0) {
            /* __builtin_ctz() built-in
             * Count trailing zeros, returns number of trailing zero bits;
             * for uint32_t gives index of lowest set bit, undefined for 0, but code guards pass != 0.
             * Compiler typically emits a single instruction (BSF/TZCNT on x86, RBIT+CLZ or equivalent on ARM)
             */
            uint32_t i = (uint32_t)__builtin_ctz(pass);
            pass &= pass - 1;
            run_task(g_tasks[i]);
        }
        g_passes++;

        /* Idle decision: check and halt with no window for a lost wakeup.
         * Time inside idle_fn() is the only time counted as idle (this includes the ISR that
         * ends the halt, which is tiny). With no idle_fn the loop spins and counts no idle. */
        cpu_cli();
        if (idle_fn != NULL && __atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) == 0) {
            g_halts++;
            uint64_t h0 = tsc_now();
            idle_fn();                        /* sti; hlt */
            g_idle_tsc += tsc_now() - h0;
        } else {
            cpu_sti();
        }
    }
}

/* metrics */

struct loop_stats loop_get_stats(void) {
    struct loop_stats v_stats = { .passes = g_passes, .halts = g_halts, .tasks = g_count };
    return v_stats;
}

const struct task *loop_get_task(uint32_t index) { return (index < g_count) ? g_tasks[index] : NULL; }

/* Share of `total` cycles that were NOT spent halted, in basis points (0..10000). */
uint64_t busy_bp(uint64_t total, uint64_t idle) {
    if (total == 0) return 0;
    if (idle > total) idle = total;                   /* defensive */
    uint64_t busy = total - idle;
    while (total > UINT64_MAX / 10000ULL) {           /* keep busy * 10000 from overflowing */
        total >>= 1;
        busy  >>= 1;
    }
    return busy * 10000ULL / total;
}

uint64_t loop_bp(void) {
    uint64_t total = tsc_now() - g_start_tsc;
    uint64_t idle  = g_idle_tsc;
    uint64_t all_bp = busy_bp(total, idle);
    return all_bp;
}

/* diagnostics & inspection */

void loop_display_status(void) {
    static uint64_t prev_total, prev_idle;
    struct loop_stats r_stats = loop_get_stats();
    uint64_t total = tsc_now() - g_start_tsc;
    uint64_t idle  = g_idle_tsc;
    uint64_t all_bp = busy_bp(total, idle);
    uint64_t win_bp = busy_bp(total - prev_total, idle - prev_idle);   /* since the last call */
    prev_total = total;
    prev_idle  = idle;

    kprintf("Thread Status\n");
    kprintf("  Running  : %u\n", (unsigned)r_stats.tasks);
    kprintf("  Awake    : %lu.%02lu%% (since start %lu.%02lu%%)\n\n",
            (unsigned long)(win_bp / 100), (unsigned long)(win_bp % 100),
            (unsigned long)(all_bp / 100), (unsigned long)(all_bp % 100));

    kprintf("  ┐ TASK                   ┐ BUDGET   ┐ PERIOD    ┐ LIMIT    ┐ RUNS       ┐ SLOW\n");
    kprintf("  └────────────────────────┼──────────┼───────────┼──────────┼────────────┼────────────┐\n");
    for (uint32_t i = 0; i < g_count; i++) {
        struct task *t = g_tasks[i];
        char tmp_runs[32];
        ticks_format(tmp_runs, sizeof(tmp_runs), (unsigned long)t->runs, NULL);
        kprintf("    %-19s %12u %9u %12u %12s %10lu\n",
                t->name,
                (unsigned)t->budget,
                (unsigned)t->period,
                (unsigned)t->limit_ticks,
                tmp_runs,
                (unsigned long)t->slow);
    }
    kprintf("  └───────────────────────────────────────────────────────────────────────────────────┐\n");
}

static void draw_irq_activity_bar(const struct irq_info *info, uint64_t max_count, size_t cols) {
    size_t filled = 0;

    if (info->count > 0 && max_count > 0) {
        filled = (size_t)((info->count * cols + max_count - 1) / max_count);
        if (filled == 0) filled = 1;
        if (filled > cols) filled = cols;
    }

    kprintf("[");
    for (size_t i = 0; i < cols; i++) {
        if (i < filled) {
            kprintf("+");
        } else if (info->spurious > 0 || info->unhandled > 0) {
            kprintf("!");
        } else {
            kprintf("-");
        }
    }
    kprintf("]");
}

static void draw_irq_row(const struct irq_view_row *row, uint64_t max_count, size_t cols) {
    char cnt_str[16];
    char spur_str[16];
    char unhd_str[16];
    if (row->info.count < 1) return; /* nothing to report */

    format_u64_compact(cnt_str, sizeof(cnt_str), row->info.count);
    format_u64_compact(spur_str, sizeof(spur_str), row->info.spurious);
    format_u64_compact(unhd_str, sizeof(unhd_str), row->info.unhandled);

    const char *state = row->info.registered ? "ACT" : "---";
    if (row->irq == 2) state = "CSK"; /* cascade line on 8259 PIC */

    kprintf("  └─[IRQ%02d vec=0x%02x %s] ",
            row->irq,
            (unsigned)(PIC_VECTOR_BASE + row->irq),
            state);

    draw_irq_activity_bar(&row->info, max_count, cols);

    kprintf(" %7s hits (sp:%s un:%s)\n",
            cnt_str,
            spur_str,
            unhd_str);
}

void loop_display_exception_table(void) {
    kprintf("CPU Exception Vectors (0x00..0x1F)\n");
    kprintf("  ┐ Vectors: 32 architectural slots\n");
    kprintf("  └───────────────────────────────────────────────────────────────────────────────────┐\n");

    for (int v = 0; v < 32; v++) {
        kprintf("  └─[0x%02x] %-30s err=%s\n",
                (unsigned)v,
                isr_exception_name(v),
                isr_has_error_code(v) ? "yes" : "no ");
    }
    kprintf("\n");
}

void loop_display_interrupt_table(void) {
    struct irq_view_row rows[VIRQ_COUNT];
    uint64_t total_hits = 0;
    uint64_t total_spur = 0;
    uint64_t total_unhd = 0;
    uint64_t max_hits = 0;
    size_t active_lines = 0;

    for (int i = 0; i < VIRQ_COUNT; i++) {
        rows[i].irq = i;
        rows[i].info = irq_get_info(i);

        if (rows[i].info.registered) active_lines++;
        total_hits += rows[i].info.count;
        total_spur += rows[i].info.spurious;
        total_unhd += rows[i].info.unhandled;
        if (rows[i].info.count > max_hits) {
            max_hits = rows[i].info.count;
        }
    }

    char hits_str[16];
    char spur_str[16];
    char unhd_str[16];
    format_u64_compact(hits_str, sizeof(hits_str), total_hits);
    format_u64_compact(spur_str, sizeof(spur_str), total_spur);
    format_u64_compact(unhd_str, sizeof(unhd_str), total_unhd);
    kprintf("  ┬ Active %zu/%d, Total %s, Spurious %s, Unhandled %s, Base 0x%02x\n",
            active_lines, VIRQ_COUNT, hits_str, spur_str, unhd_str,(unsigned)PIC_VECTOR_BASE);
    for (int i = 0; i < VIRQ_COUNT; i++) {
        draw_irq_row(&rows[i], max_hits, VIRQ_BAR_W);
    }
    kprintf("  └───────────────────────────────────────────────────────────────────────────────────┐\n");
}

/* shell back-end */
int cmd_loop_info_fn(const struct cmd_args *a) {
    (void)a;
    loop_display_status();
    loop_display_interrupt_table();
    return CMD_OK;
}
