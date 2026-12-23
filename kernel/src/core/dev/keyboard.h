#ifndef CORE_DEV_KEYBOARD_H
#define CORE_DEV_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>
#include <core/dev/mouse.h>


/* codebase: 0.4.0 */

/* Interrupt-driven PS/2 keyboard driver
 * - LED sync
 * - multi-byte prefix state machine
 * - extended release tracking
 * - shared-port routing with mouse.h (AUXBUF handoff)
 */

#define KBD_LOCK_CAPS   0x01
#define KBD_LOCK_NUM    0x02
#define KBD_LOCK_SCROLL 0x04

enum kbd_event {
    KBD_NONE = 0,
    KBD_CHAR,
    KBD_SPECIAL,
    KBD_UNKNOWN,
};

enum kbd_key {
    KBD_KEY_UP = 1,
    KBD_KEY_DOWN,
    KBD_KEY_LEFT,
    KBD_KEY_RIGHT,
    KBD_KEY_HOME,
    KBD_KEY_END,
    KBD_KEY_PGUP,
    KBD_KEY_PGDN,
    KBD_KEY_INSERT,
    KBD_KEY_DELETE,
    KBD_KEY_ESC,
    KBD_KEY_F1,
    KBD_KEY_LSHIFT,
    KBD_KEY_RSHIFT,
    KBD_KEY_LCTRL,
    KBD_KEY_RCTRL,
    KBD_KEY_LALT,
    KBD_KEY_RALT,
    KBD_KEY_CAPSLOCK,
    KBD_KEY_NUMLOCK,
    KBD_KEY_SCROLLLOCK,
    KBD_KEY_PRINTSCREEN,
    KBD_KEY_PAUSE,
};

void ps2_irq(void *ctx);
void ps2_drain(void);
void kbd_inject_byte(uint8_t b); /* Push a byte RECEIVED from the controller into the keyboard ring.
                                    called from ps2_irq() and from mouse_drain() for misrouted bytes. */
bool kbd_feed(uint8_t data); /* Write a byte TO the controller (init, LED updates). Returns true on ACK. */
bool kbd_init(void);
void kbd_reset(void);
char kbd_getchar(void);
enum kbd_event kbd_poll(char *out);
enum kbd_event kbd_wait(char *out);

struct port_input {
    const char *name;
    enum kbd_event (*poll)(char *out);
    char (*getchar)(void);
    enum kbd_event (*wait)(char *out);

    /* mouse.h */
    bool     (*mouse)(struct mouse_event *out);
};

#endif
