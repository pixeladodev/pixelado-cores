/* The picture. On the handhelds (kms): DRM master on the card with the two panels (the RG DS's DSI-1 and DSI-2, the
 * top one named by BANANADS_TOP, as BananaDS's frontend_kms finds them), the game on one panel, scaled to fit
 * keeping its aspect ratio (default) or by a whole number (2x on a 640x480 panel, 4x on 1024x768), centred; the card on
 * the other. Frames go to the screen by page flips through three dumb buffers (the newest frame waits for the next
 * flip: never a tear, never a wait). The presenter thread below renders the newest frame and owns the buffers, the
 * flips and their events, so the emu loop only copies the frame and goes on. Each output row is built once in a cached
 * line and copied to the dumb buffer (write-combined memory, never read back), with the HUD and the toasts blended in
 * a cached shadow. The modes stay as they are; closing the device gives everything back.
 * On muOS (fbdev, the H700: no DRM): the same scaling on the one panel of /dev/fb0 (XRGB8888), double buffered with
 * FBIOPAN_DISPLAY where the driver has the room, presented by the same thread so the emu loop keeps its rate; the mode
 * and the frame as found are saved on open and handed back on close (the .muxapp path does not restore the framebuffer,
 * MUOS-APPS §7.6). While Party has the screen, nothing is presented (dropped); repaint draws the last frame again.
 * Elsewhere (null): the same scaling into memory, for tests (--dump-frame). */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "px.h"

#include "pixelado/hud.h"
#include "pixelado/panel.h"
#include "pixelado/partyctl.h"
#include "pixelado/toast.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef PX_HAVE_KMS
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#endif

#ifdef PX_HAVE_FBDEV
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#endif

static int g_kms;                 /* 1: kms, 0: null */
static int g_ceded;               /* Party has the screen: no present until it gives it back */
#ifdef PX_HAVE_FBDEV
static int g_fbdev;               /* 1: fbdev (muOS) */
#endif
static int g_W = 640, g_H = 480;  /* the panels' size */
static int g_game = 0;            /* the game's panel (0 top, 1 bottom) */
static int g_npanels = 2;
static uint16_t *g_frame;         /* the last frame, as the core gave it */
static int g_fw, g_fh;
static int g_k = 1, g_ox, g_oy;   /* the whole-number scale, and where the picture starts */
static int g_ow, g_oh;            /* the picture's size on the panel */
static int g_scale = 1;           /* PX_SCALE_INTEGER 0, PX_SCALE_FIT 1 (default), PX_SCALE_STRETCH 2 */
static uint16_t g_xmap[4096], g_ymap[4096];
static uint32_t g_lut[65536];
static uint32_t g_line[4096];     /* a cached output row: built once, copied to every row that repeats it */
static uint32_t *g_view;          /* cached shadow of the panel: rendered and blended here, then copied to the target */
static int g_view_dirty;          /* the shadow needs a full clear (a repaint, or a changed layout) */
static int g_view_trows;          /* rows from the bottom the shadow's last frame has toasts in */
static px_canvas g_card;
static uint32_t *g_null_game;     /* null: the game panel as it would be shown */
static int g_hud_on, g_hud_fps = -1;   /* Pixelado's HUD (px_video_hud) and the rate it shows */
static int g_hud_items = PXHUD_ITEM_FPS, g_hud_column;   /* hud.items (1: FPS alone, until Party sends it) and hud.column */
static int g_hud_cpu = -1, g_hud_gpu = -1, g_hud_bat = -1;   /* hud.cpu/gpu/bat: whole units, -1 unknown */
static pxtoast_queue *g_toasts;        /* Party's floating notices (px_party_toasts): the channel fills it, the loop and the presenter draw it (own lock) */
static pxpanel *g_panel;               /* Party's picture for the second panel (px_party_panel): the channel fills it */
static int g_panel_show;               /* show that picture there instead of the card (px_video_panel_show, under pr_mu) */
static unsigned long g_panel_seen;     /* the presenter's last applied change (the presenter thread only) */
static void panel_service(void);       /* (below, with the presenter: applies a changed picture to the second panel) */
static void second_apply(void);        /* the second panel as it should now show (the presenter thread only) */

static void pr_lock(void);
static void pr_unlock(void);
static void pr_lock_idle(void);

static void lut_init(void)
{
    uint32_t i;
    for (i = 0; i < 65536; i++) {
        const uint32_t r = (i >> 11) & 31, g = (i >> 5) & 63, b = i & 31;
        g_lut[i] = 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
    }
}

static void clear(uint32_t *dst, int pitch, uint32_t col)
{
    int y, x;
    for (y = 0; y < g_H; y++)
        for (x = 0; x < g_W; x++) dst[(size_t)y * (size_t)pitch + x] = col;
}

/* Fit: the largest size that fits the panel keeping the game's own aspect ratio (a GBA's 3:2), centred. Integer: the
 * largest whole number. Stretch: the whole panel, the aspect ratio not kept. All are nearest-neighbour from one table
 * per axis, taken from the middle of each destination pixel, so source pixels are spread as evenly as the ratio
 * allows and pixel art stays crisp. */
static void layout(void)
{
    if (g_fw <= 0 || g_fh <= 0) return;
    if (g_scale == PX_SCALE_STRETCH) {
        g_ow = g_W;
        g_oh = g_H;
    } else if (g_scale == PX_SCALE_FIT) {
        if ((long)g_W * g_fh <= (long)g_H * g_fw) {
            g_ow = g_W;
            g_oh = (int)((long)g_W * g_fh / g_fw);
        } else {
            g_oh = g_H;
            g_ow = (int)((long)g_H * g_fw / g_fh);
        }
    } else {
        int kx = g_W / g_fw, ky = g_H / g_fh;
        g_k = kx < ky ? kx : ky;
        if (g_k < 1) g_k = 1;
        g_ow = g_fw * g_k;
        g_oh = g_fh * g_k;
    }
    if (g_ow < 1) g_ow = 1;
    if (g_oh < 1) g_oh = 1;
    if (g_ow > g_W) g_ow = g_W;
    if (g_oh > g_H) g_oh = g_H;
    g_ox = (g_W - g_ow) / 2;
    g_oy = (g_H - g_oh) / 2;
    {
        int i;
        for (i = 0; i < g_ow; i++) g_xmap[i] = (uint16_t)(((2L * i + 1) * g_fw) / (2L * g_ow));
        for (i = 0; i < g_oh; i++) g_ymap[i] = (uint16_t)(((2L * i + 1) * g_fh) / (2L * g_oh));
    }
}

/* a mode the core does not know is fit (the default) */
void px_video_scale_set(int mode)
{
    if (mode != PX_SCALE_INTEGER && mode != PX_SCALE_STRETCH) mode = PX_SCALE_FIT;
    if (mode == g_scale) return;
    pr_lock_idle();   /* the presenter reads the layout while it renders */
    g_scale = mode;
    layout();
    g_view_dirty = 1;   /* the borders change: the shadow is cleared before it is drawn on again */
    pr_unlock();
}
int px_video_scale_get(void) { return g_scale; }

/* black rows y0..y1-1 of a cached picture */
static void clear_rows(uint32_t *dst, int pitch, int y0, int y1)
{
    int y, x;
    for (y = y0; y < y1; y++)
        for (x = 0; x < g_W; x++) dst[(size_t)y * (size_t)pitch + (size_t)x] = 0xFF000000u;
}

/* the HUD over the game's picture just drawn; the toasts go over the picture as well, bottom-left, never on the HUD's
 * corner or band (toast.h's geometry). Both blend in cached memory (the shadow, or a grab's buffer) */
static int hud_over(uint32_t *dst, int pitch, int fbdev, int hud_on, const pxhud_values *v)
{
    if (hud_on) {
        if (fbdev) pxhud_draw_corner(dst, pitch, g_W, g_H, v);
        else {
            const pxhud_box video = { g_ox, g_oy, g_ow, g_oh };
            pxhud_draw_band(dst, pitch, g_W, g_H, video, v);
        }
    }
    return pxtoast_draw(g_toasts, dst, pitch, g_W, g_H);
}

/* the HUD as the shadow last drew it: when it changes, the band the old HUD covered is cleared first (the game
 * picture redrawn over it covers the video area, but a chip that shrank or moved leaves its old plate on the black
 * borders, where nothing redraws it). Only in render_shadow, which only the presenter (or the null loop) calls */
static struct {
    int valid, on, fbdev, box_x, box_y, box_w, rows;
    pxhud_values v;
} g_hud_prev;

static void clear_rect(uint32_t *dst, int pitch, int x0, int y0, int x1, int y1)
{
    int y, x;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_W) x1 = g_W;
    if (y1 > g_H) y1 = g_H;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) dst[(size_t)y * (size_t)pitch + (size_t)x] = 0xFF000000u;
}

static void hud_snapshot(pxhud_values *v)
{
    v->system = "GBA";
    v->fps_x10 = g_hud_fps;
    v->items = g_hud_items;
    v->column = g_hud_column;
    v->cpu_c = g_hud_cpu;
    v->gpu_c = g_hud_gpu;
    v->bat_c = g_hud_bat;
}

/* the game's picture (src, g_fw wide, packed) into a cached buffer (pitch in pixels): each output row is built once in
 * g_line and copied to every output row that repeats it, so the destination is never read */
static void draw_game(uint32_t *dst, int pitch, const uint16_t *src)
{
    int y = 0, x;
    if (!src || g_ow > 4096 || g_oh <= 0) return;
    while (y < g_oh) {
        const int sy = g_ymap[y];
        const uint16_t *s = src + (size_t)sy * (size_t)g_fw;
        for (x = 0; x < g_ow; x++) g_line[x] = g_lut[s[g_xmap[x]]];
        do {
            uint32_t *d = dst + (size_t)(g_oy + y) * (size_t)pitch + g_ox;
            memcpy(d, g_line, (size_t)g_ow * 4);
            y++;
        } while (y < g_oh && g_ymap[y] == sy);
    }
}

/* the panel's shadow: the borders are kept black between frames, the stale toast rows are cleared before the next
 * game picture is drawn over them, then the HUD and the toasts blend here (cached memory) */
static void render_shadow(const uint16_t *src, int hud_on, const pxhud_values *hud_v, int fbdev)
{
    pxhud_box hud_box;
    int hud_rows = 0, hud_changed = 0;
    if (!src || !g_view || g_ow > 4096 || g_oh <= 0) return;
    if (fbdev) { hud_box.x = 0; hud_box.y = 0; hud_box.w = g_W; hud_box.h = g_H; }
    else { hud_box.x = g_ox; hud_box.y = g_oy; hud_box.w = g_ow; hud_box.h = g_oh; }
    if (hud_on) hud_rows = pxhud_band_rows(hud_box.w, hud_box.h, hud_v->items, hud_v->column);
    hud_changed = !g_hud_prev.valid || g_hud_prev.on != hud_on || g_hud_prev.fbdev != fbdev ||
                  g_hud_prev.box_x != hud_box.x || g_hud_prev.box_y != hud_box.y || g_hud_prev.box_w != hud_box.w ||
                  g_hud_prev.rows != hud_rows || g_hud_prev.v.fps_x10 != hud_v->fps_x10 ||
                  g_hud_prev.v.items != hud_v->items || g_hud_prev.v.column != hud_v->column ||
                  g_hud_prev.v.cpu_c != hud_v->cpu_c || g_hud_prev.v.gpu_c != hud_v->gpu_c || g_hud_prev.v.bat_c != hud_v->bat_c;
    if (g_view_dirty) {
        clear(g_view, g_W, 0xFF000000u);
        g_view_dirty = 0;
    } else if (hud_changed && g_hud_prev.valid && g_hud_prev.on && g_hud_prev.rows > 0) {
        clear_rect(g_view, g_W, g_hud_prev.box_x, g_hud_prev.box_y, g_hud_prev.box_x + g_hud_prev.box_w,
                   g_hud_prev.box_y + g_hud_prev.rows);   /* what the old HUD covered, before the game redraws it */
        if (g_view_trows > 0) {
            int y0 = g_H - g_view_trows;
            if (y0 < 0) y0 = 0;
            clear_rows(g_view, g_W, y0, g_H);
        }
    } else if (g_view_trows > 0) {
        int y0 = g_H - g_view_trows;
        if (y0 < 0) y0 = 0;
        clear_rows(g_view, g_W, y0, g_H);
    }
    g_view_trows = 0;
    draw_game(g_view, g_W, src);
    g_hud_prev.valid = 1;
    g_hud_prev.on = hud_on;
    g_hud_prev.fbdev = fbdev;
    g_hud_prev.box_x = hud_box.x;
    g_hud_prev.box_y = hud_box.y;
    g_hud_prev.box_w = hud_box.w;
    g_hud_prev.rows = hud_rows;
    g_hud_prev.v = *hud_v;
    g_view_trows = hud_over(g_view, g_W, fbdev, hud_on, hud_v);
}

#if defined(PX_HAVE_KMS) || defined(PX_HAVE_FBDEV)
/* the shadow into the panel's buffer: write-combined on the handhelds, so only memcpy into it, never a read */
static void copy_view(uint32_t *dst, int pitch)
{
    int y;
    if (!g_view || !dst) return;
    if (pitch == g_W) {
        memcpy(dst, g_view, (size_t)g_W * (size_t)g_H * 4);
        return;
    }
    for (y = 0; y < g_H; y++)
        memcpy(dst + (size_t)y * (size_t)pitch, g_view + (size_t)y * (size_t)g_W, (size_t)g_W * 4);
}
#endif

/* a fresh cached copy of the panel (a grab): black borders, the game, the HUD and the toasts */
static void render_fresh(uint32_t *dst, int pitch, const uint16_t *src, int hud_on, const pxhud_values *hud_v, int fbdev)
{
    clear(dst, pitch, 0xFF000000u);
    draw_game(dst, pitch, src);
    hud_over(dst, pitch, fbdev, hud_on, hud_v);
}

/* ======================================== fbdev (muOS) ======================================== */
#ifdef PX_HAVE_FBDEV
static struct {
    int fd;
    int w, h, bpp, line;
    size_t map_size;
    uint8_t *map;
    int can_pan;
    int pan_y;                       /* the buffer not on screen: the next frame goes here */
    struct fb_var_screeninfo saved_var;
    int have_saved;
    uint8_t *saved_frame;
    size_t saved_len;
} fbd = {.fd = -1};

/* hand the panel back as found: the frontend's paused frame, its mode and its pan */
static void fbdev_close(void)
{
    if (fbd.map && fbd.saved_frame && fbd.saved_len) memcpy(fbd.map, fbd.saved_frame, fbd.saved_len);
    if (fbd.fd >= 0 && fbd.have_saved) {
        struct fb_var_screeninfo var = fbd.saved_var;
        int crt = 0;
        ioctl(fbd.fd, FBIOPUT_VSCREENINFO, &var);
        ioctl(fbd.fd, FBIO_WAITFORVSYNC, &crt);   /* (best-effort: some drivers lack it) */
    }
    if (fbd.map) munmap(fbd.map, fbd.map_size);
    if (fbd.fd >= 0) close(fbd.fd);
    free(fbd.saved_frame);
    memset(&fbd, 0, sizeof fbd);
    fbd.fd = -1;
}

static int fbdev_open(const px_video_cfg *cfg)
{
    const char *dev = getenv("PIXELADO_CORE_FB");
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    size_t visible;
    int shown;
    (void)cfg;
    fbd.fd = open(dev && *dev ? dev : "/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fbd.fd < 0) { px_log("[fbdev] no framebuffer device (%s)", strerror(errno)); return 0; }
    if (ioctl(fbd.fd, FBIOGET_VSCREENINFO, &var) < 0 || ioctl(fbd.fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        px_log("[fbdev] geometry ioctl (%s)", strerror(errno));
        return 0;
    }
    fbd.w = (int)var.xres;
    fbd.h = (int)var.yres;
    fbd.bpp = (int)var.bits_per_pixel;
    fbd.line = (int)fix.line_length;
    if (fbd.w <= 0 || fbd.h <= 0 || fbd.bpp != 32 || fbd.line < fbd.w * 4) {
        px_log("[fbdev] unsupported panel %dx%d at %d bpp (line %d)", fbd.w, fbd.h, fbd.bpp, fbd.line);
        return 0;
    }
    fbd.map_size = fix.smem_len > 0 ? (size_t)fix.smem_len : (size_t)fbd.line * (size_t)var.yres_virtual;
    fbd.map = mmap(NULL, fbd.map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fbd.fd, 0);
    if (fbd.map == MAP_FAILED) {
        fbd.map = NULL;
        px_log("[fbdev] mmap (%s)", strerror(errno));
        return 0;
    }
    fbd.can_pan = var.yres_virtual >= 2 * (unsigned)fbd.h;
    fbd.saved_var = var;
    fbd.have_saved = 1;
    /* the frontend's paused frame (both pages) and mode, restored on close */
    visible = var.yres_virtual > 0 ? (size_t)fbd.line * (size_t)var.yres_virtual : fbd.map_size;
    fbd.saved_len = visible < fbd.map_size ? visible : fbd.map_size;
    fbd.saved_frame = malloc(fbd.saved_len);
    if (fbd.saved_frame) memcpy(fbd.saved_frame, fbd.map, fbd.saved_len);
    shown = var.yoffset >= (unsigned)fbd.h ? fbd.h : 0;
    fbd.pan_y = fbd.can_pan ? (shown == 0 ? fbd.h : 0) : 0;
    g_W = fbd.w;
    g_H = fbd.h;
    g_npanels = 1;   /* (one panel: no second panel to offer Party) */
    px_log("[fbdev] panel %dx%d, %d bpp, line %d, pan %s", fbd.w, fbd.h, fbd.bpp, fbd.line,
           fbd.can_pan ? "yes" : "no");
    return 1;
}

/* the frame, scaled, into the back buffer, then shown with FBIOPAN_DISPLAY (which returns at the panel's vsync). Only
 * the presenter's thread calls it (see below). */
static void fbdev_present(const uint16_t *src, int hud_on, const pxhud_values *hud_v)
{
    const int off = fbd.can_pan ? fbd.pan_y : 0;
    uint32_t *dst = (uint32_t *)(void *)(fbd.map + (size_t)off * (size_t)fbd.line);
    render_shadow(src, hud_on, hud_v, 1);
    copy_view(dst, fbd.line / 4);
    if (fbd.can_pan) {
        struct fb_var_screeninfo var;
        if (ioctl(fbd.fd, FBIOGET_VSCREENINFO, &var) == 0) {
            var.yoffset = (uint32_t)off;
            if (ioctl(fbd.fd, FBIOPAN_DISPLAY, &var) == 0 || ioctl(fbd.fd, FBIOPUT_VSCREENINFO, &var) == 0)
                fbd.pan_y = off == 0 ? fbd.h : 0;
        }
    }
}
#endif /* PX_HAVE_FBDEV */

/* ======================================== the presenter ========================================
 * Both handheld backends present on this thread: on muOS FBIOPAN_DISPLAY returns at the panel's vsync, and on KMS the
 * 240x160 -> 640x426 render into the write-combined dumb buffer cost the emu loop 7-8 ms a frame. The loop only copies
 * the frame into the handover slot and signals; this thread renders the newest frame and presents it, and a frame not
 * yet shown when the next one comes is dropped. On KMS it owns the render, the HUD, the three game buffers' states
 * (k_front, k_pend, k_queued), the page flips and their events while it runs.
 * The lock covers the handover, the flags, and what the thread reads that the loop may change (the layout, the HUD, the
 * buffers' borders); the render and the present run without it. Party's drop waits for a present to end, marks the
 * presenter dropped (it does no KMS ioctl until take_master) and repaint is a flag as before. Joined on close. */
static struct {
    pthread_t th;
    int up;                  /* started, to be joined on close */
    int stop, busy, dropped, pending, repaint, service, have_last, panel_dirty;
    int test_ms;             /* the null test (--test-present-ms): each present sleeps this long, nothing else */
    uint16_t *slot;          /* the handover: the loop writes it (w*h, packed) */
    uint16_t *last;          /* the frame on the panel: the thread renders it again on a repaint */
    int stat_on;
    long long stat_sum, stat_max;   /* the presenter's present time (--stats) */
} pr;
static pthread_mutex_t pr_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pr_cv = PTHREAD_COND_INITIALIZER;     /* the thread: a frame, a repaint, the screen back, a stop */
static pthread_cond_t pr_idle = PTHREAD_COND_INITIALIZER;   /* the loop: the thread is not presenting */

static void pr_lock(void) { pthread_mutex_lock(&pr_mu); }
static void pr_unlock(void) { pthread_mutex_unlock(&pr_mu); }
/* the lock, and no present in progress: the caller may change what the thread reads */
static void pr_lock_idle(void)
{
    pthread_mutex_lock(&pr_mu);
    while (pr.busy) pthread_cond_wait(&pr_idle, &pr_mu);
}

#ifdef PX_HAVE_KMS
static void kms_present(const uint16_t *src, int hud_on, const pxhud_values *hud_v);
static void kms_service(void);
static void kms_repaint(const uint16_t *src, int hud_on, const pxhud_values *hud_v);
#endif

static void present_frame(const uint16_t *src, int hud_on, const pxhud_values *hud_v)
{
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {
        fbdev_present(src, hud_on, hud_v);
        return;
    }
#endif
#ifdef PX_HAVE_KMS
    if (g_kms) {
        kms_present(src, hud_on, hud_v);
        return;
    }
#endif
    (void)src;
    (void)hud_on;
    (void)hud_v;
    if (pr.test_ms > 0) {
        struct timespec t = {pr.test_ms / 1000, (long)(pr.test_ms % 1000) * 1000000L};
        nanosleep(&t, NULL);
    }
}

static void *pr_run(void *arg)
{
    (void)arg;
    pr_lock();
    for (;;) {
        while (!pr.stop && (pr.dropped || !(pr.pending || pr.repaint || pr.service || pr.panel_dirty)))
            pthread_cond_wait(&pr_cv, &pr_mu);
        if (pr.stop) break;
        {
            const int pending = pr.pending, repaint = pr.repaint, service = pr.service, panel_dirty = pr.panel_dirty;
            if (panel_dirty) pr.panel_dirty = 0;
            const int stats_on = pr.stat_on;
            int present, mode_repaint = 0;
            const uint16_t *src;
            (void)mode_repaint;
            long long t0 = 0, dt = 0;
            const int on = g_hud_on;
            pxhud_values hv;
            hud_snapshot(&hv);
            if (pending) {   /* the newest frame: it becomes the one on the panel, its old buffer the handover */
                uint16_t *t = pr.last;
                pr.last = pr.slot;
                pr.slot = t;
                pr.pending = 0;
                pr.have_last = 1;
            }
            if (repaint) {   /* Party drew over the panel: the shadow starts clean and the panel is modeset again */
                pr.repaint = 0;
                g_view_dirty = 1;
                mode_repaint = 1;
            }
            if (service) pr.service = 0;
            src = pr.last;
            present = pending || repaint;
            if (!present && !service && !panel_dirty) continue;
            pr.busy = 1;
            pr_unlock();
            if (stats_on) t0 = px_now_us();
            if (present) {
#ifdef PX_HAVE_KMS
                if (g_kms && mode_repaint) kms_repaint(src, on, &hv);
                else
#endif
                    present_frame(src, on, &hv);
            } else {
#ifdef PX_HAVE_KMS
                if (g_kms) kms_service();
#endif
            }
            if (panel_dirty || present || service) panel_service();   /* (Party's picture on the second panel, from here) */
            if (stats_on) dt = px_now_us() - t0;
            pr_lock();
            if (stats_on) {
                pr.stat_sum += dt;
                if (dt > pr.stat_max) pr.stat_max = dt;
            }
            pr.busy = 0;
            pthread_cond_broadcast(&pr_idle);
        }
    }
    pr_unlock();
    return NULL;
}

/* the lock held: the handover for a frame of n pixels (a new layout) */
static int pr_resize(size_t n)
{
    free(pr.slot);
    free(pr.last);
    pr.slot = malloc(n * 2);
    pr.last = malloc(n * 2);
    pr.pending = 0;
    pr.have_last = 0;
    return pr.slot && pr.last;
}

/* the presenter runs on KMS, on muOS (fbdev), and in the null test that asks for a blocking present */
static int pr_wanted(const px_video_cfg *cfg)
{
#ifdef PX_HAVE_KMS
    if (g_kms) return 1;
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) return 1;
#endif
    return cfg->test_present_ms > 0;
}
static int pr_test_ms(const px_video_cfg *cfg)
{
#ifdef PX_HAVE_KMS
    if (g_kms) return 0;
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) return 0;
#endif
    return cfg->test_present_ms;
}

static int pr_start(int test_ms)
{
    pr.test_ms = test_ms;
    pr.stop = 0;
    if (pthread_create(&pr.th, NULL, pr_run, NULL) != 0) {
        px_log("[video] no presenter thread");
        return 0;
    }
    pr.up = 1;
    return 1;
}

static void pr_stop(void)
{
    if (!pr.up) return;
    pr_lock();
    pr.stop = 1;
    pthread_cond_broadcast(&pr_cv);
    pr_unlock();
    pthread_join(pr.th, NULL);
    pr.up = 0;
    free(pr.slot);
    free(pr.last);
    pr.slot = pr.last = NULL;
    pr.pending = pr.repaint = pr.service = pr.have_last = pr.busy = pr.dropped = pr.panel_dirty = 0;
}

/* Party's picture is up and wanted on the second panel (g_panel_show under pr_mu; the picture under its own) */
static int panel_showing(void)
{
    int show;
    if (!g_panel) return 0;
    pr_lock();
    show = g_panel_show;
    pr_unlock();
    return show && pxpanel_has(g_panel);
}

/* the presenter thread: a changed picture goes to the second panel's scanout buffer from here, never the game's.
 * Also when only the show flag moved (same picture back up after our own pause): the changes counter alone
 * misses that, so the wanted state is part of what counts as seen. */
static int g_panel_show_seen = -1;
static void panel_service(void)
{
    unsigned long ch;
    int show;
    if (!g_panel) return;
    ch = pxpanel_changes(g_panel);
    pr_lock();
    show = g_panel_show;
    pr_unlock();
    if (ch == g_panel_seen && show == g_panel_show_seen) return;
    g_panel_seen = ch;
    g_panel_show_seen = show;
    second_apply();
}

#ifndef PX_HAVE_KMS
static void second_apply(void) {}   /* (null/fbdev: the second panel is what grab/dump hand out, drawn there) */
#endif

void px_video_panel_show(int on)
{
    pr_lock();
    if (g_panel_show == (on != 0)) {
        pr_unlock();
        return;
    }
    g_panel_show = on != 0;
    pr.panel_dirty = 1;
    pthread_cond_signal(&pr_cv);
    pr_unlock();
}

int px_video_second_panel(int *w, int *h)
{
    int two;
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) two = 0;
    else
#endif
        two = g_npanels == 2;
    if (w) *w = g_W;
    if (h) *h = g_H;
    return two;
}

void px_video_stats(int on)
{
    pr_lock();
    pr.stat_on = on != 0;
    pr_unlock();
}
void px_video_stats_take(long long *sum_us, long long *max_us)
{
    pr_lock();
    *sum_us = pr.stat_sum;
    *max_us = pr.stat_max;
    pr.stat_sum = pr.stat_max = 0;
    pr_unlock();
}

void px_video_hud(int on)
{
    pr_lock();
    g_hud_on = on != 0;
    pr_unlock();
}
void px_video_hud_fps(int fps_x10)
{
    pr_lock();
    g_hud_fps = fps_x10;
    pr_unlock();
}
/* Party's HUD keys (common/README.md, "Pixelado's HUD"): kept here only, never saved; the presenter reads them
 * under pr_mu with every present. hud_temp kind: 0 CPU, 1 GPU, 2 battery; value < 0: unknown (no chip) */
void px_video_hud_items(int items)
{
    pr_lock();
    g_hud_items = items & PXHUD_ITEMS_ALL;
    pr_unlock();
}
void px_video_hud_column(int column)
{
    pr_lock();
    g_hud_column = column != 0;
    pr_unlock();
}
void px_video_hud_temp(int kind, int value)
{
    pr_lock();
    if (kind == 0) g_hud_cpu = value;
    else if (kind == 1) g_hud_gpu = value;
    else if (kind == 2) g_hud_bat = value;
    pr_unlock();
}

/* ======================================== kms ======================================== */
#ifdef PX_HAVE_KMS
typedef struct kpanel {
    uint32_t conn, crtc;
    drmModeModeInfo mode;
    char name[32];
} kpanel;
typedef struct kbuf {
    uint32_t handle, pitch, fb;
    uint64_t size;
    uint8_t *map;
} kbuf;
#define NGB 3
static int kfd = -1;
static kpanel kp[2];
static kbuf gbuf[NGB], cbuf;
static int k_front = -1, k_pend = -1, k_queued = -1;

/* the card canvas into the second panel's buffer (the presenter thread, or card_commit with it idle) */
static void copy_card_to_cbuf(void)
{
    int y;
    if (!cbuf.map)
        return;
    for (y = 0; y < g_H; y++)
        memcpy(cbuf.map + (size_t)y * cbuf.pitch, g_card.px + (size_t)y * (size_t)g_W, (size_t)g_W * 4);
}

/* the second panel as it should now show (the presenter thread only): Party's picture when one is up and wanted,
 * else the core's own card. The copy into the scanout buffer happens here, off the game's thread */
static void second_apply(void)
{
    if (!g_kms || g_npanels != 2 || g_ceded) return;
    if (panel_showing() && pxpanel_draw(g_panel, (uint32_t *)(void *)cbuf.map, (int)(cbuf.pitch / 4), g_W, g_H))
        return;
    copy_card_to_cbuf();
}

static int mkbuf(kbuf *b)
{
    struct drm_mode_create_dumb c;
    struct drm_mode_map_dumb m;
    uint32_t handles[4] = {0}, pitches[4] = {0}, offsets[4] = {0};
    memset(&c, 0, sizeof c);
    c.width = (uint32_t)g_W;
    c.height = (uint32_t)g_H;
    c.bpp = 32;
    if (drmIoctl(kfd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return 0;
    b->handle = c.handle;
    b->pitch = c.pitch;
    b->size = c.size;
    handles[0] = c.handle;
    pitches[0] = c.pitch;
    if (drmModeAddFB2(kfd, (uint32_t)g_W, (uint32_t)g_H, 0x34325258u /* XR24 */, handles, pitches, offsets, &b->fb, 0))
        return 0;
    memset(&m, 0, sizeof m);
    m.handle = c.handle;
    if (drmIoctl(kfd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return 0;
    b->map = mmap(NULL, (size_t)c.size, PROT_READ | PROT_WRITE, MAP_SHARED, kfd, (off_t)m.offset);
    if (b->map == MAP_FAILED) { b->map = NULL; return 0; }
    clear((uint32_t *)(void *)b->map, (int)(b->pitch / 4), 0xFF000000u);
    return 1;
}

static void freebuf(kbuf *b)
{
    struct drm_mode_destroy_dumb d;
    if (b->map) munmap(b->map, (size_t)b->size);
    if (b->fb) drmModeRmFB(kfd, b->fb);
    if (b->handle) {
        memset(&d, 0, sizeof d);
        d.handle = b->handle;
        drmIoctl(kfd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
    }
    memset(b, 0, sizeof *b);
}

static int find_panels(const char *top)
{
    drmModeRes *res = drmModeGetResources(kfd);
    struct { kpanel q; int top; } f[2];
    uint32_t used = 0;
    int i, n = 0;
    char type[32];
    const char *dash;
    if (!res) return 0;
    /* the connector type to look for: the top's name without its number ("DSI-2": DSI) */
    snprintf(type, sizeof type, "%s", top);
    dash = strrchr(type, '-');
    if (dash) type[dash - type] = 0;
    memset(f, 0, sizeof f);
    for (i = 0; i < res->count_connectors && n < 2; i++) {
        drmModeConnector *c = drmModeGetConnector(kfd, res->connectors[i]);
        const char *tn;
        int m, e, j;
        if (!c) continue;
        tn = drmModeGetConnectorTypeName(c->connector_type);
        if (tn && !strcmp(tn, type) && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
            kpanel q;
            memset(&q, 0, sizeof q);
            /* the kernel command line's mode (video=<connector>:<mode>) first, then the panel's preferred one */
            q.mode = c->modes[0];
            for (m = 0; m < c->count_modes; m++)
                if (c->modes[m].type & DRM_MODE_TYPE_PREFERRED) { q.mode = c->modes[m]; break; }
            for (m = 0; m < c->count_modes; m++)
                if (c->modes[m].type & DRM_MODE_TYPE_USERDEF) { q.mode = c->modes[m]; break; }
            for (e = 0; e < c->count_encoders && !q.crtc; e++) {
                drmModeEncoder *enc = drmModeGetEncoder(kfd, c->encoders[e]);
                if (!enc) continue;
                for (j = 0; j < res->count_crtcs && !q.crtc; j++)
                    if ((enc->possible_crtcs & (1u << j)) && !(used & (1u << j))) {
                        q.crtc = res->crtcs[j];
                        used |= 1u << j;
                    }
                drmModeFreeEncoder(enc);
            }
            snprintf(q.name, sizeof q.name, "%s-%u", tn, c->connector_type_id);
            q.conn = c->connector_id;
            if (q.crtc) {
                f[n].q = q;
                f[n].top = !strcmp(q.name, top);
                n++;
            }
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    if (n == 0) return 0;
    if (n == 2) {
        /* the top panel: the named connector, else the second one (as banana-ui and BananaDS) */
        if (!f[0].top && !f[1].top) { kpanel t = f[0].q; f[0].q = f[1].q; f[1].q = t; }
        else if (f[1].top) { kpanel t = f[0].q; f[0].q = f[1].q; f[1].q = t; }
        if (f[0].q.mode.hdisplay != f[1].q.mode.hdisplay || f[0].q.mode.vdisplay != f[1].q.mode.vdisplay)
            px_log("[kms] the panels differ (%dx%d, %dx%d): the card follows the game's size", f[0].q.mode.hdisplay,
                   f[0].q.mode.vdisplay, f[1].q.mode.hdisplay, f[1].q.mode.vdisplay);
    }
    kp[0] = f[0].q;
    kp[1] = f[n == 2 ? 1 : 0].q;
    g_npanels = n;
    return 1;
}

static int game_i(void) { return g_npanels == 2 ? g_game : 0; }

/* what another program may have left on our panels (Party's menu, a frontend before us): every plane upright, and
 * the planes other than the primary ones off on our CRTCs (a legacy modeset only sets the primary) */
static void planes_clean(void)
{
    drmModePlaneRes *pr;
    uint32_t j;
    drmSetClientCap(kfd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    pr = drmModeGetPlaneResources(kfd);
    if (!pr) return;
    for (j = 0; j < pr->count_planes; j++) {
        drmModePlane *pl = drmModeGetPlane(kfd, pr->planes[j]);
        drmModeObjectProperties *pp = drmModeObjectGetProperties(kfd, pr->planes[j], DRM_MODE_OBJECT_PLANE);
        uint64_t type = 1;   /* (DRM_PLANE_TYPE_PRIMARY when it doesn't say) */
        uint32_t i;
        for (i = 0; pp && i < pp->count_props; i++) {
            drmModePropertyRes *prop = drmModeGetProperty(kfd, pp->props[i]);
            if (!prop) continue;
            if (!strcmp(prop->name, "rotation") && pp->prop_values[i] != 1 /* DRM_MODE_ROTATE_0 */)
                drmModeObjectSetProperty(kfd, pr->planes[j], DRM_MODE_OBJECT_PLANE, prop->prop_id, 1);
            if (!strcmp(prop->name, "type")) type = pp->prop_values[i];
            drmModeFreeProperty(prop);
        }
        if (pl && type != 1 && pl->crtc_id && (pl->crtc_id == kp[0].crtc || pl->crtc_id == kp[1].crtc))
            drmModeSetPlane(kfd, pl->plane_id, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        if (pp) drmModeFreeObjectProperties(pp);
        if (pl) drmModeFreePlane(pl);
    }
    drmModeFreePlaneResources(pr);
}

static int setcrtc(int panel, uint32_t fb)
{
    return drmModeSetCrtc(kfd, kp[panel].crtc, fb, 0, 0, &kp[panel].conn, 1, &kp[panel].mode);
}

static void on_flip(int fd, unsigned seq, unsigned sec, unsigned usec, void *data)
{
    (void)fd; (void)seq; (void)sec; (void)usec; (void)data;
    if (k_pend >= 0) k_front = k_pend;
    k_pend = -1;
}

static void k_events(int wait_ms)
{
    struct pollfd p = {kfd, POLLIN, 0};
    drmEventContext ev;
    memset(&ev, 0, sizeof ev);
    ev.version = 2;
    ev.page_flip_handler = on_flip;
    while (poll(&p, 1, wait_ms) > 0 && (p.revents & POLLIN)) {
        drmHandleEvent(kfd, &ev);
        wait_ms = 0;
    }
}

static void k_flip_queued(void)
{
    if (k_pend >= 0 || k_queued < 0) return;
    if (drmModePageFlip(kfd, kp[game_i()].crtc, gbuf[k_queued].fb, DRM_MODE_PAGE_FLIP_EVENT, NULL) == 0) {
        k_pend = k_queued;
        k_queued = -1;
    } else if (errno != EBUSY) {
        /* (a flip refused for another reason: shown by a modeset, once) */
        setcrtc(game_i(), gbuf[k_queued].fb);
        k_front = k_queued;
        k_queued = -1;
    }
}

/* the flips' events and a rendered frame waiting for the next flip (the presenter's thread only, while it runs) */
static void kms_service(void)
{
    k_events(0);
    k_flip_queued();
}

/* the newest frame into a free dumb buffer and a page flip (the presenter's thread only) */
static void kms_present(const uint16_t *src, int hud_on, const pxhud_values *hud_v)
{
    int t;
    k_events(0);
    t = k_queued;
    if (t < 0) {
        int i;
        for (i = 0; i < NGB; i++)
            if (i != k_front && i != k_pend) { t = i; break; }
    }
    if (t < 0) return;   /* (can't happen with three buffers) */
    render_shadow(src, hud_on, hud_v, 0);
    copy_view((uint32_t *)(void *)gbuf[t].map, (int)(gbuf[t].pitch / 4));
    k_queued = t;
    k_flip_queued();
}

/* after Party had the screen: our planes and modeset back, the last frame rendered again (the presenter's thread) */
static void kms_repaint(const uint16_t *src, int hud_on, const pxhud_values *hud_v)
{
    int t = k_front >= 0 ? k_front : 0;
    k_pend = k_queued = -1;
    planes_clean();
    render_shadow(src, hud_on, hud_v, 0);
    copy_view((uint32_t *)(void *)gbuf[t].map, (int)(gbuf[t].pitch / 4));
    if (setcrtc(game_i(), gbuf[t].fb)) px_log("[kms] repaint: the game panel (%s)", strerror(errno));
    k_front = t;
    second_apply();   /* (the last picture Party gave is up again on the second panel, or the card) */
    if (g_panel) g_panel_seen = pxpanel_changes(g_panel);
    if (g_npanels == 2 && setcrtc(1 - game_i(), cbuf.fb))
        px_log("[kms] repaint: the card panel (%s)", strerror(errno));
}

static int kms_take(int ms)
{
    long long end = px_now_ms() + ms;
    for (;;) {
        if (drmSetMaster(kfd) == 0) return 1;
        if (px_now_ms() >= end) return 0;
        {
            struct timespec t = {0, 10000000};
            nanosleep(&t, NULL);
        }
    }
}

static int kms_open(const px_video_cfg *cfg)
{
    const char *dev = getenv("PIXELADO_CORE_DRI");
    int i;
    kfd = open(dev && *dev ? dev : "/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (kfd < 0) { px_log("[kms] no DRM device (%s)", strerror(errno)); return 0; }
    /* (Party let go of master before starting us; a moment in case it is still doing so) */
    if (!kms_take(2000)) px_log("[kms] no DRM master yet (%s): trying anyway", strerror(errno));
    if (!find_panels(cfg->top && *cfg->top ? cfg->top : "DSI-2")) { px_log("[kms] no panel"); return 0; }
    g_W = kp[0].mode.hdisplay;
    g_H = kp[0].mode.vdisplay;
    for (i = 0; i < NGB; i++)
        if (!mkbuf(&gbuf[i])) { px_log("[kms] no buffers (%s)", strerror(errno)); return 0; }
    if (g_npanels == 2 && !mkbuf(&cbuf)) { px_log("[kms] no card buffer (%s)", strerror(errno)); return 0; }
    planes_clean();
    if (setcrtc(game_i(), gbuf[0].fb)) { px_log("[kms] the game panel's modeset failed (%s)", strerror(errno)); return 0; }
    k_front = 0;
    k_pend = k_queued = -1;
    if (g_npanels == 2 && setcrtc(1 - game_i(), cbuf.fb)) px_log("[kms] the card panel's modeset failed (%s)", strerror(errno));
    px_log("[kms] %s %dx%d (game on the %s panel, %s), %s %dx%d", kp[0].name, kp[0].mode.hdisplay, kp[0].mode.vdisplay,
           g_game ? "bottom" : "top", kp[game_i()].name, kp[1].name, kp[1].mode.hdisplay, kp[1].mode.vdisplay);
    return 1;
}

static void kms_close(void)
{
    int i;
    if (kfd < 0) return;
    if (k_pend >= 0) k_events(50);
    for (i = 0; i < NGB; i++) freebuf(&gbuf[i]);
    freebuf(&cbuf);
    drmDropMaster(kfd);
    close(kfd);
    kfd = -1;
}
#endif /* PX_HAVE_KMS */

/* ======================================== the frontend's side ======================================== */
static void toast_log(const char *line) { px_log("%s", line); }

int px_video_open(const px_video_cfg *cfg)
{
    lut_init();
    g_toasts = px_party_toasts();
    pxtoast_set_log(toast_log);
    g_panel = px_party_panel();
    g_panel_show = 0;
    g_panel_seen = pxpanel_changes(g_panel);
    g_game = cfg->game_panel ? 1 : 0;
    g_kms = 0;
#ifdef PX_HAVE_FBDEV
    g_fbdev = 0;
#endif
#ifdef PX_HAVE_KMS
    if (!cfg->kind || !strcmp(cfg->kind, "kms")) {
        if (!kms_open(cfg)) return 0;
        g_kms = 1;
    }
#else
    if (cfg->kind && !strcmp(cfg->kind, "kms")) { px_log("[video] this build has no kms"); return 0; }
#endif
#ifdef PX_HAVE_FBDEV
    if (!g_kms && (!cfg->kind || !strcmp(cfg->kind, "fbdev"))) {
        if (!fbdev_open(cfg)) { fbdev_close(); return 0; }
        g_fbdev = 1;
    }
#endif
    if (!g_kms
#ifdef PX_HAVE_FBDEV
        && !g_fbdev
#endif
    ) {
        g_W = cfg->null_w > 0 ? cfg->null_w : 640;
        g_H = cfg->null_h > 0 ? cfg->null_h : 480;
        g_npanels = cfg->null_panels == 1 ? 1 : 2;   /* (null: two panels as on the handheld, unless a test says one) */
        g_null_game = calloc((size_t)g_W * (size_t)g_H, 4);
        if (!g_null_game) return 0;
        clear(g_null_game, g_W, 0xFF000000u);
        px_log("[video] null, panels %dx%d", g_W, g_H);
    }
    g_card.w = g_W;
    g_card.h = g_H;
    g_card.pitch = g_W;
    g_card.px = calloc((size_t)g_W * (size_t)g_H, 4);
    if (!g_card.px) return 0;
    if (g_null_game) {
        g_view = g_null_game;   /* null: the picture as the panel would have it is the cached shadow */
    } else {
        g_view = malloc((size_t)g_W * (size_t)g_H * 4);
        if (!g_view) return 0;
        clear(g_view, g_W, 0xFF000000u);
    }
    g_view_dirty = 0;
    g_view_trows = 0;
    if (pr_wanted(cfg) && !pr_start(pr_test_ms(cfg))) {
        px_video_close();
        return 0;
    }
    return 1;
}

void px_video_close(void)
{
    pr_stop();   /* (joined before the panel is handed back and the buffers freed) */
#ifdef PX_HAVE_KMS
    if (g_kms) kms_close();
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {
        fbdev_close();
        g_fbdev = 0;
    }
#endif
    if (g_view && g_view != g_null_game) free(g_view);
    free(g_null_game);
    free(g_card.px);
    free(g_frame);
    g_null_game = NULL;
    g_card.px = NULL;
    g_view = NULL;
    g_frame = NULL;
    g_view_trows = 0;
    g_view_dirty = 0;
}

void px_video_frame(const uint16_t *src, int w, int h, int pitch)
{
    int y;
    if (!src || w <= 0 || h <= 0) return;
    pxtoast_tick(g_toasts, px_now_ms());
    pxtoast_frame(g_toasts);
    if (w != g_fw || h != g_fh || !g_frame) {
        pr_lock_idle();   /* the presenter reads the layout and the buffers: not while it presents */
        free(g_frame);
        g_frame = malloc((size_t)w * (size_t)h * 2);
        if (g_frame) {
            g_fw = w;
            g_fh = h;
            layout();
            g_view_dirty = 1;   /* every pixel rewritten before the next present */
            if (pr.up) pr_resize((size_t)w * (size_t)h);
        }
        pr_unlock();
        if (!g_frame) return;
        px_log("[video] the game is %dx%d, shown %dx%d at %d,%d (%s)", w, h, g_ow, g_oh, g_ox, g_oy, g_scale == PX_SCALE_STRETCH ? "stretch" : g_scale == PX_SCALE_FIT ? "fit" : "integer");
    }
    for (y = 0; y < h; y++) memcpy(g_frame + (size_t)y * (size_t)w, src + (size_t)y * (size_t)pitch, (size_t)w * 2);
    if (pr.up) {   /* the presenter renders and presents it; a frame not shown yet is dropped if it is behind */
        if (!g_ceded || g_kms) {   /* (on KMS the live menu keeps the latest frame for the repaint) */
            pr_lock();
            if (pr.slot) {
                memcpy(pr.slot, g_frame, (size_t)w * (size_t)h * 2);
                pr.pending = 1;
                pthread_cond_signal(&pr_cv);
            }
            pr_unlock();
        }
        return;
    }
    if (g_ceded) return;   /* (the live menu: the game keeps its frames, Party's menu is on the panels) */
    { pxhud_values hv; hud_snapshot(&hv); render_shadow(g_frame, g_hud_on, &hv, 0); }   /* (g_view is g_null_game on the null backend) */
}

px_canvas *px_video_card(void) { return &g_card; }

void px_video_card_commit(void)
{
#ifdef PX_HAVE_KMS
    if (g_kms) {
        const int showing = panel_showing();   /* (Party's picture owns the second panel's buffer then) */
        pr_lock_idle();   /* the presenter is not using the card panel; no write while Party has it */
        if (!showing && !g_ceded && g_npanels == 2 && cbuf.map)
            copy_card_to_cbuf();
        pr_unlock();
        return;
    }
#endif
    if (g_ceded) return;
}

void px_video_service(void)
{
#ifdef PX_HAVE_KMS
    if (g_kms) {
        pr_lock();   /* the presenter owns the events and flips while it runs */
        if (!pr.dropped && !g_ceded) {
            pr.service = 1;
            pthread_cond_signal(&pr_cv);
        }
        pr_unlock();
        return;
    }
#endif
    if (g_ceded) return;
}

void px_video_panel_size(int *w, int *h)
{
    *w = g_W;
    *h = g_H;
}

int px_video_grab(int panel, uint32_t *dst, int w, int h)
{
    if (w != g_W || h != g_H) return 0;
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {
        pr_lock_idle();
        { pxhud_values hv; hud_snapshot(&hv); render_fresh(dst, w, g_frame, g_hud_on, &hv, 1); }
        pr_unlock();
        return 1;
    }
#endif
    if (panel == g_game && !g_kms && g_null_game) {   /* (null: the picture as the panel would have it) */
        memcpy(dst, g_null_game, (size_t)w * (size_t)h * 4);
    } else if (panel != g_game && panel_showing()) {
        pxpanel_draw(g_panel, dst, w, w, h);   /* (the second panel as shown: Party's picture) */
    } else if (panel == g_game || (g_kms && g_npanels < 2)) {
#ifdef PX_HAVE_KMS
        if (g_kms) {
            pr_lock_idle();
            { pxhud_values hv; hud_snapshot(&hv); render_fresh(dst, w, g_frame, g_hud_on, &hv, 0); }
            pr_unlock();
        } else
#endif
            { pxhud_values hv; hud_snapshot(&hv); render_fresh(dst, w, g_frame, g_hud_on, &hv, 0); }
    } else
        memcpy(dst, g_card.px, (size_t)w * (size_t)h * 4);
    return 1;
}

int px_video_drop_master(void)
{
#ifdef PX_HAVE_KMS
    if (g_kms) {
        /* the presenter is idle and marked dropped before DRM master goes: no KMS ioctl of it until take_master */
        pr_lock_idle();
        pr.dropped = 1;
        pr.service = 0;
        if (k_pend >= 0) k_events(50);   /* (the last flip done first: Party copies what is on screen) */
        if (drmDropMaster(kfd) != 0) {
            pr.dropped = 0;
            pthread_cond_signal(&pr_cv);
            pr_unlock();
            return 0;
        }
        g_ceded = 1;
        pr_unlock();
        return 1;
    }
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {
        pr_lock_idle();    /* Party draws on the panel while it has the screen: no present from now on */
        pr.dropped = 1;
        g_ceded = 1;
        pr_unlock();
        return 1;
    }
#endif
    g_ceded = 1;
    return 1;
}

int px_video_take_master(int ms)
{
#ifdef PX_HAVE_KMS
    if (g_kms) {
        if (!kms_take(ms)) return 0;   /* (the presenter stays dropped until master is ours again) */
        pr_lock();
        g_ceded = 0;
        pr.dropped = 0;
        pr.repaint = 1;   /* (Party's buffers are on the CRTCs: nothing is flipped before our modeset) */
        pthread_cond_signal(&pr_cv);
        pr_unlock();
        return 1;
    }
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {
        pr_lock();
        pr.dropped = 0;
        g_ceded = 0;
        pthread_cond_signal(&pr_cv);
        pr_unlock();
        return 1;
    }
#endif
    (void)ms;
    g_ceded = 0;
    return 1;
}

void px_video_repaint(void)
{
#ifdef PX_HAVE_KMS
    if (g_kms) {
        /* Party had its own buffers on the CRTCs: the presenter modesets ours back (only if master is back), with the
         * card as it is now (what changed in it while Party had the screen was not copied) */
        px_video_card_commit();
        pr_lock();
        if (!pr.dropped) {
            pr.repaint = 1;
            pthread_cond_signal(&pr_cv);
        }
        pr_unlock();
        return;
    }
#endif
#ifdef PX_HAVE_FBDEV
    if (g_fbdev) {   /* the presenter draws the frame again (and clears the borders) once the screen is ours */
        pr_lock();
        pr.repaint = 1;
        pthread_cond_signal(&pr_cv);
        pr_unlock();
    }
#endif
}

static int dump_panel_ppm(const char *path, int panel)
{
    FILE *f = fopen(path, "wb");
    uint32_t *buf;
    int i;
    if (!f) return 0;
    buf = malloc((size_t)g_W * (size_t)g_H * 4);
    if (!buf) { fclose(f); return 0; }
    px_video_grab(panel, buf, g_W, g_H);
    fprintf(f, "P6\n%d %d\n255\n", g_W, g_H);
    for (i = 0; i < g_W * g_H; i++) {
        unsigned char p[3] = {(unsigned char)(buf[i] >> 16), (unsigned char)(buf[i] >> 8), (unsigned char)buf[i]};
        fwrite(p, 1, 3, f);
    }
    free(buf);
    fclose(f);
    return 1;
}

int px_video_dump_ppm(const char *path) { return dump_panel_ppm(path, g_game); }
int px_video_dump_second_ppm(const char *path) { return dump_panel_ppm(path, 1 - g_game); }
