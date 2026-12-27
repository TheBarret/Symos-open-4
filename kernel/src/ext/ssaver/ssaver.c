#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/version.h>
#include <core/kprintf.h>
#include <core/cmd.h>
#include <core/ext.h>
#include <core/loop.h>
#include <core/arch/isr.h>
#include <core/arch/heap.h>
#include <core/services/comp.h>
#include <core/services/display.h>

/* Small screen saver
 *   orbit  = loop tasks, a pulse flies in when a task reports units of work
 *   sparks = IRQ 1..15 (IRQ0 is the clock, it drives the beat)
 *   floor  = heap blocks, width by size, hatched when used
 * Drawn at 320x200, scaled up, only changed pixels reach the screen. */

#define HB_W 320
#define HB_H 200
#define CX   160
#define CY   80

#define BG    COMP_RGB(10, 14, 26)
#define GREEN COMP_RGB(25, 240, 28)
#define AMBER COMP_RGB(240, 190, 70)
#define DIM   COMP_RGB(110, 124, 150)
#define DARK  COMP_RGB(28, 34, 56)

#define MAX_PULSES 40
#define MAX_SPARKS 60
#define MAX_BLOCKS 64

static comp_surface_t cur, shown;
static int hb_id = -1;
static bool full_paint;
static uint32_t frames, load;

static struct { uint8_t task, t; bool live; } pulses[MAX_PULSES];
static struct { int32_t x, y, vx, vy; uint8_t life; } sparks[MAX_SPARKS];
static struct { uint32_t size; bool used; } blocks[MAX_BLOCKS];
static uint32_t block_count;
static uint64_t seen_units[LOOP_MAX_TASKS];
static uint64_t seen_irq[16];
static uint8_t  flash[LOOP_MAX_TASKS];

static struct task hb_task;

/* integer sine (Bhaskara), angle 0..255, result -256..256 */
static int32_t isin(uint32_t a) {
    int32_t h = (int32_t)(a & 127);
    int32_t p = h * (128 - h);
    int32_t v = (16 * p * 256) / (5 * 16384 - 4 * p);
    return (a & 128) ? -v : v;
}

static void orbit(uint32_t i, uint32_t n, int32_t *x, int32_t *y) {
    uint32_t a = i * 256 / (n ? n : 1) + frames / 2;
    *x = CX + isin(a + 64) * 104 / 256;
    *y = CY + isin(a) * 62 / 256;
}

static void add_load(uint32_t v) { load = (load + v > 255) ? 255 : load + v; }


/* sampling */

static void add_pulse(uint32_t task) {
    for (int i = 0; i < MAX_PULSES; i++) {
        if (pulses[i].live) continue;
        pulses[i].task = (uint8_t)task;
        pulses[i].t = 0;
        pulses[i].live = true;
        return;
    }
}

static void add_spark(int irq) {
    for (int i = 0; i < MAX_SPARKS; i++) {
        if (sparks[i].life) continue;
        int32_t x = (irq & 1) ? 0 : HB_W - 1;
        int32_t y = 8 + (int32_t)((frames * 37 + (uint32_t)irq * 53) % 140);
        sparks[i].x = x;
        sparks[i].y = y;
        sparks[i].vx = (CX - x) / 24;
        sparks[i].vy = (CY - y) / 24;
        sparks[i].life = 22;
        return;
    }
}

/* draw = false just takes a baseline, so entering does not burst */
static void sample(bool draw) {
    uint32_t n = loop_get_stats().tasks;
    for (uint32_t i = 0; i < n && i < LOOP_MAX_TASKS; i++) {
        const struct task *t = loop_get_task(i);
        if (!t || t == &hb_task) continue;
        if (draw && t->units != seen_units[i]) {
            add_pulse(i);
            flash[i] = 6;
            add_load(10);
        }
        seen_units[i] = t->units;
    }
    for (int irq = 1; irq < 16; irq++) {
        struct irq_info info = irq_get_info(irq);
        if (draw && info.count != seen_irq[irq]) {
            add_spark(irq);
            add_load(8);
        }
        seen_irq[irq] = info.count;
    }
}

static int visit_block(const struct heap_block_view *v, void *ctx) {
    (void)ctx;
    if (!v) return 1;                   /* corrupt chunk */
    if (v->sentinel) return 0;
    if (block_count >= MAX_BLOCKS) return 2;
    blocks[block_count].size = (uint32_t)v->block_size;
    blocks[block_count].used = !v->free;
    block_count++;
    return 0;
}


/* drawing */

static void draw_shapes(void) {
    uint32_t period = 30 - load / 16;           /* busier means faster */
    uint32_t t = frames % period;
    int32_t beat = t < 3 ? (int32_t)t * 4 : t < 9 ? (int32_t)(9 - t) * 2 : 0;
    int32_t r = 20 + (int32_t)(load / 32) + beat / 2;
    int32_t fill = 1 + (int32_t)(load / 64);

    for (int32_t y = -r; y <= r; y++) {
        for (int32_t x = -r; x <= r; x++) {
            int32_t d = x * x + y * y;
            if (d > r * r) continue;
            bool edge = d > (r - 2) * (r - 2);
            if (edge || ((x + y + 256) & 7) < fill || ((x - y + 256) & 7) == 0)
                comp_put_pixel(&cur, CX + x, CY + y, edge ? AMBER : GREEN);
        }
    }
}

static void draw_frame(void) {
    comp_clear(&cur, BG);
    for (uint32_t a = 0; a < 256; a += 4)
        comp_put_pixel(&cur, CX + isin(a + 64) * 104 / 256, CY + isin(a) * 62 / 256, DARK);

    draw_shapes();

    uint32_t n = loop_get_stats().tasks;
    for (int i = 0; i < MAX_PULSES; i++) {
        if (!pulses[i].live) continue;
        int32_t x, y;
        orbit(pulses[i].task, n, &x, &y);
        int32_t s = pulses[i].t;
        comp_fill_rect(&cur, x + (CX - x) * s / 16 - 1, y + (CY - y) * s / 16 - 1, 3, 3, GREEN);
        if (++pulses[i].t >= 16) pulses[i].live = false;
    }

    for (uint32_t i = 0; i < n && i < LOOP_MAX_TASKS; i++) {
        const struct task *task = loop_get_task(i);
        if (!task || task == &hb_task) continue;
        int32_t x, y;
        orbit(i, n, &x, &y);
        bool on = flash[i] > 0;
        if (on) flash[i]--;
        comp_fill_rect(&cur, x - 6, y - 6, 12, 12, on ? AMBER : DARK);
        comp_draw_char(&cur, x - 4, y - 4, task->name[0], on ? BG : GREEN, COMP_COLOR_TP);
    }

    for (int i = 0; i < MAX_SPARKS; i++) {
        if (!sparks[i].life) continue;
        sparks[i].x += sparks[i].vx;
        sparks[i].y += sparks[i].vy;
        sparks[i].life--;
        comp_fill_rect(&cur, sparks[i].x, sparks[i].y, 2, 2, sparks[i].life > 10 ? AMBER : DIM);
    }

    block_count = 0;
    heap_walk(visit_block, NULL);
    uint64_t total = 0, acc = 0;
    for (uint32_t i = 0; i < block_count; i++) total += blocks[i].size;
    for (uint32_t i = 0; total && i < block_count; i++) {
        int32_t x = 8 + (int32_t)(acc * 304 / total);
        acc += blocks[i].size;
        int32_t w = 8 + (int32_t)(acc * 304 / total) - x - 1;
        if (w < 1) w = 1;
        comp_draw_rect(&cur, x, 166, (uint32_t)w, 24, 1, GREEN);
        if (!blocks[i].used) continue;
        for (int32_t py = 168; py < 188; py++)
            for (int32_t px = x + 2; px < x + w - 2; px++)
                if ((px + py) % 3 == 0) comp_put_pixel(&cur, px, py, GREEN);
    }
}

/* integer upscale, centred; assumes 0x00RRGGBB like the splash */
static void present(void) {
    const struct limine_framebuffer *fb = display_acquire(hb_id);
    if (!fb) return;
    uint32_t sx = (uint32_t)fb->width / HB_W, sy = (uint32_t)fb->height / HB_H;
    uint32_t k = sx < sy ? sx : sy;
    if (k) {
        uint8_t *base = (uint8_t *)fb->address;
        if (full_paint)
            for (uint64_t y = 0; y < fb->height; y++) {
                uint32_t *row = (uint32_t *)(base + y * fb->pitch);
                for (uint64_t x = 0; x < fb->width; x++) row[x] = BG;
            }
        uint32_t ox = ((uint32_t)fb->width - HB_W * k) / 2;
        uint32_t oy = ((uint32_t)fb->height - HB_H * k) / 2;
        for (uint32_t y = 0; y < HB_H; y++) {
            for (uint32_t x = 0; x < HB_W; x++) {
                uint32_t c = cur.pixels[y * cur.stride + x];
                uint32_t *old = &shown.pixels[y * shown.stride + x];
                if (!full_paint && *old == c) continue;
                *old = c;
                for (uint32_t j = 0; j < k; j++) {
                    uint32_t *row = (uint32_t *)(base + (size_t)(oy + y * k + j) * fb->pitch);
                    for (uint32_t i = 0; i < k; i++) row[ox + x * k + i] = c;
                }
            }
        }
        full_paint = false;
    }
    display_release();
}


/* loop task, channel, command */

static uint32_t hb_run(void *ctx, uint32_t budget) {
    (void)ctx; (void)budget;
    if (display_active() != hb_id || !cur.pixels) return 0;
    frames++;
    if (load) load -= 1 + load / 32;
    sample(true);
    draw_frame();
    present();
    return 1;
}

static struct task hb_task = { .name = "Extensions", .run = hb_run, .budget = 8, .period = 60 };

static void hb_free(void) {
    comp_surface_destroy_ex(&cur);
    comp_surface_destroy_ex(&shown);
}

static void hb_enter(void) { full_paint = true; sample(false); }

static const struct display_channel channel = { .name = "screensaver", .pointer = false, .enter = hb_enter, .leave = hb_free, };

static int cmd_screensaver_fn(const struct cmd_args *a) {
    (void)a;
    if (hb_id < 0) return CMD_ERR;
    hb_free();
    if (comp_surface_create_ex(&cur, HB_W, HB_H) != 0 ||
        comp_surface_create_ex(&shown, HB_W, HB_H) != 0) {
        hb_free();
        kprintf("hb.c: out of memory\n");
        return CMD_ERR;
    }
    return display_switch(hb_id) ? CMD_OK : CMD_ERR;
}

static int hb_ext_init(void) {
    hb_id = display_register(&channel);
    if (hb_id < 0 || !loop_add(&hb_task)) return -1;
    return 0;
}

SYM_EXTENSION(screensaver, hb_ext_init, EXT_PRIO_CONSOLE);
SYM_COMMAND(sleep, "", "Start screensaver", cmd_screensaver_fn);
