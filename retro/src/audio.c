/* The sound. On the handhelds (alsa): ALSA's "default" (BananaOS's plug to the codec at 48 kHz: it converts the
 * core's rate), non-blocking, ~64 ms of buffer; what doesn't fit is dropped and the frame pacing (main.c) keeps the
 * buffer near its middle. The device stays ours while the game is paused (Party's menu sounds play here).
 * Elsewhere (null): nothing, with the same accounting. */
#include "px.h"

#include <stdlib.h>
#include <string.h>

#ifdef PX_HAVE_ALSA
#include <alsa/asoundlib.h>
static snd_pcm_t *g_pcm;
#endif

static int g_rate = 48000;
static int g_paused;
static float g_duck = 1.0f;
static int16_t *g_sfx;          /* a menu sound mixed over the game while it runs (the live menu) */
static size_t g_sfx_frames, g_sfx_pos;

int px_audio_rate(void) { return g_rate; }

int px_audio_open(const char *kind, int rate)
{
    g_rate = rate > 0 ? rate : 48000;
#ifdef PX_HAVE_ALSA
    if (!kind || !strcmp(kind, "alsa")) {
        const char *dev = getenv("PIXELADO_CORE_ALSA");
        int r = snd_pcm_open(&g_pcm, dev && *dev ? dev : "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
        if (r < 0) {
            px_log("[alsa] no sound device (%s): playing without sound", snd_strerror(r));
            g_pcm = NULL;
            return 1;
        }
        r = snd_pcm_set_params(g_pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, (unsigned)g_rate, 1, 64000);
        if (r < 0) {
            px_log("[alsa] %d Hz refused (%s): playing without sound", g_rate, snd_strerror(r));
            snd_pcm_close(g_pcm);
            g_pcm = NULL;
            return 1;
        }
        px_log("[alsa] %d Hz, stereo, 64 ms", g_rate);
        return 1;
    }
#endif
    (void)kind;
    px_log("[audio] none (%d Hz)", g_rate);
    return 1;
}

void px_audio_close(void)
{
#ifdef PX_HAVE_ALSA
    if (g_pcm) {
        snd_pcm_drop(g_pcm);
        snd_pcm_close(g_pcm);
        g_pcm = NULL;
    }
#endif
    free(g_sfx);
    g_sfx = NULL;
    g_sfx_frames = g_sfx_pos = 0;
}

#ifdef PX_HAVE_ALSA
static void pcm_write_raw(const int16_t *s, size_t frames)
{
    int tries = 0;
    while (frames > 0 && tries++ < 4) {
        snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, s, frames);
        if (w == -EAGAIN) return;          /* full: the rest dropped */
        if (w < 0) {
            if (snd_pcm_recover(g_pcm, (int)w, 1) < 0) return;
            continue;
        }
        s += (size_t)w * 2;
        frames -= (size_t)w;
    }
}
#endif

void px_audio_write(const int16_t *s, size_t frames)
{
#ifdef PX_HAVE_ALSA
    if (!g_pcm || g_paused) return;
    if (g_duck >= 0.999f && g_sfx_pos >= g_sfx_frames) {
        pcm_write_raw(s, frames);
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
#else
    (void)s;
    (void)frames;
#endif
}

void px_audio_duck(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 1.0f) gain = 1.0f;
    g_duck = gain;
}

int px_audio_fill_ms(void)
{
#ifdef PX_HAVE_ALSA
    snd_pcm_sframes_t d = 0;
    if (!g_pcm || g_paused) return -1;
    if (snd_pcm_delay(g_pcm, &d) < 0) return 0;
    return d < 0 ? 0 : (int)(d * 1000 / g_rate);
#else
    return -1;
#endif
}

void px_audio_pause(int on)
{
#ifdef PX_HAVE_ALSA
    if (g_pcm && on && !g_paused) snd_pcm_drop(g_pcm);
    if (g_pcm && !on && g_paused) snd_pcm_prepare(g_pcm);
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
