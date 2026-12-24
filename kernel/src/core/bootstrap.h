#ifndef CORE_SERVICES_BOOTSTRAP_H
#define CORE_SERVICES_BOOTSTRAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* codebase: 0.4.0 */

bool bootstrap(void);
void machine_shutoff(void);
void machine_reboot(void);
bool machine_has_mouse(void);
bool machine_has_kbd(void);
bool machine_has_fb(void);
bool machine_has_display(void);
#endif
