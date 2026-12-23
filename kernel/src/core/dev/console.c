#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/bus.h>
#include <core/dev/console.h>


/* console driver */

/* codebase: 0.4.0 */

static const struct port_output *consoles[CONSOLE_MAX_SUBS];
static size_t console_count;

/* Ring buffer for retaining recent kernel log history. */
static char log_buf[CONSOLE_LOG_SIZE];
static size_t log_head;
static bool log_wrapped;

int console_register(const struct port_output *sink) {
    if (sink == NULL) { return CONSOLE_INVALID; }
    if (console_count >= CONSOLE_MAX_SUBS) { return CONSOLE_FULL; }
    consoles[console_count++] = sink;
    /* replay retained history, oldest bytes first. */
    if (log_wrapped) { sink->write(log_buf + log_head, CONSOLE_LOG_SIZE - log_head); }
    sink->write(log_buf, log_head);
    return CONSOLE_OK;
}

void console_write(const char *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        log_buf[log_head] = buf[i];
        if (++log_head == CONSOLE_LOG_SIZE) {
            log_head = 0;
            log_wrapped = true;
        }
    }
    for (size_t i = 0; i < console_count; i++) { consoles[i]->write(buf, len); }
}

void console_putc(char value) { console_write(&value, 1); }

size_t console_snapshot(char *out, size_t cap) {
    if (cap == 0) return 0;
    size_t n = 0;
    size_t start = log_wrapped ? log_head : 0;
    size_t count = log_wrapped ? CONSOLE_LOG_SIZE : log_head;
    for (size_t i = 0; i < count && n + 1 < cap; i++) {
        out[n++] = log_buf[(start + i) % CONSOLE_LOG_SIZE];
    }
    out[n] = '\0';
    return n;
}
