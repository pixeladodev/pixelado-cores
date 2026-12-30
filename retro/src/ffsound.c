#include "ffsound.h"

#include <math.h>
#include <string.h>

/* a window of two hops (256 frames: 8 ms at 32 kHz), joins searched within +-SEEK of twice the hop */
enum { HOP = 256, SEEK = 160, FIFO = 16384 };

static int16_t g_in[FIFO * 2];
static int g_len, g_pos, g_nat;  /* frames held; where the next window would start; the last one's continuation */
static float g_win[2 * HOP], g_tail[HOP * 2];
static int g_ready, g_primed;

void px_ffs_reset(void)
{
    int i;
    if (!g_ready) {
        for (i = 0; i < 2 * HOP; i++) g_win[i] = 0.5f - 0.5f * (float)cos(3.14159265358979323846 * i / HOP);
        g_ready = 1;
    }
    g_len = g_pos = g_nat = g_primed = 0;
    memset(g_tail, 0, sizeof g_tail);
}

static float mono(int f) { return (float)g_in[2 * f] + (float)g_in[2 * f + 1]; }

/* the start near |around| that looks most like the last window's natural continuation */
static int seek(int around)
{
    int lo = around - SEEK, hi = around + SEEK, s, k, best;
    float top = -1e30f;
    if (lo < 0) lo = 0;
    if (hi > g_len - 2 * HOP) hi = g_len - 2 * HOP;
    best = lo;
    for (s = lo; s <= hi; s += 2) {
        float c = 0, e = 1e-3f, v;
        for (k = 0; k < HOP; k += 2) {
            const float x = mono(s + k);
            c += x * mono(g_nat + k);
            e += x * x;
        }
        v = c / sqrtf(e);
        if (v > top) top = v, best = s;
    }
    return best;
}

size_t px_ffs_process(const int16_t *in, size_t n, int16_t *out, size_t cap)
{
    size_t made = 0;
    if (!g_ready) px_ffs_reset();
    if (n > FIFO / 2) n = FIFO / 2;
    if (g_len + (int)n > FIFO) px_ffs_reset();  /* (never: at most a few hops are kept) */
    memcpy(g_in + 2 * g_len, in, n * 2 * sizeof *in);
    g_len += (int)n;
    while (made + HOP <= cap && g_pos + SEEK + 2 * HOP <= g_len && g_nat + HOP <= g_len) {
        const int s = g_primed ? seek(g_pos) : 0;
        int i, c, drop;
        for (i = 0; i < HOP; i++)
            for (c = 0; c < 2; c++) {
                /* (the first window has nothing to overlap: it starts as it is) */
                float v = g_primed ? g_tail[2 * i + c] + g_win[i] * g_in[2 * (s + i) + c] : (float)g_in[2 * (s + i) + c];
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                out[2 * made + 2 * i + c] = (int16_t)lrintf(v);
                g_tail[2 * i + c] = g_win[HOP + i] * g_in[2 * (s + HOP + i) + c];
            }
        made += HOP;
        g_primed = 1;
        g_nat = s + HOP;
        g_pos += 2 * HOP;
        drop = g_pos - SEEK < g_nat ? g_pos - SEEK : g_nat;
        if (drop >= 2048) {
            memmove(g_in, g_in + 2 * drop, (size_t)(g_len - drop) * 2 * sizeof *g_in);
            g_len -= drop;
            g_pos -= drop;
            g_nat -= drop;
        }
    }
    return made;
}

void px_ffs_leave(int16_t *s, size_t n)
{
    size_t i;
    int c;
    if (g_primed)
        for (i = 0; i < HOP && i < n; i++)
            for (c = 0; c < 2; c++) {
                float v = g_tail[2 * i + c] + g_win[i] * s[2 * i + c];
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                s[2 * i + c] = (int16_t)lrintf(v);
            }
    px_ffs_reset();
}
