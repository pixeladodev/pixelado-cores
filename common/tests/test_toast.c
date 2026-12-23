/* test_toast: the toast queue without a display, and the channel's TOAST_IMG path over a real socketpair.
 *   The queue: receive (each rejection of the contract, with its fd closed and no descriptor left open), the
 *   three-deep stack, the ttl clamp, expiry, clear, the change counter, the geometry at 640x480 and 1024x768, blend
 *   exactness, clipping, the overlay plane, the row count, and the one log line when the stack empties.
 *   The channel (px_party_open / px_party_poll on one end, a scripted Party on the other): a line split in pieces,
 *   two toasts in one read, an fd on a line that is not an image, an image sent as a pipe, an image line with no fd,
 *   more fds than the core keeps, a close in the middle of a line. A pipe's read end sees EOF once the core has
 *   closed its copy, which is how closure is checked.
 * Usage: test_toast */
#include "pixelado/partyctl.h"
#include "pixelado/toast.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define AR24 0x34325241u   /* 'A' 'R' '2' '4' as a little-endian u32 */

static long long mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* how many descriptors are open (for the leak checks) */
static int open_fds(void) {
    int fd, n = 0;
    for (fd = 0; fd < 256; fd++)
        if (fcntl(fd, F_GETFD) != -1) n++;
    return n;
}

static int is_closed(int fd) { return fcntl(fd, F_GETFD) == -1 && errno == EBADF; }

/* a pipe's read end: 1 once the writer is gone (EOF), 0 while it is still open */
static int at_eof(int r) {
    char c;
    const int f = fcntl(r, F_GETFL);
    fcntl(r, F_SETFL, f | O_NONBLOCK);
    return read(r, &c, 1) == 0;
}

static void put32(unsigned char *p, uint32_t v) {
    p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; p[3] = (v >> 24) & 255;
}

/* the fields of an image file; each can be broken on purpose. body: how many pixel bytes are written */
typedef struct {
    uint32_t seq, w, h, stride, fourcc, hsize;
    const char *magic;
    size_t body;
} spec;

static spec good(uint32_t seq, int w, int h) {
    spec s;
    s.seq = seq; s.w = (uint32_t)w; s.h = (uint32_t)h; s.stride = (uint32_t)w * 4; s.fourcc = AR24;
    s.hsize = 32; s.magic = "PXT1"; s.body = (size_t)w * (size_t)h * 4;
    return s;
}

/* an unlinked temporary file holding the header and the pixels: its fd, positioned at 0 */
static int write_image(const spec *s, const uint32_t *px) {
    const char *dir = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    char path[512];
    unsigned char hd[32];
    const size_t total = (size_t)s->w * (size_t)s->h * 4;
    int fd;
    snprintf(path, sizeof path, "%s/pxt-XXXXXX", dir);
    fd = mkstemp(path);
    if (fd < 0) { perror("mkstemp"); exit(2); }
    unlink(path);
    memset(hd, 0, sizeof hd);
    memcpy(hd, s->magic, 4);
    put32(hd + 4, s->hsize);
    put32(hd + 8, s->seq);
    put32(hd + 12, s->w);
    put32(hd + 16, s->h);
    put32(hd + 20, s->stride);
    put32(hd + 24, s->fourcc);
    if (write(fd, hd, sizeof hd) != (ssize_t)sizeof hd) { perror("write"); exit(2); }
    if (s->body && write(fd, px, s->body < total ? s->body : total) < 0) { perror("write"); exit(2); }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

static uint32_t *solid(int w, int h, uint32_t col) {
    uint32_t *p = malloc((size_t)w * (size_t)h * 4);
    int i;
    for (i = 0; i < w * h; i++) p[i] = col;
    return p;
}

static uint32_t *black(int w, int h) { return calloc((size_t)w * (size_t)h, 4); }

static uint32_t at(const uint32_t *buf, int pitch, int x, int y) { return buf[(size_t)y * (size_t)pitch + (size_t)x]; }

/* ---------------------------------------------------------------- the queue */
static void test_contract(void) {
    pxtoast_queue q;
    char why[128];
    uint32_t *px = solid(40, 12, 0xFF102030u);
    int pfd[2], before, i;
    pxtoast_init(&q);
    {
        spec s = good(1, 40, 12);
        int fd = write_image(&s, px);
        CHECK(pxtoast_receive(&q, fd, 1, 40, 12, 0, 640, 480, 1000, why, sizeof why) == 1);
        CHECK(pxtoast_count(&q) == 1);
        CHECK(q.item[0].seq == 1 && q.item[0].w == 40 && q.item[0].h == 12);
        CHECK(q.item[0].px[0] == 0xFF102030u);
        CHECK(is_closed(fd));
    }
    before = open_fds();
    CHECK(pxtoast_receive(&q, -1, 2, 40, 12, 0, 640, 480, 1000, why, sizeof why) == 0);
    CHECK(strstr(why, "no fd") != NULL);
    CHECK(pipe(pfd) == 0);
    CHECK(pxtoast_receive(&q, pfd[0], 2, 40, 12, 0, 640, 480, 1000, why, sizeof why) == 0);
    CHECK(strstr(why, "regular") != NULL);
    CHECK(is_closed(pfd[0]));
    close(pfd[1]);

    {
        static const char *names[] = {
            "wrong seq", "short file", "bad stride", "wrong fourcc", "bad magic", "bad header size",
            "too wide", "too tall", "wider than the panel", "taller than the panel", "r above a (handled below)"
        };
        spec cases[10];
        int pw[10], ph[10];
        cases[0] = good(9, 40, 12);                          pw[0] = 640; ph[0] = 480;   /* header seq 9, line seq 2 */
        cases[1] = good(2, 40, 12); cases[1].body = 100;     pw[1] = 640; ph[1] = 480;   /* short */
        cases[2] = good(2, 40, 12); cases[2].stride = 156;   pw[2] = 640; ph[2] = 480;
        cases[3] = good(2, 40, 12); cases[3].fourcc = 0x34325258u; pw[3] = 640; ph[3] = 480;   /* XR24 */
        cases[4] = good(2, 40, 12); cases[4].magic = "PXT2"; pw[4] = 640; ph[4] = 480;
        cases[5] = good(2, 40, 12); cases[5].hsize = 64;     pw[5] = 640; ph[5] = 480;
        cases[6] = good(2, 1025, 4);                         pw[6] = 2000; ph[6] = 480;
        cases[7] = good(2, 4, 129);                          pw[7] = 640; ph[7] = 480;
        cases[8] = good(2, 700, 4);                          pw[8] = 640; ph[8] = 480;
        cases[9] = good(2, 4, 100);                          pw[9] = 640; ph[9] = 60;
        for (i = 0; i < 10; i++) {
            uint32_t *big = solid(1100, 130, 0xFF000000u);
            const int fd = write_image(&cases[i], big);
            const int ok = pxtoast_receive(&q, fd, 2, (int)cases[i].w, (int)cases[i].h, 0, pw[i], ph[i], 1000, why,
                                           sizeof why);
            if (ok) fprintf(stderr, "  accepted but should not be: %s\n", names[i]);
            CHECK(!ok);
            CHECK(is_closed(fd));
            free(big);
        }
    }
    CHECK(pxtoast_count(&q) == 1);
    CHECK(open_fds() == before);   /* the rejections leaked nothing */
    /* r, g, b above a: clamped, not rejected */
    {
        uint32_t *c = solid(4, 2, 0x0AFF0000u);   /* a 10, r 255 */
        spec s = good(3, 4, 2);
        int fd = write_image(&s, c);
        CHECK(pxtoast_receive(&q, fd, 3, 4, 2, 0, 640, 480, 1000, why, sizeof why) == 1);
        CHECK(q.item[q.n - 1].px[0] == 0x0A0A0000u);
        free(c);
    }
    CHECK(open_fds() == before);
    free(px);
    pxtoast_destroy(&q);
}

static void test_stack_ttl(void) {
    pxtoast_queue q;
    char why[128];
    uint32_t *px = solid(8, 4, 0xFF334455u);
    unsigned long c0;
    uint32_t s;
    pxtoast_init(&q);
    for (s = 1; s <= 4; s++) {
        spec sp = good(s, 8, 4);
        CHECK(pxtoast_receive(&q, write_image(&sp, px), s, 8, 4, 0, 640, 480, 1000 + (long long)s, why, sizeof why) == 1);
    }
    CHECK(pxtoast_count(&q) == 3);
    CHECK(q.item[0].seq == 2 && q.item[1].seq == 3 && q.item[2].seq == 4);   /* the oldest hidden at once */
    /* seq 2 was shown at 1002 with the default 4000 ms */
    CHECK(!pxtoast_tick(&q, 5001));
    CHECK(pxtoast_tick(&q, 5002));
    CHECK(pxtoast_count(&q) == 2 && q.item[0].seq == 3);
    pxtoast_clear(&q);
    CHECK(pxtoast_count(&q) == 0);
    /* the ttl clamp: 100 -> 500, 99999 -> 12000, 0 -> 4000 */
    {
        spec sp = good(10, 8, 4);
        CHECK(pxtoast_receive(&q, write_image(&sp, px), 10, 8, 4, 100, 640, 480, 0, why, sizeof why) == 1);
        CHECK(q.item[0].ttl_ms == 500);
        CHECK(!pxtoast_tick(&q, 499));
        CHECK(pxtoast_tick(&q, 500));
    }
    {
        spec sp = good(11, 8, 4);
        CHECK(pxtoast_receive(&q, write_image(&sp, px), 11, 8, 4, 99999, 640, 480, 0, why, sizeof why) == 1);
        CHECK(q.item[0].ttl_ms == 12000);
        pxtoast_clear(&q);
    }
    {
        spec sp = good(12, 8, 4);
        CHECK(pxtoast_receive(&q, write_image(&sp, px), 12, 8, 4, 0, 640, 480, 0, why, sizeof why) == 1);
        CHECK(q.item[0].ttl_ms == 4000);
        CHECK(!pxtoast_tick(&q, 3999));
        CHECK(pxtoast_tick(&q, 4000));
    }
    /* the change counter: moves with every change and not otherwise */
    c0 = pxtoast_changes(&q);
    {
        spec sp = good(13, 8, 4);
        CHECK(pxtoast_receive(&q, write_image(&sp, px), 13, 8, 4, 0, 640, 480, 0, why, sizeof why) == 1);
    }
    CHECK(pxtoast_changes(&q) == c0 + 1);
    CHECK(!pxtoast_tick(&q, 1));
    CHECK(pxtoast_changes(&q) == c0 + 1);
    pxtoast_clear(&q);
    CHECK(pxtoast_changes(&q) == c0 + 2);
    pxtoast_clear(&q);   /* empty: no change */
    CHECK(pxtoast_changes(&q) == c0 + 2);
    free(px);
    pxtoast_destroy(&q);
}

static void test_geometry(void) {
    pxtoast_queue q;
    char why[128];
    uint32_t *red = solid(100, 20, 0xFFFF0000u), *blue = solid(100, 12, 0xFF0000FFu);
    uint32_t *red1 = solid(640, 10, 0xFF00FF00u);
    uint32_t *px;
    spec a = good(1, 100, 20), b = good(2, 100, 12), w = good(3, 640, 10);
    pxtoast_init(&q);

    /* 640x480 (k = 1): red (oldest) then blue (newest, at the bottom): blue rows 462..473 at x 6..105, red rows 438..457
     * (a gap of 4), the margin 6 on the left and below */
    CHECK(pxtoast_receive(&q, write_image(&a, red), 1, 100, 20, 0, 640, 480, 0, why, sizeof why) == 1);
    CHECK(pxtoast_receive(&q, write_image(&b, blue), 2, 100, 12, 0, 640, 480, 0, why, sizeof why) == 1);
    px = black(640, 480);
    pxtoast_draw(&q, px, 640, 640, 480);
    CHECK(at(px, 640, 6, 462) == 0xFF0000FFu);
    CHECK(at(px, 640, 105, 473) == 0xFF0000FFu);
    CHECK(at(px, 640, 6, 461) == 0);
    CHECK(at(px, 640, 106, 462) == 0);
    CHECK(at(px, 640, 6, 474) == 0);
    CHECK(at(px, 640, 5, 462) == 0);
    CHECK(at(px, 640, 6, 458) == 0);
    CHECK(at(px, 640, 6, 457) == 0xFFFF0000u);
    CHECK(at(px, 640, 6, 438) == 0xFFFF0000u);
    CHECK(at(px, 640, 6, 437) == 0);
    CHECK(pxtoast_rows(&q, 640) == 6 + 20 + 12 + 4);   /* 42: from row 438 to the bottom edge */
    free(px);
    pxtoast_clear(&q);

    /* the scale: k = 2 from 960 px wide */
    CHECK(pxtoast_scale(640) == 1 && pxtoast_scale(959) == 1 && pxtoast_scale(960) == 2 && pxtoast_scale(1024) == 2);
    /* 1024x768 (k = 2): margin 12, gap 8. Blue at rows 744..755, red at 716..735 */
    CHECK(pxtoast_receive(&q, write_image(&a, red), 1, 100, 20, 0, 1024, 768, 0, why, sizeof why) == 1);
    CHECK(pxtoast_receive(&q, write_image(&b, blue), 2, 100, 12, 0, 1024, 768, 0, why, sizeof why) == 1);
    px = black(1024, 768);
    pxtoast_draw(&q, px, 1024, 1024, 768);
    CHECK(at(px, 1024, 12, 744) == 0xFF0000FFu);
    CHECK(at(px, 1024, 12, 743) == 0);
    CHECK(at(px, 1024, 12, 755) == 0xFF0000FFu);
    CHECK(at(px, 1024, 12, 756) == 0);
    CHECK(at(px, 1024, 12, 716) == 0xFFFF0000u);
    CHECK(at(px, 1024, 12, 715) == 0);
    CHECK(pxtoast_rows(&q, 1024) == 12 + 20 + 12 + 8);   /* 52 */
    free(px);
    pxtoast_clear(&q);

    /* clipping: a toast as wide as the panel is cut at the right edge, the picture's last column included */
    CHECK(pxtoast_receive(&q, write_image(&w, red1), 3, 640, 10, 0, 640, 480, 0, why, sizeof why) == 1);
    px = black(640, 480);
    pxtoast_draw(&q, px, 640, 640, 480);
    CHECK(at(px, 640, 639, 464) == 0xFF00FF00u);
    CHECK(at(px, 640, 5, 464) == 0);
    free(px);
    pxtoast_clear(&q);

    /* the rows of an empty stack: none */
    CHECK(pxtoast_rows(&q, 640) == 0);
    free(red);
    free(blue);
    free(red1);
    pxtoast_destroy(&q);
}

static void test_blend(void) {
    pxtoast_queue q;
    char why[128];
    uint32_t *half = solid(4, 4, 0x80808080u);
    spec a = good(1, 4, 4);
    uint32_t *c;
    pxtoast_init(&q);
    /* a 50% white over XRGB 0x00103050: each channel 128 + (d * 127 + 127) / 255 (d 16 -> 8, 48 -> 24, 80 -> 40);
     * the top byte of the picture is kept. The toast sits at (6, 6) on a 16x16 picture */
    CHECK(pxtoast_receive(&q, write_image(&a, half), 1, 4, 4, 0, 640, 480, 0, why, sizeof why) == 1);
    c = solid(16, 16, 0x00103050u);
    pxtoast_draw(&q, c, 16, 16, 16);
    CHECK(at(c, 16, 6, 6) == 0x008898A8u);
    CHECK(at(c, 16, 9, 9) == 0x008898A8u);
    CHECK(at(c, 16, 5, 6) == 0x00103050u);
    CHECK(at(c, 16, 10, 6) == 0x00103050u);
    free(c);
    pxtoast_clear(&q);
    /* the overlay over a transparent plane keeps the source as it is */
    {
        uint32_t *plane = black(16, 16);
        CHECK(pxtoast_receive(&q, write_image(&a, half), 1, 4, 4, 0, 640, 480, 0, why, sizeof why) == 1);
        pxtoast_draw_overlay(&q, plane, 16, 16, 16);
        CHECK(at(plane, 16, 6, 6) == 0x80808080u);
        CHECK(at(plane, 16, 5, 6) == 0);
        free(plane);
    }
    pxtoast_clear(&q);
    /* an opaque toast over anything is a copy; a fully transparent pixel leaves the picture alone */
    {
        uint32_t *src = solid(4, 4, 0xFF123456u);
        uint32_t *dst = solid(16, 16, 0x00777777u);
        spec s = good(2, 4, 4);
        src[5] = 0;   /* a fully transparent pixel: (7, 7) of the picture */
        CHECK(pxtoast_receive(&q, write_image(&s, src), 2, 4, 4, 0, 640, 480, 0, why, sizeof why) == 1);
        pxtoast_draw(&q, dst, 16, 16, 16);
        CHECK(at(dst, 16, 6, 6) == 0xFF123456u);   /* an opaque pixel is copied */
        CHECK(at(dst, 16, 7, 7) == 0x00777777u);   /* a transparent one leaves the picture alone */
        CHECK(at(dst, 16, 5, 6) == 0x00777777u);
        free(dst);
        free(src);
    }
    pxtoast_clear(&q);
    free(half);
    pxtoast_destroy(&q);
}

/* the frame log: one line when a toast's stack empties; none if no toast ever came */
static int log_lines;
static char log_text[320];
static void capture(const char *l) {
    log_lines++;
    snprintf(log_text, sizeof log_text, "%s", l);
}

static void test_frames(void) {
    pxtoast_queue q;
    char why[128];
    uint32_t *px = solid(8, 4, 0xFF334455u), *c = black(64, 64);
    spec s = good(1, 8, 4);
    int i;
    pxtoast_init(&q);
    pxtoast_set_log(capture);
    for (i = 0; i < 5; i++) pxtoast_frame(&q);
    CHECK(log_lines == 0);   /* no toast ever: nothing */
    CHECK(pxtoast_receive(&q, write_image(&s, px), 1, 8, 4, 0, 640, 480, 0, why, sizeof why) == 1);
    for (i = 0; i < 3; i++) {
        pxtoast_draw(&q, c, 64, 64, 64);
        pxtoast_frame(&q);
    }
    CHECK(log_lines == 0);   /* still up */
    pxtoast_clear(&q);
    pxtoast_frame(&q);
    CHECK(log_lines == 1);
    CHECK(strncmp(log_text, "[toast] with: frames=", 21) == 0);
    CHECK(strstr(log_text, "; without: frames=") != NULL);
    pxtoast_frame(&q);
    CHECK(log_lines == 1);   /* once per empty */
    pxtoast_set_log(NULL);
    free(px);
    free(c);
    pxtoast_destroy(&q);
}

/* ---------------------------------------------------------------- the channel */
static void send_with_fd(int s, const void *b, size_t n, int fd) {
    struct iovec io;
    char cb[CMSG_SPACE(sizeof(int))];
    struct msghdr mh;
    struct cmsghdr *c;
    memset(cb, 0, sizeof cb);
    memset(&mh, 0, sizeof mh);
    io.iov_base = (void *)b;
    io.iov_len = n;
    mh.msg_iov = &io;
    mh.msg_iovlen = 1;
    mh.msg_control = cb;
    mh.msg_controllen = sizeof cb;
    c = CMSG_FIRSTHDR(&mh);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    if (sendmsg(s, &mh, 0) != (ssize_t)n) { perror("sendmsg"); exit(2); }
}

static void say(int s, const char *line) {
    const size_t n = strlen(line);
    if (send(s, line, n, 0) != (ssize_t)n) { perror("send"); exit(2); }
}

static void f_size(void *c, int *w, int *h) { (void)c; *w = 640; *h = 480; }

static px_party_host host;

/* polls the core's channel for up to ms, until the stack holds want toasts (want < 0: for the whole time) */
static void pump(int want, int ms) {
    const long long t0 = mono_ms();
    pxtoast_queue *q = px_party_toasts();
    do {
        px_party_poll(&host);
        if (want >= 0 && pxtoast_count(q) == want) break;
        usleep(1000);
    } while (mono_ms() - t0 < ms);
    px_party_poll(&host);
}

static void test_channel(void) {
    int sv[2], pfd[2], i, before;
    pxtoast_queue *q;
    uint32_t *px = solid(40, 12, 0xFFAABBCCu);
    memset(&host, 0, sizeof host);
    host.panel_size = f_size;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(px_party_open(sv[1], "gba", "pause-own,screen,toast-image", "Test", 0, NULL) == 1);
    q = px_party_toasts();
    before = open_fds();

    /* 1. a line in three pieces: the fd rides on the first */
    {
        spec s = good(1, 40, 12);
        const int fd = write_image(&s, px);
        send_with_fd(sv[0], "TOAST_IMG ", 10, fd);
        close(fd);
        usleep(10000);
        say(sv[0], "seq=1 w=40 ");
        usleep(10000);
        say(sv[0], "h=12 ttl_ms=4000\n");
        pump(1, 2000);
        CHECK(pxtoast_count(q) == 1);
        CHECK(q->n == 1 && q->item[0].seq == 1);
    }
    /* 2. two toasts in one read, each with its own fd */
    {
        spec s2 = good(2, 40, 12), s3 = good(3, 40, 12);
        const int f2 = write_image(&s2, px), f3 = write_image(&s3, px);
        send_with_fd(sv[0], "TOAST_IMG seq=2 w=40 h=12 ttl_ms=4000\n", 38, f2);
        send_with_fd(sv[0], "TOAST_IMG seq=3 w=40 h=12 ttl_ms=4000\n", 38, f3);
        close(f2);
        close(f3);
        pump(3, 2000);
        CHECK(pxtoast_count(q) == 3);
        CHECK(q->n == 3 && q->item[2].seq == 3);
    }
    /* 2b. other lines waiting before and after it: Linux returns the ones before in the same read as the fd */
    {
        spec s = good(9, 40, 12);
        const int fd = write_image(&s, px);
        say(sv[0], "TOAST_CLEAR\n");
        say(sv[0], "PING t=1\n");
        send_with_fd(sv[0], "TOAST_IMG seq=9 w=40 h=12 ttl_ms=4000\n", 38, fd);
        say(sv[0], "PING t=2\n");
        close(fd);
        pump(1, 2000);
        CHECK(pxtoast_count(q) == 1);
        CHECK(q->n == 1 && q->item[0].seq == 9);
        for (i = 10; i < 12; i++) {   /* and three up again for what follows */
            spec t = good((uint32_t)i, 40, 12);
            const int f = write_image(&t, px);
            char l[64];
            const int len = snprintf(l, sizeof l, "TOAST_IMG seq=%d w=40 h=12 ttl_ms=4000\n", i);
            send_with_fd(sv[0], l, (size_t)len, f);
            close(f);
        }
        pump(3, 2000);
        CHECK(pxtoast_count(q) == 3);
    }
    /* 3. an fd on a line that is not an image: closed */
    CHECK(pipe(pfd) == 0);
    send_with_fd(sv[0], "PING t=1\n", 9, pfd[1]);
    close(pfd[1]);
    pump(-1, 80);
    CHECK(at_eof(pfd[0]));
    close(pfd[0]);
    /* 4. an image line whose fd is a pipe: not a file, rejected and closed; the stack is unchanged */
    CHECK(pipe(pfd) == 0);
    send_with_fd(sv[0], "TOAST_IMG seq=4 w=40 h=12 ttl_ms=4000\n", 38, pfd[1]);
    close(pfd[1]);
    pump(-1, 80);
    CHECK(at_eof(pfd[0]));
    close(pfd[0]);
    CHECK(pxtoast_count(q) == 3);
    /* 5. an image line with no fd: rejected */
    say(sv[0], "TOAST_IMG seq=5 w=40 h=12 ttl_ms=4000\n");
    pump(-1, 80);
    CHECK(pxtoast_count(q) == 3);
    /* 6. five fds waiting with no line: the core keeps four; the fifth is closed at once */
    {
        int p5[5][2];
        for (i = 0; i < 5; i++) {
            CHECK(pipe(p5[i]) == 0);
            send_with_fd(sv[0], "X", 1, p5[i][1]);
            close(p5[i][1]);
        }
        pump(-1, 100);
        CHECK(at_eof(p5[4][0]));
        CHECK(!at_eof(p5[0][0]));
        px_party_close();   /* closing the channel closes the four kept */
        for (i = 0; i < 4; i++) {
            CHECK(at_eof(p5[i][0]));
            close(p5[i][0]);
        }
        close(p5[4][0]);
    }
    close(sv[0]);
    CHECK(pxtoast_count(q) == 3);   /* the toasts up stay up: they leave on their own time */
    CHECK(open_fds() <= before);
    free(px);
}

/* a close in the middle of a line: the fd it carries is closed with the channel, the toasts stay */
static void test_close_midway(void) {
    int sv[2], pfd[2], before;
    pxtoast_queue *q;
    before = open_fds();
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(px_party_open(sv[1], "gba", "toast-image", "T", 0, NULL) == 1);
    q = px_party_toasts();
    CHECK(pipe(pfd) == 0);
    send_with_fd(sv[0], "TOAST_IMG seq=7 w=40 h=12 ttl_ms=4000 ", 36, pfd[1]);   /* the line never ends */
    close(pfd[1]);
    pump(-1, 60);
    CHECK(!at_eof(pfd[0]));   /* waiting for its line */
    close(sv[0]);             /* Party is gone */
    pump(-1, 60);
    px_party_close();
    CHECK(at_eof(pfd[0]));
    close(pfd[0]);
    CHECK(pxtoast_count(q) == 3);
    CHECK(open_fds() <= before);
    pxtoast_destroy(q);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    test_contract();
    test_stack_ttl();
    test_geometry();
    test_blend();
    test_frames();
    test_channel();
    test_close_midway();
    printf(failures ? "toast: %d FAILED\n" : "toast: all passed\n", failures);
    return failures ? 1 : 0;
}
