#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/arch/isr.h>
#include <core/dev/keyboard.h>
#include <core/dev/mouse.h>
#include <core/dev/timer.h>
#include <core/kprintf.h>
#include <core/klog.h>
#include <core/services/logger.h>

/* codebase: 0.4.0 */

#define KBD_DATA    0x60
#define KBD_STATUS  0x64
#define KBD_COMMAND 0x64

#define STATUS_OUTPUT_FULL  0x01
#define STATUS_INPUT_FULL   0x02
#define STATUS_AUXBUF       0x20

#define CMD_READ_CONFIG     0x20
#define CMD_WRITE_CONFIG    0x60
#define CMD_DISABLE_KBD     0xAD
#define CMD_ENABLE_KBD      0xAE
#define CMD_SELF_TEST       0xAA

#define KBD_CMD_ENABLE      0xF4
#define KBD_CMD_LED         0xED

#define KBD_ACK         0xFA
#define KBD_RESEND      0xFE
#define KBD_SELFTEST_OK 0x55

/* modifier bits (internal) */
#define MOD_LSHIFT  0x01
#define MOD_RSHIFT  0x02
#define MOD_LCTRL   0x04
#define MOD_RCTRL   0x08
#define MOD_LALT    0x10
#define MOD_RALT    0x20
#define MOD_LGUI    0x40
#define MOD_RGUI    0x80

/*
 * Scancode set 1 tables (make codes, 0x00..0x7F)
 * */

static const char sc_ascii[128] = {
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
    [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
    [0x0C] = '-', [0x0D] = '=', [0x0E] = '\b',
    [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l',
    [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = 'm',
    [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x39] = ' ',
};

static const char sc_ascii_shift[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
    [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')',
    [0x0C] = '_', [0x0D] = '+', [0x0E] = '\b',
    [0x0F] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1A] = '{', [0x1B] = '}',
    [0x1C] = '\n',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L',
    [0x27] = ':', [0x28] = '"', [0x29] = '~',
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
    [0x31] = 'N', [0x32] = 'M',
    [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x39] = ' ',
};

/* Numpad, NumLock ON (digits) and OFF (navigation). 0 = no char, use key enum. */
static const char sc_numpad_num[128] = {
    [0x37] = '*', [0x38] = 0, /* alt */
    [0x47] = '7', [0x48] = '8', [0x49] = '9',
    [0x4A] = '-', [0x4B] = '4', [0x4C] = '5', [0x4D] = '6',
    [0x4E] = '+', [0x4F] = '1', [0x50] = '2', [0x51] = '3',
    [0x52] = '0', [0x53] = '.',
};

//static const char sc_numpad_nav[128] = {
//    [0x37] = '*', [0x47] = 0, [0x48] = 0, [0x49] = 0,
//    [0x4A] = '-', [0x4B] = 0, [0x4C] = 0, [0x4D] = 0,
//    [0x4E] = '+', [0x4F] = 0, [0x50] = 0, [0x51] = 0,
//    [0x52] = 0, [0x53] = '.',
//};

/* Non-extended special keys */
static int plain_special(uint8_t make) {
    switch (make) {
    case 0x01: return KBD_KEY_ESC;
    case 0x0E: return KBD_KEY_BACKSPACE; /* handled as char too */
    case 0x0F: return KBD_KEY_TAB;
    case 0x1C: return KBD_KEY_ENTER;
    case 0x39: return KBD_KEY_SPACE;
    case 0x3A: return KBD_KEY_CAPSLOCK;
    case 0x45: return KBD_KEY_NUMLOCK;
    case 0x46: return KBD_KEY_SCROLLLOCK;
    case 0x3B: return KBD_KEY_F1;
    case 0x3C: return KBD_KEY_F2;
    case 0x3D: return KBD_KEY_F3;
    case 0x3E: return KBD_KEY_F4;
    case 0x3F: return KBD_KEY_F5;
    case 0x40: return KBD_KEY_F6;
    case 0x41: return KBD_KEY_F7;
    case 0x42: return KBD_KEY_F8;
    case 0x43: return KBD_KEY_F9;
    case 0x44: return KBD_KEY_F10;
    default:   return 0;
    }
}

/* Extended (E0-prefixed) keys */
static int extended_key(uint8_t make) {
    switch (make) {
    case 0x48: return KBD_KEY_UP;
    case 0x50: return KBD_KEY_DOWN;
    case 0x4B: return KBD_KEY_LEFT;
    case 0x4D: return KBD_KEY_RIGHT;
    case 0x47: return KBD_KEY_HOME;
    case 0x4F: return KBD_KEY_END;
    case 0x49: return KBD_KEY_PGUP;
    case 0x51: return KBD_KEY_PGDN;
    case 0x52: return KBD_KEY_INSERT;
    case 0x53: return KBD_KEY_DELETE;

    case 0x1D: return KBD_KEY_RCTRL;
    case 0x38: return KBD_KEY_RALT;
    case 0x5B: return KBD_KEY_LGUI;
    case 0x5C: return KBD_KEY_RGUI;
    case 0x5D: return KBD_KEY_MENU;
    case 0x37: return KBD_KEY_PRINTSCREEN;

    case 0x1C: return KBD_KEY_KP_ENTER;
    case 0x35: return KBD_KEY_KP_SLASH;

    default:   return 0;
    }
}

/*
 * State
 * */

static uint8_t  modifiers;      /* MOD_* bitmask */
static bool     caps_lock;
static bool     num_lock = true;
static bool     scroll_lock;

/* Prefix state machine */
static bool     extended;       /* saw E0 */
static uint8_t  e1_state;       /* remaining bytes after E1 (Pause) */
static bool     e0_make_shift;  /* saw E0 2A / E0 36 fake shift */

/* ring buffer */
static uint8_t  ring_buf[KBD_RING_SIZE];
static uint32_t ring_head;
static uint32_t ring_tail;
static bool     irq_hooked;

/* metrics */
static volatile uint64_t kbd_keystrokes_total;
static volatile uint64_t kbd_chars_total;
static volatile uint64_t kbd_dropped_of;
static volatile uint8_t  kbd_locks_mod;
static volatile uint8_t  kbd_last_char;
static volatile uint8_t  kbd_last_scancode;
static volatile uint64_t kbd_last_ticks;

/*
 * Low-level controller I/O
 * */

static bool kbd_input_clear(void) {
    for (int i = 0; i < KBD_SPIN_LIMIT; i++)
        if (!(inb(KBD_STATUS) & STATUS_INPUT_FULL)) return true;
    return false;
}

static bool kbd_output_full(void) {
    for (int i = 0; i < KBD_SPIN_LIMIT; i++)
        if (inb(KBD_STATUS) & STATUS_OUTPUT_FULL) return true;
    return false;
}

static bool kbd_write_command(uint8_t cmd) {
    if (!kbd_input_clear()) return false;
    outb(KBD_COMMAND, cmd);
    return true;
}

static bool kbd_read_byte(uint8_t *out) {
    if (!kbd_output_full()) return false;
    *out = inb(KBD_DATA);
    return true;
}

static void kbd_drain(void) {
    for (int i = 0; i < 64; i++) {
        if (!(inb(KBD_STATUS) & STATUS_OUTPUT_FULL)) break;
        (void)inb(KBD_DATA);
    }
}

/*
 * Ring buffer
 * */

static bool kbd_ring_empty(void) {
    return __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE) ==
           __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
}

static void kbd_ring_push(uint8_t b) {
    uint32_t head = ring_head;
    uint32_t next = (head + 1) % KBD_RING_SIZE;
    if (next == __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE)) {
        kbd_dropped_of++;
        return;
    }
    ring_buf[head] = b;
    __atomic_store_n(&ring_head, next, __ATOMIC_RELEASE);
}

static bool kbd_ring_pop(uint8_t *out) {
    uint32_t tail = ring_tail;
    if (tail == __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE)) return false;
    *out = ring_buf[tail];
    __atomic_store_n(&ring_tail, (tail + 1) % KBD_RING_SIZE, __ATOMIC_RELEASE);
    return true;
}

/*
 * LED / locks
 * */

static void sync_locks_to_stats(void) {
    kbd_locks_mod = (caps_lock ? KBD_LOCK_CAPS : 0)
                    | (num_lock  ? KBD_LOCK_NUM  : 0)
                    | (scroll_lock ? KBD_LOCK_SCROLL : 0);
}

static void update_leds(void) {
    uint8_t led_bits = (uint8_t)((caps_lock << 2) | (num_lock << 1) | scroll_lock);
    log_write("keyboard.h: update_leds(bits=%u)\n", (unsigned)led_bits);
    uint64_t flags = cpu_irq_save();
    if (kbd_feed(KBD_CMD_LED))
        (void)kbd_feed(led_bits);
    cpu_irq_restore(flags);
    sync_locks_to_stats();
}

/*
 * Feed byte TO controller (init, LEDs)
 * */

bool kbd_feed(uint8_t data) {
    if (!kbd_input_clear()) return false;
    outb(KBD_DATA, data);
    for (int i = 0; i < KBD_SPIN_LIMIT; i++) {
        uint8_t status = inb(KBD_STATUS);
        if (!(status & STATUS_OUTPUT_FULL)) continue;
        uint8_t b = inb(KBD_DATA);
        if (status & STATUS_AUXBUF) {
            mouse_feed(b);
            continue;
        }
        if (b == KBD_ACK) return true;
        if (b == KBD_RESEND) return false;
        kbd_inject_byte(b);
    }
    return false;
}

/*
 * Setup
 * */

static bool kbd_setup(void) {
    kbd_drain();
    if (!kbd_write_command(CMD_DISABLE_KBD)) return false;
    kbd_drain();
    if (!kbd_write_command(CMD_SELF_TEST)) return false;

    uint8_t result = 0;
    if (!kbd_read_byte(&result) || result != KBD_SELFTEST_OK) return false;

    if (!kbd_write_command(CMD_READ_CONFIG)) return false;
    uint8_t config = 0;
    if (!kbd_read_byte(&config)) return false;

    config &= (uint8_t)~0x10;   /* kbd clock enable */
    config |= 0x40;             /* translation (set 2 -> set 1) */
    config |= 0x01;             /* IRQ1 */

    if (!kbd_write_command(CMD_WRITE_CONFIG)) return false;
    if (!kbd_input_clear()) return false;
    outb(KBD_DATA, config);

    if (!kbd_write_command(CMD_ENABLE_KBD)) return false;
    kbd_drain();
    bool r_cmd_enable = kbd_feed(KBD_CMD_ENABLE);
    log_write("keyboard.h: kbd_setup() %s\n", (r_cmd_enable) ? "success" : "failed");
    return r_cmd_enable;
}

/*
 * Interrupt path
 * */

void kbd_inject_byte(uint8_t b) {
    kbd_keystrokes_total++;
    kbd_last_scancode = b;
    kbd_last_ticks = timer_ticks();
    kbd_ring_push(b);
}

void ps2_drain(void) {
    for (unsigned i = 0; i < 32; i++) {
        uint8_t status = inb(KBD_STATUS);
        if (!(status & STATUS_OUTPUT_FULL))
            break;
        uint8_t data = inb(KBD_DATA);
        if (status & STATUS_AUXBUF)
            mouse_feed(data);
        else
            kbd_inject_byte(data);
    }
}

void kbd_irq(void *ctx) { (void)ctx; ps2_drain(); }

/*
 * Poller / translator
 * */

static void set_modifier(uint8_t bit, bool down) {
    if (down) modifiers |= bit;
    else      modifiers &= (uint8_t)~bit;
}

static bool shift_active(void) {
    return (modifiers & (MOD_LSHIFT | MOD_RSHIFT)) != 0;
}

static bool ctrl_active(void) {
    return (modifiers & (MOD_LCTRL | MOD_RCTRL)) != 0;
}

//static bool alt_active(void) {
//    return (modifiers & (MOD_LALT | MOD_RALT)) != 0;
//}

/* Handle a make code in the "plain" (non-extended) path.
 * Returns the kbd_event result and fills *out. */
static enum kbd_event handle_plain(uint8_t make, bool release, char *out) {
    /* Modifiers */
    if (make == 0x2A) { set_modifier(MOD_LSHIFT, !release); *out = (char)KBD_KEY_LSHIFT; return KBD_SPECIAL; }
    if (make == 0x36) { set_modifier(MOD_RSHIFT, !release); *out = (char)KBD_KEY_RSHIFT; return KBD_SPECIAL; }
    if (make == 0x1D) { set_modifier(MOD_LCTRL,  !release); *out = (char)KBD_KEY_LCTRL;  return KBD_SPECIAL; }
    if (make == 0x38) { set_modifier(MOD_LALT,   !release); *out = (char)KBD_KEY_LALT;   return KBD_SPECIAL; }

    /* Lock toggles (make only) */
    if (make == 0x3A) {
        if (!release) { caps_lock = !caps_lock; update_leds(); }
        *out = (char)KBD_KEY_CAPSLOCK; return KBD_SPECIAL;
    }
    if (make == 0x45) {
        if (!release) { num_lock = !num_lock; update_leds(); }
        *out = (char)KBD_KEY_NUMLOCK; return KBD_SPECIAL;
    }
    if (make == 0x46) {
        if (!release) { scroll_lock = !scroll_lock; update_leds(); }
        *out = (char)KBD_KEY_SCROLLLOCK; return KBD_SPECIAL;
    }

    /* Numpad: 0x47..0x53 except 0x4A(-), 0x4E(+), 0x37(*) which are always chars */
    if ((make >= 0x47 && make <= 0x53) || make == 0x37) {
        if (release) return KBD_NONE;
        /* Operators are always chars */
        if (make == 0x37 || make == 0x4A || make == 0x4E) {
            char c = sc_numpad_num[make];
            if (c) { *out = c; kbd_chars_total++; kbd_last_char = (uint8_t)c; kbd_last_ticks = timer_ticks(); return KBD_CHAR; }
        }
        if (num_lock) {
            char c = sc_numpad_num[make];
            if (c) { *out = c; kbd_chars_total++; kbd_last_char = (uint8_t)c; kbd_last_ticks = timer_ticks(); return KBD_CHAR; }
        } else {
            /* Navigation when NumLock off */
            int key = extended_key(make); /* reuse nav mapping (same make codes) */
            if (!key) {
                /* 0x52 -> Insert, 0x53 -> Delete already in extended_key
                 * 0x47 Home, 0x48 Up, 0x49 PgUp, 0x4B Left, 0x4D Right,
                 * 0x4F End, 0x50 Down, 0x51 PgDn */
            }
            if (key) { *out = (char)key; return KBD_SPECIAL; }
        }
        /* Fall through to UNKNOWN for 0x4C (5) etc. if somehow not mapped */
        *out = (char)make; return KBD_UNKNOWN;
    }

    /* Special keys (Esc, F1-F10, Tab, Enter, Backspace, Space) */
    int sp = plain_special(make);
    if (sp) {
        /* Backspace/Tab/Enter/Space are also chars in the ASCII table;
         * emit CHAR for them so shell input works, but also expose SPECIAL
         * via the special enum for callers that want it. We choose CHAR here
         * for the printable ones and SPECIAL for function keys. */
        if (sp == KBD_KEY_ESC || (sp >= KBD_KEY_F1 && sp <= KBD_KEY_F12)) {
            *out = (char)sp;
            return release ? KBD_NONE : KBD_SPECIAL;
        }
        /* Fall through to ASCII table for \b, \t, \n, ' ' */
    }

    if (release) return KBD_NONE;

    const char *table = shift_active() ? sc_ascii_shift : sc_ascii;
    char c = table[make];

    /* Ctrl+letter -> control character (0x01..0x1A) */
    if (ctrl_active() && c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 1);
        *out = c;
        kbd_chars_total++;
        kbd_last_char = (uint8_t)c;
        kbd_last_ticks = timer_ticks();
        return KBD_CHAR;
    }

    if (c == 0) {
        *out = (char)make;
        return KBD_UNKNOWN;
    }

    if (caps_lock && !shift_active() && c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    else if (caps_lock && shift_active() && c >= 'A' && c <= 'Z')
        c = (char)(c - 'A' + 'a');

    *out = c;
    kbd_chars_total++;
    kbd_last_char = (uint8_t)c;
    kbd_last_ticks = timer_ticks();
    return KBD_CHAR;
}

/* Handle a make code in the extended (E0) path. */
static enum kbd_event handle_extended(uint8_t make, bool release, char *out) {
    /* Fake shifts: E0 2A / E0 36 — ignore, they're part of PrintScreen / arrows
     * on some keyboards. Do not affect modifier state. */
    if (make == 0x2A || make == 0x36) {
        e0_make_shift = true;
        return KBD_NONE;
    }

    /* Extended modifiers */
    if (make == 0x1D) { set_modifier(MOD_RCTRL, !release); *out = (char)KBD_KEY_RCTRL; return KBD_SPECIAL; }
    if (make == 0x38) { set_modifier(MOD_RALT,  !release); *out = (char)KBD_KEY_RALT;  return KBD_SPECIAL; }
    if (make == 0x5B) { set_modifier(MOD_LGUI,  !release); *out = (char)KBD_KEY_LGUI;  return KBD_SPECIAL; }
    if (make == 0x5C) { set_modifier(MOD_RGUI,  !release); *out = (char)KBD_KEY_RGUI;  return KBD_SPECIAL; }
    if (make == 0x5D) { *out = (char)KBD_KEY_MENU; return release ? KBD_NONE : KBD_SPECIAL; }

    /* PrintScreen: E0 2A E0 37 (make) / E0 B7 E0 AA (break) */
    if (make == 0x37) {
        *out = (char)KBD_KEY_PRINTSCREEN;
        return release ? KBD_NONE : KBD_SPECIAL;
    }

    /* Numpad Enter / Slash */
    if (make == 0x1C) { *out = (char)KBD_KEY_KP_ENTER; return release ? KBD_NONE : KBD_SPECIAL; }
    if (make == 0x35) {
        if (release) return KBD_NONE;
        *out = '/';
        kbd_chars_total++;
        kbd_last_char = '/';
        kbd_last_ticks = timer_ticks();
        return KBD_CHAR;
    }

    /* Navigation cluster */
    int key = extended_key(make);
    if (key) {
        *out = (char)key;
        return release ? KBD_NONE : KBD_SPECIAL;
    }

    if (release) return KBD_NONE;
    *out = (char)make;
    return KBD_UNKNOWN;
}

enum kbd_event kbd_poll(char *out) {
    uint8_t sc;
    if (!kbd_ring_pop(&sc))
        return KBD_NONE;

    /* E1 (Pause) sequence: E1 1D 45 E1 9D C5. Consume 5 bytes after E1. */
    if (e1_state > 0) {
        e1_state--;
        if (e1_state == 0) {
            *out = (char)KBD_KEY_PAUSE;
            return KBD_SPECIAL;
        }
        return KBD_NONE;
    }
    if (sc == 0xE1) { e1_state = 5; return KBD_NONE; }

    /* E0 prefix */
    if (sc == 0xE0) { extended = true; return KBD_NONE; }

    bool release = (sc & 0x80) != 0;
    uint8_t make = sc & 0x7F;

    if (extended) {
        extended = false;
        return handle_extended(make, release, out);
    }

    return handle_plain(make, release, out);
}

/*
 * Blocking interfaces
 * */

char kbd_getchar(void) {
    for (;;) {
        char c = 0;
        if (kbd_poll(&c) == KBD_CHAR)
            return c;

        uint64_t flags = cpu_irq_save();
        if (kbd_ring_empty()) {
            cpu_sti_hlt();
        }
        cpu_irq_restore(flags);
    }
}

enum kbd_event kbd_wait(char *out) {
    for (;;) {
        enum kbd_event ev = kbd_poll(out);
        if (ev != KBD_NONE)
            return ev;

        uint64_t flags = cpu_irq_save();
        if (kbd_ring_empty()) {
            cpu_sti_hlt();
        }
        cpu_irq_restore(flags);
    }
}

/* Queries */

uint8_t kbd_modifiers(void) { return modifiers; }
uint8_t kbd_locks(void) { return kbd_locks_mod; }

const char *kbd_key_name(int key) {
    switch (key) {
    case KBD_KEY_UP: return "UP";
    case KBD_KEY_DOWN: return "DOWN";
    case KBD_KEY_LEFT: return "LEFT";
    case KBD_KEY_RIGHT: return "RIGHT";
    case KBD_KEY_HOME: return "HOME";
    case KBD_KEY_END: return "END";
    case KBD_KEY_PGUP: return "PGUP";
    case KBD_KEY_PGDN: return "PGDN";
    case KBD_KEY_INSERT: return "INSERT";
    case KBD_KEY_DELETE: return "DELETE";
    case KBD_KEY_ESC: return "ESC";
    case KBD_KEY_F1: return "F1";
    case KBD_KEY_F2: return "F2";
    case KBD_KEY_F3: return "F3";
    case KBD_KEY_F4: return "F4";
    case KBD_KEY_F5: return "F5";
    case KBD_KEY_F6: return "F6";
    case KBD_KEY_F7: return "F7";
    case KBD_KEY_F8: return "F8";
    case KBD_KEY_F9: return "F9";
    case KBD_KEY_F10: return "F10";
    case KBD_KEY_F11: return "F11";
    case KBD_KEY_F12: return "F12";
    case KBD_KEY_LSHIFT: return "LSHIFT";
    case KBD_KEY_RSHIFT: return "RSHIFT";
    case KBD_KEY_LCTRL: return "LCTRL";
    case KBD_KEY_RCTRL: return "RCTRL";
    case KBD_KEY_LALT: return "LALT";
    case KBD_KEY_RALT: return "RALT";
    case KBD_KEY_LGUI: return "LGUI";
    case KBD_KEY_RGUI: return "RGUI";
    case KBD_KEY_MENU: return "MENU";
    case KBD_KEY_CAPSLOCK: return "CAPSLOCK";
    case KBD_KEY_NUMLOCK: return "NUMLOCK";
    case KBD_KEY_SCROLLLOCK: return "SCROLLLOCK";
    case KBD_KEY_PRINTSCREEN: return "PRINTSCREEN";
    case KBD_KEY_PAUSE: return "PAUSE";
    case KBD_KEY_KP_0: return "KP0";
    case KBD_KEY_KP_1: return "KP1";
    case KBD_KEY_KP_2: return "KP2";
    case KBD_KEY_KP_3: return "KP3";
    case KBD_KEY_KP_4: return "KP4";
    case KBD_KEY_KP_5: return "KP5";
    case KBD_KEY_KP_6: return "KP6";
    case KBD_KEY_KP_7: return "KP7";
    case KBD_KEY_KP_8: return "KP8";
    case KBD_KEY_KP_9: return "KP9";
    case KBD_KEY_KP_STAR: return "KP*";
    case KBD_KEY_KP_PLUS: return "KP+";
    case KBD_KEY_KP_MINUS: return "KP-";
    case KBD_KEY_KP_DOT: return "KP.";
    case KBD_KEY_KP_SLASH: return "KP/";
    case KBD_KEY_KP_ENTER: return "KPENTER";
    case KBD_KEY_TAB: return "TAB";
    case KBD_KEY_ENTER: return "ENTER";
    case KBD_KEY_BACKSPACE: return "BACKSPACE";
    case KBD_KEY_SPACE: return "SPACE";
    default: return "?";
    }
}

/* Init */

void kbd_reset(void) {
    modifiers = 0;
    caps_lock = false;
    num_lock = true;
    scroll_lock = false;
    extended = false;
    e1_state = 0;
    e0_make_shift = false;
    ring_head = ring_tail = 0;
}

bool kbd_init(void) {
    uint64_t flags = cpu_irq_save();
    kbd_reset();
    bool ok = kbd_setup();
    if (!irq_hooked) {
        if (irq_register(KBD_IRQ, kbd_irq, NULL) != 0) return false;
        irq_hooked = true;
    }
    update_leds();
    cpu_irq_restore(flags);
    struct irq_info ir_kbd = irq_get_info(KBD_IRQ);

    klog("• KEYBOARD [%s] irq=%u, registered=%s\n",
        (irq_hooked && ok) ? "OK" : "FAILED", (unsigned)KBD_IRQ, ir_kbd.registered ? "true" : "false");

    log_write("keyboard.h: kbd_init(%s)\n", (irq_hooked && ok) ? "OK" : "FAILED");
    return true;
}
