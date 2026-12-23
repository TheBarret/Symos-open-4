#ifndef CORE_SERVICES_COMP_H
#define CORE_SERVICES_COMP_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <lib/string.h>


/* Composition library */
/* codebase: 0.4.0 */

/* color struct */
typedef uint32_t comp_color_t;

/* Construct a color from RGBA components (0–255 each) */
#define COMP_RGBA(r, g, b, a) \
    ((comp_color_t)(((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | \
                    ((uint32_t)(g) << 8)  |  (uint32_t)(b)))

/* opaque color from RGB */
#define COMP_RGB(r, g, b) COMP_RGBA((r), (g), (b), 0xFF)

/* channels & colors */
#define COMP_ALPHA(c)  (((c) >> 24) & 0xFF)
#define COMP_RED(c)    (((c) >> 16) & 0xFF)
#define COMP_GREEN(c)  (((c) >> 8)  & 0xFF)
#define COMP_BLUE(c)   ((c)         & 0xFF)
#define COMP_COLOR_TP           COMP_RGBA(0, 0, 0, 0)
#define COMP_COLOR_BLACK        COMP_RGB(0, 0, 0)
#define COMP_COLOR_WHITE        COMP_RGB(255, 255, 255)
#define COMP_COLOR_RED          COMP_RGB(255, 0, 0)
#define COMP_COLOR_GREEN        COMP_RGB(0, 255, 0)
#define COMP_COLOR_BLUE         COMP_RGB(0, 0, 255)

/* owned targets are tightly packed and uint32_t aligned, heap ceiling is inclusive,
 * larger targets use contiguous PMM pages through the HHDM. */
#define COMP_HEAP_LIMIT 4096u
typedef enum { MODE_BORROWED, MODE_HEAP, MODE_PMM } mode_owner_t;

/* surface struct */
typedef struct comp_surface {
    uint32_t        *pixels;
    uint32_t        width;
    uint32_t        height;
    uint32_t        stride;
    mode_owner_t    owner;
    const uint32_t *storage;
    uint32_t        storage_width;
    uint32_t        storage_height;
    struct comp_state *state;
} comp_surface_t;

/* dirty rectangle tracker */

#define COMP_MAX_DIRTY  32

typedef struct comp_dirty_tracker {
    struct {
        int32_t  x, y;
        uint32_t w, h;
    } rects[COMP_MAX_DIRTY];
    uint32_t count;
} comp_dirty_tracker_t;

/* gradients */
typedef enum {
    COMP_GRAD_VERTICAL,    /* top-to-bottom */
    COMP_GRAD_HORIZONTAL   /* left-to-right */
} comp_grad_dir_t;
typedef struct comp_gradient {
    comp_color_t   start;      /* color at position 0 */
    comp_color_t   end;        /* color at position 1 */
    comp_grad_dir_t direction; /* vertical or horizontal */
} comp_gradient_t;



/* ************************************************************************************************* */
/* interface */
int  comp_surface_create    (comp_surface_t *s, uint32_t w, uint32_t h);
int  comp_surface_create_ex (comp_surface_t *out, uint32_t w, uint32_t h);
void comp_surface_destroy   (comp_surface_t *s);
void comp_surface_destroy_ex(comp_surface_t *s);
int  comp_surface_view      (comp_surface_t *out, const comp_surface_t *parent, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void comp_surface_init      (comp_surface_t *s, uint32_t *pixels, uint32_t w, uint32_t h, uint32_t stride);
void comp_fill_gradient_rect(comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, const comp_gradient_t *grad);
void comp_clear             (comp_surface_t *s, comp_color_t color);
void comp_present           (uint8_t *fb, uint32_t fb_pitch, const comp_surface_t *frame, const comp_dirty_tracker_t *dt);
void comp_screen_present    (const comp_surface_t *frame, const comp_dirty_tracker_t *dt);
void comp_dirty_reset       (comp_dirty_tracker_t *dt);
void comp_dirty_add         (comp_dirty_tracker_t *dt, int32_t x, int32_t y, uint32_t w, uint32_t h);
int  comp_dirty_bounds      (comp_dirty_tracker_t *dt, int32_t *x, int32_t *y, uint32_t *w, uint32_t *h);
void comp_fill_rect         (comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, comp_color_t color);
void comp_fill_rect_alpha   (comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, comp_color_t color);
void comp_draw_rect         (comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t thickness, comp_color_t color);
void comp_fill_rounded_rect (comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t radius, comp_color_t color);
void comp_draw_rounded_rect (comp_surface_t *s, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t radius, uint32_t thickness, comp_color_t color);
void comp_fill_circle       (comp_surface_t *s, int32_t cx, int32_t cy, int32_t r, comp_color_t color);
void comp_draw_line         (comp_surface_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t thickness, comp_color_t color);
void comp_put_pixel         (comp_surface_t *s, int32_t x, int32_t y, comp_color_t color);
void comp_blend_pixel       (comp_surface_t *s, int32_t x, int32_t y, comp_color_t color);
void comp_blit              (comp_surface_t *dst, int32_t dx, int32_t dy, const comp_surface_t *src, int32_t sx, int32_t sy, uint32_t w, uint32_t h);
void comp_blit_alpha        (comp_surface_t *dst, int32_t dx, int32_t dy, const comp_surface_t *src, uint8_t alpha);
void comp_screen_put        (const comp_surface_t *src, int32_t x, int32_t y);
void comp_draw_char         (comp_surface_t *s, int32_t x, int32_t y, char c, comp_color_t fg, comp_color_t bg);
void comp_draw_text_n       (comp_surface_t *s, int32_t x, int32_t y, const char *str, size_t len, comp_color_t fg, comp_color_t bg);
void comp_draw_text         (comp_surface_t *s, int32_t x, int32_t y, const char *str, comp_color_t fg, comp_color_t bg);
uint32_t comp_text_width    (const char *str);
uint32_t comp_text_height   (void);
void comp_draw_string       (comp_surface_t *s, int32_t x, int32_t y, string str, comp_color_t fg, comp_color_t bg);
void comp_draw_text         (comp_surface_t *s, int32_t x, int32_t y, const char *cstr, comp_color_t fg, comp_color_t bg);   /* = string_of(cstr) */
uint32_t comp_string_width  (string str);   /* = str.count * 8 */
uint32_t comp_text_width    (const char *cstr); /* = string_of(cstr).count * 8 */
uint32_t comp_screen_width  (void);
uint32_t comp_screen_height (void);
bool comp_screen_init       (void);
/* diagnostics */
int cmd_cmpa_fn(const struct cmd_args *a);
int cmd_comp_fn(const struct cmd_args *a);
#endif
