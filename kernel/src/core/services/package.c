#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <core/version.h>

#include <lib/mem.h>
#include <lib/string.h>
#include <lib/measure.h>

#include <core/klog.h>
#include <core/kprintf.h>
#include <core/cmd.h>
#include <core/ext.h>

#include <core/services/package.h>
#include <core/services/logger.h>
#include <limine.h>

/* codebase: 0.4.0 */

/* Limine Package Manager */
static struct pk_stats stats;

__attribute__((used, section(".limine_requests")))
static volatile struct limine_module_request mod_req = {
    .id = LIMINE_MODULE_REQUEST_ID,
    .revision = 0,
};

int pk_count(void) {
    if (!mod_req.response) return 0;
    return (int)mod_req.response->module_count;
}

const struct pk_module *pk_get(int index) {
    log_write("package.h: pk_get(index=%i)\n", (signed)index);
    static struct pk_module out;
    if (!mod_req.response) return NULL;
    if (index < 0 || (uint64_t)index >= mod_req.response->module_count) return NULL;
    const struct limine_file *f = mod_req.response->modules[index];
    out.path    = f->path;
    out.data    = f->address;
    out.size    = f->size;
    return &out;
}

const struct pk_module *pk_find(const char *path) {
    stats.lookups++;
    log_write("package.h: pk_find(request=%s)\n", path);
    if (!path) { stats.misses++; return NULL; }
    for (int i = 0, n = pk_count(); i < n; i++) {
        const struct pk_module *m = pk_get(i);
        if (m && m->path && strcmp(m->path, path) == 0) {
            stats.hits++;
            stats.bytes_exposed += m->size;
            return m;
        }
    }
    stats.misses++;
    return NULL;
}

/* diagnostics */

struct pk_stats pk_get_stats(void) { return stats; }

int cmd_pkg_list(const struct cmd_args *a) {
    (void)a;
    kprintf("Modules Status\n");
    int n = pk_count();
    if (n == 0) {
        kprintf("package.h: found no modules\n");
        return 0;
    }

    const struct pk_stats n_meta = pk_get_stats();
    if (n_meta.hits > 0) {
        char tmp_bytes[32];
        bytes_format_i64(tmp_bytes, sizeof(tmp_bytes), (unsigned long)n_meta.bytes_exposed, NULL);
        kprintf("  Processed  : %u/%u\n", (unsigned)n_meta.hits, (unsigned)n_meta.misses);
        kprintf("  Total      : %s\n\n", tmp_bytes);
    }
    kprintf("  ┐ MODULE                                          ┐ SIZE\n");
    kprintf("  └─────────────────────────────────────────────────┼──────────────┐\n");
    for (int i = 0; i < n; i++) {
        const struct pk_module *m = pk_get(i);
        char tmp_runs[32];
        bytes_format_i64(tmp_runs, sizeof(tmp_runs), (unsigned long long)m->size, NULL);
        kprintf("    %-52s %8s\n", m->path ? m->path : "(null)", tmp_runs);
    }
    kprintf("  └────────────────────────────────────────────────────────────────┐\n");
    return 0;
}
