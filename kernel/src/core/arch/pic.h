#ifndef CORE_PIC_H
#define CORE_PIC_H

#include <stdbool.h>
#include <core/version.h>
#include <core/cmd.h>

/* codebase: 0.4.0 */

/* 8259 PIC pair. This is the seam an APIC would replace:
 * callers only use mask / unmask / eoi, so swapping controllers changes pic.c and nothing else. */

/* lapic */

enum lapic_mode {
    LAPIC_MODE_UNINIT = 0,
    LAPIC_MODE_DISABLED,
    LAPIC_MODE_MMIO_MAPPED,
    LAPIC_MODE_MAP_FAILED,
    LAPIC_MODE_X2APIC_UNSUPPORTED,
};

enum {
    MSR_IA32_APIC_BASE     = 0x1Bu,
    IA32_APIC_BASE_EXTD    = 1u << 10,
    IA32_APIC_BASE_EN      = 1u << 11,
    IA32_APIC_BASE_ADDR_MS = 0x000ffffffffff000ull,

    LAPIC_REG_SVR          = 0x0F0u,
    LAPIC_REG_EOI          = 0x0B0u,
    LAPIC_REG_LINT0        = 0x350u,

    LAPIC_SVR_ENABLE       = 1u << 8,
    LAPIC_SVR_VEC_MASK     = 0xFFu,
    LAPIC_SPURIOUS_VEC     = 0xFFu,
    LAPIC_LINT0_EXTINT     = 0x700u,
};

struct lapic_state {
    uint32_t        seq;
    enum lapic_mode mode;
    bool            virtual_wire_active;
    uint64_t        phys_base;
    volatile uint32_t *mmio;
    uint32_t        boot_svr;
    uint32_t        boot_lint0;
    uint32_t        svr;
    uint32_t        lint0;
};

struct lapic_info {
    enum lapic_mode mode;
    bool            virtual_wire_active;
    uint64_t        phys_base;
    uint32_t        boot_svr;
    uint32_t        boot_lint0;
    uint32_t        svr;
    uint32_t        lint0;
};

/* Read-only snapshot for shell/diagnostics; safe from any context. */
struct lapic_info lapic_get_info(void);


/* Remap the PIC away from the exception vectors and mask every line.
 * Call this before the first cpu_sti(). */
void pic_init(void);

void pic_mask(int irq);
void pic_unmask(int irq);   /* unmasking a slave line (8-15) also opens the IRQ2 cascade */

/* End-of-interrupt. Slave lines need both controllers acknowledged.
 *
 * Do NOT call this after pic_irq_is_spurious() returns true.
 * That function already sent the correct (or no) EOI, and a second one will desynchronise the in-service register. */
void pic_eoi(int irq);

/* IRQ7 and IRQ15 can fire with nothing behind them.
 * Returns true if this one is spurious; the right (or no) EOI has already been sent, so the caller must NOT call pic_eoi(). */
bool pic_irq_is_spurious(int irq);

/* lapic modes */
void lapic_virtual_wire(void);
void lapic_probe_and_wire(struct lapic_state *s);

/* diagnostics */
int cmd_lapic_fn(const struct cmd_args *a);
#endif
