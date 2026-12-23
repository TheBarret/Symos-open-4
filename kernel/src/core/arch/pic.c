#include <stdbool.h>
#include <stdint.h>
#include <core/arch/cpu.h>
#include <core/arch/pic.h>
#include <core/arch/vmm.h>
#include <core/klog.h>
#include <core/cmd.h>
#include <core/kprintf.h>

/* codebase: 0.4.0 */

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

#define PIC_EOI        0x20
#define PIC_READ_ISR   0x0B     /* OCW3: next read of the command port returns the In-Service Register */

#define ICW1_INIT      0x10
#define ICW1_ICW4      0x01
#define ICW4_8086      0x01

#define LAPIC_VA     VMM_DYNAMIC_LAPIC   /* see vmm.h: structurally clear of VMM_DYNAMIC_VMTEST */
#define LAPIC_SVR    (0x0F0 / 4)
#define LAPIC_LINT0  (0x350 / 4)


static uint16_t irq_mask_bits = 0xFFFF;     /* bit n set = IRQ n masked */

static struct lapic_info lapic_t_info;

/* wait utility (8259 is slow, write to the unused port 0x80 gives it time to settle) */
static inline void io_wait(void) { outb(0x80, 0); }

/* mask */
static void write_masks(void) {
    outb(PIC1_DATA, (uint8_t)(irq_mask_bits & 0xFF));
    outb(PIC2_DATA, (uint8_t)(irq_mask_bits >> 8));
}

/* lapic, virtual wire (graceful) */

static struct lapic_state pic_wire; /* lapic state */

static inline uint32_t lapic_read(const struct lapic_state *s, uint32_t reg) {
    return s->mmio[reg / 4u];
}

static inline void lapic_write(struct lapic_state *s, uint32_t reg, uint32_t val) {
    s->mmio[reg / 4u] = val;
}

void lapic_probe_and_wire(struct lapic_state *s) {
    uint32_t lo = 0, hi = 0;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_IA32_APIC_BASE));

    s->phys_base = (((uint64_t)hi << 32) | lo) & IA32_APIC_BASE_ADDR_MS;

    if (!(lo & IA32_APIC_BASE_EN)) {
        __atomic_store_n(&s->mode, LAPIC_MODE_DISABLED, __ATOMIC_RELEASE);
        return;
    }
    if (lo & IA32_APIC_BASE_EXTD) {
        __atomic_store_n(&s->mode, LAPIC_MODE_X2APIC_UNSUPPORTED, __ATOMIC_RELEASE);
        klog_warning("pic.h: lapic, x2APIC active (MSR mode not supported), PIC-direct only\n");
        return;
    }
    if (!vmm_map(LAPIC_VA, s->phys_base, VMM_WRITE | VMM_NX | VMM_NOCACHE)) {
        __atomic_store_n(&s->mode, LAPIC_MODE_MAP_FAILED, __ATOMIC_RELEASE);
        klog_warning("pic.h: lapic, vmm_map failed for phys=0x%llx, PIC-direct only\n",
                     (unsigned long long)s->phys_base);
        return;
    }

    s->mmio = (volatile uint32_t *)LAPIC_VA;
    s->boot_svr   = lapic_read(s, LAPIC_REG_SVR);
    s->boot_lint0 = lapic_read(s, LAPIC_REG_LINT0);

    s->svr   = (s->boot_svr & ~LAPIC_SVR_VEC_MASK) | LAPIC_SVR_ENABLE | LAPIC_SPURIOUS_VEC;
    s->lint0 = LAPIC_LINT0_EXTINT;

    lapic_write(s, LAPIC_REG_SVR, s->svr);
    lapic_write(s, LAPIC_REG_LINT0, s->lint0);
    s->virtual_wire_active = true;

    __atomic_store_n(&s->mode, LAPIC_MODE_MMIO_MAPPED, __ATOMIC_RELEASE);
    klog("• LAPIC    [OK] boot_lint0=%08x, boot_svr=%08x -> svr=%08x, vec=0x%02lx\n",
         s->boot_lint0, s->boot_svr, s->svr, LAPIC_SPURIOUS_VEC);
}
/* lapic, virtual wire (dirty) */
void lapic_virtual_wire(void) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1B));   /* IA32_APIC_BASE */
    if (!(lo & (1u << 11)) || (lo & (1u << 10)))
        return;     /* APIC off: the PIC already reaches the CPU. x2APIC: registers are MSRs, not handled yet */
    uint64_t phys = (((uint64_t)hi << 32) | lo) & 0x000ffffffffff000ull;
    if (!vmm_map(LAPIC_VA, phys, VMM_WRITE | VMM_NX | VMM_NOCACHE)) {
        /* If the map fails, IRQs never arrive and the only clue would be the absence of activity. */
        klog_warning("lapic_virtual_wire() map failed, PIC-direct only\n");
        return;
    }
    volatile uint32_t *r = (volatile uint32_t *)LAPIC_VA;
    klog("• LAPIC    [OK] boot_lint0=%08x, boot_svr=%08x\n", r[LAPIC_LINT0], r[LAPIC_SVR]);
    r[LAPIC_SVR]   = (r[LAPIC_SVR] & ~0xFFu) | 0x100 | 0xFF;   /* software-enable, spurious vector 0xFF */
    r[LAPIC_LINT0] = 0x700;                                    /* ExtINT, unmasked */
}


/* pic_mask and pic_unmask bracket their read-modify-write of irq_mask_bits
 * and the two write_masks() outb's in an IRQ-save region. Without it a
 * nested (or, later, SMP) caller can lose a bit update or interleave the
 * two outb's, leaving the shadow and the hardware out of step. */

void pic_mask(int irq) {
    if (irq < 0 || irq > 15)
        return;
    uint64_t flags = cpu_irq_save();
    irq_mask_bits |= (uint16_t)(1u << irq);
    write_masks();
    cpu_irq_restore(flags);
}

/* Unmasking a slave line opens the IRQ2 cascade. Masking a slave line does
 * NOT re-mask the cascade: IRQ2 stays open even if no slave IRQ is unmasked.
 * Harmless (the slave cannot assert without its own line unmasked), but the
 * shadow mask no longer reflects a pure AND of the slave IRQs. */
void pic_unmask(int irq) {
    if (irq < 0 || irq > 15)
        return;
    uint64_t flags = cpu_irq_save();
    irq_mask_bits &= (uint16_t)~(1u << irq);
    if (irq >= 8)
        irq_mask_bits &= (uint16_t)~(1u << 2);      /* open the cascade too */
    write_masks();
    cpu_irq_restore(flags);
}

/* Bounds check: pic_mask and pic_unmask already guard the same range.
 * An out-of-range EOI would be sent to one or both controllers with no
 * corresponding interrupt, which can unmask a pending line early. */
void pic_eoi(int irq) {
    if (irq < 0 || irq > 15)
        return;
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

/* Spurious IRQ7 / IRQ15. Occurs when a device drops its request line before
 * the CPU can acknowledge it. The ISR (In-Service Register) is read via OCW3;
 * a zero in the top bit means no interrupt was actually in service. */

bool pic_irq_is_spurious(int irq) {
    if (irq == 7) {
        outb(PIC1_CMD, PIC_READ_ISR);
        if (!(inb(PIC1_CMD) & 0x80))
            return true;                /* spurious master IRQ7: send NO EOI */
    } else if (irq == 15) {
        outb(PIC2_CMD, PIC_READ_ISR);
        if (!(inb(PIC2_CMD) & 0x80)) {
            outb(PIC1_CMD, PIC_EOI);    /* the master saw the cascade line, so it needs one */
            return true;                /* but the slave gets none */
        }
    }
    return false;
}

/* diagnostics & inspection */

#define LAPIC_BAR_W 24u

static const char *lapic_mode_label(enum lapic_mode mode) {
    switch (mode) {
    case LAPIC_MODE_MMIO_MAPPED:       return "MMIO";
    case LAPIC_MODE_DISABLED:          return "OFF ";
    case LAPIC_MODE_MAP_FAILED:        return "ERR ";
    case LAPIC_MODE_X2APIC_UNSUPPORTED:return "X2AP";
    case LAPIC_MODE_UNINIT:
    default:                           return "INIT";
    }
}

static const char *lapic_mode_detail(enum lapic_mode mode) {
    switch (mode) {
    case LAPIC_MODE_MMIO_MAPPED:       return "mapped";
    case LAPIC_MODE_DISABLED:          return "disabled";
    case LAPIC_MODE_MAP_FAILED:        return "map failed";
    case LAPIC_MODE_X2APIC_UNSUPPORTED:return "x2apic unsupported";
    case LAPIC_MODE_UNINIT:
    default:                           return "uninitialized";
    }
}

struct lapic_info lapic_get_info(void) {
    struct lapic_info info = {0};
    struct lapic_state *s = &pic_wire;

    for (;;) {
        uint32_t seq0 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (seq0 & 1u) {
            __asm__ volatile("pause");
            continue;
        }

        info.mode                = __atomic_load_n(&s->mode, __ATOMIC_RELAXED);
        info.virtual_wire_active = __atomic_load_n(&s->virtual_wire_active, __ATOMIC_RELAXED);
        info.phys_base           = __atomic_load_n(&s->phys_base, __ATOMIC_RELAXED);
        info.boot_svr            = __atomic_load_n(&s->boot_svr, __ATOMIC_RELAXED);
        info.boot_lint0          = __atomic_load_n(&s->boot_lint0, __ATOMIC_RELAXED);
        info.svr                 = __atomic_load_n(&s->svr, __ATOMIC_RELAXED);
        info.lint0               = __atomic_load_n(&s->lint0, __ATOMIC_RELAXED);

        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t seq1 = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
        if (seq0 == seq1)
            return info;
    }
}

static void draw_lapic_svr_bar(uint32_t svr, size_t cols) {
    /* First half: software enable (bit 8). Second half: spurious vector (0xFF). */
    size_t half = cols / 2u;
    bool enabled = (svr & (1u << 8)) != 0;
    bool vec_ff  = (svr & 0xFFu) == 0xFFu;

    kprintf("[");
    for (size_t i = 0; i < cols; i++) {
        if (i < half)
            kprintf("%c", enabled ? '+' : '-');
        else
            kprintf("%c", vec_ff ? '+' : '-');
    }
    kprintf("]");
}

static void lapic_display_status(const struct lapic_info *info) {
    const char *wire = info->virtual_wire_active ? "EXTINT" : "BYPASS";
    uint8_t sp_vec = (uint8_t)(info->svr & 0xFFu);
    bool sw_en = (info->svr & (1u << 8)) != 0;

    kprintf("LAPIC Status\n");
    kprintf("  ┬ Mode %s (%s), wire=%s, svr=%s, spvec=0x%02x\n",
            lapic_mode_label(info->mode), lapic_mode_detail(info->mode),
            wire, sw_en ? "ON" : "OFF", (unsigned)sp_vec);
    kprintf("  └─[Phys 0x%012llx] ", (unsigned long long)info->phys_base);
    draw_lapic_svr_bar(info->svr, LAPIC_BAR_W);
    kprintf(" svr=%08x lint0=%08x\n",
            (unsigned)info->svr, (unsigned)info->lint0);
    kprintf("  └─[Boot] boot_svr=%08x boot_lint0=%08x\n",
            (unsigned)info->boot_svr, (unsigned)info->boot_lint0);
    kprintf("  └───────────────────────────────────────────────────────────────────────────────────┐\n");
}

int cmd_lapic_fn(const struct cmd_args *a) {
    (void)a;
    lapic_display_status(&lapic_t_info);
    return CMD_OK;
}

/* init */
void pic_init(void) {
    /* ICW1: start initialisation, expect ICW4. */
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    /* ICW2: vector offsets. Without this IRQ0-7 land on vectors 8-15,
     * on top of the CPU exceptions (IRQ0 would look like a double fault). */
    outb(PIC1_DATA, PIC_VECTOR_BASE);      io_wait();
    outb(PIC2_DATA, PIC_VECTOR_BASE + 8);  io_wait();
    /* ICW3: the slave hangs off the master's IRQ2. */
    outb(PIC1_DATA, 1 << 2);               io_wait();
    outb(PIC2_DATA, 2);                    io_wait();
    /* ICW4: 8086 mode. */
    outb(PIC1_DATA, ICW4_8086);            io_wait();
    outb(PIC2_DATA, ICW4_8086);            io_wait();

    /* Everything masked: nothing fires until a handler asks for its line. */
    irq_mask_bits = 0xFFFF;
    write_masks();
    if (LAPIC_PROBE) {
        lapic_probe_and_wire(&pic_wire);
    } else {
        lapic_virtual_wire();
    }
    /* global object */
    lapic_t_info = lapic_get_info();

    klog("• PIC      [OK] mode=%s, base=0x%02x, probe=%s\n",
        lapic_mode_label(lapic_t_info.mode),
        PIC_VECTOR_BASE, LAPIC_PROBE ? "true" : "false");
}
