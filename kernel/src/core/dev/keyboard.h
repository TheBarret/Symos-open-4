#ifndef CORE_DEV_KEYBOARD_H
#define CORE_DEV_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>
#include <core/dev/mouse.h>

/* codebase: 0.4.0 */

/* Interrupt-driven PS/2 keyboard driver
 * - LED sync
 * - multi-byte prefix state machine (E0 / E1)
 * - scancode set 1 translation
 * - separate L/R modifier tracking
 * - shared-port routing with mouse.h (AUXBUF handoff)
 */

#define KBD_LOCK_CAPS   0x01
#define KBD_LOCK_NUM    0x02
#define KBD_LOCK_SCROLL 0x04

enum kbd_event {
    KBD_NONE = 0,   /* queue is empty */
    KBD_CHAR,       /* out is a character */
    KBD_SPECIAL,    /* out is an enum kbd_key */
    KBD_UNKNOWN,    /* out is the raw make code */
};

enum kbd_key {
    KBD_KEY_NONE = 0,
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
    KBD_KEY_F1, KBD_KEY_F2, KBD_KEY_F3, KBD_KEY_F4,
    KBD_KEY_F5, KBD_KEY_F6, KBD_KEY_F7, KBD_KEY_F8,
    KBD_KEY_F9, KBD_KEY_F10, KBD_KEY_F11, KBD_KEY_F12,

    KBD_KEY_LSHIFT,
    KBD_KEY_RSHIFT,
    KBD_KEY_LCTRL,
    KBD_KEY_RCTRL,
    KBD_KEY_LALT,
    KBD_KEY_RALT,
    KBD_KEY_LGUI,
    KBD_KEY_RGUI,
    KBD_KEY_MENU,

    KBD_KEY_CAPSLOCK,
    KBD_KEY_NUMLOCK,
    KBD_KEY_SCROLLLOCK,

    KBD_KEY_PRINTSCREEN,
    KBD_KEY_PAUSE,
    KBD_KEY_APPS,       /* never emitted by the driver */

    /* only KP_ENTER is emitted; the other keypad keys arrive as characters or navigation */
    KBD_KEY_KP_0, KBD_KEY_KP_1, KBD_KEY_KP_2, KBD_KEY_KP_3,
    KBD_KEY_KP_4, KBD_KEY_KP_5, KBD_KEY_KP_6, KBD_KEY_KP_7,
    KBD_KEY_KP_8, KBD_KEY_KP_9,
    KBD_KEY_KP_STAR, KBD_KEY_KP_PLUS, KBD_KEY_KP_MINUS,
    KBD_KEY_KP_DOT, KBD_KEY_KP_SLASH, KBD_KEY_KP_ENTER,

    KBD_KEY_TAB,        /* Tab, Enter, Backspace, Space arrive as characters */
    KBD_KEY_ENTER,
    KBD_KEY_BACKSPACE,
    KBD_KEY_SPACE,
};

void kbd_irq(void *ctx);
void ps2_drain(void);
void kbd_inject_byte(uint8_t b);
bool kbd_feed(uint8_t data);
bool kbd_init(void);
void kbd_reset(void);
char kbd_getchar(void);
enum kbd_event kbd_poll(char *out);
enum kbd_event kbd_wait(char *out);

/* Query current modifier / lock state */
uint8_t kbd_modifiers(void);     /* 1=LShift 2=RShift 4=LCtrl 8=RCtrl 16=LAlt 32=RAlt 64=LGui 128=RGui */
uint8_t kbd_locks(void);         /* KBD_LOCK_* bitmask */
const char *kbd_key_name(int key);

struct port_input {
    const char *name;
    enum kbd_event (*poll)(char *out);
    char (*getchar)(void);
    enum kbd_event (*wait)(char *out);

    bool     (*mouse)(struct mouse_event *out);
};

#endif
