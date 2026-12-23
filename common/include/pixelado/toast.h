/* pixelado-toast: the floating notices a core draws over its game while the screen is its own (common/README.md,
 * "The channel with Party"; PA-NOTICE-007, PA-NOTICE-006).
 *
 * Party renders each toast with its own UI kit into an image and hands it over in an fd (TOAST_IMG, see
 * pixelado/partyctl.h and the fd layout below). The core copies it into its own heap memory, validates it, keeps at most
 * PXTOAST_MAX toasts (the newest at the bottom; a fourth hides the oldest at once), expires each by its own ttl on the
 * core's monotonic clock, and draws the stack bottom-left of the panel that shows it. The core draws no text.
 *
 * The fd is a memfd (an unlinked file on macOS) holding a 32-byte little-endian header then the pixels:
 *   0 "PXT1" | 4 u32 header size (32) | 8 u32 seq | 12 u32 w | 16 u32 h | 20 u32 stride (w*4) | 24 u32 fourcc
 *   (AR24) | 28 u32 0, then h rows of w 32-bit ARGB8888 pixels, PREMULTIPLIED, alpha 255 where it is opaque.
 * pxtoast_receive reads it with pread() and closes the fd always: the core never maps Party's memory.
 *
 * Threads: a queue has its own mutex. The channel's reader calls receive, tick and clear; the presenter (and the
 * loop) call draw. Every function that touches the queue takes the mutex, and none waits on a vblank, a flip or an
 * ioctl while holding it. Never copy a queue: it holds a mutex and pointers to heap memory. C99 with POSIX threads. */
#ifndef PIXELADO_TOAST_H
#define PIXELADO_TOAST_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PXTOAST_MAX 3          /* toasts on the stack */
#define PXTOAST_W_MAX 1024     /* an image's limits (the panel's size caps them further) */
#define PXTOAST_H_MAX 128
#define PXTOAST_HDR 32         /* the header's size in the fd */
#define PXTOAST_TTL_DEF 4000   /* ttl_ms 0 or missing */
#define PXTOAST_TTL_MIN 500
#define PXTOAST_TTL_MAX 12000

typedef struct pxtoast_item {
    uint32_t *px;       /* w * h premultiplied ARGB8888, heap; freed when the toast leaves */
    int w, h;
    uint32_t seq;
    int ttl_ms;
    long long shown_ms;
} pxtoast_item;

/* the measurements for the one line logged when the stack empties (see pxtoast_frame) */
typedef struct pxtoast_acct {
    unsigned long draws;                 /* draw calls while a toast was up */
    long long draw_sum_us, draw_max_us;
    unsigned long with_frames;           /* presented frames with a toast up */
    long long with_sum_us, with_max_us;  /* the present interval */
    unsigned long without_frames;        /* the frames before the toast (the last up to 600): snapshot at its start */
    long long without_avg_us, without_max_us;
    int active;                          /* a toast was up at the last frame */
    long long last_us;                   /* the previous presented frame's time, 0 none yet */
    unsigned ring[600];                  /* the intervals of the frames with no toast up */
    int ring_n, ring_i;
} pxtoast_acct;

typedef struct pxtoast_queue {
    pthread_mutex_t mu;
    pxtoast_item item[PXTOAST_MAX];   /* oldest at 0, newest at n - 1 */
    int n;
    unsigned long changes;            /* bumped at every change of the stack: a redraw is due when it moved */
    pxtoast_acct acct;
} pxtoast_queue;

void pxtoast_init(pxtoast_queue *q);
void pxtoast_destroy(pxtoast_queue *q);

/* Takes the image in fd (or -1: none) for a TOAST_IMG line with seq, w, h and ttl_ms (0 or missing: the default;
 * clamped to 500..12000) into the queue at now_ms, after the checks of the contract (the header, the size, the
 * panel's size): 1 added; 0 rejected, why says how (a fixed text). The fd is closed in every case. A fourth toast
 * evicts the oldest. */
int pxtoast_receive(pxtoast_queue *q, int fd, uint32_t seq, int w, int h, int ttl_ms, int panel_w, int panel_h,
                    long long now_ms, char *why, size_t why_cap);
/* removes the toasts whose own time is up: 1 something left */
int pxtoast_tick(pxtoast_queue *q, long long now_ms);
void pxtoast_clear(pxtoast_queue *q);
int pxtoast_count(pxtoast_queue *q);
unsigned long pxtoast_changes(pxtoast_queue *q);

/* the geometry: margin 6 px and gap 4 px, doubled (k = 2) on a panel 960 px wide or more; the newest toast sits at the
 * bottom, the others stack above it, each image at its own size (1:1). pxtoast_rows: the height from the top of the
 * highest toast to the bottom edge of a panel panel_w wide (0 when the stack is empty). */
int pxtoast_scale(int panel_w);
int pxtoast_rows(pxtoast_queue *q, int panel_w);

/* draws the stack over a w x h picture of XRGB8888 (pitch in pixels), premultiplied source-over; the picture's top
 * byte (unused in XRGB) is kept where a pixel is blended and taken from the toast where it is copied. Clipped to the
 * picture. pxtoast_draw_overlay draws onto a transparent premultiplied ARGB8888 plane:
 * the destination's alpha is blended too (over zeros it is the source). The caller clears the plane first. */
/* returns how many rows from the bottom it drew in (0: none): a core that does not redraw its whole picture each frame
 * clears them before the next one */
int pxtoast_draw(pxtoast_queue *q, uint32_t *px, int pitch, int w, int h);
void pxtoast_draw_overlay(pxtoast_queue *q, uint32_t *px, int pitch, int w, int h);

/* called once per presented frame: the present interval, and whether a toast was up. When the stack empties after
 * one or more toasts, one line is logged (pxtoast_set_log); none is logged if no toast ever came. Costs two clock
 * reads and a ring write per frame. */
void pxtoast_frame(pxtoast_queue *q);
void pxtoast_set_log(void (*log)(const char *line));   /* NULL: stderr */

#ifdef __cplusplus
}
#endif
#endif /* PIXELADO_TOAST_H */
