/* test_toast: the toast stack's rules without a display: durations, the three-deep stack (a fourth evicts the
 * oldest), TTL expiry, TOAST_CLEAR, the UTF-8 decode (missing glyph falls to U+FFFD), and the plate geometry and
 * pixels on 480p and 768p pictures. Usage: test_toast [OUTDIR] (writes PPMs when OUTDIR is given). */
#include "pixelado/toast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static uint32_t *background(int w, int h) {
    uint32_t *p = malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) p[(size_t)y * w + x] = ((x / 13 + y / 11) & 1) ? 0x2B4FA0u : 0x163070u;
    return p;
}

static void write_ppm(const char *dir, const char *name, const uint32_t *p, int w, int h) {
    if (!dir || !strcmp(dir, "-")) return;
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
}

static uint32_t at(const uint32_t *p, int w, int x, int y) { return p[(size_t)y * w + x]; }

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "-";
    /* durations: 4000 base, 60 per byte past 36, cap 12000 */
    CHECK(pxtoast_duration_ms("Hola") == 4000);
    CHECK(pxtoast_duration_ms("123456789012345678901234567890123456") == 4000);
    CHECK(pxtoast_duration_ms("1234567890123456789012345678901234567") == 4060);
    CHECK(pxtoast_duration_ms("123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890") == 12000);
    CHECK(pxtoast_tone_from("warn", PXTOAST_INFO) == PXTOAST_WARN);
    CHECK(pxtoast_tone_from("bogus", PXTOAST_INFO) == PXTOAST_INFO);
    CHECK(!strcmp(pxtoast_tone_name(PXTOAST_ERROR), "error"));

    /* the stack: newest at the bottom; the fourth hides the oldest at once though it is not expired */
    pxtoast_queue q;
    memset(&q, 0, sizeof q);
    CHECK(pxtoast_push(&q, "Ana se uni\xC3\xB3 a la sala", PXTOAST_INFO, 0, 1000));
    CHECK(pxtoast_push(&q, "Kira empez\xC3\xB3 a jugar Mario Kart DS", PXTOAST_OK, 0, 1100));
    CHECK(pxtoast_push(&q, "Tavo cerr\xC3\xB3 el juego", PXTOAST_WARN, 0, 1200));
    CHECK(pxtoast_count(&q) == 3);
    CHECK(!strcmp(q.item[0].text, "Ana se uni\xC3\xB3 a la sala"));
    CHECK(!pxtoast_push(&q, "", PXTOAST_INFO, 0, 1300));
    CHECK(pxtoast_push(&q, "Lumi sali\xC3\xB3 de la sala", PXTOAST_ERROR, 9000, 1300));
    CHECK(pxtoast_count(&q) == 3);
    CHECK(!strcmp(q.item[0].text, "Kira empez\xC3\xB3 a jugar Mario Kart DS"));
    CHECK(!strcmp(q.item[2].text, "Lumi sali\xC3\xB3 de la sala"));
    CHECK(q.item[2].tone == PXTOAST_ERROR && q.item[2].ttl_ms == 9000);

    /* TTL: each leaves by its own time */
    CHECK(!pxtoast_tick(&q, 5000));
    CHECK(pxtoast_count(&q) == 3);   /* Kira 1100 + 4000 = 5100; Tavo 1200 + 4000 = 5200; Lumi 1300 + 9000 */
    CHECK(pxtoast_tick(&q, 5100));
    CHECK(pxtoast_count(&q) == 2 && !strcmp(q.item[0].text, "Tavo cerr\xC3\xB3 el juego"));
    CHECK(pxtoast_tick(&q, 5200));
    CHECK(pxtoast_count(&q) == 1 && !strcmp(q.item[0].text, "Lumi sali\xC3\xB3 de la sala"));
    CHECK(pxtoast_tick(&q, 10300));
    CHECK(pxtoast_count(&q) == 0);
    pxtoast_clear(&q);   /* TOAST_CLEAR */
    CHECK(pxtoast_count(&q) == 0);

    /* geometry: margin 6, plate 26, gap 4 at 480p; doubled at 1024 */
    CHECK(pxtoast_scale(640) == 1 && pxtoast_scale(720) == 1 && pxtoast_scale(1024) == 2);
    CHECK(pxtoast_plate_height(640) == 26 && pxtoast_plate_height(1024) == 52);
    CHECK(pxtoast_rows(640) == (6 + 78 + 8));
    CHECK(pxtoast_rows(1024) == 2 * (6 + 78 + 8));

    /* drawing on 640x480: newest at the bottom, background untouched far from the stack, nothing outside the picture;
     * a missing glyph (a name outside the Latin table) still draws */
    {
        const int w = 640, h = 480;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        memset(&q, 0, sizeof q);
        pxtoast_push(&q, "Ana se uni\xC3\xB3 a la sala", PXTOAST_INFO, 0, 0);
        pxtoast_push(&q, "Kira empez\xC3\xB3 a jugar Mario Kart DS", PXTOAST_OK, 0, 0);
        pxtoast_push(&q, "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E cerr\xC3\xB3 el juego", PXTOAST_ERROR, 0, 0);
        pxtoast_draw(p, w, w, h, &q);
        /* the newest plate's bottom-left is at (margin, h - margin): its frame on the bottom row and backdrop inside
         * (10 px in from the left is past the 4 px rounded corner) */
        CHECK(at(p, w, 16, h - 7) == 0xFF4F6Eu);
        CHECK(at(p, w, 16, h - 8) == 0x070B17u);
        /* the second plate sits 30 px above the first (26 + 4) */
        CHECK(at(p, w, 16, h - 7 - 30) == 0x60C878u);
        /* the third (oldest) at 60 px above */
        CHECK(at(p, w, 16, h - 7 - 60) == 0x9CBEFFu);
        /* far from the bottom-left stack the picture is untouched, and the top-right (the HUD's corner) is clear */
        CHECK(at(p, w, 320, 100) == at(base, w, 320, 100));
        CHECK(at(p, w, w - 8, 10) == at(base, w, w - 8, 10));
        CHECK(at(p, w, 0, h - 1) == at(base, w, 0, h - 1));
        write_ppm(dir, "toast-640x480-three", p, w, h);
        free(p);
        free(base);
    }
    /* 1024x768: the plates double; a very long line is clipped at the right margin */
    {
        const int w = 1024, h = 768;
        uint32_t *base = background(w, h), *p = malloc((size_t)w * h * 4);
        memcpy(p, base, (size_t)w * h * 4);
        memset(&q, 0, sizeof q);
        pxtoast_push(&q, "Una sala con un nombre largu\xC3\xADsimo que no cabe en una sola placa ni de lejos en la pantalla", PXTOAST_WARN, 0, 0);
        pxtoast_draw(p, w, w, h, &q);
        CHECK(at(p, w, 32, h - 13) == 0xFFC24Au);   /* margin 12, frame of the 52 px plate */
        CHECK(at(p, w, 32, h - 15) == 0x070B17u);   /* the 2 px frame then night.950 */
        CHECK(at(p, w, w - 12, h - 13) == at(base, w, w - 12, h - 13));   /* clipped inside the right margin */
        write_ppm(dir, "toast-1024x768-long", p, w, h);
        free(p);
        free(base);
    }
    if (failures) { fprintf(stderr, "test_toast: %d failure(s)\n", failures); return 1; }
    printf("test_toast: ok\n");
    return 0;
}
