#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <core/version.h>
#include <core/arch/cpu.h>
#include <core/arch/serial.h>
#include <core/dev/console.h>
#include <core/klog.h>

/* UART 16550-compatible serial sink (COM1)
 *
 * Notes:
 *  - Registers are named by DLAB state: UART_DLL/UART_DLM are the
 *    divisor latches (visible only when LCR.DLAB=1); UART_THR/RBR
 *    and UART_IER are the same addresses with DLAB=0. Using the
 *    correct name per state keeps the init sequence readable.
 *  - The UART is probed with a loopback self-test in serial_init();
 *    "SERIAL [OK]" therefore means "the port echoed a byte", not
 *    merely "console_register() returned CONSOLE_OK".
 *  - A dead port (THRE never sets within SERIAL_TX_HOLD spins) is
 *    latched in g_serial_disabled; subsequent writes are dropped
 *    instead of re-spinning per character. This prevents a
 *    bus-error/perf storm on hardware where the port is absent.
 *  - Sink contract: byte-oriented, embedded NULs are transmitted,
 *    '\n' is translated to CR+LF for terminals. ANSI escapes from
 *    klog tags pass through unmodified.
 */

/* codebase: 0.4.0 */

/* UART register offsets relative to COM1 (DLAB = 0) */
#define UART_THR      0 /* Transmitter Holding Register (write) */
#define UART_RBR      0 /* Receiver Buffer Register (read)      */
#define UART_IER      1 /* Interrupt Enable Register            */
#define UART_FCR      2 /* FIFO Control Register                */
#define UART_LCR      3 /* Line Control Register                */
#define UART_MCR      4 /* Modem Control Register               */
#define UART_LSR      5 /* Line Status Register                 */

/* UART register offsets relative to COM1 (DLAB = 1) */
#define UART_DLL      0 /* Divisor Latch Low  (when LCR.DLAB=1) */
#define UART_DLM      1 /* Divisor Latch High (when LCR.DLAB=1) */

/* Line Status Register bits */
#define UART_LSR_DR   0x01 /* Data Ready              */
#define UART_LSR_THRE 0x20 /* Transmit Holding Empty  */

/* Modem Control Register bits */
#define UART_MCR_DTR  0x01 /* Data Terminal Ready */
#define UART_MCR_RTS  0x02 /* Request To Send     */
#define UART_MCR_OUT2 0x08 /* OUT2 (IRQ gate)     */
#define UART_MCR_LOOP 0x10 /* Loopback mode       */

/* Line Control Register bits */
#define UART_LCR_DLAB 0x80 /* Divisor Latch Access Bit */
#define UART_LCR_8N1  0x03 /* 8 data bits, no parity, 1 stop */

/* 115200 baud with the standard 1.8432 MHz UART clock: divisor = 1.
 * If you change baud, change this pair, not the register names. */
#define UART_DIVISOR  1u

static bool g_serial_disabled;

static void serial_outb(char c) {
    if (g_serial_disabled) return;

    for (int spin = 0; spin < SERIAL_TX_HOLD; spin++) {
        if (inb(COM1 + UART_LSR) & UART_LSR_THRE) {
            outb(COM1 + UART_THR, (uint8_t)c);
            return;
        }
    }

    /* THRE never came up: latch the port as dead and stop trying.
     * We do not write THR here writing to a missing port is the* thing we are trying to avoid. */
    g_serial_disabled = true;
}

static void serial_write(const char *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') serial_outb('\r'); /* CR+LF for terminals */
        serial_outb(buf[i]);
    }
}

/* front-ends: bus, console subscribed */

static const struct port_output serial_sink = { .name  = "serial", .write = serial_write };

/* Loopback self-test:
 * echo one byte through MCR.LOOP and read it back.
 * Restores normal MCR afterwards, returns false if the UART does not echo, i.e. is absent or wedged.
 */
static bool serial_selftest(void) {
    outb(COM1 + UART_MCR, UART_MCR_OUT2 | UART_MCR_LOOP);

    /* Drain any stale byte (reads clear LSR.DR). */
    while (inb(COM1 + UART_LSR) & UART_LSR_DR) (void)inb(COM1 + UART_RBR);

    const uint8_t probe = 0xA5;
    outb(COM1 + UART_THR, probe);

    bool ok = false;
    for (int spin = 0; spin < SERIAL_TX_HOLD; spin++) {
        if (inb(COM1 + UART_LSR) & UART_LSR_DR) {
            ok = (inb(COM1 + UART_RBR) == probe);
            break;
        }
    }

    outb(COM1 + UART_MCR, UART_MCR_DTR | UART_MCR_RTS | UART_MCR_OUT2);
    return ok;
}

bool serial_init(void) {
    g_serial_disabled = false;

    outb(COM1 + UART_IER, 0x00);            /* Disable all UART interrupts */
    outb(COM1 + UART_LCR, UART_LCR_DLAB);   /* Enable DLAB to program divisor */
    outb(COM1 + UART_DLL, UART_DIVISOR & 0xFF);
    outb(COM1 + UART_DLM, (UART_DIVISOR >> 8) & 0xFF);
    outb(COM1 + UART_LCR, UART_LCR_8N1);    /* Disable DLAB, 8N1 */
    outb(COM1 + UART_FCR, 0xC7);            /* Enable+clear FIFOs, 14-byte threshold */
    outb(COM1 + UART_MCR, UART_MCR_DTR | UART_MCR_RTS | UART_MCR_OUT2);

    if (!serial_selftest()) {
        /* Leave the sink unregistered: a port that failed loopback
         * would silently swallow output, which is worse than no
         * sink at all. Caller sees false and can fall back. */
        klog_error("serial_init() failed loopback self-test (COM1=%#x)\n", COM1);
        return false;
    }

    if (console_register(&serial_sink) != CONSOLE_OK) {
        klog_error("console_register() failed, serial_sink is not subscribed!\n");
        return false;
    }

    klog("• SERIAL   [OK]\n");
    return true;
}
