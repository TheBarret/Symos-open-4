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
#include <core/cmd.h>
#include <core/services/logger.h>

/* codebase: 0.4.0 */

#define PS2_DATA    0x60
#define PS2_STATUS  0x64
#define PS2_COMMAND 0x64

#define PS2_OUTPUT_FULL 0x01
#define PS2_INPUT_FULL  0x02
#define PS2_AUXBUF      0x20

#define CMD_READ_CONFIG  0x20
#define CMD_WRITE_CONFIG 0x60
#define CMD_ENABLE_AUX   0xA8
#define CMD_DISABLE_KBD  0xAD
#define CMD_ENABLE_KBD   0xAE
#define CMD_WRITE_AUX    0xD4

#define MOUSE_CMD_GET_ID   0xF2
#define MOUSE_CMD_SET_RATE 0xF3
#define MOUSE_CMD_ENABLE   0xF4
#define MOUSE_CMD_DEFAULTS 0xF6
#define MOUSE_ACK          0xFA

/* event buffer */
static struct mouse_event ring[MOUSE_RING_SIZE];

/* ring buffer */
static uint32_t ring_head, ring_tail;
static uint8_t  packet[4];
static uint8_t  have, packet_len = 3;

/* states */
static bool     irq_hooked;


/* internals */

static bool mouse_wait_write(void) {
    for (int i = 0; i < MOUSE_SPIN_LIMIT; i++)
        if (!(inb(PS2_STATUS) & PS2_INPUT_FULL)) return true;
    return false;
}

static bool mouse_read_data(uint8_t *out) {
    for (int i = 0; i < MOUSE_SPIN_LIMIT; i++) {
        if (inb(PS2_STATUS) & PS2_OUTPUT_FULL) {
            *out = inb(PS2_DATA);
            return true;
        }
    }
    return false;
}

static bool mouse_command(uint8_t cmd) {
    if (!mouse_wait_write()) return false;
    outb(PS2_COMMAND, cmd);
    return true;
}

static bool mouse_write_data(uint8_t b) {
    if (!mouse_wait_write()) return false;
    outb(PS2_DATA, b);
    return true;
}

static bool mouse_send(uint8_t b) {
    uint8_t resp = 0;
    return mouse_command(CMD_WRITE_AUX) && mouse_write_data(b) &&
           mouse_read_data(&resp) && resp == MOUSE_ACK;
}

static bool mouse_set_rate(uint8_t rate) {
    return mouse_send(MOUSE_CMD_SET_RATE) && mouse_send(rate);
}

static void mouse_ring_push(const struct mouse_event *ev) {
    uint32_t head = ring_head;
    uint32_t next = (head + 1) % MOUSE_RING_SIZE;
    if (next == __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE)) return;
    ring[head] = *ev;
    __atomic_store_n(&ring_head, next, __ATOMIC_RELEASE);
}

static bool mouse_setup(void) {
    uint8_t config = 0, id = 0;

    if (!mouse_command(CMD_ENABLE_AUX)) return false;
    if (!mouse_command(CMD_READ_CONFIG) || !mouse_read_data(&config)) return false;

    config |= 0x02;              /* IRQ12 on */
    config &= (uint8_t)~0x20;    /* aux clock on */
    if (!mouse_command(CMD_WRITE_CONFIG) || !mouse_write_data(config)) return false;

    if (!mouse_send(MOUSE_CMD_DEFAULTS)) return false;
    if (!mouse_set_rate(200) || !mouse_set_rate(100) || !mouse_set_rate(80)) return false;
    if (!mouse_send(MOUSE_CMD_GET_ID) || !mouse_read_data(&id)) return false;
    packet_len = (id == 3) ? 4 : 3;
    have = 0;
    bool r_cmd_enable = mouse_send(MOUSE_CMD_ENABLE);
    log_write("mouse.h: mouse_setup() %s\n", (r_cmd_enable) ? "success" : "failed");
    return r_cmd_enable;
}

/* interfaces */

static struct mouse_stats {
    uint32_t events;
    int32_t  dx, dy, wheel;
    uint8_t  buttons;
} stats;

void mouse_feed(uint8_t b) {
    if (have == 0 && !(b & 0x08)) return;
    packet[have++] = b;
    if (have < packet_len) return;
    have = 0;

    uint8_t f = packet[0];
    if (f & 0xC0) return;

    int dx = (int)packet[1] - ((f & 0x10) ? 256 : 0);
    int dy = (int)packet[2] - ((f & 0x20) ? 256 : 0);

    struct mouse_event ev = {
        .dx      = (int16_t)dx,
        .dy      = (int16_t)-dy,
        .wheel   = packet_len == 4 ? (int8_t)packet[3] : 0,
        .buttons = (uint8_t)(f & 0x07),
    };

    stats.events++;
    stats.dx      += ev.dx;
    stats.dy      += ev.dy;
    stats.wheel   += ev.wheel;
    stats.buttons |= ev.buttons;

    mouse_ring_push(&ev);
}

/* interrupt: keyboard.h->ps2_drain() */
void mouse_irq(void *ctx) { (void)ctx;  ps2_drain(); }

bool mouse_poll(struct mouse_event *out) {
    uint32_t tail = ring_tail;
    if (tail == __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE))
        return false;
    *out = ring[tail];
    __atomic_store_n(&ring_tail, (tail + 1) % MOUSE_RING_SIZE, __ATOMIC_RELEASE);
    return true;
}

bool mouse_init(void) {
    uint64_t flags = cpu_irq_save();
    bool ok = mouse_command(CMD_DISABLE_KBD) && mouse_setup();
    if (!irq_hooked) {
        if (irq_register(MOUSE_IRQ, mouse_irq, NULL) != 0) return false;
        irq_hooked = true;
    }
    (void)mouse_command(CMD_ENABLE_KBD);
    cpu_irq_restore(flags);
    struct irq_info ir_mouse = irq_get_info(MOUSE_IRQ);
    klog("• MOUSE    [%s] irq=%u, registered=%s\n",
        (ok && irq_hooked) ? "OK" : "FAILED", (unsigned)MOUSE_IRQ, ir_mouse.registered ? "true" : "false");
    log_write("mouse.h: mouse_init(%s)\n", (irq_hooked && ok) ? "OK" : "FAILED");
    return ok;
}

/* snapshot helper */
static mouse_state_t g_mouse_state;
mouse_state_t *mouse_state(void) { return &g_mouse_state; }

/* diagnostics */

static int cmd_mouse_fn(const struct cmd_args *a) {
    (void)a;
    uint64_t flags = cpu_irq_save();    /* IRQ12 writes these */
    struct mouse_stats s = stats;
    stats = (struct mouse_stats){0};
    cpu_irq_restore(flags);

    klog_info("mouse.h: events=%u, dx=%d, dy=%d, wheel=%d, buttons=%u\n",
              s.events, s.dx, s.dy, s.wheel, s.buttons);
    return CMD_OK;
}

SYM_COMMAND(mouse, "", "Display PS/2 mouse status", cmd_mouse_fn);
