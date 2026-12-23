#ifndef CORE_DEV_MOUSE_H
#define CORE_DEV_MOUSE_H

#include <stdbool.h>
#include <stdint.h>

/* codebase: 0.4.0 */

/* Interrupt-driven PS/2 mouse driver (IRQ12), wheel aware.
 * Shares the 8042 data port with keyboard.c; routing is by STATUS_AUXBUF:
 *   AUXBUF set   -> mouse_feed()
 *   AUXBUF clear -> kbd_inject_byte()
 */

#define MOUSE_BTN_LEFT   0x01
#define MOUSE_BTN_RIGHT  0x02
#define MOUSE_BTN_MIDDLE 0x04

struct mouse_event {
    int16_t dx;
    int16_t dy;
    int8_t  wheel;
    uint8_t buttons;
};

/* live mouse state, written by run_mouse (bootstrap.c), read by canvas/widgets.
 * Writer discipline: only run_mouse writes; readers take a snapshot. */
typedef struct mouse_state {
    int32_t x, y;
    uint8_t buttons;
    bool    valid;
} mouse_state_t;

mouse_state_t *mouse_state(void);

/* IRQ12 handler: aux bytes -> mouse_feed, keyboard bytes -> kbd_inject_byte. */
void mouse_irq(void *ctx);

bool mouse_init(void);
bool mouse_poll(struct mouse_event *out);
void mouse_feed(uint8_t byte);

#endif
