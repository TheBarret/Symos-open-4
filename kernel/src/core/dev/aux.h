#ifndef CORE_DEV_AUX_H
#define CORE_DEV_AUX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <lib/string.h>
#include <lib/seed.h>

/* Aux Driver: exposes additional auxiliary capabilities */
/* codebase: 0.4.0 */

struct port_auxiliary {
    const char *name;
    /* random.h */
    uint16_t (*next16)(void);
    uint32_t (*next32)(void);
    void     (*bytes)(void *out, size_t n);
    /* seed.h */
    void        (*reseed)(enum seed_cmode kind);
    uint64_t    (*generate)(enum seed_tag tag);
    /* string.h */
    size_t      (*string_len)(const char *s);
    int         (*string_cmp)(const char *a, const char *b);
    int         (*string_ncmp)(const char *a, const char *b, size_t n);
    char       *(*string_cpy)(char *dest, const char *src);
    char       *(*string_ncpy)(char *dest, const char *src, size_t n);
    char       *(*string_chr)(const char *s, int c);
    /* base64.h */
    bool        (*b64enc)(string plain, char *out, size_t out_cap, size_t *out_len);
    bool        (*b64dec)(string encoded, uint8_t *out, size_t out_cap, size_t *out_len);
    bool        (*b64enc_len)(size_t plain_len, size_t *out_len);
    bool        (*b64dec_len)(string encoded, size_t *out_len);
    /* machine status */
    bool        (*have_mouse)(void);
    bool        (*have_kbd)(void);
    bool        (*have_fb)(void);
    bool        (*have_display)(void);
    bool        (*have_network)(void);
};
#endif
