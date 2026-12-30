/* pixelado-hud: the Pixelado HUD of the cores, drawn by the core itself on the picture it shows (the screen is the core's
 * during a game: common/README.md, "The screen handover"). Chips as Pixelado Stream's HUD draws its own: the frame rate
 * (60 FPS) and, when Party chooses them, the temperatures only it knows (CPU, GPU, BAT, in whole degrees C).
 *
 * The tone is a threshold, never a guess: the frame rate is good from 55 FPS, a warning from 40, bad below (the
 * rate rounded to a whole number). A temperature is muted below its warning point (CPU/GPU 70 C, battery 42 C), a
 * warning from there (GPU/CPU 80 C, battery 48 C is bad). A missing frame rate is drawn as an em dash: "— FPS"; a chip
 * whose temperature is unknown (-1, or never received) is not drawn at all. The system's name is kept in the values
 * but not drawn.
 *
 * Geometry is in pixels of a 480p panel (1 px per design unit) and doubles on the 1024x768 class (pxhud_scale). The
 * text is Pixelify Sans Medium baked in hud_font.h, one cell per pixel: no antialiasing, every position an integer. The
 * glyphs are 13 px tall (the glyph box sampled into 13 cells): the chip is 21 px, the glyphs with 4 px of air above and
 * below and 6 px at each side, on an opaque night.950 plate with a 1 px night.600 frame at its edge and rounded
 * corners. The chip sits in the top-right corner of the box, 6 px in from its edges.
 *
 * The module is the picture's own pixel: a picture drawn smaller than its panel and stretched by the scaler gets the
 * HUD stretched with it. The caller passes the picture at the panel's size (muOS fbdev; retro's kms buffers) or
 * draws on a plane of the panel's size.
 *
 * The caller owns the picture: a 32-bit XRGB picture (pitch in pixels). Nothing here allocates or keeps state. */
#ifndef PIXELADO_HUD_H
#define PIXELADO_HUD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* which chips are shown (pxhud_values.items): Party sends them as hud.items; until that arrives, 1 (FPS alone) */
#define PXHUD_ITEM_FPS 1
#define PXHUD_ITEM_CPU 2
#define PXHUD_ITEM_GPU 4
#define PXHUD_ITEM_BAT 8
#define PXHUD_ITEMS_ALL (PXHUD_ITEM_FPS | PXHUD_ITEM_CPU | PXHUD_ITEM_GPU | PXHUD_ITEM_BAT)

typedef struct {
    const char *system;   /* "NDS", "GBA": the letters the baked font has; NULL or other text: a missing value */
    int fps_x10;          /* the frames a second, x10 (the emulated rate); < 0: a missing value */
    int items;            /* the PXHUD_ITEM_* bits chosen (Party's hud.items; only the low four bits are read) */
    int column;           /* 0: a row (CPU GPU BAT FPS, right-aligned); 1: a column (FPS CPU GPU BAT, from the top) */
    int cpu_c;            /* CPU temperature, whole degrees C; < 0: unknown, its chip is not drawn */
    int gpu_c;            /* GPU temperature, whole degrees C; < 0: unknown, its chip is not drawn */
    int bat_c;            /* battery, whole units as Party sends it (hud.bat); < 0: unknown, its chip is not drawn */
} pxhud_values;

typedef struct {
    int x, y, w, h;
} pxhud_box;

typedef enum {
    PXHUD_NEUTRAL = 0,    /* the system's name and a missing value: ink.muted */
    PXHUD_GOOD,           /* accent.light */
    PXHUD_WARN,           /* status.warn */
    PXHUD_BAD             /* status.bad */
} pxhud_tone;

/* the module size in pixels for a panel of w pixels wide: 1 on the 480p class (640, 720), 2 on the 1024 one */
int pxhud_scale(int panel_w);

/* the rows from the top of a w x h picture that the HUD's band takes for the chosen items (its margin, its chips and
 * the gaps between them), at the picture's scale. A row takes one chip's height; a column, one per chosen item. 0 when
 * no item is chosen or the picture has no rows */
int pxhud_band_rows(int panel_w, int h, int items, int column);

/* the tone of a frame rate (x10): PXHUD_NEUTRAL when it is missing */
pxhud_tone pxhud_fps_tone(int fps_x10);

/* the tone of a CPU/GPU temperature (whole degrees C): muted below 70, a warning from 70, bad from 80;
 * PXHUD_NEUTRAL when unknown (< 0) */
pxhud_tone pxhud_temp_tone(int deg_c);

/* the tone of the battery value: muted below 42, a warning from 42, bad from 48; PXHUD_NEUTRAL when unknown (< 0) */
pxhud_tone pxhud_bat_tone(int value);

/* the chosen chips in the top-right corner of a whole picture: a single screen (muOS RG34XXSP, 720x480) or a panel */
void pxhud_draw_corner(uint32_t *px, int pitch, int w, int h, const pxhud_values *v);

/* the chosen chips in the top-right corner of a box inside the picture (the video area of a dual screen's panel); clipped
 * to the picture. The box is in the picture's pixels. Chips are 4 px apart at 1x (CHIP_GAP scaled) */
void pxhud_draw_band(uint32_t *px, int pitch, int w, int h, pxhud_box box, const pxhud_values *v);

#ifdef __cplusplus
}
#endif

#endif /* PIXELADO_HUD_H */
