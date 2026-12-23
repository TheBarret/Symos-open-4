#include <lib/string.h>
#include <lib/ctable.h>
#include <core/kprintf.h>

/* Console Tables - uniform way of presenting data and metrics
 *
 * example:
 *     static const table_col cols[] = {
 *         COL_INDEX("#"),
 *         COL_STR ("A", struct foo, some_name),
 *         COL_UINT("B", struct foo, some_value),
 *     };
 *     TABLE_PRINT(cols, foo_table, foo_count);
 */

/* codebase: 0.4.0 */

#define TABLE_MAX_COLS 16
#define MASK_ITEMS     4u

static void repeat(const char *s, size_t n) { while (n--) kprintf("%s", s); }

/* columns on screen: UTF-8 continuation bytes take none. */
static size_t text_width(const char *s) {
    size_t n = 0;
    for (; *s; s++)
        if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static uint64_t load(const unsigned char *p, size_t size) {
    uint8_t a; uint16_t b; uint32_t c; uint64_t d;
    switch (size) {
    case 1: __builtin_memcpy(&a, p, 1); return a;
    case 2: __builtin_memcpy(&b, p, 2); return b;
    case 4: __builtin_memcpy(&c, p, 4); return c;
    case 8: __builtin_memcpy(&d, p, 8); return d;
    default: return 0;
    }
}

static void put_num(char *out, uint64_t v, unsigned base, unsigned min_digits) {
    char tmp[24];
    unsigned n = 0;
    do {
        tmp[n++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v || n < min_digits);
    while (n) *out++ = tmp[--n];
    *out = '\0';
}

static void copy(char *out, const char *s) {
    size_t i = 0;
    if (!s) s = "-";
    for (; s[i] && i < TABLE_CELL_MAX - 1; i++) out[i] = s[i];
    if (s[i] && i) out[i - 1] = '~';        /* mark the cut */
    out[i] = '\0';
}

static void format_cell(char *out, const table_col *c, const unsigned char *row, size_t index) {
    const unsigned char *p = row + c->offset;
    out[0] = '\0';
    switch (c->kind) {
    case TC_INDEX: put_num(out, index, 10, 1); break;
    case TC_STR: {
        const char *s;
        __builtin_memcpy(&s, p, sizeof(s));
        copy(out, s);
        break;
    }
    case TC_UINT: put_num(out, load(p, c->size), 10, 1); break;
    case TC_HEX:
        out[0] = '0'; out[1] = 'x';
        put_num(out + 2, load(p, c->size), 16, 8);
        break;
    case TC_FLAG: copy(out, load(p, c->size) ? "*" : "."); break;
    case TC_MASK:
        format_bitmask(out, TABLE_CELL_MAX, load(p, c->size), c->lo, c->hi, MASK_ITEMS);
        break;
    case TC_FN: c->fn(out, TABLE_CELL_MAX, row); break;
    }
}

/* width[i] is the number of dashes under column i. */
static void rule(const size_t *width, size_t ncols, const char *joint) {
    kprintf("  └");
    for (size_t i = 0; i < ncols; i++) {
        if (i) kprintf("%s", joint);
        repeat("─", width[i]);
    }
    kprintf("┐\n");
}

/* prints `s` padded to `field` columns; longer text (data changed since it was measured) is printed whole. */
static void cell(const char *s, size_t field) {
    size_t used = text_width(s);
    kprintf("%s", s);
    if (used < field) repeat(" ", field - used);
}

void table_print(const table_col *cols, size_t ncols,
                 const void *rows, size_t nrows, size_t stride) {
    const unsigned char *base = rows;
    size_t width[TABLE_MAX_COLS];
    char buf[TABLE_CELL_MAX];

    if (ncols > TABLE_MAX_COLS) ncols = TABLE_MAX_COLS;

    /* pass 1: measure */
    for (size_t i = 0; i < ncols; i++) {
        size_t w = text_width(cols[i].title);
        for (size_t r = 0; r < nrows; r++) {
            format_cell(buf, &cols[i], base + r * stride, r);
            if (text_width(buf) > w) w = text_width(buf);
        }
        width[i] = w + 2;
    }

    /* pass 2: print */
    kprintf("  ");
    for (size_t i = 0; i < ncols; i++) {
        kprintf("┐ ");
        cell(cols[i].title, width[i] - 1);
    }
    kprintf("\n");
    rule(width, ncols, "┼");

    for (size_t r = 0; r < nrows; r++) {
        kprintf("  ");
        for (size_t i = 0; i < ncols; i++) {
            format_cell(buf, &cols[i], base + r * stride, r);
            kprintf("  ");
            cell(buf, width[i] - 1);
        }
        kprintf("\n");
    }
    if (nrows == 0) kprintf("    (empty)\n");
    rule(width, ncols, "─");
}
