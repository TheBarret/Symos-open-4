#ifndef LIB_CTABLE_H
#define LIB_CTABLE_H

#include <stddef.h>
#include <stdint.h>
#include <core/version.h>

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

#define TABLE_CELL_MAX 32   /* bytes per cell, incl. NUL */

/* Custom cell: write a NUL-terminated string for `row` into `out`. */
typedef void (*table_fmt_fn)(char *out, size_t cap, const void *row);

enum table_kind { TC_INDEX, TC_STR, TC_UINT, TC_HEX, TC_FLAG, TC_MASK, TC_FN };

typedef struct table_col {
    const char     *title;
    enum table_kind kind;
    size_t          offset, size;   /* member inside the row struct */
    unsigned        lo, hi;         /* TC_MASK bit range */
    table_fmt_fn    fn;             /* TC_FN */
} table_col;

#define TC_MEMBER(type, m) offsetof(type, m), sizeof(((type *)0)->m)

#define COL_INDEX(t)             { t, TC_INDEX, 0, 0, 0, 0, 0 }
#define COL_STR(t, type, m)      { t, TC_STR,  TC_MEMBER(type, m), 0, 0, 0 }   /* char * member */
#define COL_UINT(t, type, m)     { t, TC_UINT, TC_MEMBER(type, m), 0, 0, 0 }
#define COL_HEX(t, type, m)      { t, TC_HEX,  TC_MEMBER(type, m), 0, 0, 0 }   /* ints, pointers */
#define COL_FLAG(t, type, m)     { t, TC_FLAG, TC_MEMBER(type, m), 0, 0, 0 }   /* "*" or "." */
#define COL_MASK(t, type, m, lo, hi) { t, TC_MASK, TC_MEMBER(type, m), lo, hi, 0 }
#define COL_FN(t, fn)            { t, TC_FN, 0, 0, 0, 0, fn }

void table_print(const table_col *cols, size_t ncols,
                 const void *rows, size_t nrows, size_t stride);

/* `cols` must be a real array; `rows` an array or pointer to the first row. */
#define TABLE_PRINT(cols, rows, n) \
    table_print((cols), sizeof(cols) / sizeof((cols)[0]), (rows), (n), sizeof(*(rows)))

#endif
