#ifndef CORE_SERVICES_DISPLAY_H
#define CORE_SERVICES_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include <limine.h>
#include <core/dev/keyboard.h>


/* Framebuffer Muxer */

/* codebase: 0.4.0 */

/* Framebuffer muxer: one active channel owns the screen and the keyboard.
 * Thread context only (except display_seize from panic); no locking. */

#define DISPLAY_MAX_CHANNELS 8
#define DISPLAY_CONSOLE      0                 /* first registered channel */
#define DISPLAY_HOTKEY       KBD_KEY_F1        /* always returns to console */

struct display_channel {
    const char *name;
    bool pointer;                              /* show the mouse pointer? */
    void (*enter)(void);                       /* you own the screen: repaint */
    void (*leave)(void);                       /* stop drawing */
    void (*key)(enum kbd_event type, char c);
};

bool display_init(void);                       /* before term_init() */
int  display_register(const struct display_channel *ch);  /* id, or -1 */
bool display_switch(int id);
int  display_active(void);
void display_key(enum kbd_event type, char c);

/* Geometry and pixel format only. To draw, use acquire/release. */
const struct limine_framebuffer *display_fb(void);

/* The gate: NULL unless `id` is active. Pair each non-NULL result with one display_release(). */
const struct limine_framebuffer *display_acquire(int id);
void display_release(void);

void display_pointer_move(int32_t x, int32_t y);
void display_seize(void);                      /* panic: force console */

#endif
