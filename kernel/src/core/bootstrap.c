#include <stddef.h>
#include <stdint.h>
#include <limine.h>

#include <lib/seed.h>
#include <lib/random.h>
#include <lib/string.h>
#include <lib/math.h>

#include <core/version.h>

#include <core/arch/cpu.h>

#include <core/dev/console.h>
#include <core/dev/keyboard.h>
#include <core/dev/mouse.h>
#include <core/dev/timer.h>
#include <core/dev/pci.h>
#include <core/dev/rtc.h>
#include <core/dev/catalog.h>

#include <core/kprintf.h>
#include <core/klog.h>
#include <core/shell.h>
#include <core/ext.h>
#include <core/cmd.h>
#include <core/bus.h>
#include <core/loop.h>
#include <core/bootstrap.h>

#include <core/services/logger.h>
#include <core/services/terminal.h>
#include <core/services/cronjob.h>
#include <core/services/display.h>
#include <core/services/mmio.h>

#include <core/network/net.h>
#include <core/network/e1000e.h>

/* bootstrap.h: final approach for kernel
 *
 * kmain
 *   ├─ Stage 1: boot_protocol_ok
 *   │           └─ klog → serial → gdt → idt → pmm → vmm → heap → pic → timer → cpu_sti → vfs → rtc
 *   ├─ Stage 2: bootstrap (this codebase), false means PANIC in kmain
 *   │           ├─ log_open(kernel.log) → print_bootstrap_info()
 *   │           ├─ load_peripherals()  display, terminal, keyboard, mouse, tasks (fatal)
 *   │           ├─ load_libraries()    sse, seed, random, cron
 *   │           ├─ load_pci()          pci, catalog, network, mmio, icmp, icmp-chat (experimental)
 *   │           ├─ bus_init() → ext_init_all() → cmd_selfcheck()
 *   │           └─ shell_init() → welcome
 *   └─ Stage 3: loop_run(cpu_sti_hlt)
 */

/* codebase: 0.4.0 */


/* inspections */
static bool g_bootstrap_lock = false;
static bool g_dmuxer_seen    = false;
static bool g_kbd_seen       = false;
static bool g_mouse_seen     = false;
static bool g_fb_seen        = false;
static bool g_net_seen       = false;

bool machine_has_mouse(void)    { return g_mouse_seen; }
bool machine_has_kbd(void)      { return g_kbd_seen; }
bool machine_has_fb(void)       { return g_fb_seen; }
bool machine_has_display(void)  { return g_dmuxer_seen; }
bool machine_has_network(void)  { return g_net_seen; }

/* ********************************************************************** */
/* Primary kernel tasks
 *
 * Task(ctx, budget) contract:
 *   - Do at most `budget` units of work, in thread context, never block;
 *   - Return units consumed; < budget means drained (task goes to sleep),
 *   - A slow (>= budget) task means cut off (task stays ready).
 */

static uint32_t run_drain(void *ctx, uint32_t budget) {
    (void)ctx;
    /* patch note: drainers are not gated by design! */
    uint32_t processed = timer_drain();
    return (processed < budget) ? processed : budget;
}

static uint32_t run_display(void *ctx, uint32_t budget) {
    (void)ctx;
    char c = 0;
    uint32_t processed = 0;
    enum kbd_event ev;

    while (processed < budget && (ev = kbd_poll(&c)) != KBD_NONE) {
        display_key(ev, c);     /* pass the real event type through */
        processed++;
    }
    return processed;
}

static uint32_t run_mouse(void *ctx, uint32_t budget) {
    (void)ctx;
    if (!g_mouse_seen) return 0;
    const struct limine_framebuffer *fb = display_fb();
    if (!fb) return 0;

    struct mouse_event ev;
    mouse_state_t  *m         = mouse_state();
    uint32_t        processed = 0;
    bool            moved     = false;

    while (processed < budget && mouse_poll(&ev)) {
        int32_t nx = math_clamp(m->x + ev.dx, fb->width);
        int32_t ny = math_clamp(m->y + ev.dy, fb->height);
        if (nx != m->x || ny != m->y) moved = true;
        m->x = nx;
        m->y = ny;
        m->buttons = ev.buttons;
        m->valid = true;
        processed++;
    }

    if (moved) display_pointer_move(m->x, m->y);
    return processed;
}

/* hardcoded essential tasks for the kernel to operate properly */
static struct task g_tasks_table[] = {
    { .name = "Timers",  .run = run_drain,   .budget = 128, .period = 5  },
    { .name = "Mouse",   .run = run_mouse,   .budget = 256, .period = 8  },
    { .name = "Display", .run = run_display, .budget = 512, .period = 16 }
};

/* cron example every-minute */
static uint64_t cron_sanity_counter = 0;
static void cron_sanity_check(void *ctx) { (void)ctx; cron_sanity_counter++; }
struct cronjob_entry cron_m_clock = {
    .name     = "every-minute-test",
    .minute   = UINT64_MAX,  .hour     = UINT32_MAX, .dom = UINT32_MAX,
    .month    = UINT16_MAX,  .dow      = UINT8_MAX,
    .dom_star = true,        .dow_star = true,
    .action   = cron_sanity_check,
};

/* ********************************************************************** */
/* stages */

static void print_bootstrap_info(void) {
    const struct cpu_info *cpu = cpu_probe();
    uint64_t tsc_hz = cpu_tsc_hz();
    log_write("-----------------------------------------------------------\n");
    log_write("kernel           : %s-%s [%s]\n", SYM_BOOTNAME, SYM_VERSION, SYM_VERSION_INFO);
    log_write("machine          : %s (%s)\n", cpu->vendor, cpu->brand);
    log_write("threads per core : %u\n", (unsigned)cpu->threads_per_core);
    log_write("virtualised      : %s\n", cpu_is_virtualised() ? "true" : "false");
    log_write("TSC              : %luHz (%s)\n", (unsigned long)tsc_hz, cpu_tsc_source_name());
    log_write("-----------------------------------------------------------\n");
}

/* report to both sinks, always returns false */
static bool boostrap_report(const char *context) {
    klog_error("bootstrap.h: %s\n", context);
    log_write("bootstrap.h: %s\n", context);
    return false;
}

/* Peripherals: framebuffer, terminal, keyboard (required) and mouse (optional) */
static bool load_peripherals(void) {
    log_write("bootstrap.h: load_peripherals() starting...\n");

    /* display muxer owns the framebuffer; must come before any channel */
    g_dmuxer_seen = display_init();
    if (!g_dmuxer_seen) return boostrap_report("no usable framebuffer");
    log_write("bootstrap.h: display muxer is enabled\n");

    /* terminal, registers as DISPLAY_CONSOLE (id 0), owns text rendering */
    g_fb_seen = term_init();
    if (!g_fb_seen) return boostrap_report("no terminal detected");
    log_write("bootstrap.h: terminal is enabled\n");

    g_kbd_seen = kbd_init();
    if (!g_kbd_seen) return boostrap_report("no PS/2 keyboard detected");
    log_write("bootstrap.h: PS/2 keyboard is enabled\n");

    /* mouse, optional */
    g_mouse_seen = mouse_init();
    if (g_mouse_seen) {
        mouse_state_t *m = mouse_state();
        const struct limine_framebuffer *fb = display_fb();
        m->x = (int32_t)(fb->width  / 2);
        m->y = (int32_t)(fb->height / 2);
    } else {
        klog_warning("bootstrap.h: no PS/2 mouse detected, skipping...\n");
        log_write("bootstrap.h: no PS/2 mouse detected\n");
    }

    /* prime tasks */
    size_t total = sizeof g_tasks_table / sizeof g_tasks_table[0];
    log_write("bootstrap.h: re-arming %lu tasks..\n", (unsigned long)total);
    for (size_t i = 0; i < total; i++) {
        if (!loop_add(&g_tasks_table[i])) {
            klog_error("bootstrap.h: loop_add(%s) failed\n", g_tasks_table[i].name);
            log_write("bootstrap.h: loop_add(%s) failed\n", g_tasks_table[i].name);
            return false;
        }
    }
    return true;
}

/* libraries, capability initializers; nothing here is fatal */
static void load_libraries(void) {
    log_write("bootstrap.h: load_libraries()\n");
    /* enable SSE only if (makefile) build flags are set */
    if (CPU_USE_SSE) cpu_feature_enable(CPU_F_SSE);

    /* 64bit seed pool */
    if (seed_init()) {
        rnd16_reset();  /* 16bit prng provider */
        rnd32_reset();  /* 32bit prng provider */
        rnd16_next();   /* warm up */
        rnd32_next();   /* warm up */
    }

    /* cronjob service, depends on CMOS */
    if (SYM_USE_CRON) {
        if (cron_init()) cron_add(&cron_m_clock);
        else (void)boostrap_report("cron_init() failed");
    }
}

static void load_network(void) {
    bool ready  = net_init();
    bool tested = ready && net_selftest();
    g_net_seen  = tested;
    if (!g_net_seen) {
        log_write("bootstrap.h: network not ready (init=%s, selftest=%s)\n",
                  ready ? "ok" : "failed",
                  !ready ? "skipped" : tested ? "ok" : "failed");
    }
}

static void load_pci(void) {
    if (!SYM_USE_PCI) return;
    log_write("bootstrap.h: pci_discover() launching...\n");
    if (!pci_discover()) return;

    pci_catalog_build();
    pci_catalog_report();
    if (SYM_USE_NETWORK) load_network();
    mmio_report();
}

/* ********************************************************************** */
/* interface */

void machine_reboot(void) {
    kprintf("See ya soon!\n");
    cpu_cli(); /* nothing should run between the reset request and the triple-fault fallback  */
    outb(0x64, 0xFE); /* 0xFE = pulse CPU reset line via 8042 */
    /* Reset pulse takes a few cycles */
    for (volatile uint64_t i = 0; i < CPU_REBOOT_WAIT; i++) { __asm__ volatile ("pause"); }
    /* fallback: triple fault */
    struct { uint16_t limit; uint64_t base; } __attribute__((packed)) idtr = { 0, 0 };
    __asm__ volatile ("lidt %0" :: "m"(idtr));
    __asm__ volatile ("int $3");
    __builtin_unreachable();
}

void machine_shutoff(void) {
    kprintf("Bye!\n");
    cpu_halt_forever();
}

bool bootstrap(void) {
    /* primitive mutex */
    if (g_bootstrap_lock) {
        klog_warning("bootstrap.h: bootstrap() is locked\n");
        log_write("bootstrap.h: bootstrap() **locked**\n");
        return false;
    }
    g_bootstrap_lock = true;
    log_open("/kernel.log");
    print_bootstrap_info();

    if (!load_peripherals()) return false;
    load_libraries();
    load_pci();

    log_write("bootstrap.h: bus_init() launching...\n");
    bus_init();

    log_write("bootstrap.h: ext_init_all() launching...\n");
    ext_init_all();
    cmd_selfcheck();
    klog_info("Loading complete, ext=%zu, commands=%zu\n", ext_count(), cmd_count());

    if (!SYM_SHOW_BOOTLOG) kprintf("\x1b[2J\x1b[H");
    shell_init();
    kprintf("Welcome, type 'help' for commands.%s\n", SYM_VERBOSE ? "**[LOG MODE]**" : "");
    return true;
}
