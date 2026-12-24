#include <stddef.h>
#include <stdint.h>
#include <lib/mem.h>
#include <lib/string.h>
#include <core/arch/boot.h>
#include <core/arch/heap.h>
#include <core/arch/pmm.h>
#include <core/dev/timer.h>
#include <core/dev/keyboard.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/cmd.h>
#include <core/klog.h>
#include <core/services/terminal.h>
#include <core/services/logger.h>
#include <core/services/comp.h>
#include <core/services/display.h>

#include <ext/assets/fonts.h>

/* Composition library */
/* codebase: 0.4.0 */

#define DISPLAY_COMP      1                 /* second registered channel */

static comp_surface_t screen;
static bool screen_native;      /* fb layout is 0x00RRGGBB, same as COMP colours */

/* ********************************************************************** */
/* helpers */

static uint32_t div255(uint32_t v) { v += 128; return (v + (v >> 8)) >> 8; }

/* surfaces store premultiplied ARGB; colours come in straight */
static comp_color_t premul(comp_color_t c) {
    uint32_t a = COMP_ALPHA(c);
    if (a == 0xFF) return c;
    if (a == 0)    return 0;
    return (a << 24) |
           (div255(COMP_RED(c)   * a) << 16) |
           (div255(COMP_GREEN(c) * a) << 8)  |
            div255(COMP_BLUE(c)  * a);
}

/* intersect a rect with the surface; false if nothing is left */
static bool clip(const comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h,
                 uint32_t *x0, uint32_t *y0, uint32_t *x1, uint32_t *y1) {
    int64_t l = x, t = y, r = (int64_t)x + w, b = (int64_t)y + h;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (int64_t)s->width)  r = s->width;
    if (b > (int64_t)s->height) b = s->height;
    if (l >= r || t >= b) return false;
    *x0 = (uint32_t)l; *y0 = (uint32_t)t;
    *x1 = (uint32_t)r; *y1 = (uint32_t)b;
    return true;
}

/* ********************************************************************** */
/* surface lifetime */

/* 0 on success, -1 on failure. Pixels start out transparent (all zero). */
int comp_surface_create_ex(comp_surface_t *out, uint32_t w, uint32_t h) {
    if (out == NULL) return -1;
    *out = (comp_surface_t){0};
    if (w == 0 || h == 0 || w > 16384 || h > 16384) return -1;

    size_t bytes = (size_t)w * h * 4;
    uint32_t *px;
    mode_owner_t owner;

    if (bytes <= COMP_HEAP_LIMIT) {
        px = kmalloc(bytes);
        owner = MODE_HEAP;
    } else {
        uint64_t phys = pmm_alloc_contig((bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE);
        px = phys ? (uint32_t *)pmm_phys_to_virt(phys) : NULL;
        owner = MODE_PMM;
    }
    if (px == NULL) return -1;
    memset(px, 0, bytes);

    *out = (comp_surface_t){
        .pixels = px, .width = w, .height = h, .stride = w, .owner = owner,
        .storage = px, .storage_width = w, .storage_height = h,
    };
    return 0;
}

void comp_surface_destroy_ex(comp_surface_t *s) {
    if (s == NULL) return;
    if (s->owner == MODE_HEAP && s->storage != NULL) {
        kfree((void *)s->storage);
    } else if (s->owner == MODE_PMM && s->storage != NULL) {
        size_t bytes = (size_t)s->storage_width * s->storage_height * 4;
        pmm_free(pmm_virt_to_phys(s->storage),
                 (bytes + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE);
    }
    *s = (comp_surface_t){0};       /* borrowed surfaces just get forgotten */
}

int  comp_surface_create(comp_surface_t *s, uint32_t w, uint32_t h) { return comp_surface_create_ex(s, w, h); }
void comp_surface_destroy(comp_surface_t *s) { comp_surface_destroy_ex(s); }

/* ********************************************************************** */
/* first primitives */

void comp_fill_rect(comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, comp_color_t color) {
    uint32_t x0, y0, x1, y1;
    if (s == NULL || s->pixels == NULL || !clip(s, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    uint32_t px = premul(color);
    for (uint32_t row = y0; row < y1; row++) {
        uint32_t *p = s->pixels + (size_t)row * s->stride;
        for (uint32_t col = x0; col < x1; col++) p[col] = px;
    }
}

void comp_clear(comp_surface_t *s, comp_color_t color) {
    if (s) comp_fill_rect(s, 0, 0, s->width, s->height, color);
}

/* ********************************************************************** */
/* display migration */

static bool comp_can_draw(void) { return screen_native && display_active() == DISPLAY_COMP; }

static void comp_enter(void) { return; }

static void comp_leave(void) { }

static void comp_key(enum kbd_event type, char c) {
    if (type == KBD_SPECIAL && c == (char)KBD_KEY_ESC)
        display_switch(DISPLAY_CONSOLE);
}

static const struct display_channel comp_channel = {
    .name    = "composite",
    .pointer = true,
    .enter   = comp_enter,
    .leave   = comp_leave,
    .key     = comp_key,
};


/* ********************************************************************** */
/* present: dt == NULL copies the whole frame, otherwise only the dirty rects.
 * The screen is write-only here: rows are copied, never read back. */

static void present_rect(uint8_t *fb, uint32_t pitch, const comp_surface_t *f,
                         int32_t x, int32_t y, uint32_t w, uint32_t h) {
    uint32_t x0, y0, x1, y1;
    if (!clip(f, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    size_t bytes = (size_t)(x1 - x0) * 4;
    for (uint32_t row = y0; row < y1; row++)
        memcpy(fb + (size_t)row * pitch + (size_t)x0 * 4,
               f->pixels + (size_t)row * f->stride + x0, bytes);
}

void comp_present(uint8_t *fb, uint32_t fb_pitch, const comp_surface_t *frame, const comp_dirty_tracker_t *dt) {
    if (fb == NULL || frame == NULL || frame->pixels == NULL) return;
    if (dt == NULL) {
        present_rect(fb, fb_pitch, frame, 0, 0, frame->width, frame->height);
        return;
    }
    for (uint32_t i = 0; i < dt->count && i < COMP_MAX_DIRTY; i++)
        present_rect(fb, fb_pitch, frame,
                     dt->rects[i].x, dt->rects[i].y, dt->rects[i].w, dt->rects[i].h);
}

/* convenience: present to the real screen (declare it in comp.h) */
//void comp_screen_present(const comp_surface_t *frame, const comp_dirty_tracker_t *dt) {
//    const struct limine_framebuffer *fb = term_get_fb();
//    if (fb == NULL || !screen_native) return;
//    comp_present((uint8_t *)fb->address, (uint32_t)fb->pitch, frame, dt);
//}
void comp_screen_present(const comp_surface_t *frame, const comp_dirty_tracker_t *dt) {
    if (!comp_can_draw()) return;
    const struct limine_framebuffer *fb = display_fb();
    if (fb == NULL) return;
    comp_present((uint8_t *)fb->address, (uint32_t)fb->pitch, frame, dt);
}


/* ********************************************************************** */
/* dirty tracker: overlapping or touching rects merge into their bounding box */

void comp_dirty_reset(comp_dirty_tracker_t *dt) { if (dt) dt->count = 0; }

void comp_dirty_add(comp_dirty_tracker_t *dt, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    if (dt == NULL || w == 0 || h == 0) return;
    int64_t l = x, t = y, r = (int64_t)x + w, b = (int64_t)y + h;

    for (uint32_t i = 0; i < dt->count; ) {
        int64_t il = dt->rects[i].x, it = dt->rects[i].y;
        int64_t ir = il + dt->rects[i].w, ib = it + dt->rects[i].h;
        if (il <= r && ir >= l && it <= b && ib >= t) {        /* overlaps or touches */
            if (il < l) l = il;
            if (it < t) t = it;
            if (ir > r) r = ir;
            if (ib > b) b = ib;
            dt->rects[i] = dt->rects[--dt->count];             /* absorb it */
            i = 0;                                             /* grown rect may reach others */
            continue;
        }
        i++;
    }

    if (dt->count == COMP_MAX_DIRTY) {                         /* full: collapse to one rect */
        for (uint32_t i = 0; i < dt->count; i++) {
            int64_t il = dt->rects[i].x, it = dt->rects[i].y;
            int64_t ir = il + dt->rects[i].w, ib = it + dt->rects[i].h;
            if (il < l) l = il;
            if (it < t) t = it;
            if (ir > r) r = ir;
            if (ib > b) b = ib;
        }
        dt->count = 0;
    }

    dt->rects[dt->count].x = (int32_t)l;
    dt->rects[dt->count].y = (int32_t)t;
    dt->rects[dt->count].w = (uint32_t)(r - l);
    dt->rects[dt->count].h = (uint32_t)(b - t);
    dt->count++;
}

int comp_dirty_bounds(comp_dirty_tracker_t *dt, int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) {
    if (dt == NULL || dt->count == 0) return 0;
    int64_t l = dt->rects[0].x, t = dt->rects[0].y;
    int64_t r = l + dt->rects[0].w, b = t + dt->rects[0].h;
    for (uint32_t i = 1; i < dt->count; i++) {
        int64_t il = dt->rects[i].x, it = dt->rects[i].y;
        int64_t ir = il + dt->rects[i].w, ib = it + dt->rects[i].h;
        if (il < l) l = il;
        if (it < t) t = it;
        if (ir > r) r = ir;
        if (ib > b) b = ib;
    }
    if (x) *x = (int32_t)l;
    if (y) *y = (int32_t)t;
    if (w) *w = (uint32_t)(r - l);
    if (h) *h = (uint32_t)(b - t);
    return 1;
}

/* ********************************************************************** */
/* view: a window into a parent's pixels, no copy. Rejects out-of-range rects
 * rather than silently clamping, and shares the parent's stride. */

int comp_surface_view(comp_surface_t *out, const comp_surface_t *parent,
                      uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (out == NULL) return -1;
    *out = (comp_surface_t){0};
    if (parent == NULL || parent->pixels == NULL || w == 0 || h == 0) return -1;
    if (x >= parent->width || y >= parent->height) return -1;
    if (w > parent->width - x || h > parent->height - y) return -1;

    *out = (comp_surface_t){
        .pixels = parent->pixels + (size_t)y * parent->stride + x,
        .width = w, .height = h, .stride = parent->stride,
        .owner = MODE_BORROWED,
        .storage = parent->storage,
        .storage_width = parent->storage_width,
        .storage_height = parent->storage_height,
    };
    return 0;
}

/* ********************************************************************** */
/* blit: premultiplied source-over, clipped on both sides */

static inline uint32_t sat(uint32_t v) { return v > 255 ? 255 : v; }

static inline uint32_t over(uint32_t s, uint32_t d) {
    uint32_t a = s >> 24;
    if (a == 0xFF) return s;
    if (a == 0)    return d;
    uint32_t ia = 255 - a;
    return (sat(a + div255((d >> 24) * ia)) << 24) |
           (sat(((s >> 16) & 0xFF) + div255(((d >> 16) & 0xFF) * ia)) << 16) |
           (sat(((s >> 8)  & 0xFF) + div255(((d >> 8)  & 0xFF) * ia)) << 8)  |
            sat(( s        & 0xFF) + div255(( d        & 0xFF) * ia));
}

/* ********************************************************************** */
/* blit core: premultiplied source-over with an optional global alpha */

static inline uint32_t fade(uint32_t p, uint32_t a) {
    if (a == 255) return p;
    return (div255((p >> 24) * a) << 24) |
           (div255(((p >> 16) & 0xFF) * a) << 16) |
           (div255(((p >> 8)  & 0xFF) * a) << 8)  |
            div255(( p        & 0xFF) * a);
}

static void blit_core(comp_surface_t *dst, int32_t dx, int32_t dy, const comp_surface_t *src,
                      int32_t sx, int32_t sy, uint32_t w, uint32_t h, uint32_t alpha) {
    if (!dst || !src || !dst->pixels || !src->pixels) return;
    int64_t W = w, H = h;

    if (sx < 0) { dx -= sx; W += sx; sx = 0; }
    if (sy < 0) { dy -= sy; H += sy; sy = 0; }
    if (W > (int64_t)src->width  - sx) W = (int64_t)src->width  - sx;
    if (H > (int64_t)src->height - sy) H = (int64_t)src->height - sy;

    if (dx < 0) { sx -= dx; W += dx; dx = 0; }
    if (dy < 0) { sy -= dy; H += dy; dy = 0; }
    if (W > (int64_t)dst->width  - dx) W = (int64_t)dst->width  - dx;
    if (H > (int64_t)dst->height - dy) H = (int64_t)dst->height - dy;
    if (W <= 0 || H <= 0) return;

    uint32_t *dp = dst->pixels + (size_t)dy * dst->stride + dx;
    const uint32_t *sp = src->pixels + (size_t)sy * src->stride + sx;
    bool rev = dst->storage == src->storage && (const uint32_t *)dp > sp;

    for (int64_t r = 0; r < H; r++) {
        int64_t row = rev ? H - 1 - r : r;
        uint32_t *d = dp + row * dst->stride;
        const uint32_t *s = sp + row * src->stride;
        if (rev) for (int64_t c = W - 1; c >= 0; c--) d[c] = over(fade(s[c], alpha), d[c]);
        else     for (int64_t c = 0; c < W; c++)      d[c] = over(fade(s[c], alpha), d[c]);
    }
}

void comp_blit(comp_surface_t *dst, int32_t dx, int32_t dy, const comp_surface_t *src,
               int32_t sx, int32_t sy, uint32_t w, uint32_t h) {
    blit_core(dst, dx, dy, src, sx, sy, w, h, 255);
}

void comp_blit_alpha(comp_surface_t *dst, int32_t dx, int32_t dy, const comp_surface_t *src, uint8_t alpha) {
    if (src) blit_core(dst, dx, dy, src, 0, 0, src->width, src->height, alpha);
}

/* ********************************************************************** */
/* Pixels: alpha fill and outlines */

void comp_put_pixel(comp_surface_t *s, int32_t x, int32_t y, comp_color_t color) {
    if (!s || !s->pixels || x < 0 || y < 0 ||
        (uint32_t)x >= s->width || (uint32_t)y >= s->height) return;
    s->pixels[(size_t)y * s->stride + (uint32_t)x] = premul(color);
}

void comp_blend_pixel(comp_surface_t *s, int32_t x, int32_t y, comp_color_t color) {
    if (!s || !s->pixels || x < 0 || y < 0 ||
        (uint32_t)x >= s->width || (uint32_t)y >= s->height) return;
    uint32_t *p = &s->pixels[(size_t)y * s->stride + (uint32_t)x];
    *p = over(premul(color), *p);
}

void comp_fill_rect_alpha(comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, comp_color_t color) {
    if (COMP_ALPHA(color) == 0xFF) { comp_fill_rect(s, x, y, w, h, color); return; }
    uint32_t x0, y0, x1, y1;
    if (!s || !s->pixels || !clip(s, x, y, w, h, &x0, &y0, &x1, &y1)) return;
    uint32_t px = premul(color);
    for (uint32_t row = y0; row < y1; row++) {
        uint32_t *p = s->pixels + (size_t)row * s->stride;
        for (uint32_t col = x0; col < x1; col++) p[col] = over(px, p[col]);
    }
}

/* four strips that never overlap, so a translucent outline blends once per pixel */
void comp_draw_rect(comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h,
                    uint32_t t, comp_color_t color) {
    if (!w || !h || !t) return;
    if (t * 2 >= w || t * 2 >= h) { comp_fill_rect_alpha(s, x, y, w, h, color); return; }
    comp_fill_rect_alpha(s, x, y, w, t, color);
    comp_fill_rect_alpha(s, x, y + (int32_t)(h - t), w, t, color);
    comp_fill_rect_alpha(s, x, y + (int32_t)t, t, h - 2 * t, color);
    comp_fill_rect_alpha(s, x + (int32_t)(w - t), y + (int32_t)t, t, h - 2 * t, color);
}

/* ********************************************************************** */
/* Linear Gradients
 * Endpoints are interpolated straight, then premultiplied
 * per row/column, so a fade to alpha 0 comes out right. */

static comp_color_t lerp_color(comp_color_t a, comp_color_t b, uint32_t i, uint32_t n) {
    if (n == 0) return a;
    uint32_t m = n - i, half = n / 2;
    return COMP_RGBA((COMP_RED(a)   * m + COMP_RED(b)   * i + half) / n,
                     (COMP_GREEN(a) * m + COMP_GREEN(b) * i + half) / n,
                     (COMP_BLUE(a)  * m + COMP_BLUE(b)  * i + half) / n,
                     (COMP_ALPHA(a) * m + COMP_ALPHA(b) * i + half) / n);
}

void comp_fill_gradient_rect(comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h,
                             const comp_gradient_t *g) {
    uint32_t x0, y0, x1, y1;
    if (!s || !s->pixels || !g || !clip(s, x, y, w, h, &x0, &y0, &x1, &y1)) return;

    if (g->direction == COMP_GRAD_VERTICAL) {
        for (uint32_t row = y0; row < y1; row++)
            comp_fill_rect_alpha(s, (int32_t)x0, (int32_t)row, x1 - x0, 1,
                lerp_color(g->start, g->end, (uint32_t)((int64_t)row - y), h - 1));
    } else {
        for (uint32_t col = x0; col < x1; col++)
            comp_fill_rect_alpha(s, (int32_t)col, (int32_t)y0, 1, y1 - y0,
                lerp_color(g->start, g->end, (uint32_t)((int64_t)col - x), w - 1));
    }
}
/* ********************************************************************** */
/* Screen-copy */

void comp_screen_put(const comp_surface_t *src, int32_t x, int32_t y) {
    if (!comp_can_draw() || !src || !src->pixels || x < 0 || y < 0) return;
    if ((uint32_t)x + src->width > screen.width || (uint32_t)y + src->height > screen.height) return;
    for (uint32_t r = 0; r < src->height; r++)
        memcpy(screen.pixels + (size_t)(y + r) * screen.stride + x,
               src->pixels + (size_t)r * src->stride, (size_t)src->width * 4);
}
uint32_t comp_screen_width(void)  { return screen.width; }
uint32_t comp_screen_height(void) { return screen.height; }

/* ********************************************************************** */
/* Text: PSF1 glyphs */
/* Source: font.h, MSB-first, top-row-first if glyphs render mirrored horizontally, f
 * lip the bit test to 0x01 << col, if rendered upside down, walk rows in reverse. */

void comp_draw_char(comp_surface_t *s, int32_t x, int32_t y, char c,
                    comp_color_t fg, comp_color_t bg) {
    if (!s || !s->pixels) return;
    const uint8_t *glyph = &cp850_8x8_font[(uint8_t)c * 8];
    bool paint_bg = COMP_ALPHA(bg) != 0;
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            bool on = (bits & (0x80u >> col)) != 0;
            if (on)             comp_put_pixel(s, x + col, y + row, fg);
            else if (paint_bg)  comp_put_pixel(s, x + col, y + row, bg);
        }
    }
}

void comp_draw_string(comp_surface_t *s, int32_t x, int32_t y, string str, comp_color_t fg, comp_color_t bg) {
    if (!s || str.count == 0) return;
    for (size_t i = 0; i < str.count; i++)
        comp_draw_char(s, x + (int32_t)(i * 8), y, str.data[i], fg, bg);
}

void comp_draw_text(comp_surface_t *s, int32_t x, int32_t y, const char *cstr, comp_color_t fg, comp_color_t bg) {
    comp_draw_string(s, x, y, string_of(cstr), fg, bg);
}
uint32_t comp_string_width(string str) { return (uint32_t)(str.count * 8); }
uint32_t comp_text_width(const char *cstr) { return (uint32_t)(string_of(cstr).count * 8); }
uint32_t comp_text_height(void) { return 8; }


/* ********************************************************************** */
/* smoke test 1: allocate a screen-sized frame, draw, present, free */

int cmd_comp_fn(const struct cmd_args *a) {
    (void)a;
    size_t before = pmm_get_stats().free_frames;
    const comp_color_t BG = COMP_RGB(24, 28, 40);

    comp_surface_t frame, panel, view;
    if (comp_surface_create_ex(&frame, screen.width, screen.height) != 0) {
        klog_error("comp.h: frame allocation failed\n");
        return 1;
    }

    //term_set_muted(true);
    //term_set_pointer_muted(true);
    display_switch(DISPLAY_COMP); /* switch display */

    size_t during = pmm_get_stats().free_frames;

    comp_clear(&frame, BG);
    comp_fill_rect(&frame, 80,  80, 200, 120, COMP_COLOR_RED);
    comp_fill_rect(&frame, 320, 80, 200, 120, COMP_COLOR_GREEN);
    comp_fill_rect(&frame, 560, 80, 200, 120, COMP_COLOR_BLUE);

    /* translucent amber panel, blitted over red, the gap, and green, plus one clipped copy */
    if (comp_surface_create_ex(&panel, 240, 140) == 0) {
        comp_clear(&panel, COMP_RGBA(240, 190, 70, 128));      /* premultiplied on the way in */
        comp_blit(&frame, 180, 120, &panel, 0, 0, 240, 140);
        comp_blit(&frame, (int32_t)frame.width - 100, (int32_t)frame.height - 60, &panel, 0, 0, 240, 140);
        comp_surface_destroy_ex(&panel);
    }

    /* a view: the fill is clipped to the view, so nothing leaks to the left or above it */
    if (comp_surface_view(&view, &frame, 600, 300, 200, 120) == 0) {
        comp_clear(&view, COMP_RGB(60, 70, 100));
        comp_fill_rect(&view, -20, -20, 100, 100, COMP_RGB(40, 200, 200));
        comp_fill_rect(&view, 150, 80, 100, 100, COMP_RGB(40, 200, 200));
    }

    comp_screen_present(&frame, NULL);                         /* full frame, once */
    /* motion with dirty rects only: erase the old square, draw the new one */
    comp_dirty_tracker_t dt;
    int32_t x = 80;
    for (int i = 0; i < 90; i++) {
        comp_dirty_reset(&dt);
        comp_fill_rect(&frame, x, 500, 64, 64, BG);
        comp_dirty_add(&dt, x, 500, 64, 64);
        x += 8;
        comp_fill_rect(&frame, x, 500, 64, 64, COMP_RGB(240, 190, 70));
        comp_dirty_add(&dt, x, 500, 64, 64);                   /* touches the old one: merges */
        comp_screen_present(&frame, &dt);
        timer_sleep_ms(8);
    }
    char wait_out;
    kbd_wait(&wait_out);

    display_switch(DISPLAY_CONSOLE);      /* switch to console */
    comp_surface_destroy_ex(&frame);
    term_full_refresh();

    klog_info("comp.h: free frames before=%zu during=%zu after=%zu\n",
              before, during, pmm_get_stats().free_frames);

    //term_set_muted(false);
    //term_set_pointer_muted(false);
    return CMD_OK;
}


/* ********************************************************************** */
/* smoke test 2: pixel ops, an alpha fill, an outline, a linear gradient and comp_blit_alpha */

int cmd_cmpa_fn(const struct cmd_args *a) {
    (void)a;
    comp_surface_t frame, panel;
    if (comp_surface_create_ex(&frame, screen.width, screen.height) != 0) {
        klog_error("comp.h: frame allocation failed\n");
        return 1;
    }
    //term_set_muted(true);
    //term_set_pointer_muted(true);
    display_switch(DISPLAY_COMP); /* switch display */

    /* backdrop: a dark vertical gradient */
    comp_gradient_t bg = { COMP_RGB(16, 20, 40), COMP_RGB(48, 24, 64), COMP_GRAD_VERTICAL };
    comp_fill_gradient_rect(&frame, 0, 0, frame.width, frame.height, &bg);

    /* three overlapping translucent squares, 50% alpha */
    comp_fill_rect_alpha(&frame, 100, 100, 160, 160, COMP_RGBA(255, 0, 0, 128));
    comp_fill_rect_alpha(&frame, 180, 140, 160, 160, COMP_RGBA(0, 255, 0, 128));
    comp_fill_rect_alpha(&frame, 140, 180, 160, 160, COMP_RGBA(0, 0, 255, 128));
    comp_draw_rect(&frame, 90, 90, 260, 260, 3, COMP_RGBA(255, 255, 255, 160));

    /* a bar that fades from opaque amber to nothing */
    comp_gradient_t fade_g = { COMP_RGBA(240, 190, 70, 255), COMP_RGBA(240, 190, 70, 0), COMP_GRAD_HORIZONTAL };
    comp_fill_gradient_rect(&frame, 400, 100, 600, 40, &fade_g);

    /* the titlebar look, in one call instead of a loop */
    comp_gradient_t tb = { COMP_RGB(58, 76, 112), COMP_RGB(30, 40, 64), COMP_GRAD_VERTICAL };
    comp_fill_gradient_rect(&frame, 400, 180, 600, 24, &tb);
    comp_draw_rect(&frame, 400, 180, 600, 24, 1, COMP_RGB(90, 110, 140));

    /* the same opaque panel at three global alphas */
    if (comp_surface_create_ex(&panel, 120, 80) == 0) {
        comp_clear(&panel, COMP_RGB(40, 200, 200));
        comp_blit_alpha(&frame, 400, 260, &panel, 64);
        comp_blit_alpha(&frame, 540, 260, &panel, 160);
        comp_blit_alpha(&frame, 680, 260, &panel, 255);
        comp_surface_destroy_ex(&panel);
    }

    comp_screen_present(&frame, NULL);
    //timer_sleep_ms(4000);
    //term_wait((char)KBD_KEY_ESC);
    char wait_out;
    kbd_wait(&wait_out);

    display_switch(DISPLAY_CONSOLE);      /* switch to console */
    comp_surface_destroy_ex(&frame);
    term_full_refresh();
    //term_set_muted(false);
    //term_set_pointer_muted(false);
    return CMD_OK;
}

/* inits */

void comp_surface_init(comp_surface_t *s, uint32_t *pixels, uint32_t w, uint32_t h, uint32_t stride) {
    if (s == NULL) return;
    if (stride < w) stride = w;             /* stride is in pixels, never less than width */
    *s = (comp_surface_t){                  /* zeroes every field not listed */
        .pixels         = pixels,
        .width          = w,
        .height         = h,
        .stride         = stride,
        .owner          = MODE_BORROWED,
        .storage        = pixels,
        .storage_width  = stride,
        .storage_height = h,
        .state          = NULL,
    };
}
static char *comp_get_mode(void) {
    switch (screen.owner) {
        case MODE_BORROWED: return "borrowed";
        case MODE_HEAP:     return "heap";
        case MODE_PMM:      return "pmm";
        default:            return "undefined";
    }
}

bool comp_screen_init(void) {
    const struct limine_framebuffer *fb = display_fb();
    if (fb == NULL || fb->bpp != 32) {
        klog_error("comp.h: no usable 32bpp RGB framebuffer\n");
        return false;
    }
    log_write("comp.h: initializing surface...\n");
    comp_surface_init(&screen, (uint32_t *)fb->address, (uint32_t)fb->width, (uint32_t)fb->height, (uint32_t)(fb->pitch / 4));
    screen.owner = MODE_BORROWED;
    screen_native = fb->red_mask_shift == 16 && fb->green_mask_shift == 8 && fb->blue_mask_shift == 0;

    //DISPLAY_COMP = display_register(&comp_channel);
    int32_t display_id = display_register(&comp_channel);
    if (display_id < 0) {
        klog_error("comp.h: display_register(comp) failed\n");
        return false;
    }
    //log_write("comp.h: display_register(name=comp,id=%d)\n", DISPLAY_COMP);
    log_write("comp.h: success, mode=%s, native=%s\n",
             comp_get_mode(), screen_native ? "true" : "false");
    klog("• COMP     [OK] display=%i, mode=%s, native=%s\n",
        (int)display_id, comp_get_mode(), screen_native ? "true" : "false");
    return true;
}
