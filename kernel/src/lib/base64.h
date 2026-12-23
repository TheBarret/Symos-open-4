#ifndef LIB_BASE64_H
#define LIB_BASE64_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <lib/string.h>

/* codebase: 0.4.0
 * RFC 4648 Base64 library
 */

/* Computes exact encoded byte length (excluding any NUL terminator), or false on size_t overflow. */
bool base64_encoded_len(size_t plain_len, size_t *out_len);

/* Computes exact decoded byte length for a valid `count`-byte Base64 slice,
 * or false if `count` is not a multiple of 4 or padding is malformed.
 */
bool base64_decoded_len(string encoded, size_t *out_len);

/* Encodes `plain` into `out` (capacity `out_cap`).
 * Writes exact encoded byte count to `*out_len` (not NUL-terminated).
 * Returns false if `out_cap` is too small or length overflows `size_t`.
 */
bool base64_encode(string plain, char *out, size_t out_cap, size_t *out_len);

/* Decodes RFC 4648 Base64 `encoded` into `out` (capacity `out_cap`).
 * Rejects invalid characters, misplaced/excess padding,
 * and non-zero trailing unused bits. Writes decoded byte count to `*out_len`.
 */
bool base64_decode(string encoded, uint8_t *out, size_t out_cap, size_t *out_len);

#endif
