#ifndef CORE_SERVICES_TERMINAL_H
#define CORE_SERVICES_TERMINAL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <core/services/comp.h>
#include <core/dev/keyboard.h>
#include <flanterm.h>

/* codebase: 0.4.0 */


#define TERM_TITLEBAR_H 24u
#define TERM_SCROLLBAR_W 12u
#define TERM_PAD 4u

struct limine_framebuffer;
/* Live objects owned by fbcon.c after successful init.
 * NULL before init; never freed (fbcon is a boot-time extension). */
struct flanterm_context *term_get_term(void);
struct limine_framebuffer *term_get_fb(void);

/* main */
bool term_init(void);

/*  geometry  */
/* Grid dimensions in cells. 0 before successful init. */
uint32_t term_cols(void);
uint32_t term_rows(void);
/* ANSI cursor  */
/* Zero-based cell coordinates. get leaves values untouched if x or y is NULL. get/set are no-ops before init. */
void term_cursor_get(uint32_t *x, uint32_t *y);
void term_cursor_set(uint32_t x, uint32_t y);
void term_cursor_move(int32_t x, int32_t y);
uint32_t term_update_mouse(void *ctx, uint32_t budget);
/*  MOUSE getters , poller */
uint32_t term_mouse_poller(void *ctx, uint32_t budget);
void term_mouse_get(int32_t *x, int32_t *y, uint8_t *buttons);
/* Raw framebuffer point helpers (valid after term_init() succeeds). */
uint32_t term_rgb(uint8_t r, uint8_t g, uint8_t b);
void term_put_pixel(int32_t x, int32_t y, uint32_t color);
/*  active colour (stream state)  */
/* Sets the active foreground/background for subsequent stream writes.
 * Does NOT repaint existing cells. colour is 0..7, bright selects the high-intensity variant. reset returns to the theme colours. */
void term_fg_set(uint8_t colour, bool bright);
void term_fg_reset(void);
void term_bg_set(uint8_t colour, bool bright);
void term_bg_reset(void);
/*  flush / batching  */
/* Push pending cell updates. No-op-observable on a single-buffer fb. */
void term_flush(void);
/* Force a full redraw of every cell (palette/theme changes use this). */
void term_full_refresh(void);
/* Toggle automatic flush after each write. */
void term_autoflush(bool on);
/*  clear  */
/* Full clear, cursor home. No-op before init. */
void term_clear(void);
/* mute */
void term_set_muted(bool state);
void term_set_pointer_muted(bool state);
bool term_is_muted(void);
/*  theme  */
uint32_t term_theme_bg(void);
uint32_t term_theme_fg(void);
/* Writes the live palette and forces a full redraw. */
void term_theme_set(uint32_t bg, uint32_t fg);

const comp_surface_t *term_surface_get(void);
bool term_surface_take_dirty(comp_dirty_tracker_t *out, bool *full);

/* helpers */
int term_wait(enum kbd_key target); /* holds threads until keypress, isr safe */

#endif
