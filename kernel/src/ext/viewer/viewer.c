#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/cmd.h>
#include <core/ext.h>
#include <core/services/comp.h>
#include <core/services/display.h>
#include <core/services/package.h>
#include <lib/mem.h>
#include <lib/string.h>

/* Image viewer: "view <file>" shows the first frame of a GIF module.
 * Its own display channel; the muxer hotkey leaves it. */

#define VIEW_BG         COMP_RGB(10, 14, 26)
#define VIEW_MAX_SIDE   4096u
#define VIEW_MAX_PIXELS (4u * 1024u * 1024u)
#define LZW_CODES       4096

static comp_surface_t frame;
static int viewer_id = -1;

/* ********************************************************************** */
/* GIF input, every read is bounds checked */

struct gif_in {
    const uint8_t *p, *end;
    uint32_t block_left;        /* bytes left in the current data sub-block */
    uint32_t bits, nbits;
};

static bool gif_has(const struct gif_in *in, size_t n) { return (size_t)(in->end - in->p) >= n; }
static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

static bool gif_skip_blocks(struct gif_in *in) {
    while (gif_has(in, 1)) {
        uint32_t n = *in->p++;
        if (n == 0) return true;
        if (!gif_has(in, n)) return false;
        in->p += n;
    }
    return false;
}

static int gif_code(struct gif_in *in, uint32_t size) {
    while (in->nbits < size) {
        if (in->block_left == 0) {
            if (!gif_has(in, 1)) return -1;
            in->block_left = *in->p++;
            if (in->block_left == 0) return -1;
        }
        if (!gif_has(in, 1)) return -1;
        in->bits |= (uint32_t)*in->p++ << in->nbits;
        in->nbits += 8;
        in->block_left--;
    }
    int code = (int)(in->bits & ((1u << size) - 1));
    in->bits >>= size;
    in->nbits -= size;
    return code;
}

/* ********************************************************************** */
/* pixel output, handles interlacing */

struct gif_out {
    comp_surface_t *img;
    const uint8_t *pal;
    uint32_t colors;
    int transparent;            /* palette index, or -1 */
    bool interlaced;
    uint32_t x, y, pass;
    size_t done, total;
};

static void gif_emit(struct gif_out *o, uint32_t index) {
    static const uint32_t start[4] = { 0, 4, 2, 1 };
    static const uint32_t step[4]  = { 8, 8, 4, 2 };
    if (o->done >= o->total) return;

    if ((int)index != o->transparent && index < o->colors) {
        const uint8_t *c = o->pal + index * 3;
        comp_put_pixel(o->img, (int32_t)o->x, (int32_t)o->y, COMP_RGB(c[0], c[1], c[2]));
    }
    o->done++;
    if (++o->x < o->img->width) return;

    o->x = 0;
    if (!o->interlaced) { o->y++; return; }
    o->y += step[o->pass];
    while (o->y >= o->img->height && o->pass < 3) o->y = start[++o->pass];
}

static bool gif_lzw(struct gif_in *in, struct gif_out *o, uint32_t min_size) {
    static uint16_t prefix[LZW_CODES];
    static uint8_t  suffix[LZW_CODES];
    static uint8_t  stack[LZW_CODES + 1];

    const int clear = 1 << min_size;
    uint32_t size = min_size + 1;
    int next = clear + 2, prev = -1;
    uint8_t first = 0;

    while (o->done < o->total) {
        int code = gif_code(in, size);
        if (code < 0) return false;
        if (code == clear) { size = min_size + 1; next = clear + 2; prev = -1; continue; }
        if (code == clear + 1) break;

        if (prev < 0) {
            if (code > clear) return false;
            first = (uint8_t)code;
            gif_emit(o, first);
            prev = code;
            continue;
        }
        if (code > next) return false;

        int cur = code;
        size_t sp = 0;
        if (code == next) { stack[sp++] = first; cur = prev; }
        while (cur > clear + 1) { stack[sp++] = suffix[cur]; cur = prefix[cur]; }
        first = (uint8_t)cur;
        stack[sp++] = first;
        while (sp) gif_emit(o, stack[--sp]);

        if (next < LZW_CODES) {
            prefix[next] = (uint16_t)prev;
            suffix[next] = first;
            next++;
            if (next == (1 << size) && size < 12) size++;
        }
        prev = code;
    }
    return o->done == o->total;
}

/* Decode the first frame into a new surface. NULL on success, else the reason. */
static const char *gif_decode(const uint8_t *data, size_t len, comp_surface_t *img) {
    struct gif_in in = { .p = data, .end = data + len };

    if (len < 13 || data[0] != 'G' || data[1] != 'I' || data[2] != 'F' || data[3] != '8' ||
        (data[4] != '7' && data[4] != '9') || data[5] != 'a') return "not a GIF";

    uint8_t screen_flags = data[10];
    in.p += 13;

    const uint8_t *pal = NULL;
    uint32_t colors = 0;
    if (screen_flags & 0x80) {
        colors = 2u << (screen_flags & 7);
        if (!gif_has(&in, colors * 3)) return "truncated palette";
        pal = in.p;
        in.p += colors * 3;
    }

    int transparent = -1;
    while (gif_has(&in, 1)) {
        uint8_t tag = *in.p++;

        if (tag == 0x21) {                      /* extension */
            if (!gif_has(&in, 1)) break;
            uint8_t label = *in.p++;
            if (label == 0xF9 && gif_has(&in, 5) && in.p[0] == 4)
                transparent = (in.p[1] & 1) ? in.p[4] : -1;
            if (!gif_skip_blocks(&in)) break;
            continue;
        }
        if (tag != 0x2C) break;                 /* trailer or junk */

        if (!gif_has(&in, 9)) break;
        uint32_t w = le16(in.p + 4), h = le16(in.p + 6);
        uint8_t flags = in.p[8];
        in.p += 9;

        if (flags & 0x80) {                     /* local palette wins */
            colors = 2u << (flags & 7);
            if (!gif_has(&in, colors * 3)) return "truncated palette";
            pal = in.p;
            in.p += colors * 3;
        }
        if (!pal) return "no palette";
        if (!w || !h || w > VIEW_MAX_SIDE || h > VIEW_MAX_SIDE || (size_t)w * h > VIEW_MAX_PIXELS)
            return "unsupported dimensions";

        if (!gif_has(&in, 1)) break;
        uint32_t min_size = *in.p++;
        if (min_size < 2 || min_size > 8) return "bad code size";

        if (comp_surface_create_ex(img, w, h) != 0) return "out of memory";
        struct gif_out out = {
            .img = img, .pal = pal, .colors = colors, .transparent = transparent,
            .interlaced = (flags & 0x40) != 0, .total = (size_t)w * h,
        };
        if (!gif_lzw(&in, &out, min_size)) {
            comp_surface_destroy_ex(img);
            return "corrupt image data";
        }
        return NULL;
    }
    return "no image found";
}

/* ********************************************************************** */
/* layout: centred, fits half the screen, keeps the ratio, never enlarges */

static void draw_fitted(const comp_surface_t *img) {
    uint64_t sw = img->width, sh = img->height;
    uint64_t bw = frame.width / 2, bh = frame.height / 2;
    uint64_t dw = sw, dh = sh;

    if (sw > bw || sh > bh) {
        if (sw * bh > sh * bw) { dw = bw; dh = sh * bw / sw; }
        else                   { dh = bh; dw = sw * bh / sh; }
    }
    if (!dw) dw = 1;
    if (!dh) dh = 1;

    int32_t ox = (int32_t)((frame.width - dw) / 2);
    int32_t oy = (int32_t)((frame.height - dh) / 2);

    for (uint64_t y = 0; y < dh; y++) {
        const uint32_t *row = img->pixels + (y * sh / dh) * img->stride;
        for (uint64_t x = 0; x < dw; x++) {
            uint32_t px = row[x * sw / dw];
            if (COMP_ALPHA(px))
                comp_put_pixel(&frame, ox + (int32_t)x, oy + (int32_t)y, px);
        }
    }
}

/* ********************************************************************** */
/* display channel */

static void viewer_enter(void) {
    const struct limine_framebuffer *fb = display_acquire(viewer_id);
    if (!fb) return;
    comp_present((uint8_t *)fb->address, (uint32_t)fb->pitch, &frame, NULL);
    display_release();
}

static void viewer_leave(void) { comp_surface_destroy_ex(&frame); }

static const struct display_channel channel = {
    .name    = "viewer",
    .pointer = false,
    .enter   = viewer_enter,
    .leave   = viewer_leave,
};

/* ********************************************************************** */
/* module lookup: full path, or just the file name */

static const struct pk_module *find_module(const char *name) {
    for (int i = 0, n = pk_count(); i < n; i++) {
        const struct pk_module *m = pk_get(i);
        if (!m || !m->path) continue;
        const char *base = m->path;
        for (const char *s = m->path; *s; s++)
            if (*s == '/') base = s + 1;
        if (strcmp(m->path, name) == 0 || strcmp(base, name) == 0) return m;
    }
    return NULL;
}

static int cmd_view_fn(const struct cmd_args *a) {
    const struct limine_framebuffer *fb = display_fb();
    if (viewer_id < 0 || !fb) {
        kprintf("view: no display\n");
        return CMD_ERR;
    }

    const struct pk_module *m = find_module(a->argv[0]);
    if (!m) {
        kprintf("view: no module named '%s'\n", a->argv[0]);
        return CMD_ERR;
    }

    comp_surface_t img;
    const char *why = gif_decode((const uint8_t *)m->data, (size_t)m->size, &img);
    if (why) {
        kprintf("view: %s\n", why);
        return CMD_ERR;
    }

    if (comp_surface_create_ex(&frame, (uint32_t)fb->width, (uint32_t)fb->height) != 0) {
        comp_surface_destroy_ex(&img);
        kprintf("view: out of memory\n");
        return CMD_ERR;
    }
    comp_clear(&frame, VIEW_BG);
    draw_fitted(&img);
    comp_surface_destroy_ex(&img);

    return display_switch(viewer_id) ? CMD_OK : CMD_ERR;
}

static int viewer_ext_init(void) {
    viewer_id = display_register(&channel);
    return viewer_id >= 0 ? 0 : -1;
}

SYM_EXTENSION(viewer, viewer_ext_init, EXT_PRIO_CONSOLE);
SYM_COMMAND(view, "<file:str>", "Display GIF image (module)", cmd_view_fn);
