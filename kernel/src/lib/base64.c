#include <lib/string.h>
#include <lib/base64.h>


/* codebase: 0.4.0 */

static const char BASE64_TABLE[64] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Decoding lookup:
 *   0..63  = valid 6-bit value
 *  -1      = '=' padding
 *  -2      = invalid byte
 */
static const int8_t BASE64_LOOKUP[256] = {
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,62,-2,-2,-2,63,
    52,53,54,55,56,57,58,59,60,61,-2,-2,-2,-1,-2,-2,
    -2, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
    15,16,17,18,19,20,21,22,23,24,25,-2,-2,-2,-2,-2,
    -2,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
    41,42,43,44,45,46,47,48,49,50,51,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,
    -2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2,-2
};

static inline uint8_t byte_at(string s, size_t idx) {
    return (uint8_t)s.data[idx];
}

bool base64_encoded_len(size_t plain_len, size_t *out_len) {
    if (!out_len) {
        return false;
    }
    /* (plain_len + 2) / 3 * 4 without overflow */
    if (plain_len > ((SIZE_MAX - 2u) / 3u)) {
        return false;
    }
    size_t groups = (plain_len + 2u) / 3u;
    if (groups > SIZE_MAX / 4u) {
        return false;
    }
    *out_len = groups * 4u;
    return true;
}

bool base64_decoded_len(string encoded, size_t *out_len) {
    if (!out_len) {
        return false;
    }
    if (encoded.count == 0u) {
        *out_len = 0u;
        return true;
    }
    if (!encoded.data || (encoded.count % 4u) != 0u) {
        return false;
    }

    size_t n = encoded.count;
    size_t pad = 0u;
    if (encoded.data[n - 1u] == '=') {
        pad++;
        if (encoded.data[n - 2u] == '=') {
            pad++;
        }
    }

    /* Validate all characters and ensure '=' only appears at the end */
    for (size_t i = 0u; i < n; i++) {
        int8_t v = BASE64_LOOKUP[byte_at(encoded, i)];
        if (v == -2) {
            return false;
        }
        if (v == -1 && i < (n - pad)) {
            return false;
        }
    }

    size_t groups = n / 4u;
    size_t bytes = groups * 3u;
    *out_len = bytes - pad;
    return true;
}

bool base64_encode(string plain, char *out, size_t out_cap, size_t *out_len) {
    if (!out_len) {
        return false;
    }
    size_t needed = 0u;
    if (!base64_encoded_len(plain.count, &needed)) {
        return false;
    }
    if (needed > 0u && (!out || out_cap < needed)) {
        return false;
    }
    if (plain.count > 0u && !plain.data) {
        return false;
    }

    size_t o = 0u;
    size_t i = 0u;

    while (i + 3u <= plain.count) {
        uint32_t triple = ((uint32_t)byte_at(plain, i) << 16) |
                          ((uint32_t)byte_at(plain, i + 1u) << 8) |
                          ((uint32_t)byte_at(plain, i + 2u));
        out[o++] = BASE64_TABLE[(triple >> 18) & 0x3Fu];
        out[o++] = BASE64_TABLE[(triple >> 12) & 0x3Fu];
        out[o++] = BASE64_TABLE[(triple >> 6) & 0x3Fu];
        out[o++] = BASE64_TABLE[triple & 0x3Fu];
        i += 3u;
    }

    size_t rem = plain.count - i;
    if (rem == 1u) {
        uint32_t b0 = (uint32_t)byte_at(plain, i);
        out[o++] = BASE64_TABLE[(b0 >> 2) & 0x3Fu];
        out[o++] = BASE64_TABLE[(b0 << 4) & 0x3Fu];
        out[o++] = '=';
        out[o++] = '=';
    } else if (rem == 2u) {
        uint32_t b0 = (uint32_t)byte_at(plain, i);
        uint32_t b1 = (uint32_t)byte_at(plain, i + 1u);
        out[o++] = BASE64_TABLE[(b0 >> 2) & 0x3Fu];
        out[o++] = BASE64_TABLE[((b0 << 4) | (b1 >> 4)) & 0x3Fu];
        out[o++] = BASE64_TABLE[(b1 << 2) & 0x3Fu];
        out[o++] = '=';
    }

    *out_len = o;
    return true;
}

bool base64_decode(string encoded, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!out_len) {
        return false;
    }
    size_t needed = 0u;
    if (!base64_decoded_len(encoded, &needed)) {
        return false;
    }
    if (needed > 0u && (!out || out_cap < needed)) {
        return false;
    }
    if (encoded.count == 0u) {
        *out_len = 0u;
        return true;
    }

    size_t o = 0u;
    for (size_t i = 0u; i < encoded.count; i += 4u) {
        int8_t c0 = BASE64_LOOKUP[byte_at(encoded, i)];
        int8_t c1 = BASE64_LOOKUP[byte_at(encoded, i + 1u)];
        int8_t c2 = BASE64_LOOKUP[byte_at(encoded, i + 2u)];
        int8_t c3 = BASE64_LOOKUP[byte_at(encoded, i + 3u)];

        /* First two chars must never be '=' */
        if (c0 < 0 || c1 < 0) {
            return false;
        }

        if (c2 == -1) {
            /* "xx==" must be at the final 4-char block and c3 must also be '=' */
            if (c3 != -1 || (i + 4u) != encoded.count) {
                return false;
            }
            /* Unused low 4 bits of c1 must be 0 in canonical RFC 4648 */
            if ((c1 & 0x0F) != 0) {
                return false;
            }
            out[o++] = (uint8_t)(((uint32_t)c0 << 2) | ((uint32_t)c1 >> 4));
        } else if (c3 == -1) {
            /* "xxx=" must be at the final 4-char block */
            if (c2 < 0 || (i + 4u) != encoded.count) {
                return false;
            }
            /* Unused low 2 bits of c2 must be 0 in canonical RFC 4648 */
            if ((c2 & 0x03) != 0) {
                return false;
            }
            out[o++] = (uint8_t)(((uint32_t)c0 << 2) | ((uint32_t)c1 >> 4));
            out[o++] = (uint8_t)((((uint32_t)c1 & 0x0Fu) << 4) | ((uint32_t)c2 >> 2));
        } else {
            if (c2 < 0 || c3 < 0) {
                return false;
            }
            uint32_t sextet = ((uint32_t)c0 << 18) |
                              ((uint32_t)c1 << 12) |
                              ((uint32_t)c2 << 6)  |
                              ((uint32_t)c3);
            out[o++] = (uint8_t)((sextet >> 16) & 0xFFu);
            out[o++] = (uint8_t)((sextet >> 8) & 0xFFu);
            out[o++] = (uint8_t)(sextet & 0xFFu);
        }
    }

    *out_len = o;
    return true;
}
