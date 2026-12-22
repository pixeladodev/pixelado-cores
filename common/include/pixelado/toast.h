/* pixelado-toast: the floating notices a core draws while the screen is its own (common/README.md, "The channel with
 * Party"; the drop-in plan's phase 3, PA-NOTICE-006).
 *
 * Party is the source of truth: it sends TOAST seq= text=<UTF-8> tone=info|ok|warn|error ttl_ms=<n> and TOAST_CLEAR.
 * The core keeps at most three active toasts; a fourth hides the oldest at once even when its time is not up. Each
 * expires by itself after its ttl_ms (or, when none is given, 4000 ms plus 60 ms per byte past 36, capped at 12000).
 * The stack is drawn bottom-left of the picture: margin 6 px, plate 26 px, 4 px between plates at 480p, doubled on
 * the 1024x768 class (pxhud_scale's rule). The newest toast sits at the bottom; older ones stack above it. The plate
 * is opaque night.950 with a 1 px frame and text in the tone's ink (info accent.light, ok good, warn warn, error bad),
 * the text is Geist Sans 16 px baked in toast_font.h (alpha 4 bpp; missing glyphs fall back to U+FFFD).
 *
 * Nothing here allocates and nothing takes input: C99, a caller-owned queue and the caller's clock. */
#ifndef PIXELADO_TOAST_H
#define PIXELADO_TOAST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PXTOAST_MAX 3
#define PXTOAST_TEXT_MAX 256

typedef enum {
    PXTOAST_INFO = 0,
    PXTOAST_OK = 1,
    PXTOAST_WARN = 2,
    PXTOAST_ERROR = 3
} pxtoast_tone;

typedef struct {
    char text[PXTOAST_TEXT_MAX];   /* UTF-8, already translated and with the names resolved by Party */
    pxtoast_tone tone;
    int ttl_ms;
    long long shown_ms;
} pxtoast_item;

typedef struct {
    pxtoast_item item[PXTOAST_MAX];   /* oldest at 0, newest at n - 1 */
    int n;
} pxtoast_queue;

/* the plan's duration: 4000 ms + 60 ms per byte over 36, at most 12000 ms */
int pxtoast_duration_ms(const char *text);

/* the wire tone (info|ok|warn|error) and back; an unknown name yields def */
pxtoast_tone pxtoast_tone_from(const char *name, pxtoast_tone def);
const char *pxtoast_tone_name(pxtoast_tone tone);

void pxtoast_clear(pxtoast_queue *q);
/* adds a toast shown at now_ms (empty text: ignored, returns 0); a fourth evicts the oldest. 1: added */
int pxtoast_push(pxtoast_queue *q, const char *text, pxtoast_tone tone, int ttl_ms, long long now_ms);
/* removes the toasts whose own time is up; 1: something changed */
int pxtoast_tick(pxtoast_queue *q, long long now_ms);
int pxtoast_count(const pxtoast_queue *q);

/* the geometry in pixels for a picture w wide (k = 1 at 480p, 2 at the 1024 class) */
int pxtoast_scale(int w);
int pxtoast_plate_height(int w);
int pxtoast_rows(int w);   /* room three stacked plates take (they sit margin px above the bottom edge) */

/* draws the active toasts over a w x h picture (32-bit XRGB pixels, pitch in pixels), clipped to it. Nothing is
 * drawn outside the picture; a plate wider than the picture is clipped at the right margin. */
void pxtoast_draw(uint32_t *px, int pitch, int w, int h, const pxtoast_queue *q);

#ifdef __cplusplus
}
#endif
#endif /* PIXELADO_TOAST_H */
