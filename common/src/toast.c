/* pixelado-toast: the queue, its durations and the plates (see include/pixelado/toast.h). C99, no allocation. */
#include "pixelado/toast.h"

#include "toast_font.h"

#include <string.h>

#define PLATE_MARGIN 6
#define PLATE_H 26
#define PLATE_GAP 4
#define PLATE_PADX 8
#define PLATE_RADIUS 4
#define PLATE_BORDER 1

#define C_BACKDROP 0x070B17u  /* night.950 */
#define C_INFO 0x9CBEFFu      /* accent.light */
#define C_OK 0x60C878u        /* status.good */
#define C_WARN 0xFFC24Au      /* status.warn */
#define C_ERROR 0xFF4F6Eu     /* status.bad */

int pxtoast_duration_ms(const char *text) {
    const size_t n = text ? strlen(text) : 0;
    int ms = 4000;
    if (n > 36) ms += (int)(n - 36) * 60;
    if (ms > 12000) ms = 12000;
    return ms;
}

pxtoast_tone pxtoast_tone_from(const char *name, pxtoast_tone def) {
    if (!name) return def;
    if (!strcmp(name, "info")) return PXTOAST_INFO;
    if (!strcmp(name, "ok")) return PXTOAST_OK;
    if (!strcmp(name, "warn")) return PXTOAST_WARN;
    if (!strcmp(name, "error")) return PXTOAST_ERROR;
    return def;
}

const char *pxtoast_tone_name(pxtoast_tone tone) {
    switch (tone) {
        case PXTOAST_OK: return "ok";
        case PXTOAST_WARN: return "warn";
        case PXTOAST_ERROR: return "error";
        case PXTOAST_INFO: break;
    }
    return "info";
}

int pxtoast_scale(int w) { return w >= 960 ? 2 : 1; }
int pxtoast_plate_height(int w) { return PLATE_H * pxtoast_scale(w); }
int pxtoast_rows(int w) {
    const int k = pxtoast_scale(w);
    return (PLATE_MARGIN + PXTOAST_MAX * PLATE_H + (PXTOAST_MAX - 1) * PLATE_GAP) * k;
}

void pxtoast_clear(pxtoast_queue *q) {
    if (!q) return;
    q->n = 0;
}

int pxtoast_push(pxtoast_queue *q, const char *text, pxtoast_tone tone, int ttl_ms, long long now_ms) {
    if (!q || !text || !*text) return 0;
    if (q->n >= PXTOAST_MAX) {
        memmove(&q->item[0], &q->item[1], (size_t)(PXTOAST_MAX - 1) * sizeof q->item[0]);
        q->n = PXTOAST_MAX - 1;
    }
    pxtoast_item *it = &q->item[q->n];
    /* copy a whole UTF-8 sequence at most: a cut sequence would draw as U+FFFD */
    size_t n = strlen(text);
    if (n >= sizeof it->text) {
        n = sizeof it->text - 1;
        while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    }
    memcpy(it->text, text, n);
    it->text[n] = 0;
    it->tone = tone;
    it->ttl_ms = ttl_ms > 0 ? ttl_ms : pxtoast_duration_ms(it->text);
    it->shown_ms = now_ms;
    q->n++;
    return 1;
}

int pxtoast_tick(pxtoast_queue *q, long long now_ms) {
    if (!q || q->n <= 0) return 0;
    int keep = 0;
    const int before = q->n;
    for (int i = 0; i < q->n; i++) {
        if (now_ms - q->item[i].shown_ms >= q->item[i].ttl_ms) continue;
        if (keep != i) q->item[keep] = q->item[i];
        keep++;
    }
    q->n = keep;
    return keep != before;
}

int pxtoast_count(const pxtoast_queue *q) { return q ? q->n : 0; }

static uint32_t tone_ink(pxtoast_tone t) {
    switch (t) {
        case PXTOAST_OK: return C_OK;
        case PXTOAST_WARN: return C_WARN;
        case PXTOAST_ERROR: return C_ERROR;
        case PXTOAST_INFO: break;
    }
    return C_INFO;
}

static const pxtoast_glyph *glyph_of(uint32_t cp) {
    int lo = 0, hi = PXTOAST_GLYPH_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t c = PXTOAST_GLYPHS[mid].cp;
        if (c == cp) return &PXTOAST_GLYPHS[mid];
        if (c < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static const pxtoast_glyph *glyph_missing(void) {
    const pxtoast_glyph *g = glyph_of(0xFFFDu);
    return g ? g : glyph_of('?');
}

/* one codepoint from s (UTF-8; an invalid byte consumes one and returns '?'); *used gets the bytes consumed */
static uint32_t utf8_next(const char *s, int *used) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *used = 1; return p[0]; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *used = 2;
        return ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *used = 3;
        return ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *used = 4;
        return ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
               ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
    }
    *used = 1;
    return 0xFFFD;
}

static int text_width(const char *s, int k) {
    int w = 0;
    while (*s) {
        int used = 1;
        const uint32_t cp = utf8_next(s, &used);
        const pxtoast_glyph *g = glyph_of(cp);
        if (!g) g = glyph_missing();
        if (g) w += (int)g->adv * k;
        s += used;
    }
    return w;
}

static int in_rounded(int x, int y, int w, int h, int r) {
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    if (r <= 0) return 1;
    const int cx = x < r ? r : x >= w - r ? w - r : -1;
    const int cy = y < r ? r : y >= h - r ? h - r : -1;
    if (cx < 0 || cy < 0) return 1;
    const long dx = 2L * x + 1 - 2L * cx, dy = 2L * y + 1 - 2L * cy;
    return dx * dx + dy * dy <= 4L * r * r;
}

static uint32_t blend(uint32_t dst, uint32_t ink, int a) {
    if (a <= 0) return dst;
    if (a >= 255) return ink;
    const int ia = 255 - a;
    const uint32_t r = (((ink >> 16) & 0xFF) * (uint32_t)a + ((dst >> 16) & 0xFF) * (uint32_t)ia + 127) / 255;
    const uint32_t g = (((ink >> 8) & 0xFF) * (uint32_t)a + ((dst >> 8) & 0xFF) * (uint32_t)ia + 127) / 255;
    const uint32_t b = ((ink & 0xFF) * (uint32_t)a + (dst & 0xFF) * (uint32_t)ia + 127) / 255;
    return (dst & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

static void put(uint32_t *px, int pitch, int w, int h, int x, int y, uint32_t col) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    px[(size_t)y * (size_t)pitch + (size_t)x] = col;
}

static void draw_glyph(uint32_t *px, int pitch, int w, int h, int x0, int y0, const pxtoast_glyph *g, int k,
                       uint32_t ink, int clip_x0, int clip_x1) {
    if (!g || !g->w || !g->h || g->off + ((size_t)g->w * g->h + 1) / 2 > PXTOAST_ALPHA_LEN) return;
    for (int row = 0; row < (int)g->h; row++) {
        for (int col = 0; col < (int)g->w; col++) {
            const size_t i = (size_t)row * (size_t)g->w + (size_t)col;
            const uint8_t byte = PXTOAST_ALPHA[g->off + i / 2];
            const int cov = i & 1 ? (byte & 15) : (byte >> 4);
            if (!cov) continue;
            const int a = cov * 17;
            for (int ky = 0; ky < k; ky++) {
                const int y = y0 + row * k + ky;
                if (y < 0 || y >= h) continue;
                for (int kx = 0; kx < k; kx++) {
                    const int x = x0 + col * k + kx;
                    if (x < clip_x0 || x >= clip_x1 || x < 0 || x >= w) continue;
                    uint32_t *d = &px[(size_t)y * (size_t)pitch + (size_t)x];
                    *d = blend(*d, ink, a);
                }
            }
        }
    }
}

void pxtoast_draw(uint32_t *px, int pitch, int w, int h, const pxtoast_queue *q) {
    if (!px || !q || w <= 0 || h <= 0 || q->n <= 0) return;
    const int k = pxtoast_scale(w);
    const int margin = PLATE_MARGIN * k, ph = PLATE_H * k, gap = PLATE_GAP * k;
    const int padx = PLATE_PADX * k, rad = PLATE_RADIUS * k, bd = PLATE_BORDER * k;
    const int max_pw = w - 2 * margin;
    if (max_pw <= 0) return;
    for (int slot = 0; slot < q->n; slot++) {
        const pxtoast_item *it = &q->item[q->n - 1 - slot];   /* 0 the newest: at the bottom */
        int y = h - margin - ph - slot * (ph + gap);
        if (y + ph <= 0) break;
        const int tw = text_width(it->text, k);
        int pw = tw + 2 * padx;
        if (pw > max_pw) pw = max_pw;
        if (pw <= 0) continue;
        const int x = margin;
        const uint32_t ink = tone_ink(it->tone);
        /* plate: night.950 inside a 1 px frame in the tone's ink, rounded corners */
        for (int j = 0; j < ph; j++) {
            for (int i = 0; i < pw; i++) {
                if (in_rounded(i - bd, j - bd, pw - 2 * bd, ph - 2 * bd, rad - bd))
                    put(px, pitch, w, h, x + i, y + j, C_BACKDROP);
                else if (in_rounded(i, j, pw, ph, rad))
                    put(px, pitch, w, h, x + i, y + j, ink);
            }
        }
        /* the run: its glyphs' top at the line's ascent inside the plate */
        const int line_h = PXTOAST_FONT_LINE * k;
        const int baseline = y + (ph - line_h) / 2 + PXTOAST_FONT_ASCENT * k;
        int tx = x + padx;
        const char *s = it->text;
        const int clip_x0 = x + bd, clip_x1 = x + pw - bd;
        while (*s && tx < clip_x1) {
            int used = 1;
            const uint32_t cp = utf8_next(s, &used);
            const pxtoast_glyph *g = glyph_of(cp);
            if (!g) g = glyph_missing();
            if (g) {
                draw_glyph(px, pitch, w, h, tx + (int)g->bx * k, baseline - (int)g->by * k, g, k, ink, clip_x0, clip_x1);
                tx += (int)g->adv * k;
            }
            s += used;
        }
    }
}
