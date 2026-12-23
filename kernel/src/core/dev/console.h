#ifndef CORE_DEV_CONSOLE_H
#define CORE_DEV_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* console driver */

/* codebase: 0.4.0 */

/*
 * Console sink interface contract.
 * Sinks must have static lifetime; the console stores pointers, not copies.
 * The write callback must be byte-oriented, non-blocking, and re-entrant.
 */
struct port_output {
    const char *name;
    void (*write)(const char *buf, size_t len);
};

/* Return status codes for console registration operations. */
enum console_status {
    CONSOLE_OK      = 0, /* Sink attached successfully, boot log replayed */
    CONSOLE_FULL    = 1, /* Attachment failed: sink capacity exceeded */
    CONSOLE_INVALID = 2, /* Attachment failed: invalid or NULL sink pointer */
};

/*
 * Registers an output sink. Replays the retained boot log to the sink
 * before appending future outputs.
 */
int console_register(const struct port_output *sink);

/* Writes a byte stream to all registered sinks and appends it to the ring buffer log. */
void console_write(const char *buf, size_t len);

/* Convenience wrapper to write a single character via console_write. */
void console_putc(char value);

/* snapshot tool */
size_t console_snapshot(char *out, size_t cap);

#endif /* CORE_CONSOLE_H */
