/* test_panel: Party's picture for the second panel (PA-GAME-031) without a display, and the channel's PANEL_IMG
 * path over a real socketpair.
 *   The panel: receive (each rejection of the contract, with its fd closed and no descriptor left open, the
 *   previous picture staying), the one picture held (a newer replaces it), clear, the change counter, the copy
 *   (clipping included) and a concurrent draw/replace smoke run.
 *   The channel (px_party_open / px_party_poll on one end, a scripted Party on the other): the panel-image cap
 *   and the PANEL line after HELLO, a picture over the channel, a wrong size dropped, an fd on a line that is
 *   not an image, an image line with no fd, PANEL_CLEAR, a closed channel taking the picture away, LINKST once
 *   per change, and with no panel offered: no cap and no PANEL line, exactly as before.
 * Usage: test_panel */
#include "pixelado/panel.h"
#include "pixelado/partyctl.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define XR24 0x34325258u   /* 'X' 'R' '2' '4' as a little-endian u32 */
#define PW 64
#define PH 48

static long long mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* receive hands the fd to the panel's worker: wait for the publish (and the fd's close) instead of assuming */
static void wait_changes(pxpanel *p, unsigned long want) {
    long long end = mono_ms() + 3000;
    while (pxpanel_changes(p) < want && mono_ms() < end) {
        struct timespec ts = {0, 2000000};
        nanosleep(&ts, NULL);
    }
}
static int wait_closed(int fd) {
    long long end = mono_ms() + 3000;
    while (mono_ms() < end) {
        errno = 0;
        if (fcntl(fd, F_GETFD) == -1 && errno == EBADF) return 1;
        struct timespec ts = {0, 2000000};
        nanosleep(&ts, NULL);
    }
    return 0;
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

/* the fields of an image file; each can be broken on purpose. body: how many pixel bytes are written (0: all);
 * head: how many header bytes are written (32: all) */
typedef struct {
    uint32_t seq, w, h, stride, fourcc, hsize, reserved;
    const char *magic;
    size_t body, head;
} spec;

static spec good(uint32_t seq, int w, int h) {
    spec s;
    s.seq = seq; s.w = (uint32_t)w; s.h = (uint32_t)h; s.stride = (uint32_t)w * 4; s.fourcc = XR24;
    s.hsize = 32; s.reserved = 0; s.magic = "PXP1"; s.body = 0; s.head = 32;
    return s;
}

/* an unlinked temporary file holding the header and the pixels: its fd, positioned at 0 */
static int write_image(const spec *s, const uint32_t *px) {
    const char *dir = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    char path[512];
    unsigned char hd[32];
    const size_t total = (size_t)s->w * (size_t)s->h * 4;
    const size_t body = s->body ? s->body : total;
    int fd;
    snprintf(path, sizeof path, "%s/pxp-XXXXXX", dir);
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
    put32(hd + 28, s->reserved);
    if (s->head && write(fd, hd, s->head) != (ssize_t)s->head) { perror("write"); exit(2); }
    if (body && write(fd, px, body < total ? body : total) < 0) { perror("write"); exit(2); }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

static uint32_t *solid(int w, int h, uint32_t col) {
    uint32_t *p = malloc((size_t)w * (size_t)h * 4);
    int i;
    for (i = 0; i < w * h; i++) p[i] = col;
    return p;
}

/* ---------------------------------------------------------------- the panel */
static void test_contract(void) {
    pxpanel p;
    char why[128];
    uint32_t *a = solid(PW, PH, 0xFF102030u), *b = solid(PW, PH, 0xFF405060u);
    uint32_t *dst = solid(PW, PH, 0);
    int pfd[2], before;
    pxpanel_init(&p);
    CHECK(!pxpanel_has(&p));
    CHECK(pxpanel_changes(&p) == 0);
    {
        spec s = good(1, PW, PH);
        const int fd = write_image(&s, a);
        CHECK(pxpanel_receive(&p, fd, 1, PW, PH, PW, PH, why, sizeof why) == 1);
        CHECK(wait_closed(fd));
    }
    wait_changes(&p, 1);
    CHECK(pxpanel_has(&p) && p.seq == 1 && p.w == PW && p.h == PH);
    CHECK(pxpanel_changes(&p) == 1);
    CHECK(pxpanel_draw(&p, dst, PW, PW, PH) == 1);
    CHECK(dst[0] == 0xFF102030u && dst[PW * PH - 1] == 0xFF102030u);
    /* a newer picture replaces the old whole */
    {
        spec s = good(2, PW, PH);
        CHECK(pxpanel_receive(&p, write_image(&s, b), 2, PW, PH, PW, PH, why, sizeof why) == 1);
    }
    wait_changes(&p, 2);
    CHECK(p.seq == 2 && pxpanel_changes(&p) == 2);
    CHECK(pxpanel_draw(&p, dst, PW, PW, PH) == 1 && dst[5] == 0xFF405060u);

    before = open_fds();
    CHECK(pxpanel_receive(&p, -1, 3, PW, PH, PW, PH, why, sizeof why) == 0);
    CHECK(strstr(why, "no fd") != NULL);
    CHECK(pipe(pfd) == 0);
    CHECK(pxpanel_receive(&p, pfd[0], 3, PW, PH, PW, PH, why, sizeof why) == 0);
    CHECK(strstr(why, "regular") != NULL);
    CHECK(is_closed(pfd[0]));
    close(pfd[1]);

    {
        static const char *names[] = {
            "short header", "bad magic", "bad header size", "wrong seq", "header size vs line", "bad stride",
            "wrong fourcc", "bad reserved word", "short file", "width vs panel", "height vs panel",
            "no second panel", "width zero", "width over the limit"
        };
        static const char *whys[] = {
            "short header", "bad magic", "bad header size", "seq does not match", "size does not match the line",
            "bad stride", "wrong fourcc", "bad reserved word", "short file", "width does not match the panel",
            "height does not match the panel", "no second panel", "out of range", "out of range"
        };
        spec cases[14];
        int lw[14], lh[14], pw_[14], ph_[14];
        int i;
        cases[0] = good(3, PW, PH); cases[0].head = 10; cases[0].body = 1;   /* an 11-byte file */
        cases[1] = good(3, PW, PH); cases[1].magic = "PXP2";
        cases[2] = good(3, PW, PH); cases[2].hsize = 64;
        cases[3] = good(9, PW, PH);                                   /* header seq 9, line seq 3 */
        cases[4] = good(3, 32, PH);                                   /* header 32 wide, line PW */
        cases[5] = good(3, PW, PH); cases[5].stride = PW * 4 + 4;
        cases[6] = good(3, PW, PH); cases[6].fourcc = 0x34325241u;    /* AR24 */
        cases[7] = good(3, PW, PH); cases[7].reserved = 1;
        cases[8] = good(3, PW, PH); cases[8].body = 100;              /* short body */
        cases[9] = good(3, 32, PH);                                   /* narrower than the panel */
        cases[10] = good(3, PW, 24);                                  /* shorter than the panel */
        cases[11] = good(3, PW, PH);                                  /* no panel offered (pw/ph 0 below) */
        cases[12] = good(3, 0, PH);
        cases[13] = good(3, PXPANEL_W_MAX + 1, 1);
        for (i = 0; i < 14; i++) { lw[i] = (int)cases[i].w; lh[i] = (int)cases[i].h; pw_[i] = PW; ph_[i] = PH; }
        lw[4] = PW;                                                   /* the line says the panel's size */
        lw[12] = 0;
        lw[13] = PXPANEL_W_MAX + 1; pw_[13] = 5000; ph_[13] = PH;
        pw_[11] = 0; ph_[11] = 0;
        for (i = 0; i < 14; i++) {
            uint32_t *big = solid(5000, PH > 48 ? PH : 48, 0xFF000000u);
            const int fd = write_image(&cases[i], big);
            const int ok = pxpanel_receive(&p, fd, 3, lw[i], lh[i], pw_[i], ph_[i], why, sizeof why);
            if (ok) fprintf(stderr, "  accepted but should not be: %s\n", names[i]);
            CHECK(!ok);
            if (!strstr(why, whys[i])) fprintf(stderr, "  %s: why is '%s', want '%s'\n", names[i], why, whys[i]);
            CHECK(strstr(why, whys[i]) != NULL);
            CHECK(is_closed(fd));
            free(big);
        }
    }
    /* every rejection left the picture up untouched, and leaked no descriptor */
    CHECK(p.seq == 2 && pxpanel_changes(&p) == 2);
    CHECK(pxpanel_draw(&p, dst, PW, PW, PH) == 1 && dst[0] == 0xFF405060u);
    CHECK(open_fds() == before);

    /* clear: the picture goes (once), the counter moves only then; a draw then draws nothing */
    pxpanel_clear(&p);
    CHECK(!pxpanel_has(&p) && pxpanel_changes(&p) == 3);
    dst[0] = 0xDEADBEEFu;
    CHECK(pxpanel_draw(&p, dst, PW, PW, PH) == 0 && dst[0] == 0xDEADBEEFu);
    pxpanel_clear(&p);
    CHECK(pxpanel_changes(&p) == 3);
    free(a);
    free(b);
    free(dst);
    pxpanel_destroy(&p);
}

static void test_draw_clip(void) {
    pxpanel p;
    char why[128];
    uint32_t *src = solid(PW, PH, 0xFFABCDEFu);
    uint32_t *dst = solid(20, 12, 0x11111111u);
    spec s = good(1, PW, PH);
    pxpanel_init(&p);
    CHECK(pxpanel_receive(&p, write_image(&s, src), 1, PW, PH, PW, PH, why, sizeof why) == 1);
    wait_changes(&p, 1);
    /* a smaller destination (pitch 20): clipped to 12 rows x 20 columns, the padding untouched */
    CHECK(pxpanel_draw(&p, dst, 20, 20, 12) == 1);
    CHECK(dst[0] == 0xFFABCDEFu && dst[19] == 0xFFABCDEFu && dst[20 + 19] == 0xFFABCDEFu);
    CHECK(dst[20] == 0xFFABCDEFu);
    CHECK(pxpanel_draw(&p, dst, 20, 0, 12) == 0);
    CHECK(pxpanel_draw(&p, NULL, 20, 20, 12) == 0);
    free(src);
    free(dst);
    pxpanel_destroy(&p);
}

/* a presenter drawing while the reader replaces and clears: the mutex holds, every drawn pixel is whole */
static volatile int draw_stop;
static void *drawer(void *arg) {
    pxpanel *p = arg;
    uint32_t buf[PW * PH];
    while (!draw_stop) {
        if (pxpanel_draw(p, buf, PW, PW, PH)) {
            uint32_t first = buf[0];
            int i;
            for (i = 1; i < PW * PH; i++)
                if (buf[i] != first) { failures++; fprintf(stderr, "FAIL torn picture at %d\n", i); break; }
        }
    }
    return NULL;
}

static void test_concurrent(void) {
    pxpanel p;
    char why[128];
    pthread_t th;
    uint32_t *reds = solid(PW, PH, 0xFFFF0000u), *blues = solid(PW, PH, 0xFF0000FFu);
    int i;
    pxpanel_init(&p);
    draw_stop = 0;
    CHECK(pthread_create(&th, NULL, drawer, &p) == 0);
    for (i = 0; i < 30; i++) {
        spec s = good((uint32_t)(i + 1), PW, PH);
        CHECK(pxpanel_receive(&p, write_image(&s, i & 1 ? blues : reds), (uint32_t)(i + 1), PW, PH, PW, PH, why,
                               sizeof why) == 1);
        if (i % 7 == 3) pxpanel_clear(&p);
    }
    draw_stop = 1;
    pthread_join(th, NULL);
    free(reds);
    free(blues);
    pxpanel_destroy(&p);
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

typedef struct { char buf[4096]; size_t len; } reader_t;

/* one line from the core (into out), waiting up to ms in all; 0: none */
static int read_line(int s, reader_t *r, char *out, size_t cap, int ms) {
    const long long end = mono_ms() + ms;
    for (;;) {
        char *nl = memchr(r->buf, '\n', r->len);
        if (nl) {
            size_t n = (size_t)(nl - r->buf);
            if (n >= cap) n = cap - 1;
            memcpy(out, r->buf, n);
            out[n] = 0;
            memmove(r->buf, nl + 1, r->len - (size_t)(nl - r->buf) - 1);
            r->len -= (size_t)(nl - r->buf) + 1;
            return 1;
        }
        {
            long long left = end - mono_ms();
            struct pollfd p = {s, POLLIN, 0};
            ssize_t k;
            if (left <= 0 || poll(&p, 1, (int)left) <= 0) return 0;
            if (r->len >= sizeof r->buf) return 0;
            k = recv(s, r->buf + r->len, sizeof r->buf - r->len, 0);
            if (k <= 0) return 0;
            r->len += (size_t)k;
        }
    }
}

static void panel_size(void *c, int *w, int *h) { (void)c; *w = PW; *h = PH; }

static char log_text[1024];
static size_t log_len;
static void capture(void *c, const char *l) {
    const size_t n = strlen(l);
    (void)c;
    if (log_len + n < sizeof log_text) { memcpy(log_text + log_len, l, n); log_len += n; log_text[log_len] = 0; }
}

static px_party_host host;

/* polls the core's channel for up to ms, until the picture is up/down as wanted (want < 0: whole time, 0: down) */
static void pump(int want, int ms) {
    const long long t0 = mono_ms();
    pxpanel *p = px_party_panel();
    do {
        px_party_poll(&host);
        if (want >= 0 && pxpanel_has(p) == want) break;
        usleep(1000);
    } while (mono_ms() - t0 < ms);
    px_party_poll(&host);
}

static void send_img(int s, uint32_t seq, int w, int h, uint32_t col) {
    spec sp = good(seq, w, h);
    uint32_t *px = solid(w, h, col);
    char line[96];
    const int len = snprintf(line, sizeof line, "PANEL_IMG seq=%u w=%d h=%d\n", seq, w, h);
    const int fd = write_image(&sp, px);
    send_with_fd(s, line, (size_t)len, fd);
    close(fd);
    free(px);
}

static void test_channel(void) {
    int sv[2], pfd[2], before;
    reader_t rd;
    char line[512];
    pxpanel *p = px_party_panel();
    uint32_t *dst = solid(PW, PH, 0);
    memset(&host, 0, sizeof host);
    host.panel_size = panel_size;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    memset(&rd, 0, sizeof rd);
    px_party_set_panel(1, PW, PH);
    CHECK(px_party_open(sv[1], "gba", "pause-own,screen", "Test", 0, NULL) == 1);
    /* HELLO carries the cap, and PANEL follows it at once */
    CHECK(read_line(sv[0], &rd, line, sizeof line, 2000));
    CHECK(strstr(line, "caps=") != NULL && strstr(line, "panel-image") != NULL);
    CHECK(read_line(sv[0], &rd, line, sizeof line, 2000));
    {
        char want[64];
        snprintf(want, sizeof want, "PANEL w=%d h=%d", PW, PH);
        CHECK(!strcmp(line, want));
    }
    before = open_fds();

    /* a picture over the channel */
    send_img(sv[0], 1, PW, PH, 0xFF00FF00u);
    pump(1, 2000);
    CHECK(pxpanel_has(p) && p->seq == 1);
    CHECK(pxpanel_draw(p, dst, PW, PW, PH) == 1 && dst[7] == 0xFF00FF00u);

    /* a wrong size (the line and the header agree, the panel does not): dropped, the picture stays */
    {
        char why_at[sizeof log_text];
        (void)why_at;
    }
    log_len = 0;
    log_text[0] = 0;
    host.log = capture;
    send_img(sv[0], 2, 32, PH, 0xFFFF0000u);
    pump(-1, 120);
    CHECK(p->seq == 1);
    CHECK(strstr(log_text, "[panel] dropped: width does not match the panel") != NULL);
    /* an image line with no fd: rejected */
    say(sv[0], "PANEL_IMG seq=3 w=64 h=48\n");
    pump(-1, 80);
    CHECK(p->seq == 1);
    /* an fd on a line that is not an image: closed */
    CHECK(pipe(pfd) == 0);
    send_with_fd(sv[0], "PING t=1\n", 9, pfd[1]);
    close(pfd[1]);
    pump(-1, 80);
    CHECK(at_eof(pfd[0]));
    close(pfd[0]);

    /* PANEL_CLEAR, then a new picture */
    say(sv[0], "PANEL_CLEAR\n");
    pump(0, 2000);
    CHECK(!pxpanel_has(p));
    send_img(sv[0], 4, PW, PH, 0xFF0000FFu);
    pump(1, 2000);
    CHECK(p->seq == 4);

    /* LINKST: once per change */
    px_party_send_linkst("waiting", 1);
    px_party_send_linkst("waiting", 1);
    px_party_send_linkst("linked", 2);
    px_party_send_linkst("linked", 2);
    {
        const int got = read_line(sv[0], &rd, line, sizeof line, 2000);
        if (!got || strcmp(line, "PONG t=1")) fprintf(stderr, "  after the LINKSTs, first line is '%s' (got %d)\n", got ? line : "?", got);
        CHECK(got && !strcmp(line, "PONG t=1"));
    }
    {
        int got_wait = 0, got_linked = 0, extra = 0;
        long long end = mono_ms() + 400;
        while (mono_ms() < end) {
            char l2[512];
            if (!read_line(sv[0], &rd, l2, sizeof l2, 100)) { if (mono_ms() >= end) break; continue; }
            if (!strcmp(l2, "LINKST state=waiting players=1")) got_wait++;
            else if (!strcmp(l2, "LINKST state=linked players=2")) got_linked++;
            else if (!strncmp(l2, "LINKST", 6)) extra++;
        }
        CHECK(got_wait == 1 && got_linked == 1 && extra == 0);
    }
    host.log = NULL;

    /* the channel closes: the picture goes with it (the core's own card shows again) */
    close(sv[0]);
    pump(0, 2000);
    CHECK(!pxpanel_has(p));
    CHECK(!px_party_up());
    px_party_close();
    CHECK(open_fds() <= before);

    /* no panel offered: no cap, no PANEL line (exactly as before) */
    px_party_set_panel(0, 0, 0);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    memset(&rd, 0, sizeof rd);
    CHECK(px_party_open(sv[1], "gba", "pause-own,screen", "Test", 0, NULL) == 1);
    {
        const int got = read_line(sv[0], &rd, line, sizeof line, 2000);
        if (!got) fprintf(stderr, "  second HELLO: nothing read\n");
        CHECK(got);
    }
    CHECK(strstr(line, "panel-image") == NULL);
    say(sv[0], "PING t=7\n");
    pump(-1, 150);
    {
        const int got = read_line(sv[0], &rd, line, sizeof line, 2000);
        if (!got || strcmp(line, "PONG t=7")) fprintf(stderr, "  no-panel PONG check: line is '%s' (got %d)\n", got ? line : "?", got);
        CHECK(got && strncmp(line, "PANEL", 5) != 0 && !strcmp(line, "PONG t=7"));
    }
    /* a picture sent anyway is dropped and its fd closed */
    send_img(sv[0], 1, PW, PH, 0xFF00FF00u);
    pump(-1, 120);
    CHECK(!pxpanel_has(p));
    close(sv[0]);
    px_party_close();
    free(dst);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    test_contract();
    test_draw_clip();
    test_concurrent();
    test_channel();
    printf(failures ? "panel: %d FAILED\n" : "panel: all passed\n", failures);
    return failures ? 1 : 0;
}
