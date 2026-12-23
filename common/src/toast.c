/* pixelado-toast: the queue, its validation, its geometry and its drawing (see include/pixelado/toast.h). C99 with
 * POSIX threads and heap memory per toast; nothing here draws text. */
#include "pixelado/toast.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MARGIN 6
#define GAP 4
#define FOURCC_AR24 0x34325241u   /* 'A' 'R' '2' '4' as a little-endian u32 */
#define FRAME_RING 600

static void (*g_log)(const char *line);

static long long mono_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void pxtoast_init(pxtoast_queue *q)
{
    memset(q, 0, sizeof *q);
    pthread_mutex_init(&q->mu, NULL);
}

static void free_all(pxtoast_queue *q)
{
    int i;
    for (i = 0; i < q->n; i++) {
        free(q->item[i].px);
        q->item[i].px = NULL;
    }
    q->n = 0;
}

void pxtoast_destroy(pxtoast_queue *q)
{
    pthread_mutex_lock(&q->mu);
    free_all(q);
    pthread_mutex_unlock(&q->mu);
    pthread_mutex_destroy(&q->mu);
}

/* the file's header and pixels into a new buffer of w * h words; NULL with why set when the contract is not met */
static uint32_t *read_image(int fd, uint32_t seq, int w, int h, char *why, size_t why_cap)
{
    unsigned char hd[PXTOAST_HDR];
    struct stat st;
    uint32_t *px;
    const size_t row = (size_t)w * 4, body = row * (size_t)h;
    size_t got = 0;
    ssize_t k;
    if (fstat(fd, &st) != 0) { snprintf(why, why_cap, "fstat failed"); return NULL; }
    if (!S_ISREG(st.st_mode)) { snprintf(why, why_cap, "fd is not a regular file"); return NULL; }
    if (pread(fd, hd, sizeof hd, 0) != (ssize_t)sizeof hd) { snprintf(why, why_cap, "short header"); return NULL; }
    if (memcmp(hd, "PXT1", 4) != 0) { snprintf(why, why_cap, "bad magic"); return NULL; }
    if (rd32(hd + 4) != PXTOAST_HDR) { snprintf(why, why_cap, "bad header size"); return NULL; }
    if (rd32(hd + 8) != seq) { snprintf(why, why_cap, "seq does not match the line"); return NULL; }
    if (rd32(hd + 12) != (uint32_t)w || rd32(hd + 16) != (uint32_t)h) { snprintf(why, why_cap, "size does not match the line"); return NULL; }
    if (rd32(hd + 20) != row) { snprintf(why, why_cap, "bad stride"); return NULL; }
    if (rd32(hd + 24) != FOURCC_AR24) { snprintf(why, why_cap, "wrong fourcc"); return NULL; }
    if (st.st_size < (off_t)(PXTOAST_HDR + body)) { snprintf(why, why_cap, "short file"); return NULL; }
    px = malloc(body);
    if (!px) { snprintf(why, why_cap, "no memory"); return NULL; }
    while (got < body) {
        k = pread(fd, (unsigned char *)px + got, body - got, (off_t)(PXTOAST_HDR + got));
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { free(px); snprintf(why, why_cap, "short file"); return NULL; }
        got += (size_t)k;
    }
    return px;
}

int pxtoast_receive(pxtoast_queue *q, int fd, uint32_t seq, int w, int h, int ttl_ms, int panel_w, int panel_h,
                    long long now_ms, char *why, size_t why_cap)
{
    uint32_t *px;
    int i;
    if (!why_cap) why_cap = 1;
    why[0] = 0;
    if (fd < 0) { snprintf(why, why_cap, "no fd"); return 0; }
    if (w < 1 || w > PXTOAST_W_MAX || w > panel_w) { snprintf(why, why_cap, "width %d out of range", w); close(fd); return 0; }
    if (h < 1 || h > PXTOAST_H_MAX || h > panel_h) { snprintf(why, why_cap, "height %d out of range", h); close(fd); return 0; }
    if (ttl_ms <= 0) ttl_ms = PXTOAST_TTL_DEF;
    if (ttl_ms < PXTOAST_TTL_MIN) ttl_ms = PXTOAST_TTL_MIN;
    if (ttl_ms > PXTOAST_TTL_MAX) ttl_ms = PXTOAST_TTL_MAX;
    px = read_image(fd, seq, w, h, why, why_cap);
    close(fd);   /* always: Party's copy is not ours to keep */
    if (!px) return 0;
    /* premultiplied: r, g, b at most a; a pixel that breaks it is clamped, not rejected */
    for (i = 0; i < w * h; i++) {
        const uint32_t p = px[i], a = p >> 24;
        uint32_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        if (r > a) r = a;
        if (g > a) g = a;
        if (b > a) b = a;
        px[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    pthread_mutex_lock(&q->mu);
    if (q->n >= PXTOAST_MAX) {   /* the oldest leaves at once */
        free(q->item[0].px);
        memmove(&q->item[0], &q->item[1], (size_t)(PXTOAST_MAX - 1) * sizeof q->item[0]);
        q->n = PXTOAST_MAX - 1;
    }
    {
        pxtoast_item *it = &q->item[q->n++];
        it->px = px;
        it->w = w;
        it->h = h;
        it->seq = seq;
        it->ttl_ms = ttl_ms;
        it->shown_ms = now_ms;
    }
    q->changes++;
    pthread_mutex_unlock(&q->mu);
    return 1;
}

int pxtoast_tick(pxtoast_queue *q, long long now_ms)
{
    int i, keep = 0, before;
    pthread_mutex_lock(&q->mu);
    before = q->n;
    for (i = 0; i < q->n; i++) {
        pxtoast_item *it = &q->item[i];
        if (now_ms - it->shown_ms < it->ttl_ms) {
            if (keep != i) q->item[keep] = *it;
            keep++;
        } else
            free(it->px);
    }
    q->n = keep;
    if (keep != before) q->changes++;
    pthread_mutex_unlock(&q->mu);
    return keep != before;
}

void pxtoast_clear(pxtoast_queue *q)
{
    pthread_mutex_lock(&q->mu);
    if (q->n) q->changes++;
    free_all(q);
    pthread_mutex_unlock(&q->mu);
}

int pxtoast_count(pxtoast_queue *q)
{
    int n;
    pthread_mutex_lock(&q->mu);
    n = q->n;
    pthread_mutex_unlock(&q->mu);
    return n;
}

unsigned long pxtoast_changes(pxtoast_queue *q)
{
    unsigned long c;
    pthread_mutex_lock(&q->mu);
    c = q->changes;
    pthread_mutex_unlock(&q->mu);
    return c;
}

int pxtoast_scale(int panel_w) { return panel_w >= 960 ? 2 : 1; }

int pxtoast_rows(pxtoast_queue *q, int panel_w)
{
    const int k = pxtoast_scale(panel_w);
    int i, rows = 0;
    pthread_mutex_lock(&q->mu);
    if (q->n > 0) {
        rows = MARGIN * k + (q->n - 1) * GAP * k;
        for (i = 0; i < q->n; i++) rows += q->item[i].h;
    }
    pthread_mutex_unlock(&q->mu);
    return rows;
}

/* the destination pixel under a premultiplied source: source-over, rounded (exact for a = 0 and a = 255) */
static inline uint32_t over(uint32_t s, uint32_t d, int keep_top)
{
    const uint32_t a = s >> 24, ia = 255 - a;
    uint32_t r, g, b, t;
    if (a == 255) return s;
    r = (s >> 16 & 255) + ((d >> 16 & 255) * ia + 127) / 255;
    g = (s >> 8 & 255) + ((d >> 8 & 255) * ia + 127) / 255;
    b = (s & 255) + ((d & 255) * ia + 127) / 255;
    t = keep_top ? (d & 0xFF000000u) : (((((d >> 24) * ia + 127) / 255) + a) << 24);
    return (t & 0xFF000000u) | r << 16 | g << 8 | b;
}

/* one stack, drawn over px: keep_top 1 for XRGB (the top byte is not alpha), 0 for the ARGB plane */
static int draw_stack(pxtoast_queue *q, uint32_t *px, int pitch, int w, int h, int keep_top)
{
    const int k = pxtoast_scale(w);
    const int mx = MARGIN * k, gap = GAP * k;
    int i, bottom = h - mx, highest = h;
    for (i = q->n - 1; i >= 0; i--) {   /* the newest first: at the bottom */
        const pxtoast_item *it = &q->item[i];
        const int top = bottom - it->h, x0 = mx;
        int y, x, y0, y1, x1;
        bottom = top - gap;
        if (top >= h) continue;
        if (top + it->h <= 0) break;
        y0 = top < 0 ? 0 : top;
        if (y0 < highest) highest = y0;
        y1 = top + it->h > h ? h : top + it->h;
        x1 = x0 + it->w > w ? w : x0 + it->w;
        for (y = y0; y < y1; y++) {
            const uint32_t *src = it->px + (size_t)(y - top) * (size_t)it->w;
            uint32_t *dst = px + (size_t)y * (size_t)pitch;
            for (x = x0; x < x1; x++) {
                const uint32_t s = src[x - x0];
                if (s >> 24 == 0) continue;                      /* fully transparent: nothing */
                if (s >> 24 == 255) {                             /* opaque run: copy */
                    int e = x + 1;
                    while (e < x1 && (src[e - x0] >> 24) == 255) e++;
                    memcpy(&dst[x], &src[x - x0], (size_t)(e - x) * sizeof *dst);
                    x = e - 1;
                    continue;
                }
                dst[x] = over(s, dst[x], keep_top);
            }
        }
    }
    return h - highest;
}

int pxtoast_draw(pxtoast_queue *q, uint32_t *px, int pitch, int w, int h)
{
    long long t0, t1;
    int rows = 0;
    if (!px || w <= 0 || h <= 0) return 0;
    t0 = mono_us();
    pthread_mutex_lock(&q->mu);
    if (q->n > 0) {
        rows = draw_stack(q, px, pitch, w, h, 1);
        t1 = mono_us();
        q->acct.draws++;
        q->acct.draw_sum_us += t1 - t0;
        if (t1 - t0 > q->acct.draw_max_us) q->acct.draw_max_us = t1 - t0;
    }
    pthread_mutex_unlock(&q->mu);
    return rows;
}

void pxtoast_draw_overlay(pxtoast_queue *q, uint32_t *px, int pitch, int w, int h)
{
    long long t0, t1;
    if (!px || w <= 0 || h <= 0) return;
    t0 = mono_us();
    pthread_mutex_lock(&q->mu);
    if (q->n > 0) {
        draw_stack(q, px, pitch, w, h, 0);
        t1 = mono_us();
        q->acct.draws++;
        q->acct.draw_sum_us += t1 - t0;
        if (t1 - t0 > q->acct.draw_max_us) q->acct.draw_max_us = t1 - t0;
    }
    pthread_mutex_unlock(&q->mu);
}

void pxtoast_set_log(void (*log)(const char *line)) { g_log = log; }

static void emit(const char *line)
{
    if (g_log) g_log(line);
    else fprintf(stderr, "%s\n", line);
}

void pxtoast_frame(pxtoast_queue *q)
{
    pxtoast_acct *a = &q->acct;
    const long long now = mono_us();
    char line[320];
    pthread_mutex_lock(&q->mu);
    if (a->last_us) {
        const long long iv = now - a->last_us;
        if (q->n > 0) {
            if (!a->active) {   /* a toast comes: the frames before it are the "without" stretch */
                long long sum = 0, mx = 0;
                int i;
                for (i = 0; i < a->ring_n; i++) {
                    sum += a->ring[i];
                    if (a->ring[i] > mx) mx = a->ring[i];
                }
                a->without_frames = (unsigned long)a->ring_n;
                a->without_avg_us = a->ring_n ? sum / a->ring_n : 0;
                a->without_max_us = mx;
                a->active = 1;
                a->with_frames = 0;
                a->with_sum_us = a->with_max_us = 0;
                a->draws = 0;
                a->draw_sum_us = a->draw_max_us = 0;
            }
            a->with_frames++;
            a->with_sum_us += iv;
            if (iv > a->with_max_us) a->with_max_us = iv;
        } else {
            if (a->ring_n < FRAME_RING) a->ring_n++;
            a->ring[a->ring_i] = (unsigned)(iv > 0xFFFFFFFFLL ? 0xFFFFFFFFu : (unsigned)iv);
            a->ring_i = (a->ring_i + 1) % FRAME_RING;
        }
    }
    if (q->n == 0 && a->active) {   /* the stack empties: the one line */
        a->active = 0;
        snprintf(line, sizeof line,
                 "[toast] with: frames=%lu interval_us avg=%lld max=%lld draw_us avg=%lld max=%lld; "
                 "without: frames=%lu interval_us avg=%lld max=%lld",
                 a->with_frames, a->with_frames ? a->with_sum_us / (long long)a->with_frames : 0LL, a->with_max_us,
                 a->draws ? a->draw_sum_us / (long long)a->draws : 0LL, a->draw_max_us, a->without_frames,
                 a->without_avg_us, a->without_max_us);
        pthread_mutex_unlock(&q->mu);
        emit(line);
        pthread_mutex_lock(&q->mu);
    }
    a->last_us = now;
    pthread_mutex_unlock(&q->mu);
}
