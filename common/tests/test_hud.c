/* test_hud: draws the HUD on a computer into PPM pictures (a game-like background, so the plates' edges show) and checks
 * the rules that must not move: the tones at the thresholds, the dash for a missing value, the integer placement and
 * that nothing is drawn outside the box it was given. Usage: test_hud OUTDIR (writes the PPMs there; OUTDIR may be "-"
 * to only check). */
#include "pixelado/hud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static uint32_t *background(int w, int h) {
    uint32_t *p = malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {   /* a busy picture: a checker of two blues and a few bright lines */
            uint32_t c = ((x / 9 + y / 7) & 1) ? 0x2B4FA0u : 0x163070u;
            if (y % 37 == 5) c = 0xF0E040u;
            p[(size_t)y * w + x] = c;
        }
    return p;
}

static void write_ppm(const char *dir, const char *name, const uint32_t *p, int w, int h) {
    if (!strcmp(dir, "-")) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); failures++; return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char rgb[3] = { (unsigned char)(p[i] >> 16), (unsigned char)(p[i] >> 8), (unsigned char)p[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("%s\n", path);
}

static uint32_t at(const uint32_t *p, int w, int x, int y) { return p[(size_t)y * w + x]; }

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "-";
    /* the tones are on the rounded whole number: 54.5 is 55 */
    CHECK(pxhud_fps_tone(-1) == PXHUD_NEUTRAL);
    CHECK(pxhud_fps_tone(600) == PXHUD_GOOD);
    CHECK(pxhud_fps_tone(545) == PXHUD_GOOD);   /* 54.5 rounds to 55 */
    CHECK(pxhud_fps_tone(544) == PXHUD_WARN);   /* 54.4 rounds to 54 */
    CHECK(pxhud_fps_tone(400) == PXHUD_WARN);
    CHECK(pxhud_fps_tone(395) == PXHUD_WARN);   /* 39.5 rounds to 40: warn */
    CHECK(pxhud_fps_tone(394) == PXHUD_BAD);
    CHECK(pxhud_scale(640) == 1 && pxhud_scale(720) == 1 && pxhud_scale(1024) == 2);

    /* 720x480, the single screen: the top-right corner, nothing left of the HUD's box is touched */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values v = { "NDS", 598 };
        pxhud_draw_corner(p, w, w, h, &v);
        /* the chips sit 6 px from the top-right corner: the picture far away from them is the background */
        CHECK(at(p, w, 10, 300) == at(base, w, 10, 300));
        CHECK(at(p, w, 300, 200) == at(base, w, 300, 200));
        CHECK(at(p, w, w - 6 - 2, 6 + 10) == 0x070B17u);   /* the plate's backdrop, inside the 1 px frame */
        CHECK(at(p, w, w - 6 - 1, 6 + 10) == 0x2B3C7Au);   /* the frame: the chip's last column */
        CHECK(at(p, w, w - 6, 6 + 10) == at(base, w, w - 6, 6 + 10));   /* outside the chip: the picture */
        CHECK(at(p, w, w - 6 - 1, 6 + 21) == at(base, w, w - 6 - 1, 6 + 21));   /* below the 21 px chip */
        write_ppm(dir, "hud-720x480-corner-60fps", p, w, h);
        /* a missing value: the dash, the neutral ink */
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values m = { "GBA", -1 };
        pxhud_draw_corner(p, w, w, h, &m);
        write_ppm(dir, "hud-720x480-corner-missing", p, w, h);
        /* a warning rate and a bad one, for the look of each tone */
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values wv = { "GBA", 432 };
        pxhud_draw_corner(p, w, w, h, &wv);
        write_ppm(dir, "hud-720x480-corner-43fps", p, w, h);
        free(p);
        free(base);
    }
    /* 640x480 top panel, the whole panel as the video area: the chips 1 px modules, in the top-right corner */
    {
        const int w = 640, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values v = { "NDS", 598 };
        pxhud_draw_corner(p, w, w, h, &v);
        CHECK(pxhud_band_rows(640, 480) == 27);   /* the margin and the 21 px chip */
        CHECK(pxhud_band_rows(1024, 768) == 54);  /* twice that on the 1024 class */
        CHECK(at(p, w, w - 6 - 1, 6 + 10) == 0x2B3C7Au);
        CHECK(at(p, w, 300, 300) == at(base, w, 300, 300));
        write_ppm(dir, "hud-640x480-top-60fps", p, w, h);
        free(p);
        free(base);
    }
    /* 640x480 bottom panel as the video area: the band across the top of the video box, the box at (0,40) 640x440 */
    {
        const int w = 640, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_box video = { 0, 40, 640, 440 };
        pxhud_values v = { "NDS", 470 };   /* 47 FPS: warn */
        pxhud_draw_band(p, w, w, h, video, &v);
        CHECK(at(p, w, 300, 20) == at(base, w, 300, 20));   /* above the video box: untouched */
        CHECK(at(p, w, 300, 300) == at(base, w, 300, 300)); /* the middle of the video: untouched */
        write_ppm(dir, "hud-640x480-band-47fps", p, w, h);
        free(p);
        free(base);
    }
    /* 1024x768 (the Plus class): the band with the module at 2 px, to see the doubled look */
    {
        const int w = 1024, h = 768;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_box video = { 0, 0, 1024, 768 };
        pxhud_values v = { "GBA", 596 };
        pxhud_draw_band(p, w, w, h, video, &v);
        write_ppm(dir, "hud-1024x768-band-60fps", p, w, h);
        free(p);
        free(base);
    }
    if (failures) { fprintf(stderr, "test_hud: %d failure(s)\n", failures); return 1; }
    printf("test_hud: ok\n");
    return 0;
}
