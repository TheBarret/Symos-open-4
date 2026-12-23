#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <lib/mem.h>
#include <lib/string.h>
#include <core/arch/heap.h>

/* codebase: 0.4.0 */


size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n] != '\0')
        n++;
    return n;
}

/* Returns <0, 0, >0 like the standard. */
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    if (n == 0)
        return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strcpy(char *dest, const char *src) {
    char *d = dest;
    while ((*d++ = *src++) != '\0')
        ;
    return dest;
}

char *strncpy(char *dest, const char *src, size_t n) {
    size_t i;
    for (i = 0; i < n && src[i] != '\0'; i++)
        dest[i] = src[i];
    for (; i < n; i++)
        dest[i] = '\0';
    return dest;
}

char *strchr(const char *s, int c) {
    while (*s != (char)c) {
        if (*s == '\0')
            return NULL;
        s++;
    }
    return (char *)s;
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c)
            last = s;
        if (*s == '\0')
            return (char *)last;
    }
}

char *strcat(char *dest, const char *src) {
    char *d = dest + strlen(dest);
    while ((*d++ = *src++) != '\0')
        ;
    return dest;
}

char *strncat(char *dest, const char *src, size_t n) {
    char *d = dest + strlen(dest);
    while (n && *src) {
        *d++ = *src++;
        n--;
    }
    *d = '\0';
    return dest;
}

size_t strspn(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n]) {
        const char *a = accept;
        while (*a && *a != s[n])
            a++;
        if (!*a)
            break;
        n++;
    }
    return n;
}

size_t strcspn(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n]) {
        const char *r = reject;
        while (*r && *r != s[n])
            r++;
        if (*r)
            break;
        n++;
    }
    return n;
}

char *strpbrk(const char *s, const char *accept) {
    while (*s) {
        const char *a = accept;
        while (*a && *a != *s)
            a++;
        if (*a)
            return (char *)s;
        s++;
    }
    return NULL;
}

char *strstr(const char *haystack, const char *needle) {
    /* Empty needle: the standard returns haystack. */
    if (!*needle)
        return (char *)haystack;
    for (; *haystack; haystack++) {
        const char *h = haystack;
        const char *n = needle;
        while (*h && *n && *h == *n) {
            h++;
            n++;
        }
        if (!*n)
            return (char *)haystack;
    }
    return NULL;
}

/*  conversions  */

static int digit_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

uint64_t strtoull(const char *s, char **endp, int base) {
    while (*s == ' ' || *s == '\t' || *s == '\n' ||
           *s == '\r' || *s == '\v' || *s == '\f')
        s++;

    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
            base = 16;
            s += 2;
        } else if (s[0] == '0') {
            base = 8;
            s += 1;
        } else {
            base = 10;
        }
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }

    uint64_t v = 0;
    const char *last = s;
    for (;; s++) {
        int d = digit_value(*s);
        if (d < 0 || d >= base)
            break;
        if (v > (UINT64_MAX - (uint64_t)d) / (uint64_t)base) {
            if (endp) *endp = (char *)last;
            return UINT64_MAX;
        }
        v = v * (uint64_t)base + (uint64_t)d;
        last = s + 1;
    }

    if (endp)
        *endp = (char *)last;
    return v;
}

int64_t strtoll(const char *s, char **endp, int base) {
    const char *start = s;

    while (*s == ' ' || *s == '\t' || *s == '\n' ||
           *s == '\r' || *s == '\v' || *s == '\f')
        s++;

    int neg = 0;
    if (*s == '+') {
        s++;
    } else if (*s == '-') {
        neg = 1;
        s++;
    }

    char *inner_end = NULL;
    uint64_t mag = strtoull(s, &inner_end, base);

    /* The magnitude limit differs by sign: INT64_MAX for positive,
     * (uint64_t)INT64_MAX + 1 for negative (to allow INT64_MIN, whose
     * magnitude is one more than INT64_MAX). Written as two branches
     * so the boundary is visible. */
    uint64_t limit = neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    if (mag > limit) {
        if (endp) *endp = (char *)start;
        return neg ? INT64_MIN : INT64_MAX;
    }

    if (endp)
        *endp = inner_end;
    /* Unsigned subtraction then reinterpret: avoids signed overflow UB on INT64_MIN. */
    if (neg) return (int64_t)(0 - mag);
    return (int64_t)mag;
}

/* strtoull */

bool kstrtoull(const char *s, uint64_t *out) {
    if (s == NULL || *s == '\0')
        return false;

    unsigned base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
        if (*s == '\0')
            return false;
    }

    uint64_t v = 0;
    for (; *s; s++) {
        int d = digit_value(*s);
        if (d < 0 || (unsigned)d >= base)
            return false;
        if (v > (UINT64_MAX - (uint64_t)d) / base)
            return false;
        v = v * base + (uint64_t)d;
    }
    *out = v;
    return true;
}

/* slice type */

string string_of(const char *cstr) {
    string s;
    if (cstr == NULL) {
        s.data = NULL;
        s.count = 0;
    } else {
        s.data = cstr;
        s.count = strlen(cstr);
    }
    return s;
}

string string_make(const char *data, size_t count) {
    string s;
    s.data = data;
    s.count = count;
    return s;
}

char string_at(const string str, size_t at) {
    return str.data[at];
}

char string_at_or(const string str, size_t at, char if_out_of_range) {
    /* Unsigned compare avoids a branch for negative at on signed callers. */
    if ((uint64_t)at < (uint64_t)str.count)
        return str.data[at];
    return if_out_of_range;
}

string string_head(const string str, size_t to) {
    string s;
    s.data = str.data;
    s.count = to;
    return s;
}

string string_tail(const string str, size_t from) {
    string s;
    s.data = str.data + from;
    s.count = str.count - from;
    return s;
}

string string_range(const string str, size_t from, size_t to) {
    return string_tail(string_head(str, to), from);
}

static size_t clamp_size(ptrdiff_t v, size_t hi) {
    if (v < 0)
        return 0;
    if ((uint64_t)v > (uint64_t)hi)
        return hi;
    return (size_t)v;
}

string string_safe_head(const string str, ptrdiff_t to) {
    return string_head(str, clamp_size(to, str.count));
}

string string_safe_tail(const string str, ptrdiff_t from) {
    return string_tail(str, clamp_size(from, str.count));
}

string string_safe_range(const string str, ptrdiff_t from, ptrdiff_t to) {
    size_t lo = clamp_size(from, str.count);
    size_t hi = clamp_size(to, str.count);
    if (hi < lo)
        hi = lo;
    return string_range(str, lo, hi);
}

/* slice comparison */

bool string_is_equal(string a, string b) {
    if (a.count != b.count)
        return false;
    if (a.count == 0)
        return true;
    return memcmp(a.data, b.data, a.count) == 0;
}

bool string_is_equal_nocase(string a, string b) {
    if (a.count != b.count)
        return false;
    for (size_t i = 0; i < a.count; i++)
        if (char_to_lower(a.data[i]) != char_to_lower(b.data[i]))
            return false;
    return true;
}

bool string_is_prefixed_with(string str, string prefix) {
    if (str.count < prefix.count)
        return false;
    return string_is_equal(string_head(str, prefix.count), prefix);
}

/*   fixed:
 *   upstream used string_tail(str, postfix.count),
 *   which takes the range [postfix.count, str.count),
 *   the *first* count-postfix.count bytes, not the last postfix.count.
 *   It only happens to work when str.count == 2 * postfix.count.
 *   Correct form drops the leading (str.count - postfix.count) bytes.
 */
bool string_is_postfixed_with(string str, string postfix) {
    if (str.count < postfix.count)
        return false;
    return string_is_equal(string_tail(str, str.count - postfix.count), postfix);
}

bool string_has_substring_at(string str, string substring, size_t at_index) {
    if (at_index > str.count)
        return false;
    if (str.count - at_index < substring.count)
        return false;
    return string_is_equal(string_range(str, at_index, at_index + substring.count),
                           substring);
}

int string_compare_lexicographic(string a, string b) {
    size_t n = a.count < b.count ? a.count : b.count;
    if (n != 0) {
        int c = memcmp(a.data, b.data, n);
        if (c != 0)
            return c;
    }
    if (a.count < b.count) return -1;
    if (a.count > b.count) return  1;
    return 0;
}

/* slice search */

size_t string_find_first(string str, string needle, size_t from) {
    if (from > str.count)
        return (size_t)-1;
    if (needle.count == 0)
        return from;
    if (needle.count > str.count - from)
        return (size_t)-1;

    if (needle.count == 1)
        return string_find_first_char(str, needle.data[0], from);

    /* Boyer–Moore–Horspool-lite:
     * memchr for the first byte, then memcmp the remainder.
     * Same shape as upstream, plus a guard that the memcmp length is needle.count - 1
     * (upstream used count - 2, which only works because the last-byte check gates it first).
     */
    const char *base = str.data + from;
    const char *end  = str.data + str.count - needle.count + 1;
    char first = needle.data[0];
    const char *rest     = needle.data + 1;
    size_t      rest_len = needle.count - 1;

    while (base < end) {
        const char *hit = memchr(base, (uint8_t)first, (size_t)(end - base));
        if (hit == NULL)
            return (size_t)-1;
        if (memcmp(hit + 1, rest, rest_len) == 0)
            return (size_t)(hit - str.data);
        base = hit + 1;
    }
    return (size_t)-1;
}

size_t string_find_first_char(string str, char needle, size_t from) {
    if (from > str.count)
        return (size_t)-1;
    if (from == str.count)
        return (size_t)-1;
    const char *hit = memchr(str.data + from, (uint8_t)needle, str.count - from);
    return hit ? (size_t)(hit - str.data) : (size_t)-1;
}

/* trimming */

string string_trim_prefix_whitespace(string s) {
    size_t from = 0;
    while (from < s.count && char_is_space(s.data[from]))
        from++;
    return string_tail(s, from);
}

string string_trim_postfix_whitespace(string s) {
    size_t to = s.count;
    while (to > 0 && char_is_space(s.data[to - 1]))
        to--;
    return string_head(s, to);
}

string string_trim_whitespace(string s) {
    return string_trim_postfix_whitespace(string_trim_prefix_whitespace(s));
}

/* character classification  */

bool char_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' ||
           c == '\r' || c == '\v' || c == '\f';
}

bool char_is_digit(char c) {
    return c >= '0' && c <= '9';
}

bool char_is_lower(char c) {
    return c >= 'a' && c <= 'z';
}

bool char_is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

bool char_is_alpha(char c) {
    /* Branchless: mask bit 5 (the case bit) then one range check.
     * Relies on 'A'..'Z' and 'a'..'z' being 32 apart, which is guaranteed by ASCII and by EBCDIC-incompatible C.
     */
    unsigned masked = (unsigned)((unsigned char)c - 'A') & ~(1u << 5);
    return masked <= (unsigned)('Z' - 'A');
}

char char_to_upper(char c) {
    if (c >= 'a' && c <= 'z')
        return (char)(c - 'a' + 'A');
    return c;
}

char char_to_lower(char c) {
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

/* line iteration */

bool line_iterator_next(line_iterator *it, string str) {
    size_t from = it->next_line_from;
    if (from >= str.count)
        return false;

    size_t line_to       = str.count;
    size_t next_line_from = str.count;

    for (size_t i = from; i < str.count; i++) {
        if (str.data[i] == '\n') {
            line_to        = i;
            next_line_from = i + 1;
            break;
        }
        if (str.data[i] == '\r') {
            line_to = i;
            /* arch note: windows "\r\n" consumes the pair; classic mac "\r" alone. */
            if (i + 1 < str.count && str.data[i + 1] == '\n')
                next_line_from = i + 2;
            else
                next_line_from = i + 1;
            break;
        }
    }

    if (next_line_from > str.count)
        next_line_from = str.count;

    it->line_number    += 1;
    it->line_from       = from;
    it->line_to         = line_to;
    it->next_line_from  = next_line_from;
    it->line            = string_range(str, from, line_to);
    return true;
}

/* slice search (reverse) */

size_t string_find_last(string str, string needle, size_t from) {
    if (from > str.count)
        from = str.count;
    if (needle.count == 0)
        return from;
    if (needle.count > str.count)
        return (size_t)-1;

    /* Largest feasible start index: str.count - needle.count, search backwards from min(from, that). */
    size_t max_start = str.count - needle.count;
    if (from > max_start)
        from = max_start;

    if (needle.count == 1)
        return string_find_last_char(str, needle.data[0], from);

    /* Walk backwards; at each candidate, check the LAST byte first
     * (it's the one closest to where we're scanning from,
     * and for common cases like "find the end of this word" the last byte discriminates fastest),
     * then memcmp the prefix. This is the same "cheap gate, then verify" shape as find_first,
     * but oriented to the reverse scan.
     *
     * Upstream MODULE_STRING's _or variant re-checked data[0] then memcmp'd the *whole* needle,
     * that re-checks the byte you just gated on and also scans forwards, defeating the reverse orientation.
     * This version gates on the last byte and memcmp's needle[0..count-1).
     */
    const char *data  = str.data;
    const char *first = needle.data;
    size_t      tail_len = needle.count - 1;
    char        last  = needle.data[needle.count - 1];

    size_t i = from;
    for (;;) {
        if (data[i + tail_len] == last &&
            memcmp(data + i, first, tail_len) == 0)
            return i;
        if (i == 0)
            break;
        i--;
    }
    return (size_t)-1;
}

size_t string_find_last_char(string str, char needle, size_t from) {
    if (from >= str.count)
        return (size_t)-1;
    /* memrchr-style: scan backwards. lib/mem.c has memchr but not memrchr,
     * and for a single byte the compiler usually vectorises this loop itself under -O2. */
    const char *data = str.data;
    size_t i = from + 1;
    while (i > 0) {
        i--;
        if (data[i] == needle)
            return i;
    }
    return (size_t)-1;
}

/* splitting */

static bool is_delim(char c, string delims) {
    for (size_t i = 0; i < delims.count; i++)
        if (delims.data[i] == c)
            return true;
    return false;
}

/* Collapse mode: skip leading delimiters, then yield up to the next delimiter, skipping the run of delimiters after it. */
bool string_split_next(string_splitter *sp, string str, string delims, string *out) {
    if (sp->done)
        return false;

    size_t i = sp->next_from;

    /* Skip delimiters at the start of this token.
     * On the first call this also skips leading delimiters;
     * on later calls it skips the run that terminated the previous token.
     */
    while (i < str.count && is_delim(str.data[i], delims))
        i++;

    if (i >= str.count) {
        sp->done = true;
        return false;
    }

    size_t start = i;
    while (i < str.count && !is_delim(str.data[i], delims))
        i++;

    *out = string_range(str, start, i);
    sp->next_from = i;
    sp->started = true;
    return true;
}

/* Keep-empty mode: every delimiter closes a token. */
bool string_split_keep_empty_next(string_splitter *sp, string str, string delims,
                                  string *out) {
    if (sp->done)
        return false;

    size_t i = sp->next_from;

    /* The "one past the end" call yields the trailing token after the final delimiter,
     * if any, that's the (count+1)-th empty token for an all-delimiter input. After that, done. */
    if (i == str.count && sp->started) {
        sp->done = true;
        return false;
    }

    size_t start = i;
    while (i < str.count && !is_delim(str.data[i], delims))
        i++;

    *out = string_range(str, start, i);
    sp->started = true;

    if (i >= str.count) {
        /* We just yielded the final segment (possibly empty for trailing delimiter). Next call is the synthetic one-past-end. */
        sp->next_from = str.count;
        if (i == str.count && start == i) {
            /* Last segment was empty because string ends in a delimiter.
             * Emit it, then we're done. Set done so the synthetic call doesn't happen,
             * that case is only for "no trailing delim".
             */
            sp->done = true;
        }
    } else {
        sp->next_from = i + 1;   /* skip the one delimiter byte */
    }

    return true;
}

/* formatting */

static void sb_putc(struct format_buffer *b, char c) {
    if (b->len + 1 < b->cap)
        b->data[b->len] = c;
    if (b->len + 1 <= b->cap)
        b->len++;
    /* invariant: b->len <= b->cap - 1, so data[len] is always writable for NUL */
}

static void sb_puts(struct format_buffer *b, const char *s) {
    while (*s) sb_putc(b, *s++);
}

static void sb_putu(struct format_buffer *b, unsigned v) {
    char tmp[10];          /* max UINT32 digits */
    size_t n = 0;
    do { tmp[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) sb_putc(b, tmp[--n]);
}

static void sb_finish(struct format_buffer *b) {
    if (b->cap)
        b->data[b->len < b->cap ? b->len : b->cap - 1] = '\0';
}

/* Renders a bitmask field into `out`. If the rendered list would exceed `out_cap-1`,
 * it elides with "..." once a cap on emitted items is hit.
 * `max_items` bounds the count so worst-case length is predictable: max_items * (digits(hi) + 1) + 4.
 */
void format_bitmask(char *out, size_t out_cap, uint64_t mask, unsigned lo, unsigned hi, unsigned max_items) {
    struct format_buffer b = { out, out_cap, 0 };

    /* all set? then "*" */
    bool all = true;
    for (unsigned i = lo; i <= hi; i++)
        if (!((mask >> i) & 1u)) { all = false; break; }
    if (all) { sb_putc(&b, '*'); sb_finish(&b); return; }

    unsigned emitted = 0;
    bool first = true;
    for (unsigned i = lo; i <= hi; i++) {
        if (!((mask >> i) & 1u)) continue;
        if (emitted == max_items) { sb_puts(&b, ",..."); break; }
        if (!first) sb_putc(&b, ',');
        sb_putu(&b, i);
        first = false;
        emitted++;
    }
    if (emitted == 0) sb_putc(&b, '-');
    sb_finish(&b);
}

void format_dow(char *out, size_t out_cap, uint8_t mask) {
    static const char d[7] = { 'S','M','T','W','T','F','S' };
    struct format_buffer b = { out, out_cap, 0 };

    if ((mask & 0x7Fu) == 0x7Fu) { sb_putc(&b, '*'); sb_finish(&b); return; }

    bool first = true, any = false;
    for (unsigned i = 0; i < 7; i++) {
        if (!((mask >> i) & 1u)) continue;
        if (!first) sb_putc(&b, ',');
        sb_putc(&b, d[i]);
        first = false;
        any = true;
    }
    if (!any) sb_putc(&b, '-');
    sb_finish(&b);
}
