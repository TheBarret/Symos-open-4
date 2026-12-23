#ifndef LIB_STRING_H
#define LIB_STRING_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* codebase: 0.4.0 */

size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *dest, const char *src);
char *strncpy(char *dest, const char *src, size_t n);
char *strchr(const char *s, int c);

/*  additions  */

char *strrchr(const char *s, int c);
char *strcat(char *dest, const char *src);
char *strncat(char *dest, const char *src, size_t n);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strpbrk(const char *s, const char *accept);
char *strstr(const char *haystack, const char *needle);

/*  conversions  */

uint64_t strtoull(const char *s, char **endp, int base);
int64_t strtoll(const char *s, char **endp, int base);
bool kstrtoull(const char *s, uint64_t *out);


/*  slice type  */

/* Non-owning view of a character range. `data` is not guaranteed to be NUL-terminated.
 * `count` is the number of bytes in the view and may be 0 even when `data` is non-NULL.
 * Use string_of() to view a C string.
 *
 * The "unchecked" constructors (head/tail/range)
 * require the caller to supply in-bounds indices; the "safe_" variants clamp.
 */
typedef struct string {
    const char *data;
    size_t      count;
} string;

string string_of(const char *cstr);              /* cstr == NULL => empty */
string string_make(const char *data, size_t count);

/* Unchecked; caller must supply 0 <= at < str.count. */
char   string_at(const string str, size_t at);

/* Returns str.data[at], or if_out_of_range when at is out of bounds. */
char   string_at_or(const string str, size_t at, char if_out_of_range);

/* Unchecked; caller must supply 0 <= to <= str.count. */
string string_head(const string str, size_t to);         /* [0, to) */
string string_tail(const string str, size_t from);       /* [from, count) */
string string_range(const string str, size_t from, size_t to);

/* Clamped; from/to outside [0, count] are clamped into range. */
string string_safe_head(const string str, ptrdiff_t to);
string string_safe_tail(const string str, ptrdiff_t from);
string string_safe_range(const string str, ptrdiff_t from, ptrdiff_t to);

/*  slice comparison  */

/* Same length and same bytes. */
bool string_is_equal(string a, string b);
bool string_is_equal_nocase(string a, string b);

bool string_is_prefixed_with(string str, string prefix);
bool string_is_postfixed_with(string str, string postfix);
bool string_has_substring_at(string str, string substring, size_t at_index);

/* strcmp-style ordering of the byte ranges, then by length if one is a
 * prefix of the other. Equal => 0. */
int  string_compare_lexicographic(string a, string b);

/*  slice search  */

/* Returns the index of the first occurrence of `needle` in `str` at
 * or after `from`, or (size_t)-1 if absent. Empty needle matches at `from`.
 */
size_t string_find_first(string str, string needle, size_t from);
size_t string_find_first_char(string str, char needle, size_t from);

/*  trimming  */

string string_trim_prefix_whitespace(string s);   /* " \t\n abc   " -> "abc   " */
string string_trim_postfix_whitespace(string s);  /* " \t\n abc   " -> " \t\n abc" */
string string_trim_whitespace(string s);          /* " \t\n abc   " -> "abc" */

/*  character classification  */

bool char_is_space(char c);   /* ' ' '\t' '\n' '\r' '\v' '\f' */
bool char_is_digit(char c);   /* [0-9] */
bool char_is_lower(char c);   /* [a-z] */
bool char_is_upper(char c);   /* [A-Z] */
bool char_is_alpha(char c);   /* [A-Za-z] */

char char_to_upper(char c);
char char_to_lower(char c);

/*  line iteration  */

/* Iterates lines terminated by "\n", "\r\n", or "\r".
 * The line delimiter itself is not part of `line`. A trailing unterminated segment is yielded as a final line.
 *
 *   for (line_iterator it = {0}; line_iterator_next(&it, str); )
 *       ... it.line ...
 *
 * line_number is 1-based and increments once per successful call.
 */
typedef struct line_iterator {
    string line;
    size_t line_number;
    size_t line_from;
    size_t line_to;
    size_t next_line_from;
} line_iterator;

bool line_iterator_next(line_iterator *it, string str);

/*  slice search (reverse)  */

/* Returns the index of the last occurrence of `needle` in `str` at or
 * before position `from` (inclusive; `from == str.count` means "search the
 * whole slice"). Returns (size_t)-1 if absent.
 *
 * Behavior when `needle` is empty: returns `from` if `from <= str.count`,
 * else (size_t)-1. Matches "empty string matches everywhere" convention. */
size_t string_find_last(string str, string needle, size_t from);
size_t string_find_last_char(string str, char needle, size_t from);

/*  splitting  */

/* Non-destructive tokenizer. Walks `str` from front to back,
 * yielding slices that do NOT include the delimiter.
 * The input is not modified and no allocation happens; each yielded token is a view into `str.data`.
 *
 * Usage:
 *     string_splitter sp = {0};
 *     string tok;
 *     while (string_split_next(&sp, str, delims, &tok))
 *         ... use tok ...
 *
 * "Collapse" mode (string_split): adjacent delimiters produce no empty token,
 * leading/trailing delimiters are skipped, and an all-delimiter string yields zero tokens.
 * This matches strtok() semantics without the global state and without mutation.
 *
 * "Keep-empty" mode (string_split_keep_empty): every delimiter closes a token, including empty ones.
 * An empty input yields zero tokens; a string that is all delimiters yields (count+1) empty tokens.
 * Matches Python's str.split(sep) for a single-char sep, generalised to multi-char delim sets
 * (each byte of `delims` is treated independently, so "\t " is the two-byte set {'\t', ' '}, not the three-byte string "\t ").
 */
typedef struct string_splitter {
    size_t next_from;
    bool   started;
    bool   done;
} string_splitter;

bool string_split_next(string_splitter *sp, string str, string delims, string *out);
bool string_split_keep_empty_next(string_splitter *sp, string str, string delims, string *out);

/* formatting */

struct format_buffer {
    char  *data;
    size_t cap;    /* total capacity incl. NUL */
    size_t len;    /* bytes written, excl. NUL */
};

/* Renders a bitmask field into `out`. If the rendered list would exceed `out_cap-1`,
 * it elides with "..." once a cap on emitted items is hit.
 * `max_items` bounds the count so worst-case length is predictable: max_items * (digits(hi) + 1) + 4.
 */
void format_bitmask(char *out, size_t out_cap, uint64_t mask, unsigned lo, unsigned hi, unsigned max_items);
void format_dow(char *out, size_t out_cap, uint8_t mask);

#endif
