#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/arch/cpu.h>
#include <core/arch/isr.h>
#include <core/arch/pic.h>
#include <core/panic.h>

/* codebase: 0.4.0 */

enum {
    EXCEPTION_COUNT       = 32,
    IRQ_COUNT             = 16,
    IRQ_CASCADE           = 2,
    LAPIC_SPURIOUS_VECTOR = 0xFF,
    /* Bitmask of x86_64 exceptions (vectors 0..31) that push an error code. */
    EXCEPTION_ERROR_MASK  = (1u << 8)  | (1u << 10) | (1u << 11) | (1u << 12) |
                            (1u << 13) | (1u << 14) | (1u << 17) | (1u << 21) |
                            (1u << 29) | (1u << 30),
};

_Static_assert(sizeof(struct isr_frame) == 22 * 8,           "isr.h: isr_frame must match isr_common's pushes");
_Static_assert(offsetof(struct isr_frame, r15)    == 0 * 8,  "isr.h: isr_frame.r15 offset mismatch");
_Static_assert(offsetof(struct isr_frame, rax)    == 14 * 8, "isr.h: isr_frame.rax offset mismatch");
_Static_assert(offsetof(struct isr_frame, vector) == 15 * 8, "isr.h: isr_frame.vector offset mismatch");
_Static_assert(offsetof(struct isr_frame, error)  == 16 * 8, "isr.h: isr_frame.error offset mismatch");
_Static_assert(offsetof(struct isr_frame, rip)    == 17 * 8, "isr.h: isr_frame.rip offset mismatch");
_Static_assert(offsetof(struct isr_frame, ss)     == 21 * 8, "isr.h: isr_frame.ss offset mismatch");

bool isr_has_error_code(int v) {
    if (v < 0 || v >= EXCEPTION_COUNT)
        return false;
    return (EXCEPTION_ERROR_MASK & (1u << (unsigned)v)) != 0;
}

const char *isr_exception_name(int v) {
    static const char *const names[EXCEPTION_COUNT] = {
        "#DE divide error",             "#DB debug",
        "NMI non-maskable interrupt",   "#BP breakpoint",
        "#OF overflow",                 "#BR bound range exceeded",
        "#UD invalid opcode",           "#NM device not available",
        "#DF double fault",             "coprocessor segment overrun",
        "#TS invalid TSS",              "#NP segment not present",
        "#SS stack-segment fault",      "#GP general protection fault",
        "#PF page fault",               "(reserved 15)",
        "#MF x87 floating-point error", "#AC alignment check",
        "#MC machine check",            "#XM SIMD floating-point error",
        "#VE virtualization exception", "#CP control protection",
        "(reserved 22)", "(reserved 23)", "(reserved 24)", "(reserved 25)",
        "(reserved 26)", "(reserved 27)",
        "#HV hypervisor injection",     "#VC VMM communication",
        "#SX security exception",       "(reserved 31)",
    };
    return (v >= 0 && v < EXCEPTION_COUNT) ? names[v] : "(not an exception)";
}

/*  IRQ table  */

struct irq_slot {
    irq_handler_t fn;
    void *ctx;
    uint32_t seq; /* odd while mutating slot metadata */
};

struct irq_stats {
    uint64_t count;
    uint64_t spurious;
    uint64_t unhandled;
};

static struct irq_slot irq_table[IRQ_COUNT];
static struct irq_stats irq_stats[IRQ_COUNT];

static inline bool irq_valid_line(int irq) {
    return irq >= 0 && irq < IRQ_COUNT;
}

static inline bool irq_allocatable_line(int irq) {
    return irq_valid_line(irq) && irq != IRQ_CASCADE;
}

static inline void stat_inc(uint64_t *stat) {
    uint64_t cur = __atomic_load_n(stat, __ATOMIC_RELAXED);
    __atomic_store_n(stat, cur + 1, __ATOMIC_RELAXED);
}

/* Snapshot handler + context without tearing against concurrent unregister. */
static bool irq_snapshot_slot(int irq, irq_handler_t *out_fn, void **out_ctx) {
    struct irq_slot *slot = &irq_table[irq];

    for (;;) {
        uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (seq & 1u) {
            __asm__ volatile("pause");
            continue;
        }

        irq_handler_t fn = __atomic_load_n(&slot->fn, __ATOMIC_ACQUIRE);
        void *ctx = __atomic_load_n(&slot->ctx, __ATOMIC_RELAXED);

        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t seq_end = __atomic_load_n(&slot->seq, __ATOMIC_RELAXED);
        if (seq == seq_end) {
            *out_fn = fn;
            *out_ctx = ctx;
            return fn != NULL;
        }
    }
}

int irq_register(int irq, irq_handler_t fn, void *ctx) {
    if (!irq_allocatable_line(irq) || fn == NULL)
        return -1;

    uint64_t flags = cpu_irq_save();
    struct irq_slot *slot = &irq_table[irq];

    if (__atomic_load_n(&slot->fn, __ATOMIC_RELAXED) != NULL) {
        cpu_irq_restore(flags);
        return -1;
    }

    uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->seq, seq + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->ctx, ctx, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->fn, fn, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->seq, seq + 2u, __ATOMIC_RELEASE);

    pic_unmask(irq);

    cpu_irq_restore(flags);
    return 0;
}

void irq_unregister(int irq) {
    if (!irq_allocatable_line(irq))
        return;

    uint64_t flags = cpu_irq_save();
    struct irq_slot *slot = &irq_table[irq];

    pic_mask(irq); /* mask first: line should not fire after this */

    uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->seq, seq + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->fn, NULL, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->ctx, NULL, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->seq, seq + 2u, __ATOMIC_RELEASE);

    cpu_irq_restore(flags);
}

struct irq_info irq_get_info(int irq) {
    struct irq_info info = {0};
    if (!irq_valid_line(irq))
        return info;

    irq_handler_t fn = NULL;
    void *ctx = NULL;
    info.registered = irq_snapshot_slot(irq, &fn, &ctx);
    info.count      = __atomic_load_n(&irq_stats[irq].count, __ATOMIC_RELAXED);
    info.spurious   = __atomic_load_n(&irq_stats[irq].spurious, __ATOMIC_RELAXED);
    info.unhandled  = __atomic_load_n(&irq_stats[irq].unhandled, __ATOMIC_RELAXED);
    return info;
}

/*  the one entry point  */

static void dispatch_pic_irq(int irq) {
    if (pic_irq_is_spurious(irq)) { /* EOI already handled by the check */
        stat_inc(&irq_stats[irq].spurious);
        return;
    }

    stat_inc(&irq_stats[irq].count);

    irq_handler_t fn = NULL;
    void *ctx = NULL;
    if (irq_snapshot_slot(irq, &fn, &ctx))
        fn(ctx);
    else
        stat_inc(&irq_stats[irq].unhandled);

    pic_eoi(irq);
}

void interrupt_dispatch(struct isr_frame *f) {
    uint64_t v = f->vector;

    /* Coupled to pic.c lapic_virtual_wire(): SVR spurious vector is written as 0xFF. */
    if (v == LAPIC_SPURIOUS_VECTOR)
        return;

    if (v < EXCEPTION_COUNT)
        panic_exception(f);

    if (v >= PIC_VECTOR_BASE && v < PIC_VECTOR_BASE + IRQ_COUNT) {
        dispatch_pic_irq((int)(v - PIC_VECTOR_BASE));
        return;
    }

    panic_exception(f);
}
