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

/* FNV-1a 64 over the pixels (B, G, R, 0 per pixel, so the hash does not depend on the host's byte order) */
static unsigned long long pic_hash(const uint32_t *p, int n) {
    unsigned long long hh = 1469598103934665603ull;
    for (int i = 0; i < n; i++) {
        const uint32_t v = p[i];
        const unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), 0 };
        for (int j = 0; j < 4; j++) { hh ^= b[j]; hh *= 1099511628211ull; }
    }
    return hh;
}

static int count_color(const uint32_t *p, int n, uint32_t col) {
    int c = 0;
    for (int i = 0; i < n; i++) if (p[i] == col) c++;
    return c;
}

#define INK_MUTED 0x9AA8D6u
#define INK_GOOD 0x9CBEFFu
#define INK_WARN 0xFFC24Au
#define INK_BAD 0xFF4F6Eu
#define PLATE 0x070B17u
#define FRAME 0x2B3C7Au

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
    /* the temperatures' tones at their limits: CPU/GPU muted below 70, warn from 70, bad from 80;
     * the battery muted below 42, warn from 42, bad from 48 */
    CHECK(pxhud_temp_tone(-1) == PXHUD_NEUTRAL && pxhud_temp_tone(0) == PXHUD_NEUTRAL && pxhud_temp_tone(69) == PXHUD_NEUTRAL);
    CHECK(pxhud_temp_tone(70) == PXHUD_WARN && pxhud_temp_tone(79) == PXHUD_WARN);
    CHECK(pxhud_temp_tone(80) == PXHUD_BAD && pxhud_temp_tone(105) == PXHUD_BAD);
    CHECK(pxhud_bat_tone(-1) == PXHUD_NEUTRAL && pxhud_bat_tone(41) == PXHUD_NEUTRAL);
    CHECK(pxhud_bat_tone(42) == PXHUD_WARN && pxhud_bat_tone(47) == PXHUD_WARN);
    CHECK(pxhud_bat_tone(48) == PXHUD_BAD && pxhud_bat_tone(100) == PXHUD_BAD);
    /* the band's rows: a row is one chip tall whatever is chosen; a column, one per chosen item (4 px gaps) */
    CHECK(pxhud_band_rows(640, 480, 0, 0) == 0 && pxhud_band_rows(640, 480, 0, 1) == 0);
    CHECK(pxhud_band_rows(640, 480, PXHUD_ITEMS_ALL, 0) == 27);
    CHECK(pxhud_band_rows(640, 480, PXHUD_ITEMS_ALL, 1) == 6 + 4 * 21 + 3 * 4);   /* 102 */
    CHECK(pxhud_band_rows(640, 480, PXHUD_ITEM_CPU, 1) == 27);
    CHECK(pxhud_band_rows(640, 480, PXHUD_ITEM_FPS | PXHUD_ITEM_BAT, 1) == 6 + 2 * 21 + 4);
    CHECK(pxhud_band_rows(1024, 768, PXHUD_ITEMS_ALL, 1) == 2 * (6 + 4 * 21 + 3 * 4));   /* doubled at 2x */
    CHECK(pxhud_band_rows(640, 50, PXHUD_ITEMS_ALL, 1) == 50);   /* clamped to the picture */
    CHECK(pxhud_band_rows(640, 0, PXHUD_ITEM_FPS, 0) == 0);

    /* 720x480, the single screen: the top-right corner, nothing left of the HUD's box is touched */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values v = { "NDS", 598, PXHUD_ITEM_FPS, 0, -1, -1, -1 };
        pxhud_draw_corner(p, w, w, h, &v);
        /* the chips sit 6 px from the top-right corner: the picture far away from them is the background */
        CHECK(at(p, w, 10, 300) == at(base, w, 10, 300));
        CHECK(at(p, w, 300, 200) == at(base, w, 300, 200));
        CHECK(at(p, w, w - 6 - 2, 6 + 10) == 0x070B17u);   /* the plate's backdrop, inside the 1 px frame */
        CHECK(at(p, w, w - 6 - 1, 6 + 10) == 0x2B3C7Au);   /* the frame: the chip's last column */
        CHECK(at(p, w, w - 6, 6 + 10) == at(base, w, w - 6, 6 + 10));   /* outside the chip: the picture */
        CHECK(at(p, w, w - 6 - 1, 6 + 21) == at(base, w, w - 6 - 1, 6 + 21));   /* below the 21 px chip */
        write_ppm(dir, "hud-720x480-corner-60fps", p, w, h);
        /* items=1 (FPS alone) is the picture of before the items existed, pixel for pixel */
        CHECK(pic_hash(p, w * h) == 0xf9c1147fb0aa67dfull);
        /* a missing value: the dash, the neutral ink */
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values m = { "GBA", -1, PXHUD_ITEM_FPS, 0, -1, -1, -1 };
        pxhud_draw_corner(p, w, w, h, &m);
        write_ppm(dir, "hud-720x480-corner-missing", p, w, h);
        CHECK(pic_hash(p, w * h) == 0xa1c81e1c37d6c19eull);   /* the dash alone, byte for byte as before */
        /* a warning rate and a bad one, for the look of each tone */
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_values wv = { "GBA", 432, PXHUD_ITEM_FPS, 0, -1, -1, -1 };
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
        pxhud_values v = { "NDS", 598, PXHUD_ITEM_FPS, 0, -1, -1, -1 };
        pxhud_draw_corner(p, w, w, h, &v);
        CHECK(pxhud_band_rows(640, 480, PXHUD_ITEM_FPS, 0) == 27);   /* the margin and the 21 px chip */
        CHECK(pxhud_band_rows(1024, 768, PXHUD_ITEM_FPS, 0) == 54);  /* twice that on the 1024 class */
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
        pxhud_values v = { "NDS", 470, PXHUD_ITEM_FPS, 0, -1, -1, -1 };   /* 47 FPS: warn */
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
        pxhud_values v = { "GBA", 596, PXHUD_ITEM_FPS, 0, -1, -1, -1 };
        pxhud_draw_band(p, w, w, h, video, &v);
        write_ppm(dir, "hud-1024x768-band-60fps", p, w, h);
        free(p);
        free(base);
    }
    /* every item alone, in a row: its chip in the corner where the FPS chip sits, nothing beside it */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        const pxhud_values alone[4] = {
            { "NDS", 598, PXHUD_ITEM_FPS, 0, -1, -1, -1 },
            { "NDS", 598, PXHUD_ITEM_CPU, 0, 62, -1, -1 },
            { "NDS", 598, PXHUD_ITEM_GPU, 0, -1, 57, -1 },
            { "NDS", 598, PXHUD_ITEM_BAT, 0, -1, -1, 31 },
        };
        const char *names[4] = { "hud-alone-fps", "hud-alone-cpu", "hud-alone-gpu", "hud-alone-bat" };
        for (int i = 0; i < 4; i++) {
            memcpy(p, base, (size_t)w * h * 4);
            pxhud_draw_corner(p, w, w, h, &alone[i]);
            CHECK(at(p, w, w - 6 - 1, 6 + 10) == FRAME);          /* the chip's right frame column */
            CHECK(at(p, w, w - 6 - 2, 6 + 10) == PLATE);
            CHECK(at(p, w, w - 6 - 90, 6 + 10) == at(base, w, w - 6 - 90, 6 + 10));   /* nothing left of one chip */
            CHECK(at(p, w, w - 6 - 1, 6 + 21) == at(base, w, w - 6 - 1, 6 + 21));     /* and nothing below it */
            write_ppm(dir, names[i], p, w, h);
        }
        /* every item alone, in a column: the same chip at the top, whatever it is */
        for (int i = 0; i < 4; i++) {
            pxhud_values v = alone[i];
            v.column = 1;
            memcpy(p, base, (size_t)w * h * 4);
            pxhud_draw_corner(p, w, w, h, &v);
            CHECK(at(p, w, w - 6 - 1, 6 + 10) == FRAME);
            CHECK(at(p, w, w - 6 - 1, 6 + 21 + 4 + 10) == at(base, w, w - 6 - 1, 6 + 21 + 4 + 10));   /* no second chip */
            write_ppm(dir, names[i], p, w, h);
        }
        free(p);
        free(base);
    }
    /* all four in a row: CPU GPU BAT FPS left to right, FPS where it always was, 4 px between chips */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        pxhud_values v = { "NDS", 598, PXHUD_ITEMS_ALL, 0, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &v);
        /* "60 FPS" is 76 px wide, a temperature chip 82: from the right edge (714) back, with 4 px gaps */
        CHECK(at(p, w, 714 - 1, 6 + 10) == FRAME);                    /* FPS, as today */
        CHECK(at(p, w, 714 - 76 - 4 - 1, 6 + 10) == FRAME);           /* BAT's right edge */
        CHECK(at(p, w, 714 - 76 - 4 - 82 - 4 - 1, 6 + 10) == FRAME);  /* GPU's right edge */
        CHECK(at(p, w, 714 - 76 - 4 - 82 - 4 - 82 - 4 - 1, 6 + 10) == FRAME);   /* CPU's right edge */
        CHECK(at(p, w, 714 - 76 - 2, 6 + 10) == at(base, w, 714 - 76 - 2, 6 + 10));   /* the gap between BAT and FPS */
        CHECK(at(p, w, 714 - 76 - 4 - 82 - 4 - 82 - 4 - 82 - 2, 6 + 10) == at(base, w, 714 - 76 - 4 - 82 - 4 - 82 - 4 - 82 - 2, 6 + 10));   /* left of the CPU */
        CHECK(at(p, w, 714 - 1, 6 + 21) == at(base, w, 714 - 1, 6 + 21));   /* one row tall */
        write_ppm(dir, "hud-row-all", p, w, h);
        /* a chip with no value is not drawn: with the CPU unknown the GPU takes the CPU's place at the left */
        pxhud_values m = { "NDS", 598, PXHUD_ITEMS_ALL, 0, -1, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &m);
        CHECK(at(p, w, 714 - 76 - 4 - 82 - 4 - 1, 6 + 10) == FRAME);   /* GPU's right edge, unchanged */
        CHECK(at(p, w, 714 - 76 - 4 - 82 - 4 - 82 - 4 - 1, 6 + 10) == at(base, w, 714 - 76 - 4 - 82 - 4 - 82 - 4 - 1, 6 + 10));   /* no CPU chip */
        write_ppm(dir, "hud-row-missing-cpu", p, w, h);
        /* the tones reach the ink: a warm CPU chip in warn ink, a hot battery in bad ink */
        pxhud_values hot = { "NDS", 598, PXHUD_ITEM_CPU | PXHUD_ITEM_BAT, 0, 75, -1, 52 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &hot);
        CHECK(count_color(p, w * h, INK_WARN) > 0 && count_color(p, w * h, INK_BAD) > 0);
        CHECK(count_color(p, w * h, INK_GOOD) == 0);   /* no FPS chip here */
        free(p);
        free(base);
    }
    /* all four in a column: FPS CPU GPU BAT from the top, 4 px between chips */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        pxhud_values v = { "NDS", 598, PXHUD_ITEMS_ALL, 1, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &v);
        for (int i = 0; i < 4; i++) {
            const int y = 6 + i * (21 + 4) + 10;
            CHECK(at(p, w, w - 6 - 1, y) == FRAME);   /* each chip right-aligned, one per row */
            CHECK(at(p, w, w - 6 - 1, 6 + i * (21 + 4) + 21) == at(base, w, w - 6 - 1, 6 + i * (21 + 4) + 21));   /* the gaps */
        }
        CHECK(at(p, w, w - 6 - 1, 6 + 4 * (21 + 4) + 10) == at(base, w, w - 6 - 1, 6 + 4 * (21 + 4) + 10));   /* nothing under the BAT */
        write_ppm(dir, "hud-column-all", p, w, h);
        /* without the FPS the CPU takes the top; with the GPU unknown the BAT moves up a place */
        pxhud_values m = { "NDS", 598, PXHUD_ITEM_CPU | PXHUD_ITEM_GPU | PXHUD_ITEM_BAT, 1, 62, -1, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &m);
        CHECK(at(p, w, w - 6 - 1, 6 + 10) == FRAME);                        /* CPU at the top */
        CHECK(at(p, w, w - 6 - 1, 6 + (21 + 4) + 10) == FRAME);             /* BAT right under it */
        CHECK(at(p, w, w - 6 - 1, 6 + 2 * (21 + 4) + 10) == at(base, w, w - 6 - 1, 6 + 2 * (21 + 4) + 10));   /* no third chip */
        write_ppm(dir, "hud-column-missing", p, w, h);
        /* no item at all: nothing drawn, in either layout */
        pxhud_values none = { "NDS", 598, 0, 1, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &none);
        CHECK(!memcmp(p, base, (size_t)w * h * 4));
        /* chosen temperatures that are all unknown: nothing drawn either */
        pxhud_values unk = { "NDS", 598, PXHUD_ITEM_CPU | PXHUD_ITEM_GPU | PXHUD_ITEM_BAT, 1, -1, -1, -1 };
        pxhud_draw_corner(p, w, w, h, &unk);
        CHECK(!memcmp(p, base, (size_t)w * h * 4));
        write_ppm(dir, "hud-column-none", p, w, h);
        free(p);
        free(base);
    }
    /* the tones at the limits, in the ink of a lone chip */
    {
        const int w = 720, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        const struct { int item, value; uint32_t ink; } cases[] = {
            { PXHUD_ITEM_CPU, 69, INK_MUTED }, { PXHUD_ITEM_CPU, 70, INK_WARN }, { PXHUD_ITEM_CPU, 79, INK_WARN }, { PXHUD_ITEM_CPU, 80, INK_BAD },
            { PXHUD_ITEM_GPU, 70, INK_WARN }, { PXHUD_ITEM_GPU, 80, INK_BAD },
            { PXHUD_ITEM_BAT, 41, INK_MUTED }, { PXHUD_ITEM_BAT, 42, INK_WARN }, { PXHUD_ITEM_BAT, 47, INK_WARN }, { PXHUD_ITEM_BAT, 48, INK_BAD },
        };
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
            pxhud_values v = { "NDS", 598, cases[i].item, 0, -1, -1, -1 };
            if (cases[i].item == PXHUD_ITEM_CPU) v.cpu_c = cases[i].value;
            else if (cases[i].item == PXHUD_ITEM_GPU) v.gpu_c = cases[i].value;
            else v.bat_c = cases[i].value;
            memcpy(p, base, (size_t)w * h * 4);
            pxhud_draw_corner(p, w, w, h, &v);
            CHECK(count_color(p, w * h, cases[i].ink) > 0);
            CHECK(count_color(p, w * h, INK_BAD) == (cases[i].ink == INK_BAD ? count_color(p, w * h, INK_BAD) : 0));
        }
        free(p);
        free(base);
    }
    /* narrow boxes: in a row the chips that do not fit at the left are dropped (the CPU last reached);
     * in a column a chip too wide is skipped and the ones below it still show */
    {
        const int w = 200, h = 120;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        pxhud_box narrow = { 0, 0, 100, 60 };   /* the FPS (76 px) fits with the margin; BAT/GPU/CPU do not */
        pxhud_values v = { "NDS", 598, PXHUD_ITEMS_ALL, 0, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_band(p, w, w, h, narrow, &v);
        CHECK(at(p, w, 100 - 6 - 1, 6 + 10) == FRAME);   /* the FPS, where it always is */
        CHECK(at(p, w, 10, 6 + 10) == at(base, w, 10, 6 + 10));
        write_ppm(dir, "hud-narrow-row", p, w, h);
        pxhud_box tiny = { 0, 0, 50, 60 };   /* not even the FPS fits: nothing, as before */
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_band(p, w, w, h, tiny, &v);
        CHECK(!memcmp(p, base, (size_t)w * h * 4));
        /* a box in which the BAT fits but the GPU and CPU do not: FPS and BAT show */
        pxhud_box mid = { 0, 0, 180, 60 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_band(p, w, w, h, mid, &v);
        CHECK(at(p, w, 180 - 6 - 76 - 4 - 1, 6 + 10) == FRAME);   /* BAT's right edge */
        CHECK(at(p, w, 180 - 6 - 76 - 4 - 82 - 4 - 1, 6 + 10) == at(base, w, 180 - 6 - 76 - 4 - 82 - 4 - 1, 6 + 10));   /* no GPU */
        /* column, box 90 wide: the FPS (76 px) fits, the temperatures (82 px) do not */
        pxhud_box col90 = { 0, 0, 90, 120 };
        pxhud_values c = { "NDS", 598, PXHUD_ITEMS_ALL, 1, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_band(p, w, w, h, col90, &c);
        CHECK(at(p, w, 90 - 6 - 1, 6 + 10) == FRAME);
        CHECK(at(p, w, 90 - 6 - 1, 6 + 21 + 4 + 10) == at(base, w, 90 - 6 - 1, 6 + 21 + 4 + 10));
        write_ppm(dir, "hud-narrow-column", p, w, h);
        free(p);
        free(base);
    }
    /* scale 2: the 1024 class, all four in a column, everything (margins, gaps, chips) doubled */
    {
        const int w = 1024, h = 768;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        pxhud_values v = { "NDS", 598, PXHUD_ITEMS_ALL, 1, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &v);
        CHECK(at(p, w, w - 12 - 1, 12 + 20) == FRAME);                     /* FPS at 2x */
        CHECK(at(p, w, w - 12 - 1, 12 + 42 + 8 + 20) == FRAME);            /* CPU under it, 8 px gap */
        CHECK(at(p, w, w - 12 - 1, 12 + 42 + 8 + 20) == FRAME);
        CHECK(at(p, w, w - 12 - 1, 12 + 42 + 4) == at(base, w, w - 12 - 1, 12 + 42 + 4));   /* in the gap */
        pxhud_values r = { "NDS", 598, PXHUD_ITEMS_ALL, 0, 62, 57, 31 };
        memcpy(p, base, (size_t)w * h * 4);
        pxhud_draw_corner(p, w, w, h, &r);
        CHECK(at(p, w, w - 12 - 1, 12 + 20) == FRAME);
        CHECK(at(p, w, w - 12 - 2 * 76 - 8 - 1, 12 + 20) == FRAME);   /* BAT's right frame, 8 px gap at 2x */
        write_ppm(dir, "hud-1024x768-row-all", p, w, h);
        free(p);
        free(base);
    }
    if (failures) { fprintf(stderr, "test_hud: %d failure(s)\n", failures); return 1; }
    printf("test_hud: ok\n");
    return 0;
}
