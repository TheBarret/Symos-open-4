#include <stddef.h>
#include <stdint.h>
#include <limine.h>

#include <lib/seed.h>
#include <lib/random.h>
#include <lib/string.h>
#include <lib/measure.h>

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
#include <core/panic.h>
#include <core/shell.h>
#include <core/ext.h>
#include <core/cmd.h>
#include <core/bus.h>
#include <core/loop.h>
#include <core/bootstrap.h>

#include <core/services/logger.h>
#include <core/services/terminal.h>
#include <core/services/comp.h>
#include <core/services/cronjob.h>


/* bootstrap.h: final approach for kernel
 *
 * kmain
 *   ├─ Stage 1: boot_protocol_ok
 *   |                ↳ → klog → serial → gdt → idt → pmm → vmm → heap → [pic → timer → cpu_sti → vfs → rtc]
 *   ├─ Stage 2: machine_bootstrap (this codebase)
 *   │           ├─ log_open(kernel.log)
 *   │           ├─ load_peripherals()
 *   │           ├─ load_terminal()
 *   │           ├─ load_libraries()
 *   │           ├─ pci_discover() → catalog_build()
 *   │           ├─ load_bus() → bus_init()
 *   │           ├─ load_composite() → comp_screen_init()
 *   │           ├─ ext_init_all()
 *   │           └─ cmd_selfcheck()
 *   └─ Stage 3: machine_welcome → machine_can_run → loop_run(cpu_sti_hlt)
 *
 */

/* codebase: 0.4.0 */

/* shortcuts */
static bool g_bootstrap_lock = false;
static bool g_kbd_seen = false;
static bool g_mouse_seen = false;
static bool g_fb_seen = false;
static bool g_comp_seen = false;

bool machine_has_mouse(void) { return g_mouse_seen; }
bool machine_has_kbd(void) { return g_kbd_seen; }
bool machine_has_fb(void) { return g_fb_seen; }
bool machine_has_comp(void) { return g_comp_seen; }

/* pointer state, in framebuffer pixels */
const struct limine_framebuffer *g_screen_buffer;

/* helpers */

static int32_t clamp(int32_t v, uint64_t size) {
    if (v < 0) return 0;
    if (v >= (int32_t)size) return (int32_t)size - 1;
    return v;
}


/* Primary kernel tasks, period & budget schemes:
 *
 * Approximated deltas at 1000 Hz:
 * 16 ticks    : 0.625 Hz (every 1.6 seconds)
 * 33 ticks    : 0.30 Hz  (every 3.3 seconds)
 * 50 ticks    : 0.20 Hz  (every 5.0 seconds)
 * 100 ticks   : 0.10 Hz  (every 10.0 seconds)
 * 450 ticks   : 0.022 Hz (every 45.0 seconds)
 *
 * Task(ctx, budget) contract:
 *   - Do at most `budget` units of work, in thread context, never block;
 *   - Return units consumed; < budget means drained (task goes to sleep),
 *   - A slow (>= budget) task means cut off (task stays ready).
 *
 * Recommended:
 * • Timers (10 -> 1 or 5 ticks):
 *   If this drains a timer queue or updates system time,
 *   running it every 1 ms (1000 Hz) or 5 ms (200 Hz) prevents timer drift and missed deadlines.
 *   Because draining a queue is usually fast, lower the budget to 64–128 cycles so it doesn't block input.
 * • Mouse (20 -> 8 or 16 ticks):
 *   Standard USB/PS2 mouse polling runs at 125 Hz (8 ms),
 *   or 62.5 Hz (16 ms)—matching the 60 FPS frame interval from your first table.
 *   Dropping from 20 to 8 or 16 makes cursor movement noticeably smoother. Keep the budget moderate (128–256 cycles).
 * • Shell (30 -> 33 or 50 ticks):
 *   Humans rarely notice a 30 ms vs. 50 ms delay when typing in a terminal.
 *   Moving the shell to 33 ticks (~30 Hz) or 50 ticks (20 Hz) frees up CPU headroom for the mouse and timers.
 *   Keep its budget high (256–512 cycles) since parsing commands or printing text takes more work.
 *
 */

static uint32_t run_drain(void *ctx, uint32_t budget) {
    (void)ctx;
    uint32_t processed = timer_drain();
    return (processed < budget) ? processed : budget;
}

static uint32_t run_shell(void *ctx, uint32_t budget) {
    (void)ctx;
    uint32_t processed = 0;
    char c = 0;
    while (processed < budget && kbd_poll(&c) == KBD_CHAR) {
        shell_tick(c);
        processed++;
    }
    return processed;
}

static uint32_t run_mouse(void *ctx, uint32_t budget) {
    (void)ctx;
    if (!g_screen_buffer) return 0;

    struct mouse_event ev;
    mouse_state_t  *m           = mouse_state();
    uint32_t        processed   = 0;
    bool            moved       = false;

    while (processed < budget && mouse_poll(&ev)) {
        int32_t nx = clamp(m->x + ev.dx, g_screen_buffer->width);
        int32_t ny = clamp(m->y + ev.dy, g_screen_buffer->height);
        if (nx != m->x || ny != m->y) moved = true;
        m->x = nx;
        m->y = ny;
        m->buttons = ev.buttons;
        m->valid = true;
        processed++;
    }

    if (moved) { term_cursor_move(m->x, m->y); }
    return processed;
}


/* hardcoded essential tasks for the kernel to operate properly */
static struct task g_tasks_base[] = {
    { .name = "Timers",   .run = run_drain, .budget = 128, .period = 5  }, // 200 Hz (5 ms)
    { .name = "Shell",    .run = run_shell, .budget = 512, .period = 33 }, // ~30 Hz (33 ms)
};
/* mouse is considered optional, bootstrap will grab mouse task if its detected */
static struct task g_task_mouse = { .name = "Mouse",    .run = run_mouse, .budget = 256, .period = 8  }; // 125 Hz (8 ms)


/* Peripherals: framebuffer, keyboard (required) and mouse (optional) */

static void load_peripherals(void) {
    log_write("bootstrap.h: load_peripherals() starting...\n");

    /* terminal */
    g_fb_seen = term_init();                /* terminal framebuffer console */
    if (!g_fb_seen) {
        klog_error("no terminal detected, halting...\n");
        cpu_halt_forever();
    } else {
        g_screen_buffer = term_get_fb();
        log_write("bootstrap.h: terminal is enabled\n");
    }
    /* keyboard */
    if (!g_kbd_seen) g_kbd_seen = kbd_init();
    if (!g_kbd_seen) {
        klog_error("no PS/2 keyboard detected, halting...\n");
        cpu_halt_forever();
    } else {
        log_write("bootstrap.h: PS/2 keyboard is enabled\n");
    }
    /* mouse */
    if (!g_mouse_seen) g_mouse_seen = mouse_init();
    if (!g_mouse_seen) {
        klog_warning("no PS/2 mouse detected, skipping...\n");
        log_write("bootstrap.h: no PS/2 mouse detected\n");
    } else {
        if (g_screen_buffer) {
            mouse_state_t *m = mouse_state();
            m->x = (int32_t)(g_screen_buffer->width / 2);
            m->y = (int32_t)(g_screen_buffer->height / 2);
            if (!loop_add(&g_task_mouse)) {
                klog_warning("bootstrap.h: loop_add(%s) failed\n", g_task_mouse.name);
            } else {
                log_write("bootstrap.h: PS/2 mouse is enabled\n");
            }
        }
    }
}

/* returns true if everything is ready to be primed */
static bool bootstrap_primed(void) { return (g_kbd_seen && g_fb_seen); }


/* CPU info */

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
    log_write("MAX LOG BUFFER   = %u\n", (unsigned)CONSOLE_LOG_SIZE);
    log_write("MAX TASKS        = %u\n", (unsigned)LOOP_MAX_TASKS);
    log_write("MAX PMM          = %u\n", (unsigned)PMM_PAGE_SIZE);
    log_write("MAX VMM          = %u\n", (unsigned)VMM_PAGE_SIZE);
    log_write("MAX BUS DEVICES  = %u\n", (unsigned)BUS_MAX_DEVICES);
    log_write("MAX PCI DEVICES  = %u\n", (unsigned)PCI_MAX_DEVICES);

}


/* libraries, capability initializers */

static void load_libraries(void) {
    log_write("bootstrap.h: load_libraries()\n");
    /* enable SSE only if (makefile) build flags are set */
    if (CPU_USE_SSE) { cpu_feature_enable(CPU_F_SSE); }
     /* 64bit seed pool */
    if (seed_init()) {
        rnd16_reset();  /* 16bit prng provider */
        rnd32_reset();  /* 32bit prng provider */
        rnd16_next();   /* warm up */
        rnd32_next();   /* warm up */
    }
     /* cronjob service, depends on CMOS */
    if (SYM_USE_CRON) {  if (!cron_init()) { klog_error("bootstrap.h: cron_init() failed\n"); } }
}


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
    /* bootstrap should only run once */
    if (g_bootstrap_lock) {
        klog_warning("bootstrap.h: bootstrap() is locked\n");
        log_write("bootstrap.h: bootstrap() **locked**\n");
        return false;
    }

    if (!SYM_SHOW_BOOTLOG) { kprintf("\x1b[2J\x1b[H"); /* clean up */ }
    g_bootstrap_lock = true;    /* seal off bootstrap logic */
    log_open("/kernel.log");
    print_bootstrap_info();
    load_peripherals();         /* kbd, mouse, console */
    load_libraries();           /* discrete library initializers */

    /* PCI */
    if (SYM_USE_PCI) {
        log_write("bootstrap.h: pci_discover() launching...\n");
        if (pci_discover()) {
            pci_catalog_build();    /* analyze devices */
            pci_catalog_report();   /* inspection */
        }
    }

    /* UNIFIED BUS */
    log_write("bootstrap.h: bus_init() launching...\n");
    bus_init();

    /* COMPOSITE RENDER */
    if (SYM_USE_COMP) {
        log_write("bootstrap.h: comp_screen_init() launching...\n");
        g_comp_seen = comp_screen_init();
        if (!g_comp_seen) { klog_warning("compositing renderer is disabled"); }
    }

    /* EXTENSIONS */
    log_write("bootstrap.h: ext_init_all() launching...\n");
    ext_init_all();             /* extension dispatcher */
    cmd_selfcheck();            /* command table, self-test */
    klog_info("Loading complete, ext=%zu, commands=%zu\n", ext_count(), cmd_count());

    /* PRIMERS */
    for (size_t i = 0; i < sizeof g_tasks_base / sizeof g_tasks_base[0]; i++) {
        if (!loop_add(&g_tasks_base[i])) {
            klog_warning("bootstrap.h: loop_add(%s) failed\n", g_tasks_base[i].name);
            return false;
        }
    }
    /* TASKS */
    if (!bootstrap_primed()) {
        klog_error("bootstrap.h: bootstrap_primed() failed\n");
        cpu_halt_forever();
    }

    /* SHELL */
    shell_init();
    kprintf("Welcome, type 'help' for commands.%s\n", SYM_VERBOSE ? "**[LOG MODE]**" : "");
    return true;
}
