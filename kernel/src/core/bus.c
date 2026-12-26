#include <stddef.h>
#include <stdint.h>
#include <lib/string.h>
#include <lib/seed.h>
#include <lib/random.h>
#include <lib/string.h>
#include <lib/base64.h>

#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/dev/keyboard.h>
#include <core/dev/mouse.h>
#include <core/dev/console.h>
#include <core/dev/timer.h>
#include <core/dev/vfs.h>
#include <core/dev/rtc.h>
#include <core/dev/pci.h>
#include <core/dev/catalog.h>
#include <core/dev/aux.h>
#include <core/bus.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/version.h>
#include <core/bootstrap.h>
#include <core/services/cronjob.h>
#include <core/services/logger.h>
#include <core/services/comp.h>
#include <core/services/display.h>


/* codebase: 0.4.0 */

static size_t bus_used = 0;
static bool   bus_enabled = false;
static bool   bus_attached = false;
static struct bus_device bus_table[BUS_MAX_DEVICES];


/* helpers */

const struct bus_device *bus_find(const char *name) {
    if (!bus_enabled) return NULL;
    if (name == NULL)
        return NULL;
    for (size_t i = 0; i < bus_used; i++) {
        if (strcmp(bus_table[i].name, name) == 0)
            return &bus_table[i];
    }
    return NULL;
}

const struct bus_device *bus_find_class(enum bus_class class, size_t index) {
    if (!bus_enabled) return NULL;
    if (class == BUS_CLASS_NULL)
        return NULL;
    size_t seen = 0;
    for (size_t i = 0; i < bus_used; i++) {
        if (bus_table[i].class != class)
            continue;
        if (seen == index)
            return &bus_table[i];
        seen++;
    }
    return NULL;
}

const struct bus_device *bus_at(size_t index) {
    if (!bus_enabled) return NULL;
    if (index >= bus_used)
        return NULL;
    return &bus_table[index];
}

/* interface */
bool bus_has(const char *name) {
    if (!bus_enabled) return false;
    return bus_find(name) != NULL;
}

size_t bus_count(void) { return bus_used; }
bool   bus_ready(void) { return bus_enabled; }
int    bus_register(const struct bus_device *dev) {
    if (!bus_enabled) return -1;
    if (dev == NULL || dev->name == NULL || dev->name[0] == '\0')
        return -1;
    if (dev->class == BUS_CLASS_NULL)
        return -1;
    if (dev->ops == NULL)
        return -1;
    if (dev->version != BUS_ABI_VERSION)
        return -1;
    if (bus_used >= BUS_MAX_DEVICES)
        return -1;

    /* first registrant wins. duplicate name is a caller bug. */
    for (size_t i = 0; i < bus_used; i++) {
        if (strcmp(bus_table[i].name, dev->name) == 0)
            return -1;
    }

    /* warn (do not reject) on a second device of the same class;
     * the *_0 accessors will keep returning the first one. */
    if (bus_find_class(dev->class, 0) != NULL)
        klog_error("bus.h: duplicate class %d detected!\n", (int)dev->class);

    bus_table[bus_used] = *dev;
    bus_used++;
    log_write("bus.h: bus_register(class=%u,version=%u,registrant=%s) success\n",
              (unsigned)dev->class, (unsigned)dev->version, dev->name);
    //klog("  •─[bus:%u:%s] registrant success\n", (unsigned)dev->class, dev->name);
    return 0;
}


/* ops structs
 *
 * Each accessor returns the ops pointer of the first device of the matching class or NULL.
 * Only index 0 is exposed; multi-device access goes through bus_find_class() directly.
 */

/* ops: output device */
const struct port_output *std_output(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_OUTPUT, 0);
    return (d != NULL) ? (const struct port_output *)d->ops : NULL;
}
/* ops: input device */
const struct port_input *std_input(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_INPUT, 0);
    return (d != NULL) ? (const struct port_input *)d->ops : NULL;
}
/* ops: timer device */
const struct port_timer *std_timer(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_TIMER, 0);
    return (d != NULL) ? (const struct port_timer *)d->ops : NULL;
}
/* ops: clock device */
const struct port_clock *std_clock(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_CLOCK, 0);
    return (d != NULL) ? (const struct port_clock *)d->ops : NULL;
}
/* ops: storage device */
const struct port_storage *std_storage(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_STORAGE, 0);
    return (d != NULL) ? (const struct port_storage *)d->ops : NULL;
}
/* ops: composite device */
const struct port_comp *std_graphics(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_COMP, 0);
    return (d != NULL) ? (const struct port_comp *)d->ops : NULL;
}
/* ops: aux device */
const struct port_auxiliary *std_aux(void) {
    const struct bus_device *d = bus_find_class(BUS_CLASS_AUXILIARY, 0);
    return (d != NULL) ? (const struct port_auxiliary *)d->ops : NULL;
}



/* bus structures */

/* ********************************************************************** */
/* bus.h hot-wires all `/dev` subsystems to an unified standard convention:
 * - output     : *std_output(void);   (console driver, with multiple sinks)
 * - input      : *std_input(void);    (keyboard/mouse driver)
 * - timer      : *std_timer(void);    (pit driver, programmable interrupts)
 * - clock      : *std_clock(void);    (cmos, RTC driver)
 * - storage    : *std_storage(void);  (ramfs driver)
 * - graphics   : *std_graphics(void); (composite driver)
 * - auxiliary  : *std_aux(void);      (auxiliary functions, utilities)
 */

static const struct port_output output_ops = {
    .name = "console",
    .write = console_write,
};

static const struct port_input input_ops = {
    .name    = "peripherals",
    .poll    = kbd_poll,
    .getchar = kbd_getchar,
    .wait    = kbd_wait,
    .mouse   = mouse_poll,
};

static const struct port_timer timer_ops = {
    .name      = "pit",
    .hz        = timer_hz,
    .ticks     = timer_ticks,
    .uptime_ms = uptime_ms,
    .sleep_ms  = timer_sleep_ms,
    .after     = timer_after,
    .cancel    = timer_cancel,
};

static const struct port_clock rtc_ops = {
    .name         = "cmos",
    .gettime      = rtc_gettime,
    .settime      = rtc_settime,
    .get_unixtime = rtc_get_unixtime,
    .set_unixtime = rtc_set_unixtime,
    .cron         = cron_enabled,
};

static const struct port_storage vfs_ops = {
    .name    = "ramfs",
    .open    = vfs_open,
    .close   = vfs_close,
    .read    = vfs_read,
    .write   = vfs_write,
    .lseek   = vfs_lseek,
    .mkdir   = vfs_mkdir,
    .unlink  = vfs_unlink,
    .stat    = vfs_stat,
    .readdir = vfs_readdir,
};

static const struct port_comp comp_ops = {
    .name            = "graphics",
};

static const struct port_auxiliary aux_ops = {
    .name       = "auxiliary",
    .next16     = rnd16_next,
    .next32     = rnd32_next,
    .bytes      = rnd64_fill,
    .reseed     = seed_refresh,
    .generate   = seed_pop,
    .b64enc_len = base64_encoded_len,
    .b64dec_len = base64_decoded_len,
    .b64enc     = base64_encode,
    .b64dec     = base64_decode,
    .string_len     = strlen,
    .string_cmp     = strcmp,
    .string_ncmp    = strncmp,
    .string_cpy     = strcpy,
    .string_ncpy    = strncpy,
    .string_chr     = strchr,
    .have_mouse     = machine_has_mouse,
    .have_kbd       = machine_has_kbd,
    .have_fb        = machine_has_fb,
    .have_display   = machine_has_display,
    .have_network   = machine_has_network
};


/* bus helpers */

const char *bus_class_name(enum bus_class c) {
    switch (c) {
        case BUS_CLASS_OUTPUT:    return "OUTPUT";
        case BUS_CLASS_INPUT:     return "INPUT";
        case BUS_CLASS_TIMER:     return "TIMER";
        case BUS_CLASS_CLOCK:     return "CLOCK";
        case BUS_CLASS_STORAGE:   return "STORAGE";
        case BUS_CLASS_COMP:      return "GRAPHICS";
        case BUS_CLASS_AUXILIARY: return "AUXILIARY";
        default:                  return "?";
    }
}

const char *ops_name_of(const struct bus_device *d) {
    if (!d || !d->ops) return NULL;
    switch (d->class) {
        case BUS_CLASS_OUTPUT:    return ((const struct port_output *)d->ops)->name;
        case BUS_CLASS_INPUT:     return ((const struct port_input *)d->ops)->name;
        case BUS_CLASS_TIMER:     return ((const struct port_timer *)d->ops)->name;
        case BUS_CLASS_CLOCK:     return ((const struct port_clock *)d->ops)->name;
        case BUS_CLASS_STORAGE:   return ((const struct port_storage *)d->ops)->name;
        case BUS_CLASS_COMP:      return ((const struct port_comp *)d->ops)->name;
        case BUS_CLASS_AUXILIARY: return ((const struct port_auxiliary *)d->ops)->name;
        default:                  return NULL;
    }
}


static bool bus_attach(void) {
    /* console */
    struct bus_device devoutput = {
        .name    = "output",
        .class   = BUS_CLASS_OUTPUT,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &output_ops,
    };
    if (bus_register(&devoutput) != 0) { return false; }
    /* keyboard & mouse */
    struct bus_device devinput = {
        .name    = "input",
        .class   = BUS_CLASS_INPUT,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &input_ops,
    };
    if (bus_register(&devinput) != 0) { return false; }
    /* timer */
    struct bus_device devpit = {
        .name    = "pit",
        .class   = BUS_CLASS_TIMER,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &timer_ops,
    };
    if (bus_register(&devpit) != 0) { return false; }
    /* clock */
    struct bus_device devcmos = {
        .name    = "cmos",
        .class   = BUS_CLASS_CLOCK,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &rtc_ops,
    };
    if (bus_register(&devcmos) != 0) { return false; }
    /* storage */
    struct bus_device devramfs = {
        .name    = "ramfs",
        .class   = BUS_CLASS_STORAGE,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &vfs_ops,
    };
    if (bus_register(&devramfs) != 0) { return false; }
    /* display muxer */
    struct bus_device devdisplay = {
        .name    = "graphics",
        .class   = BUS_CLASS_COMP,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &comp_ops,
    };
    if (bus_register(&devdisplay) != 0) { return false; }
    /* aux */
    struct bus_device devaux = {
        .name    = "auxiliary",
        .class   = BUS_CLASS_AUXILIARY,
        .version = BUS_ABI_VERSION,
        .tag     = seed_pop(SEED_TAG_RND64),
        .ops     = &aux_ops,
    };
    if (bus_register(&devaux) != 0) { return false; }
    return true;
}

static bool bus_reset(void) {
    bus_enabled = false;
    for (size_t i = 0; i < BUS_MAX_DEVICES; i++) {
        bus_table[i].name    = NULL;
        bus_table[i].class   = BUS_CLASS_NULL;
        bus_table[i].version = 0;
        bus_table[i].ops     = NULL;
    }
    bus_used = 0;
    bus_enabled = true;
    bus_attached = bus_attach();
    return bus_attached;
}

/* tail */

bool bus_init(void) {
    bus_reset();
    klog("• BUS      [%s] capacity=%u\n",
        (bus_enabled && bus_attached) ? "OK" : "FAILED", (unsigned)BUS_MAX_DEVICES);
    log_write("bus.h: bus_init(%s, capacity=%u)\n",
        (bus_enabled && bus_attached) ? "OK" : "FAILED", (unsigned)BUS_MAX_DEVICES);
    return (bus_enabled && bus_attached);
}
