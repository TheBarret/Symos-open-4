#include <stddef.h>
#include <stdint.h>
#include <lib/string.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/arch/isr.h>
#include <core/dev/keyboard.h>
#include <core/dev/console.h>
#include <core/dev/timer.h>
#include <core/dev/vfs.h>
#include <core/dev/rtc.h>
#include <core/kprintf.h>
#include <core/panic.h>
#include <core/cmd.h>
#include <core/ext.h>
#include <core/bootstrap.h>

/* System-level commands & utilities */

/* codebase: 0.4.0 */

#define U(x) ((unsigned long long)(x))


/*  date and time  */
static int cmd_gettime_fn(const struct cmd_args *a) {
    (void)a;
    rtc_time_t dt;
    uint64_t dt_unit = rtc_get_unixtime();
    rtc_gettime(&dt);
    kprintf("Currently: %u:%u:%u • %u.%u.%u • %llu\n",
           (unsigned)dt.hour,
           (unsigned)dt.minute,
           (unsigned)dt.second,
           (unsigned)dt.day,
           (unsigned)dt.month,
           (unsigned)dt.year,
           (unsigned long long)dt_unit);
    return CMD_OK;
}

/*  version  */

static int cmd_version_fn(const struct cmd_args *a) {
    (void)a;
    kprintf("%s %s-%s\n",SYM_BOOTNAME, SYM_VERSION, SYM_VERSION_INFO);
    return CMD_OK;
}

/*  clear  */

static int cmd_clear_fn(const struct cmd_args *a) {
    (void)a;
    /* ANSI: ESC[2J clears the screen, ESC[H homes the cursor. */
    kprintf("\x1b[2J\x1b[H\n");
    return CMD_OK;
}

/*  halt  */
static int cmd_halt_fn(const struct cmd_args *a) {
    (void)a;
    machine_shutoff();
    return CMD_OK;      /* not reached */
}

/*  reboot  */
static int cmd_reboot_fn(const struct cmd_args *a) {
    (void)a;
    machine_reboot();
    return CMD_OK;      /* not reached */
}



/*  irqs
static int cmd_irqs(const struct cmd_args *a) {
    (void)a;
    kprintf("irq  handler   count        spurious  unhandled\n");
    for (int i = 0; i < 16; i++) {
        struct irq_info in = irq_get_info(i);
        if (!in.registered && in.count == 0 && in.spurious == 0 && in.unhandled == 0)
            continue;
        kprintf("%3d  %-8s  %-11llu  %-8llu  %llu\n", i, in.registered ? "yes" : "-",
                U(in.count), U(in.spurious), U(in.unhandled));
    }
    return 0;
}
SYM_COMMAND(irqs    , "", "IRQ interrupt status", cmd_irqs);
 */

/*  uptime */

static int cmd_uptime(const struct cmd_args *a) {
    (void)a;
    uint64_t ms = uptime_ms();
    kprintf("uptime %llu.%03llu seconds (%llu ms) %llu ticks @ %uHz\n",
            U(ms / 1000), U(ms % 1000), U(ms), U(timer_ticks()), timer_hz());
    return 0;
}

/* help */
static int cmd_help(const struct cmd_args *a) {
    /* No argument: list every registered command with its one-line help. */
    if (a->argc == 0) {
        size_t n = cmd_count();
        kprintf("%zu command%s:\n", n, n == 1 ? "" : "s");
        for (size_t i = 0; i < n; i++) {
            const struct sym_cmd *c = cmd_at(i);
            kprintf("  %-14s %s\n", c->name, c->help);
        }
        return CMD_OK;
    }

    /* One or more names: print the info block for each. */
    int rc = CMD_OK;
    for (int i = 0; i < a->argc; i++) {
        const struct sym_cmd *c = cmd_find(a->argv[i]);
        if (!c) {
            kprintf("%s: no such command\n", a->argv[i]);
            rc = 1;
            continue;
        }
        kprintf("%s — %s\n", c->name, c->help);
        cmd_print_usage(c);
    }
    return rc;
}

SYM_COMMAND(date , "", "Display time and date", cmd_gettime_fn);
SYM_COMMAND(version , "", "Display kernel version", cmd_version_fn);
SYM_COMMAND(clear   , "", "Clear screen (ANSI)", cmd_clear_fn);
SYM_COMMAND(halt    , "", "Halt Machine (shutdown)", cmd_halt_fn);
SYM_COMMAND(reset    , "", "Reboot Machine", cmd_reboot_fn);
SYM_COMMAND(uptime  , "", "Time since boot", cmd_uptime);
SYM_COMMAND(help    , "[command:str...]", "List all commands or inspect with help <cmd>", cmd_help);

/* Ramfs operations */

/* current path */
static char current_cwd[VFS_PATH_MAX] = "/";

/* Helper to resolve absolute or relative paths */
static void resolve_path(const char *input, char *output, size_t max_len) {
    if (!input || input[0] == '\0') {
        strncpy(output, current_cwd, max_len);
        output[max_len - 1] = '\0';
        return;
    }

    if (input[0] == '/') {
        // Absolute path
        strncpy(output, input, max_len);
        output[max_len - 1] = '\0';
    } else {
        // Relative path
        strncpy(output, current_cwd, max_len);
        output[max_len - 1] = '\0';
        size_t len = strlen(output);
        if (len > 1 && output[len - 1] != '/') {
            if (len + 1 < max_len) {
                output[len] = '/';
                output[len + 1] = '\0';
            }
        }
        strncat(output, input, max_len - strlen(output) - 1);
    }
}

/* list (ls) */
static int cmd_list_fn(const struct cmd_args *a) {
    char path[VFS_PATH_MAX];
    const char *target = (a->argc > 0) ? a->argv[0] : "";
    resolve_path(target, path, sizeof(path));

    struct vfs_stat st;
    if (vfs_stat(path, &st) < 0 || st.type != VFS_DIR) {
        kprintf("list: %s: No such directory\n", path);
        return 1;
    }

    kprintf("Directory: %s\n", path);
    size_t iter = 0;
    char name[VFS_NAME_MAX + 1];

    while (vfs_readdir(path, &iter, name)) {
        char subpath[VFS_PATH_MAX];
        strcpy(subpath, path);
        size_t slen = strlen(subpath);
        if (slen > 1 && subpath[slen - 1] != '/') {
            subpath[slen] = '/';
            subpath[slen + 1] = '\0';
        }
        strcat(subpath, name);
        struct vfs_stat subst;
        if (vfs_stat(subpath, &subst) == 0) {
            if (subst.type == VFS_DIR) {
                kprintf("   <DIR> %s\n", name);
            } else {
                kprintf("   %6lu %s\n", (unsigned long)subst.size, name);
            }
        } else {
            kprintf("   %s\n", name);
        }
    }
    return CMD_OK;
}

/* cd */
static int cmd_cd_fn(const struct cmd_args *a) {
    if (a->argc == 0) {
        kprintf("%s\n", current_cwd);
        return CMD_OK;
    }

    char path[VFS_PATH_MAX];
    resolve_path(a->argv[0], path, sizeof(path));

    struct vfs_stat st;
    if (vfs_stat(path, &st) < 0) {
        kprintf("cd: can't find '%s'\n", path);
        return 1;
    }
    if (st.type != VFS_DIR) {
        kprintf("cd: %s is a file\n", path);
        return 1;
    }

    strcpy(current_cwd, path);
    return CMD_OK;
}

/* cat */
static int cmd_cat_fn(const struct cmd_args *a) {
    if (a->argc == 0) {
        kprintf("cat: argument missing\n");
        return 1;
    }
    char path[VFS_PATH_MAX];
    resolve_path(a->argv[0], path, sizeof(path));
    struct vfs_file *f = vfs_open(path, VFS_O_RDONLY);
    if (!f) {
        kprintf("cat: can't open file '%s'\n", path);
        return 1;
    }
    char buf[4096]; //4kb cap
    long n;
    while ((n = vfs_read(f, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        kprintf("%s", buf);
    }
    kprintf("\n");
    vfs_close(f);
    return CMD_OK;
}



/* rm */
static int cmd_rm_fn(const struct cmd_args *a) {
    if (a->argc == 0) {
        kprintf("rm: argument missing\n");
        return 1;
    }

    char path[VFS_PATH_MAX];
    resolve_path(a->argv[0], path, sizeof(path));

    if (vfs_unlink(path) < 0) {
        kprintf("rm: could not remove '%s'\n", path);
        return 1;
    }
    return CMD_OK;
}

SYM_COMMAND(ls  , "[path:str]",  "Ramfs: List directory", cmd_list_fn);
SYM_COMMAND(cd  , "[path:str]",  "Ramfs: Change directory", cmd_cd_fn);
SYM_COMMAND(cat , "<file:str>",  "Ramfs: Concatenate file contents", cmd_cat_fn);
SYM_COMMAND(rm  , "<file:str>",  "Ramfs: Remove file or directory", cmd_rm_fn);

/* extension greeter */
static int system_ext_init(void) { return 0; }
SYM_EXTENSION(system, system_ext_init, EXT_PRIO_SERVICE);
