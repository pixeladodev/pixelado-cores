/* pixelado-panel: the picture Party draws on a core's second panel (workspace/reviews/2026-12-27-panel-contract.md;
 * PA-GAME-031). Party renders the second panel with its own UI kit and hands it over in an fd (PANEL_IMG, see
 * pixelado/partyctl.h and the fd layout below). The core copies it into its own heap memory, validates it, keeps the
 * one picture (a newer one replaces it whole) and shows it until the next one or a PANEL_CLEAR. The core draws
 * nothing of its own over it: when no picture is up (or Party is gone) the core's own card shows instead.
 *
 * The fd is a memfd (an unlinked file on macOS) holding a 32-byte little-endian header then the pixels:
 *   0 "PXP1" | 4 u32 header size (32) | 8 u32 seq | 12 u32 w | 16 u32 h | 20 u32 stride (w*4) | 24 u32 fourcc
 *   (XR24) | 28 u32 0, then h rows of w 32-bit XRGB8888 pixels. w and h must equal the second panel's size
 *   (the PANEL line's), seq must match the PANEL_IMG line's, the file must hold every byte.
 *
 * Threads: pxpanel_receive (the channel's reader) only checks the header and hands the fd to the panel's own
 * worker thread, which reads the pixels, validates and publishes by swapping one pointer under the mutex;
 * pxpanel_draw (the presenter's) copy runs outside that mutex under a reference, so the game's thread never
 * waits on more than the pointer swap. pxpanel_clear is the same swap-out. Never copy a panel: it holds a
 * mutex and a pointer to heap memory. C99 with POSIX threads. */
#ifndef PIXELADO_PANEL_H
#define PIXELADO_PANEL_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PXPANEL_W_MAX 4096     /* an image's limits (the panel's size caps them further: the picture is the panel) */
#define PXPANEL_H_MAX 4096
#define PXPANEL_HDR 32         /* the header's size in the fd */

typedef struct pxpanel_buf pxpanel_buf;   /* one published picture (its pixels, size and reader count; see panel.c) */

/* the one picture up: its pixels (w * h XRGB8888, heap; freed when it is replaced or cleared), its size and seq.
 * px/w/h/seq mirror the published picture for inspection; the authoritative buffer is cur (panel.c). */
typedef struct pxpanel {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint32_t *px;
    int w, h;
    uint32_t seq;
    int have;
    unsigned long changes;    /* bumped at every change of the picture: a redraw is due when it moved */
    struct pxpanel_buf *cur;  /* the published picture (refcounted; px above mirrors it) */
    struct pxpanel_buf *old;  /* retired pictures still being drawn from, freed at their last reader */
    int pend_fd;              /* the worker's next picture (-1: none) */
    uint32_t pend_seq;
    int pend_w, pend_h;
    size_t pend_body;
    pthread_t worker;
    int worker_up, stop;
    char last_why[96];        /* the last async drop's reason (a body that came up short) */
} pxpanel;

void pxpanel_init(pxpanel *p);
void pxpanel_destroy(pxpanel *p);

/* Takes the image in fd (or -1: none) for a PANEL_IMG line with seq, w, h into the panel: the header and the
 * size are checked here and now (why says how when rejected, the previous picture stays); the pixels are read
 * by the panel's worker and published whole. 1: queued; 0: rejected. The fd is closed in every case (by the
 * worker once queued). */
int pxpanel_receive(pxpanel *p, int fd, uint32_t seq, int w, int h, int panel_w, int panel_h, char *why,
                    size_t why_cap);
void pxpanel_clear(pxpanel *p);
int pxpanel_has(pxpanel *p);
unsigned long pxpanel_changes(pxpanel *p);

/* copies the picture (clipped) over a w x h picture of XRGB8888 (pitch in pixels): 1 drawn, 0 none up. The
 * copy runs outside the panel's mutex under a reference to the published buffer. */
int pxpanel_draw(pxpanel *p, uint32_t *px, int pitch, int w, int h);

#ifdef __cplusplus
}
#endif
#endif
