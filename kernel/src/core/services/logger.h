#ifndef CORE_SERVICES_LOGGER_H
#define CORE_SERVICES_LOGGER_H

#include <stdarg.h>
#include <stddef.h>

/* codebase: 0.4.0 */

#define LOGGER_MAX_SIZE 256u

bool log_open(const char *path);
bool log_close(void);
int log_write(const char *fmt, ...);
size_t log_last_line(char *dst, size_t cap);

#endif
