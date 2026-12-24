#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/klog.h>
#include <core/cmd.h>
#include <core/ext.h>

#include <core/services/comp.h>
#include <core/services/display.h>

#include <ext/assets/fonts.h>
#include <ext/splash/splash.h>


/* Boot splash: its own display channel. Uses comp.h only for drawing.
 * The picture exists only while the splash is on screen.
 * Assumes a 0x00RRGGBB framebuffer (comp reports native=true). */

#define BG_TOP  COMP_RGB(10, 14, 26)
#define BG_BOT  COMP_RGB(28, 22, 44)
#define FG      COMP_RGB(25, 240, 28)
#define DIM     COMP_RGB(110, 124, 150)
#define ACCENT  COMP_RGB(240, 190, 70)

static comp_surface_t frame;
static int splash_id = DISPLAY_BOOT;              /* has its own id */
static bool splash_is_enabled = false;

/* 8x8 font, each pixel drawn as a k x k block, centred horizontally */
static void centred(int32_t y, const char *s, uint32_t k, comp_color_t color) {
    int32_t x = ((int32_t)frame.width - (int32_t)(comp_text_width(s) * k)) / 2;
    for (; *s; s++, x += (int32_t)(8 * k)) {
        const uint8_t *g = (const uint8_t *)&cp850_8x8_font[(uint8_t)*s * 8];
        for (uint32_t row = 0; row < 8; row++)
            for (uint32_t col = 0; col < 8; col++)
                if (g[row] & (0x80u >> col))
                    comp_fill_rect(&frame, x + (int32_t)(col * k), y + (int32_t)(row * k), k, k, color);
    }
}

static void draw_splash(void) {
    comp_gradient_t bg = { BG_TOP, BG_BOT, COMP_GRAD_VERTICAL };
    comp_fill_gradient_rect(&frame, 0, 0, frame.width, frame.height, &bg);

    int32_t y = (int32_t)frame.height / 2 - 120;

    centred(y, SYM_BOOTNAME, 12, FG);
    comp_fill_rect(&frame, (int32_t)frame.width / 2 - 200, y + 104, 400, 3, ACCENT);

    centred(y + 132, "A tiny monolithic kernel", 2, ACCENT);
    centred(y + 168, SYM_BOOTNAME "-" SYM_VERSION "-" SYM_ARCH "-" SYM_VERSION_INFO, 1, DIM);
    centred(y + 216, "Designed by Zephyroku", 2, FG);

    centred((int32_t)frame.height - 48, "* * Press esc to continue * *", 1, DIM);
}

static void splash_enter(void) {
    const struct limine_framebuffer *fb = display_acquire(splash_id);
    if (!fb) return;
    comp_present((uint8_t *)fb->address, (uint32_t)fb->pitch, &frame, NULL);
    display_release();
}

static void splash_leave(void) {
    comp_surface_destroy_ex(&frame);        /* nothing left behind */
}

static void splash_key(enum kbd_event type, char c) {
    if (type == KBD_SPECIAL && c == (char)KBD_KEY_ESC)
        display_switch(DISPLAY_CONSOLE); /* return to default */
}

/* composite contract */
static const struct display_channel channel = {
    .name    = "boot",
    .pointer = false,
    .enter   = splash_enter,
    .leave   = splash_leave,
    .key     = splash_key,
};

bool splash_init(void) {
    if (splash_is_enabled) return true;
    splash_id = display_register(&channel);
    splash_is_enabled = (splash_id >= 0);
    return splash_is_enabled;
}

bool splash_enabled(void) { return splash_is_enabled; }

bool splash_show(void) {
    const struct limine_framebuffer *fb = display_fb();
    if (splash_id < 0 || !fb) return false;
    if (display_active() == splash_id) return true;

    if (comp_surface_create_ex(&frame, (uint32_t)fb->width, (uint32_t)fb->height) != 0) {
        klog_error("splash.h: frame allocation failed\n");
        return false;
    }
    draw_splash();
    return display_switch(splash_id);
}

/* extension greeter */
static int splash_ext_init(void) {
    splash_init();
    splash_show();
    return 0;
}

SYM_EXTENSION(splash, splash_ext_init, EXT_PRIO_SERVICE);

int cmd_splash_fn(const struct cmd_args *a) {
    (void)a;
    splash_show();
    return CMD_OK;
}

SYM_COMMAND(about, "", "Display about screen", cmd_splash_fn);
