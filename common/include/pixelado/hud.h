/* pixelado-hud: the Pixelado HUD of the cores, drawn by the core itself on the picture it shows (the screen is the core's
 * during a game: common/README.md, "The screen handover"). Two chips, as Pixelado Stream's HUD draws its own: the
 * system's name (NDS, GBA) and the frame rate (60 FPS). Nothing else: no latency, bitrate, quality or temperature.
 *
 * The tone is a threshold, never a guess: the frame rate is good from 55 FPS, a warning from 40, bad below (the
 * rate rounded to a whole number). A missing value is drawn as an em dash: "—" for the system, "— FPS" for the rate.
 *
 * Geometry is in pixels of a 480p panel (1 px per design unit) and doubles on the 1024x768 class (pxhud_scale). The
 * text is Geist Pixel Square baked in hud_font.h, one module per pixel: no antialiasing, every position an integer. The
 * plates are opaque (night.950 with a 2 px night.600 border, the corners rounded in whole pixels).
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

/* the module size in pixels for a panel of w pixels wide: 1 on the 480p class, 2 on the 768p one */
int pxhud_scale(int panel_w);

/* the tone of a frame rate (x10): PXHUD_NEUTRAL when it is missing */
pxhud_tone pxhud_fps_tone(int fps_x10);

/* a single screen (muOS RG34XXSP, 720x480): both chips right-aligned in the picture's top-right corner */
void pxhud_draw_corner(uint32_t *px, int pitch, int w, int h, const pxhud_values *v);

/* a dual screen: both chips across the top band of the video area (the game's picture on the bottom panel): the
 * system on its left edge, the rate on its right edge. The box is in the picture's pixels; it is clipped to it. */
void pxhud_draw_band(uint32_t *px, int pitch, int w, int h, pxhud_box video, const pxhud_values *v);

#ifdef __cplusplus
}
#endif

#endif /* PIXELADO_HUD_H */
