#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <core/version.h>
#include <core/arch/cpu.h>

/* codebase: 0.4.0 */

/* CPUID leaf 0x15 reports the ratio of the TSC frequency to the core
 * crystal clock:
 *     EBX = TSC numerator   (TSC ticks per crystal tick)
 *     EAX = TSC denominator
 *     ECX = crystal Hz, or 0 if the CPU does not report it
 * TSC_Hz = (EBX / EAX) * ECX.
 * When ECX is 0, the crystal frequency comes from the family/model table.
 * If leaf 0x15 gives nothing, two fallbacks follow:
 * the hypervisor timing leaf 0x40000010 (TSC kHz in EAX) and, on Intel, leaf 0x16 (base MHz,
 * which is what the TSC ticks at on those parts). cpu_tsc_source() says which one answered.
 */

static enum cpu_tsc_src g_tsc_src = CPU_TSC_NONE;

/* Nominal core crystal clock for common Intel families, in Hz.
 * Returns 0 when unknown, including every AMD CPU: AMD leaf 0x15 is not
 * populated, so there is no crystal to report. */
static uint64_t crystal_hz_for(uint32_t family, uint32_t model) {
    if (family != 0x06)
        return 0;
    switch (model) {
    case 0x4E: case 0x5E:                    /* Skylake, Kaby Lake */
    case 0x8E: case 0x9E:                    /* Coffee Lake        */
    case 0xA5: case 0xA6:                    /* Comet Lake         */
    case 0x66:                               /* Cannon Lake        */
    case 0x7D: case 0x7E:                    /* Ice Lake           */
    case 0x8C: case 0x8D:                    /* Tiger Lake         */
    case 0x9A:                               /* Alder Lake Mobile  */
    case 0x97: case 0x98:                    /* Alder Lake Desktop */
    case 0xB7: case 0xBF:                    /* Raptor Lake        */
    case 0xAA: case 0xAC:                    /* Meteor Lake        */
    case 0xBA:                               /* Arrow Lake         */
    case 0xBD:                               /* Lunar Lake         */
        return 24000000;
    case 0x55:                               /* Skylake-X, Cascade Lake-X */
    case 0x6A: case 0x6C:                    /* Cooper Lake / Ice Lake-SP */
    case 0x8F:                               /* Sapphire Rapids    */
    case 0xCF:                               /* Emerald Rapids     */
    case 0xAE:                               /* Granite Rapids     */
        return 25000000;
    case 0x5C: case 0x5F:                    /* Goldmont, Denverton */
    case 0x7A:                               /* Goldmont Plus       */
        return 19200000;
    case 0x86:                               /* Tremont (Elkhart Lake) */
    case 0x96:                               /* Tremont (Jasper Lake)  */
        return 25000000;                     /* or 19.2 MHz, platform dependent */
    default:
        return 0;                           /* undefined type, fallback required */
    }
}

/* Decode CPUID.1 EAX into family/model/stepping. */
static void decode_fms(uint32_t eax, uint32_t *fam, uint32_t *mod, uint32_t *step) {
    uint32_t bf = (eax >> 8) & 0xF, bm = (eax >> 4) & 0xF;
    uint32_t f = bf, m = bm;
    if (bf == 0xF)                 f += (eax >> 20) & 0xFF;
    if (bf == 0x6 || bf == 0xF)    m += ((eax >> 16) & 0xF) << 4;
    *fam = f; *mod = m; *step = eax & 0xF;
}

static void put_regs(char *dst, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t r[4] = { a, b, c, d };
    for (int i = 0; i < 16; i++)
        dst[i] = (char)(r[i >> 2] >> ((i & 3) * 8));
}

uint64_t cpu_tsc_hz(void) {
    uint32_t eax, ebx, ecx, edx;

    cpuid(0, 0, &eax, &ebx, &ecx, &edx);
    uint32_t max_leaf = eax;
    bool intel = (ebx == 0x756E6547 && edx == 0x49656E69 && ecx == 0x6C65746E);

    /* Leaf 0x15 */
    if (max_leaf >= 0x15) {
        cpuid(0x15, 0, &eax, &ebx, &ecx, &edx);
        if (eax != 0 && ebx != 0) {
            uint64_t crystal = ecx;
            if (crystal == 0) {
                uint32_t f_eax, f_ebx, f_ecx, f_edx, fam, mod, step;
                cpuid(1, 0, &f_eax, &f_ebx, &f_ecx, &f_edx);
                decode_fms(f_eax, &fam, &mod, &step);
                crystal = crystal_hz_for(fam, mod);
            }
            if (crystal != 0) {
                g_tsc_src = CPU_TSC_CPUID15;
                return (uint64_t)ebx * crystal / eax;
            }
        }
    }

    /* Hypervisor timing leaf: EAX = TSC kHz (VMware, some KVM setups) */
    cpuid(1, 0, &eax, &ebx, &ecx, &edx);
    if (ecx & (1u << 31)) {
        cpuid(0x40000000, 0, &eax, &ebx, &ecx, &edx);
        if (eax >= 0x40000010) {
            cpuid(0x40000010, 0, &eax, &ebx, &ecx, &edx);
            if (eax != 0) {
                g_tsc_src = CPU_TSC_HYPERVISOR;
                return (uint64_t)eax * 1000ull;
            }
        }
    }

    /* Intel leaf 0x16: base MHz */
    if (intel && max_leaf >= 0x16) {
        cpuid(0x16, 0, &eax, &ebx, &ecx, &edx);
        if ((eax & 0xFFFF) != 0) {
            g_tsc_src = CPU_TSC_CPUID16;
            return (uint64_t)(eax & 0xFFFF) * 1000000ull;
        }
    }
    /* fallback */
    return CPU_TSC_FALLBACK;
}

enum cpu_tsc_src cpu_tsc_source(void) { return g_tsc_src; }

const char *cpu_tsc_source_name(void) {
    switch (g_tsc_src) {
    case CPU_TSC_CPUID15:    return "cpuid.15";
    case CPU_TSC_HYPERVISOR: return "hypervisor";
    case CPU_TSC_CPUID16:    return "cpuid.16";
    default:                 return "fallback";
    }
}

/*  probe  */

enum { R_EAX, R_EBX, R_ECX, R_EDX };
struct feat { uint32_t leaf; uint8_t reg, bit; const char *name; };

/* Order must match enum cpu_feature. */
static const struct feat feats[] = {
    { 1, R_EDX,  0, "fpu"    }, { 1, R_EDX,  4, "tsc"    }, { 1, R_EDX,  5, "msr"    },
    { 1, R_EDX,  6, "pae"    }, { 1, R_EDX,  9, "apic"   }, { 1, R_EDX, 15, "cmov"   },
    { 1, R_EDX, 23, "mmx"    }, { 1, R_EDX, 25, "sse"    }, { 1, R_EDX, 26, "sse2"   },
    { 1, R_ECX,  0, "sse3"   }, { 1, R_ECX,  9, "ssse3"  }, { 1, R_ECX, 19, "sse4.1" },
    { 1, R_ECX, 20, "sse4.2" }, { 1, R_ECX, 21, "x2apic" }, { 1, R_ECX, 25, "aes"    },
    { 1, R_ECX, 28, "avx"    }, { 1, R_ECX, 30, "rdrand" }, { 1, R_ECX, 31, "hypervisor" },
    { 7, R_EBX,  5, "avx2"   }, { 7, R_EBX, 18, "rdseed" },
    { 0x80000001u, R_EDX, 20, "nx"      }, { 0x80000001u, R_EDX, 26, "pdpe1gb" },
    { 0x80000001u, R_EDX, 29, "lm"      }, { 0x80000007u, R_EDX,  8, "tsc_inv" },
};
_Static_assert(sizeof feats / sizeof feats[0] == CPU_F_COUNT, "cpu: feature table out of step with enum cpu_feature");
_Static_assert(CPU_F_COUNT <= 64, "cpu: feature bitmap is 64 bits");

static struct cpu_info g_info;
static uint64_t        g_feat_bits;
static bool            g_probed;

const struct cpu_info *cpu_probe(void) {
    if (g_probed) return &g_info;
    uint32_t a, b, c, d, regs[4];

    cpuid(0, 0, &a, &b, &c, &d);
    g_info.max_leaf = a;
    put_regs(g_info.vendor, b, d, c, 0);      /* vendor order is EBX, EDX, ECX */
    g_info.vendor[12] = '\0';

    cpuid(0x80000000u, 0, &a, &b, &c, &d);
    g_info.max_ext_leaf = (a >= 0x80000000u) ? a : 0;

    cpuid(1, 0, &a, &b, &c, &d);
    decode_fms(a, &g_info.family, &g_info.model, &g_info.stepping);
    uint32_t htt = (d >> 28) & 1, max_ids = (b >> 16) & 0xFF;

    /* features */
    for (uint32_t i = 0; i < CPU_F_COUNT; i++) {
        uint32_t leaf = feats[i].leaf;
        bool ext = leaf >= 0x80000000u;
        if (ext ? leaf > g_info.max_ext_leaf : leaf > g_info.max_leaf) continue;
        cpuid(leaf, 0, &regs[0], &regs[1], &regs[2], &regs[3]);
        if ((regs[feats[i].reg] >> feats[i].bit) & 1)
            g_feat_bits |= 1ull << i;
    }

    /* brand string */
    g_info.brand[0] = '\0';
    if (g_info.max_ext_leaf >= 0x80000004u) {
        for (uint32_t i = 0; i < 3; i++) {
            cpuid(0x80000002u + i, 0, &a, &b, &c, &d);
            put_regs(g_info.brand + i * 16, a, b, c, d);
        }
        g_info.brand[48] = '\0';
    }

    /* hypervisor signature */
    g_info.hypervisor[0] = '\0';
    if (g_feat_bits & (1ull << CPU_F_HYPERVISOR)) {
        cpuid(0x40000000u, 0, &a, &b, &c, &d);
        put_regs(g_info.hypervisor, b, c, d, 0);
        g_info.hypervisor[12] = '\0';
    }

    /* topology: leaf 0xB if present, else the legacy HTT field */
    g_info.logical_cpus = htt && max_ids ? max_ids : 1;
    g_info.threads_per_core = 1;
    if (g_info.max_leaf >= 0xB) {
        for (uint32_t sub = 0; sub < 8; sub++) {
            cpuid(0xB, sub, &a, &b, &c, &d);
            uint32_t type = (c >> 8) & 0xFF;
            if (type == 0) break;
            if (type == 1) g_info.threads_per_core = b & 0xFFFF;
            if (type == 2) g_info.logical_cpus     = b & 0xFFFF;
        }
    }

    /* address widths */
    g_info.phys_bits = 36; g_info.virt_bits = 48;     /* conservative defaults */
    if (g_info.max_ext_leaf >= 0x80000008u) {
        cpuid(0x80000008u, 0, &a, &b, &c, &d);
        g_info.phys_bits = (uint8_t)(a & 0xFF);
        g_info.virt_bits = (uint8_t)((a >> 8) & 0xFF);
    }

    g_probed = true;
    return &g_info;
}

bool cpu_has(enum cpu_feature f) {
    if ((unsigned)f >= CPU_F_COUNT) return false;
    cpu_probe();
    return (g_feat_bits >> f) & 1;
}

const char *cpu_feature_name(enum cpu_feature f) { return (unsigned)f < CPU_F_COUNT ? feats[f].name : "undefined"; }

bool cpu_is_virtualised(void) { return cpu_has(CPU_F_HYPERVISOR); }

/*  caches  */

bool cpu_cache_get(uint32_t idx, struct cpu_cache *out) {
    const struct cpu_info *ci = cpu_probe();
    uint32_t leaf;
    if (ci->vendor[0] == 'G')                                   /* GenuineIntel */
        leaf = (ci->max_leaf >= 4) ? 4 : 0;
    else
        leaf = (ci->max_ext_leaf >= 0x8000001Du) ? 0x8000001Du : 0;   /* AMD */
    if (!leaf || !out) return false;

    uint32_t a, b, c, d;
    cpuid(leaf, idx, &a, &b, &c, &d);
    uint32_t type = a & 0x1F;
    if (type == 0) return false;

    uint32_t ways  = (b >> 22) + 1, parts = ((b >> 12) & 0x3FF) + 1;
    uint32_t line  = (b & 0xFFF) + 1, sets = c + 1;
    out->level = (uint8_t)((a >> 5) & 7);
    out->type  = type == 1 ? 'D' : type == 2 ? 'I' : 'U';
    out->line  = line;
    out->ways  = (uint16_t)ways;
    out->size  = ways * parts * line * sets;
    return true;
}

/*  entropy  */

bool cpu_rdrand64(uint64_t *out) {
    if (!out || !cpu_has(CPU_F_RDRAND)) return false;
    for (int i = 0; i < 10; i++) {
        uint64_t v; uint8_t ok;
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(v), "=qm"(ok) :: "cc");
        if (ok) { *out = v; return true; }
    }
    return false;
}

bool cpu_rdseed64(uint64_t *out) {
    if (!out || !cpu_has(CPU_F_RDSEED)) return false;
    for (int i = 0; i < CPU_RDSEED_MAX; i++) {          /* ref: config.h */
        uint64_t v; uint8_t ok;
        __asm__ volatile ("rdseed %0; setc %1" : "=r"(v), "=qm"(ok) :: "cc");
        if (ok) { *out = v; return true; }
        cpu_relax();
    }
    return false;
}

/*  backtrace  */

size_t cpu_backtrace(uint64_t *out, size_t max) {
    const uint64_t HALF = 0xFFFF800000000000ull;     /* kernel stacks live in the upper half */
    uint64_t *fp = __builtin_frame_address(0);
    size_t n = 0;
    while (n < max && (uint64_t)fp >= HALF && ((uint64_t)fp & 7) == 0) {
        uint64_t ret = fp[1];
        if (ret < HALF) break;
        out[n++] = ret;
        uint64_t *next = (uint64_t *)fp[0];
        if (next <= fp) break;                       /* chain must climb */
        fp = next;
    }
    return n;
}

/* cpu features */

static void sse_enable(void) {
    uint64_t cr0 = (read_cr0() & ~((1ull << 2) | (1ull << 3))) | (1ull << 1);
    __asm__ volatile ("mov %0, %%cr0" :: "r"(cr0) : "memory");
    uint64_t cr4 = read_cr4() | (1ull << 9) | (1ull << 10);
    __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4) : "memory");
    uint32_t mxcsr = 0x1F80;
    __asm__ volatile ("ldmxcsr %0" :: "m"(mxcsr));
}

bool cpu_feature_enable(enum cpu_feature f) {
    if (!cpu_has(f)) return false;
    switch (f) {
    case CPU_F_SSE: sse_enable(); return true;
    default:        return false;
    }
}
