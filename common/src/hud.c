/* pixelado-hud: the chip, its plate and the baked text (see include/pixelado/hud.h). C99, no allocation. */
#include "pixelado/hud.h"

#include "hud_font.h"

#include <string.h>

/* the design (480p units = pixels) and the brand colours, XRGB8888. The glyphs are PXHUD_FONT_ROWS modules tall (13: the
 * 19-module design resampled, hud_font.h), one module per pixel on a 480p panel. The chip is the glyphs with 4 px of air
 * above and below and 6 px at each side, on an opaque plate with a 1 px frame at its edge: 21 px high. */
#define CHIP_PADX 6    /* the run's inset on each side */
#define CHIP_PADY 4    /* the air above and below the glyphs */
#define CHIP_BORDER 1  /* the plate's frame, at its outer edge */
#define CHIP_MARGIN 6  /* from the picture's (or the video area's) top-right corner */
#define CHIP_RADIUS 4  /* the plate's corner */
#define CHIP_BOX_H (PXHUD_FONT_ROWS + 2 * CHIP_PADY)  /* the chip's height at 1x: 21 px */
#define CHIP_GAP 4     /* between two chips, at 1x */
#define MAX_RUN 16     /* codepoints in one run ("100 FPS" and the dashes fit) */

#define C_BACKDROP 0x070B17u  /* night.950 */
#define C_BORDER 0x2B3C7Au    /* night.600 */
#define C_MUTED 0x9AA8D6u     /* ink.muted */
#define C_GOOD 0x9CBEFFu      /* accent.light */
#define C_WARN 0xFFC24Au      /* status.warn */
#define C_BAD 0xFF4F6Eu       /* status.bad */

#define CP_DASH 0x2014u       /* the em dash of a missing value */
#define CP_DEGREE 0x00B0u     /* the degree sign of a temperature */

/* a run of codepoints, as the glyph table has them */
typedef struct {
    uint32_t cp[MAX_RUN];
    int n;
} run_t;

int pxhud_scale(int panel_w) { return panel_w >= 960 ? 2 : 1; }

int pxhud_band_rows(int panel_w, int h, int items, int column) {
    if (h <= 0) return 0;
    int n = 0;
    items &= PXHUD_ITEMS_ALL;
    if (!items) return 0;
    if (column) {
        for (int b = 0; b < 4; b++) n += (items >> b) & 1;
    } else
        n = 1;
    const int r = (CHIP_MARGIN + n * CHIP_BOX_H + (n - 1) * CHIP_GAP) * pxhud_scale(panel_w);
    return r > h ? h : r;
}

pxhud_tone pxhud_fps_tone(int fps_x10) {
    if (fps_x10 < 0) return PXHUD_NEUTRAL;
    const int v = (fps_x10 + 5) / 10;
    if (v >= 55) return PXHUD_GOOD;
    if (v >= 40) return PXHUD_WARN;
    return PXHUD_BAD;
}

pxhud_tone pxhud_temp_tone(int deg_c) {
    if (deg_c < 0) return PXHUD_NEUTRAL;
    if (deg_c >= 80) return PXHUD_BAD;
    if (deg_c >= 70) return PXHUD_WARN;
    return PXHUD_NEUTRAL;
}

pxhud_tone pxhud_bat_tone(int value) {
    if (value < 0) return PXHUD_NEUTRAL;
    if (value >= 48) return PXHUD_BAD;
    if (value >= 42) return PXHUD_WARN;
    return PXHUD_NEUTRAL;
}

static uint32_t tone_ink(pxhud_tone t) {
    switch (t) {
        case PXHUD_GOOD: return C_GOOD;
        case PXHUD_WARN: return C_WARN;
        case PXHUD_BAD: return C_BAD;
        case PXHUD_NEUTRAL: break;
    }
    return C_MUTED;
}

static void run_push(run_t *r, uint32_t cp) {
    if (r->n < MAX_RUN) r->cp[r->n++] = cp;
}

static void run_int(run_t *r, int v) {   /* a non-negative integer, decimal */
    char d[12];
    int j = 0;
    do { d[j++] = (char)('0' + v % 10); v /= 10; } while (v && j < 10);
    while (j) run_push(r, (uint32_t)(unsigned char)d[--j]);
}

/* the rate's run: "60 FPS", or "— FPS" when missing */
static void run_fps(run_t *r, int fps_x10) {
    if (fps_x10 < 0) run_push(r, CP_DASH);
    else run_int(r, (fps_x10 + 5) / 10);
    run_push(r, ' ');
    for (const char *s = "FPS"; *s; s++) run_push(r, (unsigned char)*s);
}

/* a temperature's run: "CPU 62°" (label, value, degree sign); only called for a known value */
static void run_temp(run_t *r, const char *label, int value) {
    for (const char *s = label; *s; s++) run_push(r, (unsigned char)*s);
    run_push(r, ' ');
    run_int(r, value);
    run_push(r, CP_DEGREE);
}

static const pxhud_glyph *glyph_of(uint32_t cp) {
    for (size_t g = 0; g < sizeof PXHUD_GLYPHS / sizeof PXHUD_GLYPHS[0]; g++)
        if (PXHUD_GLYPHS[g].cp == cp) return &PXHUD_GLYPHS[g];
    return NULL;
}

/* the run's width in pixels: its advances, k px each */
static int run_width(const run_t *r, int k) {
    int w = 0;
    for (int i = 0; i < r->n; i++) {
        const pxhud_glyph *g = glyph_of(r->cp[i]);
        w += (g ? g->cols : 0) * k;
    }
    return w;
}

static int chip_width(const run_t *r, int k) { return run_width(r, k) + 2 * CHIP_PADX * k; }

/* a pixel inside a w x h rectangle with corners of radius r (relative coordinates): whole pixels, the pixel's centre
 * against the corner's centre, doubled to stay in integers */
static int in_rounded(int x, int y, int w, int h, int r) {
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    if (r <= 0) return 1;
    const int cx = x < r ? r : x >= w - r ? w - r : -1;
    const int cy = y < r ? r : y >= h - r ? h - r : -1;
    if (cx < 0 || cy < 0) return 1;
    const long dx = 2L * x + 1 - 2L * cx, dy = 2L * y + 1 - 2L * cy;
    return dx * dx + dy * dy <= 4L * r * r;
}

/* clipped fill of a rectangle */
static void fill(uint32_t *px, int pitch, int w, int h, int x0, int y0, int x1, int y1, uint32_t col) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (int y = y0; y < y1; y++) {
        uint32_t *d = px + (size_t)y * pitch;
        for (int x = x0; x < x1; x++) d[x] = col;
    }
}

/* one chip: the plate (opaque, a frame of CHIP_BORDER*k at its edge), then the run in its tone, its glyphs centred
 * between the air above and below */
static void draw_chip(uint32_t *px, int pitch, int w, int h, int x, int y, int cw, int k, const run_t *r, uint32_t ink) {
    const int ch = CHIP_BOX_H * k, rad = CHIP_RADIUS * k, bd = CHIP_BORDER * k;
    for (int j = 0; j < ch; j++) {
        const int py = y + j;
        if (py < 0 || py >= h) continue;
        for (int i = 0; i < cw; i++) {
            const int px_x = x + i;
            if (px_x < 0 || px_x >= w) continue;
            if (in_rounded(i - bd, j - bd, cw - 2 * bd, ch - 2 * bd, rad - bd)) px[(size_t)py * pitch + px_x] = C_BACKDROP;
            else if (in_rounded(i, j, cw, ch, rad)) px[(size_t)py * pitch + px_x] = C_BORDER;
        }
    }
    /* the run: its glyphs' modules, k x k pixels each, the glyphs' top at the air above them */
    const int tx0 = x + CHIP_PADX * k, ty0 = y + CHIP_PADY * k;
    int tx = tx0;
    for (int i = 0; i < r->n; i++) {
        const pxhud_glyph *g = glyph_of(r->cp[i]);
        if (!g) continue;
        for (int row = 0; row < PXHUD_FONT_ROWS; row++) {
            const uint32_t bits = g->rows[row];
            if (!bits) continue;
            for (int c = 0; c < g->cols; c++)
                if (bits & (1u << c))
                    fill(px, pitch, w, h, tx + c * k, ty0 + row * k, tx + (c + 1) * k, ty0 + (row + 1) * k, ink);
        }
        tx += g->cols * k;
    }
}

/* one chip ready to draw: its run and its ink */
typedef struct {
    run_t run;
    uint32_t ink;
} chip_t;

/* the chips the values ask for and can show, in drawing order: a column's (FPS, CPU, GPU, BAT) or a row's, left to
 * right (CPU, GPU, BAT, FPS). The frame rate always (a dash when missing, as before), a temperature only when its
 * value is known */
static int build_chips(const pxhud_values *v, chip_t chips[4]) {
    static const int kinds[2][4] = {
        { PXHUD_ITEM_CPU, PXHUD_ITEM_GPU, PXHUD_ITEM_BAT, PXHUD_ITEM_FPS },   /* a row, left to right */
        { PXHUD_ITEM_FPS, PXHUD_ITEM_CPU, PXHUD_ITEM_GPU, PXHUD_ITEM_BAT },   /* a column, top to bottom */
    };
    const int items = v->items & PXHUD_ITEMS_ALL;
    const int *order = kinds[v->column ? 1 : 0];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        const char *label = NULL;
        int value = -1;
        pxhud_tone tone = PXHUD_NEUTRAL;
        if (!(items & order[i])) continue;
        switch (order[i]) {
            case PXHUD_ITEM_FPS:
                chips[n].run.n = 0;
                run_fps(&chips[n].run, v->fps_x10);
                chips[n].ink = tone_ink(pxhud_fps_tone(v->fps_x10));
                n++;
                break;
            case PXHUD_ITEM_CPU: label = "CPU"; value = v->cpu_c; tone = pxhud_temp_tone(value); break;
            case PXHUD_ITEM_GPU: label = "GPU"; value = v->gpu_c; tone = pxhud_temp_tone(value); break;
            default: label = "BAT"; value = v->bat_c; tone = pxhud_bat_tone(value); break;
        }
        if (label) {
            if (value < 0) continue;   /* an unknown temperature's chip is not drawn */
            chips[n].run.n = 0;
            run_temp(&chips[n].run, label, value);
            chips[n].ink = tone_ink(tone);
            n++;
        }
    }
    return n;
}

/* the chosen chips, right-aligned in the box's top-right corner, CHIP_MARGIN in from its edges. A row (column == 0):
 * CPU GPU BAT FPS left to right, placed from the right (FPS first, where it always was), so a chip that would cross
 * the left margin is dropped and the ones left of it with it (the CPU is reached last). A column: FPS CPU GPU BAT
 * from the top, each right-aligned; without the FPS the next chip takes the top, and a chip too wide for the box is
 * skipped (the ones below it still show). The system's name (v->system) is not drawn. */
void pxhud_draw_band(uint32_t *px, int pitch, int w, int h, pxhud_box box, const pxhud_values *v) {
    if (!px || !v || w <= 0 || h <= 0 || box.w <= 0 || box.h <= 0) return;
    const int k = pxhud_scale(box.w);
    const int mg = CHIP_MARGIN * k, gap = CHIP_GAP * k;
    chip_t chips[4];
    const int n = build_chips(v, chips);
    if (!n) return;
    if (v->column) {
        const int ch = CHIP_BOX_H * k;
        int y = box.y + mg;
        for (int i = 0; i < n; i++) {
            const int cw = chip_width(&chips[i].run, k);
            if (y >= box.y + box.h) break;
            if (box.x + box.w - mg - cw >= box.x + mg) draw_chip(px, pitch, w, h, box.x + box.w - mg - cw, y, cw, k, &chips[i].run, chips[i].ink);
            else continue;   /* too wide for this box: skipped, the next chip takes its place below the top */
            y += ch + gap;
        }
    } else {
        const int y = box.y + mg;
        int right = box.x + box.w - mg;   /* the next chip's right edge */
        for (int i = n - 1; i >= 0; i--) {   /* from the right: FPS, BAT, GPU, CPU */
            const int cw = chip_width(&chips[i].run, k);
            const int x = right - cw;
            if (x < box.x + mg) break;   /* does not fit at the left: this chip and the ones left of it are dropped */
            draw_chip(px, pitch, w, h, x, y, cw, k, &chips[i].run, chips[i].ink);
            right = x - gap;
        }
    }
}

void pxhud_draw_corner(uint32_t *px, int pitch, int w, int h, const pxhud_values *v) {
    const pxhud_box whole = { 0, 0, w, h };
    pxhud_draw_band(px, pitch, w, h, whole, v);
}
