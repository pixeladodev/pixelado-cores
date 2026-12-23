/* pixelado-hud: the Pixelado HUD of the cores, drawn by the core itself on the picture it shows (the screen is the core's
 * during a game: common/README.md, "The screen handover"). Two chips, as Pixelado Stream's HUD draws its own: the
 * system's name (NDS, GBA) and the frame rate (60 FPS). Nothing else: no latency, bitrate, quality or temperature.
 *
 * The tone is a threshold, never a guess: the frame rate is good from 55 FPS, a warning from 40, bad below (the
 * rate rounded to a whole number). A missing value is drawn as an em dash: "— FPS" for the rate. For now the HUD is
 * the rate alone: the system's name is kept in the values but not drawn.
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

typedef struct {
    const char *system;   /* "NDS", "GBA": the letters the baked font has; NULL or other text: a missing value */
    int fps_x10;          /* the frames a second, x10 (the emulated rate); < 0: a missing value */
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

/* the rows from the top of a w x h picture that the HUD's band takes (its margin and its chip), at the picture's scale */
int pxhud_band_rows(int panel_w, int h);

/* the tone of a frame rate (x10): PXHUD_NEUTRAL when it is missing */
pxhud_tone pxhud_fps_tone(int fps_x10);

/* the rate's chip in the top-right corner of a whole picture: a single screen (muOS RG34XXSP, 720x480) or a panel */
void pxhud_draw_corner(uint32_t *px, int pitch, int w, int h, const pxhud_values *v);

/* the rate's chip in the top-right corner of a box inside the picture (the video area of a dual screen's panel); clipped
 * to the picture. The box is in the picture's pixels. */
void pxhud_draw_band(uint32_t *px, int pitch, int w, int h, pxhud_box box, const pxhud_values *v);

#ifdef __cplusplus
}
#endif

#endif /* PIXELADO_HUD_H */
