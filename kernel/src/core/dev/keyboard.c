#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/arch/isr.h>
#include <core/dev/keyboard.h>
#include <core/dev/mouse.h>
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

/* Scancode set 1 tables (make codes, 0x00..0x7F) */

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

/* keypad with NumLock on; '*', '-', '+' are characters either way */
static const char sc_numpad[128] = {
    [0x37] = '*',
    [0x47] = '7', [0x48] = '8', [0x49] = '9',
    [0x4A] = '-', [0x4B] = '4', [0x4C] = '5', [0x4D] = '6',
    [0x4E] = '+', [0x4F] = '1', [0x50] = '2', [0x51] = '3',
    [0x52] = '0', [0x53] = '.',
};

/* Non-extended keys that have no character */
static int function_key(uint8_t make) {
    if (make == 0x01) return KBD_KEY_ESC;
    if (make >= 0x3B && make <= 0x44) return KBD_KEY_F1 + (make - 0x3B);
    if (make == 0x57) return KBD_KEY_F11;
    if (make == 0x58) return KBD_KEY_F12;
    return 0;
}

/* Navigation cluster; the keypad shares these make codes when NumLock is off */
static int nav_key(uint8_t make) {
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
    default:   return 0;
    }
}

/* State */

static uint8_t  modifiers;      /* MOD_* bitmask */
static bool     caps_lock;
static bool     num_lock = true;
static bool     scroll_lock;

/* Prefix state machine */
static bool     extended;       /* saw E0 */
static uint8_t  e1_state;       /* remaining bytes after E1 (Pause) */

/* ring buffer */
static uint8_t  ring_buf[KBD_RING_SIZE];
static uint32_t ring_head;
static uint32_t ring_tail;
static bool     irq_hooked;

/* Low-level controller I/O */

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

/* Ring buffer: a full ring drops the newest byte */

static bool kbd_ring_empty(void) {
    return __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE) ==
           __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
}

static void kbd_ring_push(uint8_t b) {
    uint32_t head = ring_head;
    uint32_t next = (head + 1) % KBD_RING_SIZE;
    if (next == __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE)) return;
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

/* LED / locks */

static void update_leds(void) {
    uint8_t led_bits = (uint8_t)((caps_lock << 2) | (num_lock << 1) | scroll_lock);
    log_write("keyboard.h: update_leds(bits=%u)\n", (unsigned)led_bits);
    uint64_t flags = cpu_irq_save();
    if (kbd_feed(KBD_CMD_LED))
        (void)kbd_feed(led_bits);
    cpu_irq_restore(flags);
}

/* Feed byte TO the keyboard (init, LEDs) */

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

/* Setup */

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
    bool enabled = kbd_feed(KBD_CMD_ENABLE);
    log_write("keyboard.h: kbd_setup() %s\n", enabled ? "success" : "failed");
    return enabled;
}

/* Interrupt path */

void kbd_inject_byte(uint8_t b) { kbd_ring_push(b); }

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

/* Translator */

static void set_modifier(uint8_t bit, bool down) {
    if (down) modifiers |= bit;
    else      modifiers &= (uint8_t)~bit;
}

static enum kbd_event special(int key, char *out) {
    *out = (char)key;
    return KBD_SPECIAL;
}

static enum kbd_event character(char c, char *out) {
    *out = c;
    return KBD_CHAR;
}

/* `make` is always sc & 0x7F (0..127), so the cast to char is lossless. */
static enum kbd_event unknown(uint8_t make, char *out) {
    *out = (char)make;
    return KBD_UNKNOWN;
}

/* modifiers report both press and release */
static enum kbd_event modifier(uint8_t bit, int key, bool release, char *out) {
    set_modifier(bit, !release);
    return special(key, out);
}

static enum kbd_event lock_key(bool *state, int key, bool release, char *out) {
    if (!release) { *state = !*state; update_leds(); }
    return special(key, out);
}

static enum kbd_event handle_plain(uint8_t make, bool release, char *out) {
    switch (make) {
    case 0x2A: return modifier(MOD_LSHIFT, KBD_KEY_LSHIFT, release, out);
    case 0x36: return modifier(MOD_RSHIFT, KBD_KEY_RSHIFT, release, out);
    case 0x1D: return modifier(MOD_LCTRL,  KBD_KEY_LCTRL,  release, out);
    case 0x38: return modifier(MOD_LALT,   KBD_KEY_LALT,   release, out);
    case 0x3A: return lock_key(&caps_lock,   KBD_KEY_CAPSLOCK,   release, out);
    case 0x45: return lock_key(&num_lock,    KBD_KEY_NUMLOCK,    release, out);
    case 0x46: return lock_key(&scroll_lock, KBD_KEY_SCROLLLOCK, release, out);
    default:   break;
    }

    /* everything below reports presses only */
    if (release) return KBD_NONE;

    if (sc_numpad[make]) {
        bool is_operator = make == 0x37 || make == 0x4A || make == 0x4E;
        if (is_operator || num_lock) return character(sc_numpad[make], out);
        int nav = nav_key(make);
        return nav ? special(nav, out) : unknown(make, out);
    }

    int key = function_key(make);
    if (key) return special(key, out);

    /* Ctrl must be evaluated before CapsLock folding: the Ctrl branch
     * matches lowercase 'a'..'z' straight from sc_ascii. */
    bool shift = (modifiers & (MOD_LSHIFT | MOD_RSHIFT)) != 0;
    char c = shift ? sc_ascii_shift[make] : sc_ascii[make];
    if (!c) return unknown(make, out);

    /* Ctrl+letter -> control character (0x01..0x1A) */
    if ((modifiers & (MOD_LCTRL | MOD_RCTRL)) && c >= 'a' && c <= 'z')
        return character((char)(c - 'a' + 1), out);

    if (caps_lock && c >= 'a' && c <= 'z')      c = (char)(c - 'a' + 'A');
    else if (caps_lock && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');

    return character(c, out);
}

static enum kbd_event handle_extended(uint8_t make, bool release, char *out) {
    switch (make) {
    case 0x2A:
    case 0x36: return KBD_NONE;     /* fake shifts around PrintScreen / arrows */
    case 0x1D: return modifier(MOD_RCTRL, KBD_KEY_RCTRL, release, out);
    case 0x38: return modifier(MOD_RALT,  KBD_KEY_RALT,  release, out);
    case 0x5B: return modifier(MOD_LGUI,  KBD_KEY_LGUI,  release, out);
    case 0x5C: return modifier(MOD_RGUI,  KBD_KEY_RGUI,  release, out);
    default:   break;
    }

    if (release) return KBD_NONE;

    switch (make) {
    case 0x5D: return special(KBD_KEY_MENU, out);
    case 0x37: return special(KBD_KEY_PRINTSCREEN, out);
    case 0x1C: return special(KBD_KEY_KP_ENTER, out);
    case 0x35: return character('/', out);   /* KP '/' is '/' regardless of NumLock */
    default:   break;
    }

    int key = nav_key(make);
    return key ? special(key, out) : unknown(make, out);
}

/* one raw byte in, at most one event out */
static enum kbd_event decode(uint8_t sc, char *out) {
    /* E1 (Pause) sequence: E1 1D 45 E1 9D C5. Consume 5 bytes after E1. */
    if (e1_state > 0) {
        if (--e1_state == 0) return special(KBD_KEY_PAUSE, out);
        return KBD_NONE;
    }
    if (sc == 0xE1) { e1_state = 5; return KBD_NONE; }
    if (sc == 0xE0) { extended = true; return KBD_NONE; }

    bool release = (sc & 0x80) != 0;
    uint8_t make = sc & 0x7F;

    if (extended) {
        extended = false;
        return handle_extended(make, release, out);
    }
    return handle_plain(make, release, out);
}

/* KBD_NONE only once the queue is empty */
enum kbd_event kbd_poll(char *out) {
    uint8_t sc;
    while (kbd_ring_pop(&sc)) {
        enum kbd_event ev = decode(sc, out);
        if (ev != KBD_NONE) return ev;
    }
    return KBD_NONE;
}

/* Blocking interfaces */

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

char kbd_getchar(void) {
    char c = 0;
    while (kbd_wait(&c) != KBD_CHAR) { }
    return c;
}

/* Queries */

uint8_t kbd_modifiers(void) { return modifiers; }

uint8_t kbd_locks(void) {
    return (uint8_t)((caps_lock   ? KBD_LOCK_CAPS   : 0) |
                     (num_lock    ? KBD_LOCK_NUM    : 0) |
                     (scroll_lock ? KBD_LOCK_SCROLL : 0));
}

const char *kbd_key_name(int key) {
    static const char *const names[] = {
        [KBD_KEY_NONE] = "NONE",
        [KBD_KEY_UP] = "UP", [KBD_KEY_DOWN] = "DOWN", [KBD_KEY_LEFT] = "LEFT", [KBD_KEY_RIGHT] = "RIGHT",
        [KBD_KEY_HOME] = "HOME", [KBD_KEY_END] = "END", [KBD_KEY_PGUP] = "PGUP", [KBD_KEY_PGDN] = "PGDN",
        [KBD_KEY_INSERT] = "INSERT", [KBD_KEY_DELETE] = "DELETE", [KBD_KEY_ESC] = "ESC",
        [KBD_KEY_F1] = "F1", [KBD_KEY_F2] = "F2", [KBD_KEY_F3] = "F3", [KBD_KEY_F4] = "F4",
        [KBD_KEY_F5] = "F5", [KBD_KEY_F6] = "F6", [KBD_KEY_F7] = "F7", [KBD_KEY_F8] = "F8",
        [KBD_KEY_F9] = "F9", [KBD_KEY_F10] = "F10", [KBD_KEY_F11] = "F11", [KBD_KEY_F12] = "F12",
        [KBD_KEY_LSHIFT] = "LSHIFT", [KBD_KEY_RSHIFT] = "RSHIFT",
        [KBD_KEY_LCTRL] = "LCTRL", [KBD_KEY_RCTRL] = "RCTRL",
        [KBD_KEY_LALT] = "LALT", [KBD_KEY_RALT] = "RALT",
        [KBD_KEY_LGUI] = "LGUI", [KBD_KEY_RGUI] = "RGUI", [KBD_KEY_MENU] = "MENU",
        [KBD_KEY_CAPSLOCK] = "CAPSLOCK", [KBD_KEY_NUMLOCK] = "NUMLOCK",
        [KBD_KEY_SCROLLLOCK] = "SCROLLLOCK",
        [KBD_KEY_PRINTSCREEN] = "PRINTSCREEN", [KBD_KEY_PAUSE] = "PAUSE",
        [KBD_KEY_KP_0] = "KP0", [KBD_KEY_KP_1] = "KP1", [KBD_KEY_KP_2] = "KP2", [KBD_KEY_KP_3] = "KP3",
        [KBD_KEY_KP_4] = "KP4", [KBD_KEY_KP_5] = "KP5", [KBD_KEY_KP_6] = "KP6", [KBD_KEY_KP_7] = "KP7",
        [KBD_KEY_KP_8] = "KP8", [KBD_KEY_KP_9] = "KP9",
        [KBD_KEY_KP_STAR] = "KP*", [KBD_KEY_KP_PLUS] = "KP+", [KBD_KEY_KP_MINUS] = "KP-",
        [KBD_KEY_KP_DOT] = "KP.", [KBD_KEY_KP_SLASH] = "KP/", [KBD_KEY_KP_ENTER] = "KPENTER",
        [KBD_KEY_TAB] = "TAB", [KBD_KEY_ENTER] = "ENTER",
        [KBD_KEY_BACKSPACE] = "BACKSPACE", [KBD_KEY_SPACE] = "SPACE",
    };
    if (key < 0 || (size_t)key >= sizeof names / sizeof names[0] || !names[key]) return "?";
    return names[key];
}

/* Init */

void kbd_reset(void) {
    modifiers = 0;
    caps_lock = false;
    num_lock = true;
    scroll_lock = false;
    extended = false;
    e1_state = 0;
    ring_head = ring_tail = 0;
}

bool kbd_init(void) {
    uint64_t flags = cpu_irq_save();
    kbd_reset();
    bool kbd_rdy_state = kbd_setup();

    if (kbd_rdy_state && !irq_hooked) { irq_hooked = irq_register(KBD_IRQ, kbd_irq, NULL) == 0; }

    kbd_rdy_state = kbd_rdy_state && irq_hooked;

    if (kbd_rdy_state) {
        update_leds();
    } else if (!irq_hooked) {
        /* No handler is installed: leave the controller idle rather than
         * feeding an interrupt vector that has nobody listening. */
        (void)kbd_write_command(CMD_DISABLE_KBD);
        kbd_drain();
    }

    cpu_irq_restore(flags);

    struct irq_info info = irq_get_info(KBD_IRQ);
    klog("• KEYBOARD [%s] irq=%u, registered=%s\n",
         kbd_rdy_state ? "OK" : "FAILED", (unsigned)KBD_IRQ, info.registered ? "true" : "false");
    log_write("keyboard.h: kbd_init(%s)\n", kbd_rdy_state ? "OK" : "FAILED");
    return kbd_rdy_state;
}
