#include <stddef.h>
#include <stdint.h>
#include <lib/mem.h>
#include <core/version.h>
#include <core/arch/boot.h>
#include <core/arch/heap.h>
#include <core/arch/isr.h>
#include <core/arch/cpu.h>

#include <core/dev/console.h>
#include <core/dev/timer.h>
#include <core/dev/mouse.h>
#include <core/dev/keyboard.h>

#include <core/kprintf.h>
#include <core/klog.h>
#include <core/loop.h>
#include <core/services/terminal.h>
#include <core/services/logger.h>

/* Assets */
#include <ext/assets/fonts.h>

/* Flanterm Terminal c99 (Mintsuki) https://github.com/mintsuki/flanterm */
#include <flanterm.h>
#include <flanterm_backends/fb.h>

/* Priority orders:
 * Terminal is the primary output device, it owns the framebuffer,
 * Composition renderer is a guest in this context,
 * expected to use terminal muters to step-down the terminal temporary.
 */

/* codebase: 0.4.0 */

static struct flanterm_context *term;
static struct limine_framebuffer *fb;

struct flanterm_context *term_get_term(void) { return term; }
struct limine_framebuffer *term_get_fb(void)  { return fb;  }

/* color theme parameters (ref: config.h) */

static uint32_t theme_bg = SYM_FBCON_BG;
static uint32_t theme_fg = SYM_FBCON_FG;

uint32_t term_theme_bg(void) { return theme_bg; }
uint32_t term_theme_fg(void) { return theme_fg; }

/* mute capability */

static bool term_muted;
static bool pointer_muted;   /* suppress pointer drawing; events unaffected */


/* mouse cursor  */
static const char *const shell_knife[] = {
                "X",
                "XX",
                "XXX",
                "XXXX",
                "XX..X",
                "XX...X",
                "XX....X",
                "XX.....X",
                "XX......X",
                "XX......XX",
                "XX.....XX.",
                "XX....XX..",
                "XXXXXXX...",
                "..........",
                "..........",
                "..........",
};

static int32_t cursor_px;
static int32_t cursor_py;
static bool    cursor_state;   /* pointer is enabled */
static bool    cursor_drawn;   /* an XOR pair is currently open on the fb */

static void pointer_xor(void) {
    if (pointer_muted) return;      /* draw nothing while muted */
    for (size_t r = 0; r < sizeof shell_knife / sizeof shell_knife[0]; r++) {
        uint64_t y = (uint64_t)cursor_py + r;
        if (y >= fb->height) break;
        volatile uint32_t *row =
            (volatile uint32_t *)((uint8_t *)fb->address + y * fb->pitch);
        for (size_t c = 0; shell_knife[r][c]; c++) {
            uint64_t x = (uint64_t)cursor_px + c;
            if (shell_knife[r][c] == 'X' && x < fb->width) row[x] ^= 0x00ffffff;
        }
    }
}

static void pointer_hide(void) {
    if (cursor_drawn) { pointer_xor(); cursor_drawn = false; }
}
static void pointer_show(void) {
    if (cursor_state && !cursor_drawn) { pointer_xor(); cursor_drawn = true; }
}

/*  sink  */

static void term_write(const char *buf, size_t len) {
    if (term_muted) return;
    pointer_hide();
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            flanterm_write(term, buf + start, i - start);
            flanterm_write(term, "\r\n", 2);
            start = i + 1;
        }
    }
    flanterm_write(term, buf + start, len - start);
    pointer_show();
}

 /* front-ends: bus, console subscribed */
static const struct port_output term_sink = { .name = "terminal", .write = term_write };



/*  geometry  */

uint32_t term_cols(void) {
    if (term == NULL) return 0;
    size_t c = 0, r = 0;
    flanterm_get_dimensions(term, &c, &r);
    return (uint32_t)c;
}

uint32_t term_rows(void) {
    if (term == NULL) return 0;
    size_t c = 0, r = 0;
    flanterm_get_dimensions(term, &c, &r);
    return (uint32_t)r;
}


/*  active colour (stream state)  */

void term_fg_set(uint8_t colour, bool bright) {
    if (term == NULL) return;
    flanterm_set_text_fg(term, (size_t)colour, bright);
}
void term_fg_reset(void) {
    if (term == NULL) return;
    flanterm_reset_text_fg(term);
}
void term_bg_set(uint8_t colour, bool bright) {
    if (term == NULL) return;
    flanterm_set_text_bg(term, (size_t)colour, bright);
}
void term_bg_reset(void) {
    if (term == NULL) return;
    flanterm_reset_text_bg(term);
}


/*  flush / batching */

void term_flush(void) {
    if (term == NULL) return;
    pointer_hide();
    flanterm_flush(term);
    pointer_show();
}

void term_full_refresh(void) {
    if (term == NULL) return;
    pointer_hide();
    flanterm_full_refresh(term);
    pointer_show();
}

void term_autoflush(bool on) {
    if (term == NULL) return;
    flanterm_set_autoflush(term, on);
}


/*  muters  */

void term_set_muted(bool state) {
    //log_write("terminal.h: term_set_muted(%s)\n", state ? "true" : "false");
    term_muted = state;
}

void term_set_pointer_muted(bool state) {
    //log_write("terminal.h: term_set_pointer_muted(%s)\n", state ? "true" : "false");
    if (state && cursor_state) {
        /* erase the pointer if it's currently drawn, then stop drawing */
        pointer_xor();
        cursor_drawn = false;
    }
    pointer_muted = state;
    if (!state && cursor_state && !cursor_drawn) {
        /* re-show if it was enabled and is now un-muted */
        pointer_xor();
        cursor_drawn = true;
    }
}


/*  clear  */

void term_clear(void) {
    if (term == NULL) return;
    pointer_hide();
    flanterm_clear(term, true);
    pointer_show();
}


/*  theme  */

void term_theme_set(uint32_t bg, uint32_t fg) {
    theme_bg = bg;
    theme_fg = fg;
    /* Flanterm reads theme_bg/theme_fg by pointer on next draw.
     * A palette change needs every cell re-rendered, so full_refresh. */
    term_full_refresh();
}



/*  cursor */

void term_cursor_move(int32_t x, int32_t y) {
    if (term == NULL || (cursor_state && x == cursor_px && y == cursor_py)) return;
    pointer_hide();                    /* un-XOR old if drawn, clear flag */
    cursor_px = x;
    cursor_py = y;
    cursor_state = true;
    pointer_show();                    /* XOR new if not muted, set flag */
}

void term_cursor_get(uint32_t *x, uint32_t *y) {
    if (term == NULL) return;
    size_t cx = 0, cy = 0;
    flanterm_get_cursor_pos(term, &cx, &cy);
    if (x) *x = (uint32_t)cx;
    if (y) *y = (uint32_t)cy;
}

void term_cursor_set(uint32_t x, uint32_t y) {
    if (term == NULL) return;
    pointer_hide();
    flanterm_set_cursor_pos(term, (size_t)x, (size_t)y);
    pointer_show();
}


/*  pixels */

/* pack 8-bit R, G, B into the framebuffer's native 32-bit pixel format. */
uint32_t term_rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (fb == NULL) { return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b; }
    return ((uint32_t)r << fb->red_mask_shift) |
           ((uint32_t)g << fb->green_mask_shift) |
           ((uint32_t)b << fb->blue_mask_shift);
}

/* draw a single pixel at (x, y) directly to the framebuffer. */
void term_put_pixel(int32_t x, int32_t y, uint32_t color) {
    if (term == NULL || fb == NULL || fb->address == NULL) return;
    if (x < 0 || y < 0) return;

    uint64_t ux = (uint64_t)x;
    uint64_t uy = (uint64_t)y;
    if (ux >= fb->width || uy >= fb->height) return;

    volatile uint32_t *row = (volatile uint32_t *)((uint8_t *)fb->address + uy * fb->pitch);
    row[ux] = color;
}


/* waiter (isr safe) */

static bool term_wait_active = false;   /* gate */

int term_wait(enum kbd_key target) {        /* make thread wait for keystroke */
    if (term_wait_active)  { return 1; }
    term_wait_active = true;
    log_write("terminal.h: term_wait(target=%u) started\n", (unsigned)target);
    for (;;) {
        char c = 0;
        uint64_t flags = cpu_irq_save();
        if (kbd_poll(&c) == KBD_SPECIAL) {
            if (c == (char)target) {
                cpu_irq_restore(flags);
                log_write("terminal.h: term_wait(target=%u) interrupted\n", (unsigned)target);
                term_wait_active = false;
                return 0;
            }
        }
        /* enable IRQs and halt until next interrupt. */
        cpu_sti_hlt();
        cpu_irq_restore(flags);
    }
    log_write("terminal.h: term_wait(target=%u) unexpected exit\n", (unsigned)target);
    term_wait_active = false;
    return 0; /* should never reached */
}


/* setup */
static int term_allocate(void) {
    fb = boot_framebuffer();
    if (fb == NULL) {
        klog_error("terminal.h: term_allocate() framebuffer is not provided\n");
        return 1;
    }
    if (fb->memory_model != LIMINE_FRAMEBUFFER_RGB || fb->bpp != 32) {
        klog_error("terminal.h: term_allocate() framebuffer mismatch (flanterm bpp=%u, limine=%u)\n",
                 (unsigned)fb->bpp, (unsigned)LIMINE_FRAMEBUFFER_RGB);
        return 2;
    }

    term = flanterm_fb_init(
        kmalloc, NULL,
        fb->address, fb->width, fb->height, fb->pitch,
        fb->red_mask_size, fb->red_mask_shift,
        fb->green_mask_size, fb->green_mask_shift,
        fb->blue_mask_size, fb->blue_mask_shift,
        NULL,
        NULL, NULL,
        &theme_bg, &theme_fg,
        NULL, NULL,
        (void *)cp850_8x16_font, DEFAULT_CHAR_W, DEFAULT_CHAR_H,
        1, 0, 0, 0,
        FLANTERM_FB_ROTATE_0,
        true);
    if (term == NULL) {
        klog_error("terminal.h: term_allocate() terminal is not provided\n");
        return 3;
    }
    if (console_register(&term_sink) != CONSOLE_OK) {
        klog_error("terminal.h: console_register() failed, term_sink is not subscribed!\n");
        return 1;
    }
    klog("• TERMINAL [OK] width=%u, height=%u, bg=%u, fg=%u\n",
        (unsigned)fb->width, (unsigned)fb->height, (unsigned)theme_bg, (unsigned)theme_fg);
    log_write("terminal.h: term_allocate(width=%u,height=%u,bg=%u,fg=%u)\n",
             (unsigned)fb->width, (unsigned)fb->height, (unsigned)theme_bg, (unsigned)theme_fg);
    return 0;
}

/* entry */
bool term_init(void) {
    if (term_allocate() == 0) {
        term_set_pointer_muted(false);
        term_set_muted(false);
        return true;
    }
    return false;
}
