/* pixelado-panel: the picture, its validation and holding the one picture (see include/pixelado/panel.h). C99 with
 * POSIX threads and heap memory per picture; nothing here draws text.
 *
 * Receive path: the caller's cheap checks (the header, the file's size) run in pxpanel_receive, which then
 * hands the fd to the worker thread; the worker preads the pixels and publishes by swapping one pointer under
 * the mutex. Draw takes a reference to the published buffer under the same mutex, copies outside it, and the
 * last reader of a retired buffer frees it -- so the game's/presenter's thread waits only for a pointer swap,
 * never for a read or a megabyte-sized copy under a lock. */
#include "pixelado/panel.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FOURCC_XR24 0x34325258u   /* 'X' 'R' '2' '4' as a little-endian u32 */

struct pxpanel_buf {
    uint32_t *px;
    int w, h, refs;
    struct pxpanel_buf *next;   /* the retired list */
};

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void buf_free(pxpanel_buf *b)
{
    if (!b) return;
    free(b->px);
    free(b);
}

/* retire the published buffer (mu held): freed here when nobody draws from it, else at the last reader's drop */
static void retire(pxpanel *p, pxpanel_buf *b)
{
    if (!b) return;
    if (b->refs == 0) {
        buf_free(b);
        return;
    }
    b->next = p->old;
    p->old = b;
}

static void *panel_worker(void *arg)
{
    pxpanel *p = arg;
    for (;;) {
        int fd, w, h;
        uint32_t seq;
        size_t body, got = 0;
        uint32_t *px;
        ssize_t k;
        pthread_mutex_lock(&p->mu);
        while (p->pend_fd < 0 && !p->stop) pthread_cond_wait(&p->cv, &p->mu);
        if (p->pend_fd < 0 && p->stop) {
            pthread_mutex_unlock(&p->mu);
            return NULL;
        }
        fd = p->pend_fd;
        seq = p->pend_seq;
        w = p->pend_w;
        h = p->pend_h;
        body = p->pend_body;
        p->pend_fd = -1;
        pthread_mutex_unlock(&p->mu);

        px = malloc(body);
        if (px) {
            while (got < body) {
                k = pread(fd, (unsigned char *)px + got, body - got, (off_t)(PXPANEL_HDR + got));
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) break;
                got += (size_t)k;
            }
        }
        close(fd);
        pthread_mutex_lock(&p->mu);
        if (!px || got < body) {
            free(px);
            snprintf(p->last_why, sizeof p->last_why, "short file");
            pthread_mutex_unlock(&p->mu);
            continue;
        }
        {
            pxpanel_buf *nb = malloc(sizeof *nb);
            if (!nb) {
                free(px);
                snprintf(p->last_why, sizeof p->last_why, "no memory");
                pthread_mutex_unlock(&p->mu);
                continue;
            }
            nb->px = px;
            nb->w = w;
            nb->h = h;
            nb->refs = 0;
            nb->next = NULL;
            retire(p, p->cur);
            p->cur = nb;
            p->px = px;
            p->w = w;
            p->h = h;
            p->seq = seq;
            p->have = 1;
            p->changes++;
        }
        pthread_mutex_unlock(&p->mu);
    }
}

void pxpanel_init(pxpanel *p)
{
    memset(p, 0, sizeof *p);
    pthread_mutex_init(&p->mu, NULL);
    pthread_cond_init(&p->cv, NULL);
    p->pend_fd = -1;
    p->worker_up = pthread_create(&p->worker, NULL, panel_worker, p) == 0;
}

void pxpanel_destroy(pxpanel *p)
{
    if (p->worker_up) {
        pthread_mutex_lock(&p->mu);
        p->stop = 1;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
        pthread_join(p->worker, NULL);
    }
    pthread_mutex_lock(&p->mu);
    if (p->pend_fd >= 0) close(p->pend_fd);
    p->pend_fd = -1;
    while (p->old) {
        pxpanel_buf *next = p->old->next;
        buf_free(p->old);
        p->old = next;
    }
    buf_free(p->cur);
    p->cur = NULL;
    p->px = NULL;
    p->have = 0;
    pthread_mutex_unlock(&p->mu);
    pthread_mutex_destroy(&p->mu);
    pthread_cond_destroy(&p->cv);
}

/* the header and the size, checked in the caller's thread (microseconds): 1 when the body may be queued */
static int check_header(int fd, uint32_t seq, int w, int h, char *why, size_t why_cap)
{
    unsigned char hd[PXPANEL_HDR];
    struct stat st;
    const size_t row = (size_t)w * 4, body = row * (size_t)h;
    if (fstat(fd, &st) != 0) { snprintf(why, why_cap, "fstat failed"); return 0; }
    if (!S_ISREG(st.st_mode)) { snprintf(why, why_cap, "fd is not a regular file"); return 0; }
    if (pread(fd, hd, sizeof hd, 0) != (ssize_t)sizeof hd) { snprintf(why, why_cap, "short header"); return 0; }
    if (memcmp(hd, "PXP1", 4) != 0) { snprintf(why, why_cap, "bad magic"); return 0; }
    if (rd32(hd + 4) != PXPANEL_HDR) { snprintf(why, why_cap, "bad header size"); return 0; }
    if (rd32(hd + 8) != seq) { snprintf(why, why_cap, "seq does not match the line"); return 0; }
    if (rd32(hd + 12) != (uint32_t)w || rd32(hd + 16) != (uint32_t)h) { snprintf(why, why_cap, "size does not match the line"); return 0; }
    if (rd32(hd + 20) != row) { snprintf(why, why_cap, "bad stride"); return 0; }
    if (rd32(hd + 24) != FOURCC_XR24) { snprintf(why, why_cap, "wrong fourcc"); return 0; }
    if (rd32(hd + 28) != 0) { snprintf(why, why_cap, "bad reserved word"); return 0; }
    if (st.st_size < (off_t)(PXPANEL_HDR + body)) { snprintf(why, why_cap, "short file"); return 0; }
    return 1;
}

int pxpanel_receive(pxpanel *p, int fd, uint32_t seq, int w, int h, int panel_w, int panel_h, char *why,
                    size_t why_cap)
{
    if (!why_cap) why_cap = 1;
    why[0] = 0;
    if (fd < 0) { snprintf(why, why_cap, "no fd"); return 0; }
    if (panel_w <= 0 || panel_h <= 0) { snprintf(why, why_cap, "no second panel"); close(fd); return 0; }
    if (w < 1 || w > PXPANEL_W_MAX) { snprintf(why, why_cap, "width %d out of range", w); close(fd); return 0; }
    if (h < 1 || h > PXPANEL_H_MAX) { snprintf(why, why_cap, "height %d out of range", h); close(fd); return 0; }
    if (w != panel_w) { snprintf(why, why_cap, "width does not match the panel"); close(fd); return 0; }
    if (h != panel_h) { snprintf(why, why_cap, "height does not match the panel"); close(fd); return 0; }
    if (!check_header(fd, seq, w, h, why, why_cap)) { close(fd); return 0; }
    if (!p->worker_up) {   /* (no worker: the old synchronous read, on this thread) */
        uint32_t *px = malloc((size_t)w * (size_t)h * 4);
        size_t body = (size_t)w * (size_t)h * 4, got = 0;
        ssize_t k;
        if (px) {
            while (got < body) {
                k = pread(fd, (unsigned char *)px + got, body - got, (off_t)(PXPANEL_HDR + got));
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) break;
                got += (size_t)k;
            }
        }
        close(fd);
        if (!px || got < body) {
            free(px);
            snprintf(why, why_cap, "short file");
            return 0;
        }
        pthread_mutex_lock(&p->mu);
        {
            pxpanel_buf *nb = malloc(sizeof *nb);
            if (!nb) {
                free(px);
                pthread_mutex_unlock(&p->mu);
                snprintf(why, why_cap, "no memory");
                return 0;
            }
            nb->px = px; nb->w = w; nb->h = h; nb->refs = 0; nb->next = NULL;
            retire(p, p->cur);
            p->cur = nb; p->px = px; p->w = w; p->h = h; p->seq = seq; p->have = 1; p->changes++;
        }
        pthread_mutex_unlock(&p->mu);
        return 1;
    }
    pthread_mutex_lock(&p->mu);
    if (p->pend_fd >= 0) close(p->pend_fd);   /* (a newer line supersedes a queued one nobody read yet) */
    p->pend_fd = fd;
    p->pend_seq = seq;
    p->pend_w = w;
    p->pend_h = h;
    p->pend_body = (size_t)w * (size_t)h * 4;
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
    return 1;
}

void pxpanel_clear(pxpanel *p)
{
    pthread_mutex_lock(&p->mu);
    if (p->have) {
        retire(p, p->cur);
        p->cur = NULL;
        p->px = NULL;
        p->w = p->h = 0;
        p->have = 0;
        p->changes++;
    }
    pthread_mutex_unlock(&p->mu);
}

int pxpanel_has(pxpanel *p)
{
    int have;
    pthread_mutex_lock(&p->mu);
    have = p->have;
    pthread_mutex_unlock(&p->mu);
    return have;
}

unsigned long pxpanel_changes(pxpanel *p)
{
    unsigned long c;
    pthread_mutex_lock(&p->mu);
    c = p->changes;
    pthread_mutex_unlock(&p->mu);
    return c;
}

int pxpanel_draw(pxpanel *p, uint32_t *px, int pitch, int w, int h)
{
    pxpanel_buf *b;
    int rows, cols, y;
    if (!px || w <= 0 || h <= 0 || pitch < w) return 0;
    pthread_mutex_lock(&p->mu);
    b = p->cur;
    if (!b) {
        pthread_mutex_unlock(&p->mu);
        return 0;
    }
    b->refs++;
    rows = b->h < h ? b->h : h;
    cols = b->w < w ? b->w : w;
    pthread_mutex_unlock(&p->mu);
    for (y = 0; y < rows; y++)   /* (the copy, outside the mutex, under the reference) */
        memcpy(px + (size_t)y * (size_t)pitch, b->px + (size_t)y * (size_t)b->w, (size_t)cols * sizeof *px);
    pthread_mutex_lock(&p->mu);
    if (--b->refs == 0 && b != p->cur) {
        pxpanel_buf **link = &p->old;
        while (*link && *link != b) link = &(*link)->next;
        if (*link == b) *link = b->next;
        pthread_mutex_unlock(&p->mu);
        buf_free(b);
        return 1;
    }
    pthread_mutex_unlock(&p->mu);
    return 1;
}
