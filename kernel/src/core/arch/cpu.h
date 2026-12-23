#ifndef CORE_CPU_H
#define CORE_CPU_H
#include <stdarg.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/* codebase: 0.4.0 */

/*  Time  */

/* TSC field. Non-serializing; sufficient for an estimated timestamp. */
static inline uint64_t rdtsc(void) {
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}

/* Discover TSC frequency in Hz.
 * Should be at CPUID 0x15, a family/model table for the ECX==0 case.
 * Returns default fallback if no estimate is available. No panics, no blocks. */
uint64_t cpu_tsc_hz(void);

/*
 * Port I/O
 *
 * Patch: every port access now carries a "memory" clobber. A port write
 * can have observable side effects on memory (device DMA, MMIO-adjacent
 * registers), and a sequence of port accesses must not be reordered by
 * the compiler relative to memory. The clobber is a compiler barrier,
 * not a CPU fence, so it costs nothing at runtime.
 *  */

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

static inline uint8_t inb(uint16_t port) {
    uint8_t val;
    __asm__ volatile ("inb %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

/* Patch: added for symmetry with inw. */
static inline void outw(uint16_t port, uint16_t val) {
    __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

static inline uint16_t inw(uint16_t port) {
    uint16_t val;
    __asm__ volatile ("inw %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

/* Note: Moved up from the "PCI handlers" section.
 * outl/inl are general 32-bit port I/O; PCI happens to use them,
 * but so does anything else that talks to a 32-bit port. */
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

static inline uint32_t inl(uint16_t port) {
    uint32_t val;
    __asm__ volatile ("inl %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

/* Read `count` 16-bit words from a port into memory (ATA PIO uses this).
 * void* drops volatile; callers doing volatile MMIO must use inline asm directly. */
static inline void insw(uint16_t port, void *addr, uint64_t count) {
    __asm__ volatile ("rep insw" : "+D"(addr), "+c"(count) : "d"(port) : "memory");
}

static inline void outsw(uint16_t port, const void *addr, uint64_t count) {
    __asm__ volatile ("rep outsw" : "+S"(addr), "+c"(count) : "d"(port) : "memory");
}

/*
 * Interrupt control
 *  */

/* cli/sti also act as compiler barriers ("memory"):
 * code that checks a flag an interrupt handler sets must not be reordered
 * across them. */
static inline void cpu_cli(void) { __asm__ volatile ("cli" ::: "memory"); }
static inline void cpu_sti(void) { __asm__ volatile ("sti" ::: "memory"); }

/* Patch: hlt now carries a "memory" clobber. It is a synchronisation
 * point; code after the halt may depend on data the wakeup interrupt
 * wrote, and the compiler must not move that data across the hlt. */
static inline void cpu_hlt(void) { __asm__ volatile ("hlt" ::: "memory"); }

/* sti immediately followed by hlt, in ONE asm statement.
 * The CPU delays interrupt delivery until after the instruction following sti,
 * so a wakeup cannot slip in between the two and be lost.
 * This is the only race-free way to sleep until an interrupt. Use it as:
 *     cpu_cli(); while (!condition) { cpu_sti_hlt(); cpu_cli(); } ...
 */
static inline void cpu_sti_hlt(void) { __asm__ volatile ("sti; hlt" ::: "memory"); }

#define CPU_RFLAGS_IF (1ull << 9)

/* Disable interrupts and return the previous RFLAGS;
 * give that value back to cpu_irq_restore() to re-enable ONLY if they were enabled before.
 * This is what a function should use instead of a bare cpu_sti():
 * it must not turn interrupts on behind a caller that had them off. */
static inline uint64_t cpu_irq_save(void) {
    uint64_t flags;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static inline void cpu_irq_restore(uint64_t flags) {
    if (flags & CPU_RFLAGS_IF)
        cpu_sti();
}

/*
 * Control registers and paging
 *
 * Patch: read_cr2/read_cr3/write_cr3/invlpg now carry a "memory" clobber.
 * A CR3 write changes the entire address-space mapping,
 * and an invlpg invalidates a TLB entry. Without the clobber,
 * the compiler is free to hoist a store above the CR3 write,
 * which is exactly the kind of bug that shows up once and never reproduces.
 *  */

static inline uint64_t read_cr2(void) {
    uint64_t v;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(v) : : "memory");
    return v;
}

static inline uint64_t read_cr3(void) {
    uint64_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v) : : "memory");
    return v;
}

static inline void write_cr3(uint64_t v) {
    __asm__ volatile ("mov %0, %%cr3" :: "r"(v) : "memory");
}

static inline void invlpg(const void *addr) {
    __asm__ volatile ("invlpg (%0)" :: "r"(addr) : "memory");
}

/*
 * Descriptor tables
 *  */

/* Descriptor-table register image used by lgdt / lidt. */
struct dt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static inline void cpu_lgdt(const struct dt_ptr *p) {
    __asm__ volatile ("lgdt %0" :: "m"(*p) : "memory");
}

static inline void cpu_lidt(const struct dt_ptr *p) {
    __asm__ volatile ("lidt %0" :: "m"(*p) : "memory");
}

/* Patch: kept the "memory" clobber that was already here.
 * Loading the task register changes what the CPU will do on the next privilege transition; nothing may be reordered across it. */
static inline void cpu_ltr(uint16_t selector) {
    __asm__ volatile ("ltr %0" :: "r"(selector) : "memory");
}

/*
 * Halt
 *  */

/* Stop this CPU for good. Interrupts off first so nothing can wake it. */
__attribute__((noreturn))
static inline void cpu_halt_forever(void) {
    cpu_cli();
    for (;;)
        __asm__ volatile ("hlt" ::: "memory");
}

/*
 * CPUID
 *  */

static inline void cpuid(uint32_t leaf, uint32_t subleaf,
                         uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile ("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                              : "a"(leaf), "c"(subleaf) : "memory");
}


/* extras utilities */

static inline void cpu_relax(void)  { __asm__ volatile ("pause"  ::: "memory"); }
static inline void cpu_lfence(void) { __asm__ volatile ("lfence" ::: "memory"); }
static inline void cpu_sfence(void) { __asm__ volatile ("sfence" ::: "memory"); }
static inline void cpu_mfence(void) { __asm__ volatile ("mfence" ::: "memory"); }

/* rdtsc that cannot execute ahead of earlier instructions. */
static inline uint64_t rdtsc_ordered(void) {
    uint32_t lo, hi;
    __asm__ volatile ("lfence; rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

/* MSRs. A bad index raises #GP: check cpu_has(CPU_F_MSR) and know the register. */
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr) : "memory");
    return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr(uint32_t msr, uint64_t v) {
    __asm__ volatile ("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}

static inline uint64_t read_rflags(void) {
    uint64_t v;
    __asm__ volatile ("pushfq; pop %0" : "=r"(v) :: "memory");
    return v;
}
static inline uint64_t read_cr0(void) {
    uint64_t v; __asm__ volatile ("mov %%cr0, %0" : "=r"(v) :: "memory"); return v;
}
static inline uint64_t read_cr4(void) {
    uint64_t v; __asm__ volatile ("mov %%cr4, %0" : "=r"(v) :: "memory"); return v;
}

/* CPUID Probe, sweep and cache, all getters below call cpu_probe() lazily.  */

struct cpu_info {
    char     vendor[13];        /* "GenuineIntel", "AuthenticAMD", ... */
    char     brand[49];         /* marketing name, "" if the CPU has none */
    char     hypervisor[13];    /* "KVMKVMKVM", "TCGTCGTCGTCG", ... or "" if bare metal */
    uint32_t family, model, stepping;
    uint32_t max_leaf, max_ext_leaf;
    uint32_t logical_cpus;      /* logical processors in the package */
    uint32_t threads_per_core;
    uint8_t  phys_bits, virt_bits;
};

/* Features, in display order. Add one: a row in cpu.c's table + one name here. */
enum cpu_feature {
    CPU_F_FPU, CPU_F_TSC, CPU_F_MSR, CPU_F_PAE, CPU_F_APIC, CPU_F_CMOV, CPU_F_MMX,
    CPU_F_SSE, CPU_F_SSE2, CPU_F_SSE3, CPU_F_SSSE3, CPU_F_SSE41, CPU_F_SSE42,
    CPU_F_X2APIC, CPU_F_AES, CPU_F_AVX, CPU_F_RDRAND, CPU_F_HYPERVISOR,
    CPU_F_AVX2, CPU_F_RDSEED, CPU_F_NX, CPU_F_PDPE1GB, CPU_F_LM, CPU_F_TSC_INVARIANT,
    CPU_F_COUNT
};

const struct cpu_info *cpu_probe(void);
bool        cpu_has(enum cpu_feature f);
const char *cpu_feature_name(enum cpu_feature f);   /* "?" if out of range */
bool        cpu_is_virtualised(void);

/* Where cpu_tsc_hz() got its answer from (valid after the first call). */
enum cpu_tsc_src { CPU_TSC_NONE, CPU_TSC_CPUID15, CPU_TSC_HYPERVISOR, CPU_TSC_CPUID16 };
enum cpu_tsc_src cpu_tsc_source(void);
const char      *cpu_tsc_source_name(void);         /* "none", "cpuid.15", "hypervisor", "cpuid.16" */

/* Caches. Walk idx = 0,1,2.. until false. size is in bytes. */
struct cpu_cache { uint8_t level; char type; /* 'D','I','U' */ uint32_t size; uint32_t line; uint16_t ways; };
bool cpu_cache_get(uint32_t idx, struct cpu_cache *out);

/* Hardware entropy. false if the CPU lacks it or keeps failing. */
bool cpu_rdrand64(uint64_t *out);
bool cpu_rdseed64(uint64_t *out);

/* Frame-pointer backtrace (needs -fno-omit-frame-pointer, which you already use).
 * Writes up to `max` return addresses, returns how many. Safe against garbage chains. */
size_t cpu_backtrace(uint64_t *out, size_t max);


/* cpu features  */

bool cpu_feature_enable(enum cpu_feature f);

#endif
