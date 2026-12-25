#ifndef LIB_SHA1_H
#define LIB_SHA1_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/* SHA-1 (FIPS 180-4)
 * DO NOT USE FOR SECURITY PURPOSE
 */

/* codebase: 0.4.0 */

#define SHA1_DIGEST_LEN 20u
#define SHA1_BLOCK_LEN  64u

struct sha1_ctx {
    uint32_t state[5];                  /* running hash state H0..H4 */
    uint64_t total_len;                 /* total message bytes absorbed */
    uint8_t  buf[SHA1_BLOCK_LEN];       /* partial block buffer */
    uint32_t buf_len;                   /* bytes currently buffered (< 64) */
};

/* Streaming API. Call init, then update zero or more times, then final.
 * sha1_final() CONSUMES the context (zeroes it); do not reuse after final. */
void sha1_init  (struct sha1_ctx *ctx);
void sha1_update(struct sha1_ctx *ctx, const void *data, uint32_t len);
void sha1_final (struct sha1_ctx *ctx, uint8_t out[SHA1_DIGEST_LEN]);

/* One-shot. sha1(NULL, n, out) with n > 0 is a caller error: leaves out
 * zeroed and returns. sha1(NULL, 0, out) hashes the empty message. */
void sha1(const void *data, uint32_t len, uint8_t out[SHA1_DIGEST_LEN]);

#endif /* LIB_SHA1_H */
