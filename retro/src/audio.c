/* The sound. On the handhelds (alsa): ALSA's "default" (BananaOS's plug to the codec at 48 kHz: it converts the
 * core's rate), non-blocking; ~64 ms of buffer unlinked (today's behaviour), and in a link session 128 ms of buffer
 * and a 64 ms target with the rate control on the samples: each frame is resampled from the fill (linear
 * interpolation with the phase kept between frames, at most +-0.5% normally and up to +-2% when the fill is under
 * half or over 1.5x the target), so the pace stays the link parent's. An underrun prepares, prefills to the target
 * with silence and fades the first 5 ms in; a write that does not fit is shortened with a crossfade. The device stays
 * ours while the game is paused (Party's menu sounds play here). Elsewhere (null): nothing, with the same accounting;
 * "fake" is the test sink with a virtual clock (tests/audio_test.c). */
#include "px.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef PX_HAVE_ALSA
#include <alsa/asoundlib.h>
static snd_pcm_t *g_pcm;
#endif

enum { SINK_NONE = 0, SINK_ALSA, SINK_FAKE };
static int g_sink;
static int g_rate = 48000;
static int g_linked;
static int g_buffer_ms = 64, g_target_ms = 40;
static int g_paused;
static float g_duck = 1.0f;
static int16_t *g_sfx;          /* a menu sound mixed over the game while it runs (the live menu) */
static size_t g_sfx_frames, g_sfx_pos;

/* the resampler: output/input ratio, phase kept between frames (g_pos may be negative: between the previous
 * frame's last sample and this frame's first) */
static double g_ratio = 1.0;
static double g_pos;
static int16_t g_prev[2];
static int g_have_prev;
static int16_t *g_rs;
static size_t g_rscap;
static int16_t *g_mix;
static size_t g_mixcap;
/* the fade-in after a prefill (the first 5 ms of sound written after it) */
static size_t g_fade_left, g_fade_frames;

typedef struct audio_acct {
    unsigned long underruns, shortened;
    long long fill_sum;
    unsigned long fill_n;
    int fill_min, fill_max;
} audio_acct;
static audio_acct g_interval, g_session;
static int g_sess_open;

/* ---- the fake sink (tests) ---- */
static struct {
    int cap, len;
    int16_t *data;
    long long rem;                  /* fractional sample of the virtual clock */
    int xrun;
    long long max_step;             /* the largest left-channel step written (a click shows here) */
    long long max_join;             /* the largest left-channel step at a write's join with the previous one */
    int have_last;
    int16_t last_l;
} fake;

int px_audio_rate(void) { return g_rate; }

static void acct_reset(audio_acct *a)
{
    a->underruns = a->shortened = 0;
    a->fill_sum = 0;
    a->fill_n = 0;
    a->fill_min = a->fill_max = 0;
}

static void note_underrun(void)
{
    g_interval.underruns++;
    g_session.underruns++;
}

static void note_shortened(void)
{
    g_interval.shortened++;
    g_session.shortened++;
}

static void note_fill(int ms)
{
    audio_acct *a;
    int k;
    if (ms < 0) return;
    for (k = 0; k < 2; k++) {
        a = k ? &g_session : &g_interval;
        a->fill_sum += ms;
        if (a->fill_n == 0 || ms < a->fill_min) a->fill_min = ms;
        if (a->fill_n == 0 || ms > a->fill_max) a->fill_max = ms;
        a->fill_n++;
    }
}

static void session_start(void)
{
    acct_reset(&g_session);
    g_sess_open = 1;
}

static void session_end(void)
{
    if (!g_sess_open) return;
    {
        const int mn = g_session.fill_n ? g_session.fill_min : 0;
        const int mx = g_session.fill_n ? g_session.fill_max : 0;
        const int av = g_session.fill_n ? (int)((g_session.fill_sum + (long long)g_session.fill_n / 2) /
                                                (long long)g_session.fill_n) : 0;
        px_log("[audio] session: %lu underruns, %lu shortened, fill %d/%d/%d ms (min/avg/max)",
               g_session.underruns, g_session.shortened, mn, av, mx);
    }
    g_sess_open = 0;
}

unsigned long px_audio_underruns_total(void)
{
    return g_session.underruns;
}

void px_audio_stats_take(px_audio_stats *s)
{
    if (!s) return;
    s->underruns = g_interval.underruns;
    s->shortened = g_interval.shortened;
    if (g_interval.fill_n) {
        s->fill_min_ms = g_interval.fill_min;
        s->fill_max_ms = g_interval.fill_max;
        s->fill_avg_ms = (int)((g_interval.fill_sum + (long long)g_interval.fill_n / 2) /
                               (long long)g_interval.fill_n);
    } else {
        s->fill_min_ms = s->fill_avg_ms = s->fill_max_ms = 0;
    }
    acct_reset(&g_interval);
}

static void rs_reset(void)
{
    g_ratio = 1.0;
    g_pos = 0.0;
    g_have_prev = 0;
    g_prev[0] = g_prev[1] = 0;
}

static void fade_start(void)
{
    g_fade_frames = (size_t)((long long)g_rate * 5 / 1000);
    if (g_fade_frames < 1) g_fade_frames = 1;
    g_fade_left = g_fade_frames;
}

static int sink_ready(void)
{
    if (g_sink == SINK_FAKE) return 1;
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) return 1;
#endif
    return 0;
}

/* ---- the fake sink ---- */
static void fake_close(void)
{
    free(fake.data);
    memset(&fake, 0, sizeof fake);
}

static void fake_open(void)
{
    fake_close();
    fake.cap = g_rate * g_buffer_ms / 1000;
    if (fake.cap < 1) fake.cap = 1;
    fake.data = calloc((size_t)fake.cap * 2, sizeof(int16_t));
    fake.len = 0;
    fake.rem = 0;
    fake.xrun = 0;
    fake.max_step = 0;
    fake.max_join = 0;
    fake.have_last = 0;
}

static void fake_track(const int16_t *s, size_t frames)
{
    size_t i;
    if (!frames) return;
    for (i = 0; i < frames; i++) {
        const int v = s[i * 2];
        if (fake.have_last) {
            long long d = (long long)v - (long long)fake.last_l;
            if (d < 0) d = -d;
            if (d > fake.max_step) fake.max_step = d;
            if (i == 0 && d > fake.max_join) fake.max_join = d;
        }
        fake.last_l = (int16_t)v;
        fake.have_last = 1;
    }
}

static void fake_prefill(void)
{
    size_t n = (size_t)(((long long)g_rate * g_target_ms + 999) / 1000);
    if (!fake.data) return;
    if (n > (size_t)fake.cap) n = (size_t)fake.cap;
    memset(fake.data, 0, n * 2 * sizeof(int16_t));
    fake.len = (int)n;
    fake.xrun = 0;
    fake.have_last = 1;
    fake.last_l = 0;
}

static int fake_space_frames(void)
{
    return fake.data ? fake.cap - fake.len : 0;
}

static size_t fake_write(const int16_t *s, size_t frames)
{
    size_t room = fake.data ? (size_t)(fake.cap - fake.len) : 0;
    if (frames > room) frames = room;
    if (frames == 0) return 0;
    fake_track(s, frames);
    memcpy(fake.data + (size_t)fake.len * 2, s, frames * 2 * sizeof(int16_t));
    fake.len += (int)frames;
    return frames;
}

static void fake_advance(long long us)
{
    long long total, consume;
    if (us <= 0 || g_paused) return;
    total = fake.rem + us * (long long)g_rate;
    consume = total / 1000000;
    fake.rem = total % 1000000;
    if (consume <= 0) return;
    if ((long long)fake.len > consume) {
        const size_t c = (size_t)consume;
        memmove(fake.data, fake.data + c * 2, ((size_t)fake.len - c) * 2 * sizeof(int16_t));
        fake.len -= (int)c;
    } else {
        fake.len = 0;
        fake.xrun = 1;   /* (drained: the next write finds the device dry, an underrun) */
    }
}

/* ---- ALSA ---- */
#ifdef PX_HAVE_ALSA
static int alsa_open_sink(int initial)
{
    const char *dev = getenv("PIXELADO_CORE_ALSA");
    int r = snd_pcm_open(&g_pcm, dev && *dev ? dev : "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
    if (r < 0) {
        if (initial) px_log("[alsa] no sound device (%s): playing without sound", snd_strerror(r));
        else px_log("[alsa] reopen (%s): playing without sound", snd_strerror(r));
        g_pcm = NULL;
        return 0;
    }
    r = snd_pcm_set_params(g_pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, (unsigned)g_rate, 1,
                           (unsigned)g_buffer_ms * 1000u);
    if (r < 0) {
        px_log("[alsa] %d Hz refused (%s): playing without sound", g_rate, snd_strerror(r));
        snd_pcm_close(g_pcm);
        g_pcm = NULL;
        return 0;
    }
    px_log("[alsa] %d Hz, stereo, %d ms", g_rate, g_buffer_ms);
    return 1;
}

static void alsa_close_sink(void)
{
    if (g_pcm) {
        snd_pcm_drop(g_pcm);
        snd_pcm_close(g_pcm);
        g_pcm = NULL;
    }
}

/* Starts what is queued now. snd_pcm_set_params only starts a stream by itself once the whole buffer is full: after a
 * prefill that would be 64 ms more of silence and a buffer stuck at its top, and a short menu sound would never play. */
static void alsa_start(void)
{
    if (g_pcm && snd_pcm_state(g_pcm) == SND_PCM_STATE_PREPARED) (void)snd_pcm_start(g_pcm);
}

static void alsa_prefill(void)
{
    size_t n = (size_t)(((long long)g_rate * g_target_ms + 999) / 1000), off = 0;
    int tries = 0;
    int16_t *z;
    if (!g_pcm) return;
    if (snd_pcm_prepare(g_pcm) < 0) return;
    z = calloc(n, 2 * sizeof(int16_t));
    if (!z) return;
    while (off < n && tries++ < 8) {
        snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, z + off * 2, n - off);
        if (w == -EAGAIN) break;
        if (w < 0) {
            if (snd_pcm_recover(g_pcm, (int)w, 0) < 0) break;
            continue;
        }
        off += (size_t)w;
    }
    free(z);
    if (off) alsa_start();
}
#endif

static void sink_close(void)
{
    if (g_sink == SINK_FAKE) fake_close();
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA) alsa_close_sink();
#endif
    if (g_sink != SINK_NONE) g_sink = SINK_NONE;
}

static void sink_reopen(void)
{
    const int was = g_sink;
    if (was == SINK_FAKE) {
        fake_close();
        fake_open();
#ifdef PX_HAVE_ALSA
    } else if (was == SINK_ALSA) {
        alsa_close_sink();
        if (!alsa_open_sink(0)) g_sink = SINK_NONE;
#endif
    }
}

static int sink_fill_ms(void);

static void linked_prepare_prefill(void)
{
    if (g_sink == SINK_FAKE) fake_prefill();
#ifdef PX_HAVE_ALSA
    else if (g_sink == SINK_ALSA) alsa_prefill();
#endif
    rs_reset();
    fade_start();
}

static int sink_check_xrun(void)
{
    if (g_sink == SINK_FAKE) return fake.xrun != 0;
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        const snd_pcm_state_t st = snd_pcm_state(g_pcm);
        if (st == SND_PCM_STATE_XRUN || st == SND_PCM_STATE_SUSPENDED) return 1;
    }
#endif
    return 0;
}

static int sink_fill_ms(void)
{
    if (g_paused) return -1;
    if (g_sink == SINK_FAKE) return fake.data ? fake.len * 1000 / g_rate : 0;
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        snd_pcm_sframes_t d = 0;
        if (snd_pcm_delay(g_pcm, &d) < 0) return 0;
        return d < 0 ? 0 : (int)(d * 1000 / g_rate);
    }
#endif
    return -1;
}

static long long sink_space_frames(void)
{
    if (g_sink == SINK_FAKE) return fake_space_frames();
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        snd_pcm_sframes_t a = snd_pcm_avail_update(g_pcm);
        if (a < 0) return -1;
        return a;
    }
#endif
    return 0;
}

int px_audio_open(const char *kind, int rate, int linked)
{
    g_rate = rate > 0 ? rate : 48000;
    g_linked = linked != 0;
    g_buffer_ms = g_linked ? 128 : 64;
    g_target_ms = g_linked ? 64 : 40;
    g_paused = 0;
    acct_reset(&g_interval);
    acct_reset(&g_session);
    g_sess_open = 0;
    rs_reset();
    g_fade_left = g_fade_frames = 0;
    g_sink = SINK_NONE;
    if (kind && !strcmp(kind, "fake")) {
        g_sink = SINK_FAKE;
        fake_open();
        if (g_linked) linked_prepare_prefill();
        px_log("[audio] fake sink (%d Hz, %d ms%s)", g_rate, g_buffer_ms, g_linked ? ", linked" : "");
        if (g_linked) session_start();
        return 1;
    }
#ifdef PX_HAVE_ALSA
    if (!kind || !strcmp(kind, "alsa")) {
        if (alsa_open_sink(1)) {
            g_sink = SINK_ALSA;
            if (g_linked) linked_prepare_prefill();
        }
        if (g_linked) session_start();
        return 1;
    }
#endif
    px_log("[audio] none (%d Hz)", g_rate);
    if (g_linked) session_start();
    return 1;
}

void px_audio_linked(int on)
{
    on = on != 0;
    if (on == g_linked) return;
    if (!on) session_end();
    g_linked = on;
    g_buffer_ms = g_linked ? 128 : 64;
    g_target_ms = g_linked ? 64 : 40;
    rs_reset();
    sink_reopen();
    if (g_linked) {
        session_start();
        if (!g_paused && sink_ready()) {
            linked_prepare_prefill();
        }
    } else {
        g_fade_left = g_fade_frames = 0;
    }
}

void px_audio_close(void)
{
    if (g_sess_open) session_end();
    sink_close();
    free(g_sfx);
    g_sfx = NULL;
    g_sfx_frames = g_sfx_pos = 0;
    free(g_rs);
    g_rs = NULL;
    g_rscap = 0;
    free(g_mix);
    g_mix = NULL;
    g_mixcap = 0;
    g_paused = 0;
    g_linked = 0;
}

void px_audio_test_advance(long long us)
{
    if (g_sink == SINK_FAKE) fake_advance(us);
}

long long px_audio_test_max_step(void)
{
    return g_sink == SINK_FAKE ? fake.max_step : 0;
}

long long px_audio_test_max_join_step(void)
{
    return g_sink == SINK_FAKE ? fake.max_join : 0;
}

/* ---- the write path ---- */
static void pcm_write_raw(const int16_t *s, size_t frames)
{
    if (g_sink == SINK_FAKE) {
        if (fake_write(s, frames) < frames) note_shortened();
        return;
    }
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        int tries = 0;
        while (frames > 0 && tries++ < 4) {
            snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, s, frames);
            if (w == -EAGAIN) { note_shortened(); return; }
            if (w < 0) {
                if (w == -EPIPE) note_underrun();
                if (snd_pcm_recover(g_pcm, (int)w, 1) < 0) return;
                continue;
            }
            s += (size_t)w * 2;
            frames -= (size_t)w;
        }
        if (frames > 0) note_shortened();
    }
#else
    (void)s;
    (void)frames;
#endif
}

/* the ratio from the fill: at most +-0.5% while the fill is between half and 1.5x the target, up to +-2% beyond */
static double ratio_for_fill(int fill_ms)
{
    double e, a, mag;
    if (fill_ms < 0) return 1.0;
    e = ((double)fill_ms - (double)g_target_ms) / (double)g_target_ms;
    a = fabs(e);
    if (a <= 0.5) {
        mag = a * 0.05;
        if (mag > 0.005) mag = 0.005;
    } else {
        mag = 0.02;   /* under half or over 1.5x the target */
    }
    return 1.0 - (e >= 0 ? mag : -mag);
}

static void update_ratio(int fill_ms)
{
    double want = ratio_for_fill(fill_ms);
    double d = want - g_ratio;
    /* smooth: at most 0.5% a frame normally, up to 2% when the fill is out of the safe band */
    const double step = fill_ms >= 0 && (fill_ms * 2 < g_target_ms || fill_ms * 2 > g_target_ms * 3) ? 0.02 : 0.005;
    if (d > step) d = step;
    if (d < -step) d = -step;
    g_ratio += d;
    if (g_ratio > 1.02) g_ratio = 1.02;
    if (g_ratio < 0.98) g_ratio = 0.98;
}

/* linear interpolation of one frame into g_rs; the phase and the previous frame's last sample are kept */
static size_t resample_frame(const int16_t *in, size_t n)
{
    const size_t cap = (size_t)((double)n * 1.03 + 8.0);
    double p = g_pos;
    const double step = 1.0 / g_ratio;
    size_t out = 0;
    if (cap > g_rscap) {
        int16_t *b = realloc(g_rs, cap * 2 * sizeof(int16_t));
        if (!b) return 0;
        g_rs = b;
        g_rscap = cap;
    }
    if (n == 0) return 0;
    for (;;) {
        int16_t a[2], b[2];
        double frac, f;
        int k;
        if (p < 0.0) {
            if (!g_have_prev) { p = 0.0; continue; }
            frac = p + 1.0;
            if (frac < 0.0) frac = 0.0;
            if (frac > 1.0) frac = 1.0;
            a[0] = g_prev[0]; a[1] = g_prev[1];
            b[0] = in[0]; b[1] = in[1];
        } else if (p <= (double)(n - 1)) {
            const size_t i = (size_t)p;
            frac = p - (double)i;
            a[0] = in[i * 2]; a[1] = in[i * 2 + 1];
            if (i + 1 < n && frac > 0.0) {
                b[0] = in[(i + 1) * 2]; b[1] = in[(i + 1) * 2 + 1];
            } else {
                b[0] = a[0]; b[1] = a[1];
            }
        } else {
            break;
        }
        if (out >= g_rscap) {
            int16_t *nb = realloc(g_rs, (out + 16) * 2 * sizeof(int16_t));
            if (!nb) break;
            g_rs = nb;
            g_rscap = out + 16;
        }
        for (k = 0; k < 2; k++) {
            f = (double)a[k] + ((double)b[k] - (double)a[k]) * frac;
            g_rs[out * 2 + (size_t)k] = (int16_t)lrint(f);
        }
        out++;
        p += step;
    }
    g_prev[0] = in[(n - 1) * 2];
    g_prev[1] = in[(n - 1) * 2 + 1];
    g_have_prev = 1;
    g_pos = p - (double)n;
    return out;
}

static void apply_fade(int16_t *buf, size_t frames)
{
    size_t i;
    if (g_fade_left == 0 || !buf) return;
    for (i = 0; i < frames && g_fade_left > 0; i++) {
        const long long num = (long long)(g_fade_frames - g_fade_left + 1);
        const long long den = (long long)g_fade_frames;
        buf[i * 2] = (int16_t)((long long)buf[i * 2] * num / den);
        buf[i * 2 + 1] = (int16_t)((long long)buf[i * 2 + 1] * num / den);
        g_fade_left--;
    }
}

/* shorten a write of n frames to m (< n) with a crossfade into the last fade frames of the full write, so the next
 * frame (which starts after sample n-1) joins without a step */
static void shorten_crossfade(int16_t *buf, size_t n, size_t m)
{
    size_t fade = (size_t)((long long)g_rate * 5 / 1000), j;
    if (m == 0) return;
    if (fade > m) fade = m;
    if (fade > n) fade = n;
    if (fade < 1) fade = 1;
    for (j = 0; j < fade; j++) {
        const size_t dst = m - fade + j;
        const size_t src_b = n - fade + j;
        const long long wb = (long long)j + 1, wa = (long long)fade - wb;
        int k;
        for (k = 0; k < 2; k++) {
            const long long a = buf[dst * 2 + (size_t)k], b = buf[src_b * 2 + (size_t)k];
            buf[dst * 2 + (size_t)k] = (int16_t)((a * wa + b * wb) / (long long)fade);
        }
    }
}

static void linked_recover(void)
{
    note_underrun();
    linked_prepare_prefill();
}

static void linked_write(int16_t *buf, size_t n)
{
    long long space;
    size_t m = n, done = 0;
    if (n == 0) return;
    if (sink_check_xrun()) linked_recover();
    space = sink_space_frames();
    if (space < 0) {
        if (sink_check_xrun()) linked_recover();
        space = sink_space_frames();
        if (space < 0) space = 0;
    }
    if ((size_t)space < m) {
        m = (size_t)space;
        note_shortened();
        if (m == 0) return;
        shorten_crossfade(buf, n, m);
    }
    if (g_sink == SINK_FAKE) {
        if (fake_write(buf, m) < m) note_shortened();
        return;
    }
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        int tries = 0;
        while (done < m && tries++ < 8) {
            snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, buf + done * 2, m - done);
            if (w == -EAGAIN) break;
            if (w == -EPIPE) {
                linked_recover();
                return;
            }
            if (w < 0) {
                if (snd_pcm_recover(g_pcm, (int)w, 1) < 0) return;
                continue;
            }
            done += (size_t)w;
        }
        if (done < m) note_shortened();
    }
#else
    (void)done;
#endif
}

void px_audio_write(const int16_t *s, size_t frames)
{
    if (!s || !frames || !sink_ready() || g_paused) return;
    if (!g_linked) {
        int fill;
        if (g_duck >= 0.999f && g_sfx_pos >= g_sfx_frames) {
            pcm_write_raw(s, frames);
            fill = sink_fill_ms();
            if (fill >= 0) note_fill(fill);
            return;
        }
        {
            int16_t tmp[1024 * 2];
            while (frames > 0) {
                size_t n = frames > 1024 ? 1024 : frames, i;
                for (i = 0; i < n; i++) {
                    int32_t l = (int32_t)(s[i * 2] * g_duck), r = (int32_t)(s[i * 2 + 1] * g_duck);
                    if (g_sfx_pos < g_sfx_frames) {
                        l += g_sfx[g_sfx_pos * 2];
                        r += g_sfx[g_sfx_pos * 2 + 1];
                        g_sfx_pos++;
                    }
                    if (l > 32767) l = 32767;
                    if (l < -32768) l = -32768;
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    tmp[i * 2] = (int16_t)l;
                    tmp[i * 2 + 1] = (int16_t)r;
                }
                pcm_write_raw(tmp, n);
                s += n * 2;
                frames -= n;
            }
            if (g_sfx_pos >= g_sfx_frames) {
                free(g_sfx);
                g_sfx = NULL;
                g_sfx_frames = g_sfx_pos = 0;
            }
        }
        fill = sink_fill_ms();
        if (fill >= 0) note_fill(fill);
        return;
    }
    {
        const int16_t *in = s;
        size_t n = frames, out_n;
        int fill;
        if (sink_check_xrun()) linked_recover();
        fill = sink_fill_ms();
        if (fill >= 0) note_fill(fill);
        update_ratio(fill);
        if (g_duck < 0.999f || g_sfx_pos < g_sfx_frames) {
            size_t i;
            if (frames > g_mixcap) {
                int16_t *b = realloc(g_mix, frames * 2 * sizeof(int16_t));
                if (b) {
                    g_mix = b;
                    g_mixcap = frames;
                }
            }
            if (g_mix && g_mixcap >= frames) {
                for (i = 0; i < frames; i++) {
                    int32_t l = (int32_t)(s[i * 2] * g_duck), r = (int32_t)(s[i * 2 + 1] * g_duck);
                    if (g_sfx_pos < g_sfx_frames) {
                        l += g_sfx[g_sfx_pos * 2];
                        r += g_sfx[g_sfx_pos * 2 + 1];
                        g_sfx_pos++;
                    }
                    if (l > 32767) l = 32767;
                    if (l < -32768) l = -32768;
                    if (r > 32767) r = 32767;
                    if (r < -32768) r = -32768;
                    g_mix[i * 2] = (int16_t)l;
                    g_mix[i * 2 + 1] = (int16_t)r;
                }
                in = g_mix;
            }
            if (g_sfx_pos >= g_sfx_frames) {
                free(g_sfx);
                g_sfx = NULL;
                g_sfx_frames = g_sfx_pos = 0;
            }
        }
        out_n = resample_frame(in, n);
        if (out_n) {
            apply_fade(g_rs, out_n);
            linked_write(g_rs, out_n);
        }
    }
}

void px_audio_duck(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 1.0f) gain = 1.0f;
    g_duck = gain;
}

int px_audio_fill_ms(void)
{
    return sink_fill_ms();
}

void px_audio_pause(int on)
{
    if (g_sink == SINK_FAKE) {
        if (on && !g_paused) {
            fake.len = 0;
            fake.xrun = 0;
        } else if (!on && g_paused) {
            if (g_linked) {
                linked_prepare_prefill();
            } else {
                fake.len = 0;
                fake.xrun = 0;
                fake.rem = 0;
            }
        }
    }
#ifdef PX_HAVE_ALSA
    if (g_sink == SINK_ALSA && g_pcm) {
        if (on && !g_paused) snd_pcm_drop(g_pcm);
        if (!on && g_paused) {
            if (g_linked) linked_prepare_prefill();
            else snd_pcm_prepare(g_pcm);
        }
    }
#endif
    g_paused = on;
}

void px_audio_sfx(const int16_t *s, size_t frames, int rate)
{
#ifdef PX_HAVE_ALSA
    int16_t *o;
    size_t n, i;
    if (!g_pcm || !s || !frames || rate <= 0) return;
    /* (nearest-sample to the device's rate: a menu blip) */
    n = (size_t)((double)frames * g_rate / rate);
    o = malloc(n * 4);
    if (!o) return;
    for (i = 0; i < n; i++) {
        const size_t k = (size_t)((double)i * rate / g_rate);
        o[i * 2] = s[(k < frames ? k : frames - 1) * 2];
        o[i * 2 + 1] = s[(k < frames ? k : frames - 1) * 2 + 1];
    }
    if (g_paused) {
        /* (blocking pause: the device is ours alone; drop what was queued and play it) */
        snd_pcm_drop(g_pcm);
        snd_pcm_prepare(g_pcm);
        pcm_write_raw(o, n);
        alsa_start();
        free(o);
    } else {
        /* (the game keeps playing: mixed into the next writes, never dropping the device's buffer) */
        size_t keep = g_sfx_frames - g_sfx_pos;
        int16_t *m = realloc(g_sfx, (keep + n) * 4);
        if (!m) {
            free(o);
            return;
        }
        if (keep && g_sfx_pos) memmove(m, m + g_sfx_pos * 2, keep * 4);
        memcpy(m + keep * 2, o, n * 4);
        g_sfx = m;
        g_sfx_frames = keep + n;
        g_sfx_pos = 0;
        free(o);
    }
#else
    (void)s;
    (void)frames;
    (void)rate;
#endif
}
