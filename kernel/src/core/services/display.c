#include <stddef.h>
#include <stdint.h>
#include <core/arch/boot.h>
#include <core/klog.h>
#include <core/services/display.h>
#include <core/services/logger.h>
#include <core/services/terminal.h>

/* Framebuffer Muxer */

/* codebase: 0.4.0 */

static const struct limine_framebuffer *fb;
static const struct display_channel *channels[DISPLAY_MAX_CHANNELS];
static int channel_count;
static int active = DISPLAY_CONSOLE;

/*  pointer overlay */

static const char *const pointer_shape[] = {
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
};

static int32_t ptr_x, ptr_y;
static bool ptr_known;          /* the mouse has moved at least once */
static bool ptr_drawn;          /* an XOR image is on screen */
static unsigned draw_depth;     /* >0 while someone is drawing */

static void pointer_xor(void) {
    for (size_t r = 0; r < sizeof pointer_shape / sizeof pointer_shape[0]; r++) {
        uint64_t y = (uint64_t)ptr_y + r;
        if (y >= fb->height) break;
        volatile uint32_t *row =
            (volatile uint32_t *)((uint8_t *)fb->address + y * fb->pitch);
        for (size_t c = 0; pointer_shape[r][c]; c++) {
            uint64_t x = (uint64_t)ptr_x + c;
            if (pointer_shape[r][c] == 'X' && x < fb->width) row[x] ^= 0x00ffffff;
        }
    }
}

static void pointer_hide(void) {
    if (ptr_drawn) { pointer_xor(); ptr_drawn = false; }
}

/* the only place that decides whether the pointer is visible */
static void pointer_show(void) {
    if (ptr_drawn || draw_depth || !ptr_known || !channel_count) return;
    if (!channels[active]->pointer) return;
    pointer_xor();
    ptr_drawn = true;
}

void display_pointer_move(int32_t x, int32_t y) {
    if (!fb) return;
    pointer_hide();
    ptr_x = x;
    ptr_y = y;
    ptr_known = true;
    pointer_show();
}

/* interface */

bool display_init(void) {
    fb = boot_framebuffer();
    if (!fb || fb->memory_model != LIMINE_FRAMEBUFFER_RGB || fb->bpp != 32) {
        fb = NULL;
        klog_error("display.h: no usable 32bpp RGB framebuffer\n");
        return false;
    }
    klog("• DISPLAY  [OK] width=%u, height=%u, pitch=%u\n",
        (unsigned)fb->width, (unsigned)fb->height, (unsigned)fb->pitch);
    log_write("display.h: display_init(width=%u,height=%u,pitch=%u)\n",
              (unsigned)fb->width, (unsigned)fb->height, (unsigned)fb->pitch);
    return true;
}

int display_register(const struct display_channel *ch) {
    if (!fb || !ch || channel_count >= DISPLAY_MAX_CHANNELS) return -1;
    channels[channel_count] = ch;
    log_write("display.h: display_register(name=%s,id=%i) success\n", ch->name, channel_count);
    return channel_count++;
}

/* toggle between console and composite */
bool display_switch(int id) {
    if (id < 0 || id >= channel_count) return false;
    if (id == active) return true;
    pointer_hide();
    if (channels[active]->leave) channels[active]->leave();
    active = id;
    if (channels[active]->enter) channels[active]->enter();
    pointer_show();
    log_write("display.h: display_switch(%s)\n", channels[active]->name);
    return true;
}

int display_active(void) { return active; }

void display_key(enum kbd_event type, char c) {
    if (!channel_count) { return; }
    /* return on escape */
    if (c == (char)KBD_KEY_ESC) {
        if (display_active() != DISPLAY_CONSOLE) {
            display_switch(DISPLAY_CONSOLE);
            term_full_refresh();
        }
    }
    /* update */
    if (channels[active]->key) channels[active]->key(type, c);
}

/* the gate */

const struct limine_framebuffer *display_fb(void) { return fb; }

const struct limine_framebuffer *display_acquire(int id) {
    if (!fb || id != active || id >= channel_count) return NULL;
    pointer_hide();
    draw_depth++;
    return fb;
}

void display_release(void) {
    if (draw_depth) draw_depth--;
    pointer_show();
}

/* Seize, no leave() here after a panic, other channels' state can't be trusted. */
void display_seize(void) {
    if (!channel_count) return;
    pointer_hide();
    ptr_known = false;
    draw_depth = 0;
    active = DISPLAY_CONSOLE;
    if (channels[active]->enter) channels[active]->enter();
}
