/* The linked audio path on the fake sink (tests/audio.sh): a trace of 16.7 ms frames with 30/40 ms spikes and a
 * guest's double frames; no underrun, no step larger than a sine's natural one at the joins, the fill back near the
 * target in under 2 s, shortened writes with a crossfade, and the session line at the end. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "px.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails;
static const int RATE = 32768;
static const double TARGET = 64.0;
static const long long FRAME_US = 16700;
static const double FRAME_SAMPLES = 16700.0 * 32768.0 / 1e6;   /* 547.23 samples: a GBA frame at 16.7 ms */
static long long g_sim_us;
static long long g_sample, g_nominal;
static int16_t frame[2048 * 2];

static void check(const char *name, int ok, const char *detail)
{
    printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, detail && *detail ? " (" : "", detail ? detail : "");
    if (!ok) fails++;
}

/* the frame count for k nominal frames (no long-run drift: 547/548 samples alternate to the exact rate) */
static size_t samples_for(long long k)
{
    const long long tot = (long long)floor((double)(g_nominal + k) * FRAME_SAMPLES);
    return (size_t)(tot - g_sample);
}

static void gen_sine(size_t frames)
{
    size_t i;
    for (i = 0; i < frames; i++) {
        const double t = (double)g_sample / (double)RATE;
        const int16_t v = (int16_t)lrint(8000.0 * sin(2.0 * M_PI * 440.0 * t));
        frame[i * 2] = v;
        frame[i * 2 + 1] = v;
        g_sample++;
    }
}

/* one write k nominal frames after dt_us of the trace; returns the fill the controller saw before the write (ms) */
static int step(long long dt_us, long long k)
{
    size_t n;
    int before;
    g_sim_us += dt_us;
    px_audio_test_advance(dt_us);
    n = samples_for(k);
    g_nominal += k;
    gen_sine(n);
    before = px_audio_fill_ms();
    px_audio_write(frame, n);
    return before;
}

static int near_target(int fill, int tol)
{
    return fill >= (int)TARGET - tol && fill <= (int)TARGET + tol;
}

/* run normal frames until the fill is within tol of the target; returns the seconds taken (-1 if not) */
static double settle(int tol, int max_frames)
{
    const long long t0 = g_sim_us;
    int i, fill = -1;
    for (i = 0; i < max_frames; i++) {
        fill = step(FRAME_US, 1);
        if (near_target(fill, tol)) return (double)(g_sim_us - t0) / 1e6;
    }
    (void)fill;
    return -1.0;
}

int main(void)
{
    char logp[] = "/tmp/pixelado-audio-XXXXXX";
    int lfd = mkstemp(logp), i, fill;
    char detail[192];
    px_audio_stats st;
    long long max_join;
    double secs;

    close(lfd);
    unlink(logp);
    px_log_open(logp);
    check("open the fake sink linked", px_audio_open("fake", RATE, 1) == 1, "");

    /* open reports the prefilled queue, before any frame has been written */
    fill = px_audio_fill_ms();
    snprintf(detail, sizeof detail, "fill %d ms", fill);
    check("opened prefilled to the target", near_target(fill, 2), detail);

    /* settle at 16.7 ms frames */
    secs = settle(8, 600);
    snprintf(detail, sizeof detail, "%.2f s, fill %d ms", secs, px_audio_fill_ms());
    check("16.7 ms frames settle near the target", secs >= 0.0, detail);

    /* a 30 ms spike and a 40 ms spike: no underrun, back near the target in under 2 s (within 25 ms) */
    fill = step(30000, 1);
    snprintf(detail, sizeof detail, "fill %d ms", fill);
    check("30 ms spike: no underrun, still playing", fill >= 0, detail);
    secs = settle(25, 300);
    snprintf(detail, sizeof detail, "%.2f s", secs);
    check("30 ms spike: fill back near the target in under 2 s", secs >= 0.0 && secs < 2.0, detail);
    settle(8, 600);

    fill = step(40000, 1);
    snprintf(detail, sizeof detail, "fill %d ms after the spike", fill);
    check("40 ms spike: no underrun, still playing", fill >= 0, detail);
    secs = settle(25, 300);
    snprintf(detail, sizeof detail, "%.2f s", secs);
    check("40 ms spike: fill back near the target in under 2 s", secs >= 0.0 && secs < 2.0, detail);
    settle(8, 600);

    /* a guest's double frames: two frames' sound in one go */
    step(FRAME_US, 2);
    step(FRAME_US, 2);
    fill = px_audio_fill_ms();
    snprintf(detail, sizeof detail, "fill %d ms", fill);
    check("guest double frames raise the fill", fill > (int)TARGET + 8, detail);
    secs = settle(25, 300);
    snprintf(detail, sizeof detail, "%.2f s", secs);
    check("guest double frames: fill back near the target in under 2 s", secs >= 0.0 && secs < 2.0, detail);

    /* a long burst of double frames fills the buffer: writes are shortened with a crossfade, never cut */
    for (i = 0; i < 12; i++) step(FRAME_US, 2);
    px_audio_stats_take(&st);
    snprintf(detail, sizeof detail, "%lu shortened, %d ms queued", st.shortened, px_audio_fill_ms());
    check("a full buffer shortens writes instead of dropping them", st.shortened > 0, detail);
    check("no underrun in the burst", st.underruns == 0, detail);

    max_join = px_audio_test_max_join_step();
    snprintf(detail, sizeof detail, "max join step %lld, natural %.0f at ratio 0.98: %.0f", max_join,
             2.0 * 8000.0 * sin(M_PI * 440.0 / RATE), 2.0 * 8000.0 * sin(M_PI * 440.0 / RATE) / 0.98);
    check("no step larger than the resampled sine's natural one at the joins",
          max_join <= 2.0 * 8000.0 * sin(M_PI * 440.0 / RATE) / 0.98 + 2.0, detail);

    px_audio_linked(0);
    fill = px_audio_fill_ms();
    snprintf(detail, sizeof detail, "fill %d ms", fill);
    check("ending the session reopens the solo sink", fill == 0, detail);
    px_audio_linked(1);
    fill = px_audio_fill_ms();
    snprintf(detail, sizeof detail, "fill %d ms", fill);
    check("starting a session reopens the linked sink prefilled to the target", near_target(fill, 2), detail);
    px_audio_linked(0);
    px_audio_close();
    {
        FILE *f = fopen(logp, "r");
        char line[512] = "";
        char b[1024];
        int sessions = 0;
        if (f) {
            while (fgets(b, sizeof b, f)) {
                if (strstr(b, "[audio] session:")) {
                    sessions++;
                    if (sessions == 1) snprintf(line, sizeof line, "%s", strchr(b, '['));
                }
            }
            fclose(f);
        }
        check("one session line each time a session ends, no underrun in the trace",
              sessions == 2 && strstr(line, "[audio] session: 0 underruns,") && strstr(line, "ms (min/avg/max)"),
              line);
    }
    unlink(logp);
    printf("audio: %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
