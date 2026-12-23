#include <stdarg.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/dev/vfs.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/dev/timer.h>
#include <core/services/logger.h>

/* codebase: 0.4.0 */
static bool              e_verbose = SYM_VERBOSE; /* very verbose, log mode */
static bool              e_warned = false;
static bool              e_open = false;
static struct vfs_file  *e_node = NULL;
static char              log_buffer[LOGGER_MAX_SIZE];

bool log_open(const char *path) {
    e_node = vfs_open(path, VFS_O_WRONLY | VFS_O_CREAT | VFS_O_APPEND);
    if (e_node == NULL) {
        e_open = false;
        return false;
    }
    e_open = true;
    /* stamp the open event too; goes through the same path as everything else */
    log_write("log_open(path=%s)\n", path);
    return true;
}

static bool log_isvalid(void) {
    if (!e_open || !e_node)
        return false;

    struct vfs_stat st;
    if (vfs_stat("/kernel.log", &st) != 0)
        return false;                 /* path gone — node is dead, writes go nowhere */
    if (st.type != VFS_FILE)
        return false;                 /* path replaced by a directory or something */

    return true;
}

bool log_close(void) {
    if (!e_open) return false;
    vfs_close(e_node);
    e_open = false;
    e_node = NULL;
    return true;
}

int log_write(const char *fmt, ...) {

    if (!log_isvalid()) {
        if (!e_warned) {
            klog_error("logger.c: file node disappeared\n");
            log_close();
            e_warned = true;
        }
        return -1;
    }

    /* stamp */
    int off = ksnprintf(log_buffer, sizeof log_buffer,
                        "[%lu] ", (unsigned long)timer_ticks());
    if (off < 0) return -1;
    if (off >= (int)sizeof log_buffer) off = sizeof log_buffer - 1;

    /* formatter */
    va_list ap;
    va_start(ap, fmt);
    int body = kvsnprintf(log_buffer + off, sizeof log_buffer - (size_t)off, fmt, ap);
    va_end(ap);

    if (body < 0) return -1;
    size_t total = (size_t)off + (size_t)body;
    if (total >= sizeof log_buffer) {
        total = sizeof log_buffer - 1;
        log_buffer[total - 1] = '~';   /* visible truncation marker */
    }
    /* verbosity switch */
    if (e_verbose) {  kprintf("%s", log_buffer);  }

    long w = vfs_write(e_node, log_buffer, total);
    return (w == (long)total) ? 0 : -1;
}

/* Copy the most recent complete line (without the trailing '\n') into dst.
 * Returns the number of bytes written (0 if no line is available).
 * Safe to call from any task context; does no I/O. */
size_t log_last_line(char *dst, size_t cap) {
    if (!dst || cap == 0) return 0;

    if (!e_open || !e_node) { dst[0] = '\0'; return 0; }

    /* log_buffer holds "[ticks] ...body\n" for the last write; find the
     * last '\n' and treat everything between the previous '\n' and it as
     * the line. For the common single-line case this is the whole buffer. */
    size_t len = 0;
    while (len < sizeof log_buffer && log_buffer[len] != '\0') len++;
    /* trim trailing newline(s) */
    while (len > 0 && (log_buffer[len - 1] == '\n' || log_buffer[len - 1] == '\r')) len--;
    if (len == 0) { dst[0] = '\0'; return 0; }

    /* take the last physical line only */
    size_t start = 0;
    for (size_t i = len; i-- > 0; ) {
        if (log_buffer[i] == '\n') { start = i + 1; break; }
    }
    size_t n = len - start;
    if (n >= cap) n = cap - 1;
    memcpy(dst, log_buffer + start, n);
    dst[n] = '\0';
    return n;
}
