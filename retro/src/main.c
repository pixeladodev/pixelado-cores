/* pixelado-retro's program: one libretro core, the handheld's panels, sound and buttons, the link to the other
 * handhelds, and Pixelado Party's channel (its menu, the group's pause). See retro/README.md for the options and
 * common/README.md for how Party runs it. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "cable_tune.h"
#include "ffsound.h"
#include "px.h"
#include "pixelado/line.h"
#include "pixelado/partyctl.h"
#include "pixelado/roomctl.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PX_SYS
#define PX_SYS "retro"
#endif
#ifndef PX_VERSION
#define PX_VERSION "0.0.0"
#endif
#ifndef PX_CORE
#define PX_CORE PX_SYS   /* the core's name in --link-query (gpsp, not the system gba) */
#endif
#ifndef PX_DEFAULT_OPTIONS
#define PX_DEFAULT_OPTIONS ""
#endif
#ifndef PX_SAVE_EXT
#define PX_SAVE_EXT ".srm"
#endif

enum { RC_QUIT = 0, RC_ERROR = 2, RC_END = 10, RC_NO_SESSION = 11, RC_SESSION_LOST = 12 };

static volatile sig_atomic_t g_stop;
static int g_fps_on, g_fps, g_fps10 = -1, g_hud_on, cli_hud;

/* --stats (or --set stats=on): one line a second of the frame loop (PARTY-042): the core's run, the presenter's
 * present of the video (rendered on its thread), the loop's own video call (the copy and the handover), the sleep to
 * the next frame, the frames that ended after their deadline, and the CPU clock and governor (policy0). Times are a
 * mean and a max in ms. Off by default: a few clock reads a frame and nothing else. */
static struct {
    int on, n, late;
    unsigned long long samples;
    long long core_sum, core_max, loop_sum, loop_max, sleep_sum, sleep_max;
} g_st;
static void st_add(long long *sum, long long *max, long long us)
{
    *sum += us;
    if (us > *max) *max = us;
}

/* Cable diagnostics (patch 0007): one line per 10 s of a netpacket cable session, from the
 * core's counters (serialcable_stats) plus this loop's own timings. The guest-ahead switch
 * (patch 0006) comes from --set cable.ahead=on|off|ab or PIXELADO_CABLE_AHEAD (on by default);
 * "ab" alternates every two windows, applied at window boundaries so no window mixes modes. */
static int g_cab_mode = 1;   /* cable.ahead: 0 off, 1 on (default: 60 fps on the consoles, 56 without it), 2 alternate */
static int g_cab_cli;        /* --set cable.ahead was given (env loses to it) */
static struct {
    int active;
    long long win_start_ms, win_index;
    int win_ahead;
    long long frames, core_sum, core_max, late;
    long long iter_start_us, core_us, video_us, audio_us, sleep_us;
    int slow_n;
    unsigned long under0;
} g_cab;
static const unsigned long long cab_edges[20] = { 100, 250, 500, 750, 1000, 1500, 2000, 3000, 4000, 6000,
                                                  8000, 12000, 16000, 24000, 32000, 48000, 64000, 96000, 128000, 192000 };
static double cab_pct(const unsigned long long *hist, unsigned long long count, double pct)
{
    unsigned long long need, cum = 0;
    int i;
    if (!count)
        return 0;
    need = (unsigned long long)(count * pct);
    if (!need)
        need = 1;
    for (i = 0; i < 21; i++) {
        if (cum + hist[i] >= need) {
            const unsigned long long lo = i ? cab_edges[i - 1] : 0;
            const unsigned long long hi = i < 20 ? cab_edges[i] : lo * 2 + 1000;
            if (!hist[i])
                return (double)lo / 1000.0;
            return (lo + (hi - lo) * (double)(need - cum) / (double)hist[i]) / 1000.0;
        }
        cum += hist[i];
    }
    return cab_edges[19] / 1000.0;
}
static int cab_ahead_for(long long win_index)
{
    if (g_cab_mode == 2)
        return ((win_index / 2) % 2) == 0;
    return g_cab_mode == 1;
}
static void cab_line(long long dt_ms)
{
    unsigned long long v[64];
    const double fps = dt_ms > 0 ? g_cab.frames * 1000.0 / (double)dt_ms : 0;
    const int child = px_core_link_child();
    char waitbuf[96], rttbuf[96];
    double xpf;
    if (px_core_cable_stats(v, 64, 1) < 0)
        return;
    if (!v[1] && !px_link_using())
        return;
    xpf = v[0] ? (double)v[1] / (double)v[0] : 0;
    if (child) {
        snprintf(waitbuf, sizeof waitbuf, "-");
        snprintf(rttbuf, sizeof rttbuf, "-");
    } else {
        snprintf(waitbuf, sizeof waitbuf, "%.2f %.2f %.2f %.2f",
                 v[0] ? v[4] / (double)v[0] / 1000.0 : 0,
                 cab_pct(&v[6], v[3], 0.50), cab_pct(&v[6], v[3], 0.95), v[5] / 1000.0);
        snprintf(rttbuf, sizeof rttbuf, "%.2f %.2f %.2f",
                 cab_pct(&v[32], v[29], 0.50), cab_pct(&v[32], v[29], 0.95), v[31] / 1000.0);
    }
    px_log("[cable] 10 s: %.1f fps | xfer/frame %.2f (max %llu) | host wait ms/frame %s | word ready %llu%% | rtt ms %s | core ms/frame %.2f %.2f | loop late %lld | audio underruns %lu | ahead %s",
           fps, xpf, v[2], waitbuf,
           v[28] ? v[27] * 100 / v[28] : 0ULL,
           rttbuf,
           g_cab.frames ? g_cab.core_sum / (double)g_cab.frames / 1000.0 : 0,
           g_cab.core_max / 1000.0,
           g_cab.late,
           px_audio_underruns_total() - g_cab.under0,
           child ? (g_cab.win_ahead ? "on" : "off") : "-");
}
/* Runtime cable options (patch 0009): PIXELADO_CABLE_TUNE="key=value,...", read once here at start and applied
 * through the core. One summary line with the number of keys the core accepted and one line per rejected key;
 * values are never logged. The guest-ahead switch below (cable.ahead / PIXELADO_CABLE_AHEAD) is applied after
 * this and wins for the "ahead" key. A missing or malformed variable changes nothing. */
static void cab_tune_reject(void *ctx, const char *key)
{
    (void)ctx;
    px_log("[cable] tune rejected: %s", key);
}
static void cab_tune_apply(void)
{
    const char *e = getenv("PIXELADO_CABLE_TUNE");
    int applied;
    if (!e)
        return;
    applied = px_cable_tune_apply(e, px_core_cable_tune, cab_tune_reject, NULL);
    px_log("[cable] tune: %d keys applied", applied);
}
static void cab_roll(long long now_ms)
{
    cab_line(now_ms - g_cab.win_start_ms);
    g_cab.win_start_ms = now_ms;
    g_cab.frames = g_cab.core_sum = g_cab.core_max = g_cab.late = 0;
    g_cab.slow_n = 0;
    g_cab.under0 = px_audio_underruns_total();
    g_cab.win_index++;
    g_cab.win_ahead = cab_ahead_for(g_cab.win_index);
    px_core_cable_set_ahead(g_cab.win_ahead);
}
static void st_line(long long dt_ms)
{
    char gov[64] = "?";
    long khz = -1;
    FILE *f;
    if (!g_st.on) return;
    f = fopen("/sys/devices/system/cpu/cpufreq/policy0/scaling_governor", "r");
    if (f) {
        if (fgets(gov, sizeof gov, f)) gov[strcspn(gov, "\n")] = 0;
        fclose(f);
    }
    f = fopen("/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq", "r");
    if (f) {
        if (fscanf(f, "%ld", &khz) != 1) khz = -1;
        fclose(f);
    }
    {
        const double n = g_st.n > 0 ? (double)g_st.n : 1.0;
        long long psum = 0, pmax = 0;
        px_audio_stats as;
        px_video_stats_take(&psum, &pmax);
        px_audio_stats_take(&as);
        const long long samples_s = dt_ms > 0 ? (long long)((g_st.samples * 1000 + (unsigned long long)dt_ms / 2) /
                                                             (unsigned long long)dt_ms) : 0;
        px_log("[stats] 1 s: %d frames, %d late | samples %lld/s | core %.2f/%.2f ms | video %.2f/%.2f ms | loop %.2f/%.2f ms | audio %lu underruns, %lu shortened, fill %d/%d/%d ms | sleep %.2f/%.2f ms | cpu %s %ld kHz",
               g_st.n, g_st.late, samples_s,
               g_st.core_sum / n / 1000.0, g_st.core_max / 1000.0,
               psum / n / 1000.0, pmax / 1000.0,
               g_st.loop_sum / n / 1000.0, g_st.loop_max / 1000.0,
               as.underruns, as.shortened, as.fill_min_ms, as.fill_avg_ms, as.fill_max_ms,
               g_st.sleep_sum / n / 1000.0, g_st.sleep_max / 1000.0,
               gov, khz);
    }
    g_st.n = g_st.late = 0;
    g_st.samples = 0;
    g_st.core_sum = g_st.core_max = g_st.sleep_sum = g_st.sleep_max = 0;
    g_st.loop_sum = g_st.loop_max = 0;
}
static long long g_frame;
static char g_title[128], g_nick[64];
static int g_role, g_player;
static px_card g_card_shown;
static int g_card_valid;
static char g_pause_line[64];
static int g_paused_ui;
static int g_own_pause_ui;   /* our own pause without Party is up (own_pause): the card shows, not Party's picture */
static unsigned long g_panel_seen;   /* Party's picture's change counter at the last card_update (main loop) */
static int g_party_was_up;
/* Party's first picture is on its way: the second panel stays plain, not our card, until it lands or this time passes
 * (an older Party sends none). 0: not waiting */
#define PANEL_WAIT_MS 3000
static long long g_panel_wait_until;
static unsigned long g_panel_wait_seen;   /* the change counter when the wait began: any change ends it */
static int g_live;   /* the live menu: Party has the screen while the game keeps running (PA-GAME-016) */
static int g_was_using;   /* px_link_using() last frame (the LINK line to Party goes on its changes) */
static int g_audio_linked;   /* the link session owns the pace and the audio rate control */
static int g_ff_on;  /* fast-forward: two core runs a loop, the last one's picture, the sound halved */
static int16_t *g_ffbuf;
static size_t g_ffcap, g_ffn;
/* "Fast-forward sound" (PA-EMU-028): on, the two runs' sound keeps its pitch (ffsound.c); off, silence with a short
 * fade. The mode of the last buffer written: 0 normal, 1 shortened, 2 muted */
static int g_ff_sound = 1, g_ff_mode;
static int16_t *g_ffout;
static size_t g_ffoutcap;
static const char *const FF_NAMES[] = {"none", "l2", "r2", "l3", "r3"};

/* an active session for the link rules (live menu, no fast-forward): in a room, its host/guest link up; in
 * autodiscovery, px_link_using() (plugged, with a peer, and the game using it -- PA-EMU-026) */
static int session_active(void) { return px_link_using(); }

/* the game is using its autodiscovery link right now (peer present and the core on it), plugged or not:
 * a fast-forward already on (which unplugged us by AWAY) ends here first, as PA-EMU-026 asks */
static int link_in_use_now(void)
{
    return px_link_is_auto() && px_link_peers() > 1 && px_core_link_in_use();
}

/* fast-forward is not for a room: the others would run at another speed (a link, or the room's socket) */
static int ff_blocked(const char *room_ctl)
{
    return g_role != 0 || (room_ctl && *room_ctl) || session_active() || link_in_use_now();
}

static void ff_set(int on)
{
    g_ff_on = on ? 1 : 0;
    px_log("[ff] %s", g_ff_on ? "on" : "off");
}

/* the stereo sound of one core run, halved: each pair of frames averaged (an odd last frame as it is), into g_ffbuf
 * (grown when it must, never per frame) */
static void ff_add(const int16_t *s, size_t n)
{
    if (g_ffn + n > g_ffcap) {
        size_t cap = g_ffcap ? g_ffcap : 4096;
        int16_t *b;
        while (cap < g_ffn + n) cap *= 2;
        b = realloc(g_ffbuf, cap * 2 * sizeof *b);
        if (!b) return;
        g_ffbuf = b;
        g_ffcap = cap;
    }
    memcpy(g_ffbuf + 2 * g_ffn, s, n * 2 * sizeof *s);
    g_ffn += n;
}

/* a 256-frame ramp over the start of |s|, up (from silence) or down (to silence, the rest zeros) */
static void ff_ramp(int16_t *s, size_t n, int up)
{
    size_t i;
    for (i = 0; i < n; i++) {
        float g = i < 256 ? (float)i / 256.0f : 1.0f;
        if (!up) g = 1.0f - g;
        s[2 * i] = (int16_t)(s[2 * i] * g);
        s[2 * i + 1] = (int16_t)(s[2 * i + 1] * g);
    }
}

/* what to write this loop: |s| holds one core run's sound, or two one after the other when |mode| is not 0 */
static const int16_t *ff_output(const int16_t *s, size_t *n, int mode)
{
    size_t half = *n / 2, i;
    if (mode == 0 && g_ff_mode == 0) return s;
    if (*n > g_ffoutcap) {
        int16_t *b = realloc(g_ffout, *n * 2 * sizeof *b);
        if (!b) return s;
        g_ffout = b;
        g_ffoutcap = *n;
    }
    if (mode == 0) {
        memcpy(g_ffout, s, *n * 2 * sizeof *s);
        if (g_ff_mode == 1) px_ffs_leave(g_ffout, *n);
        else ff_ramp(g_ffout, *n, 1);
    } else if (mode == 1) {
        if (g_ff_mode != 1) px_ffs_reset();
        *n = px_ffs_process(s, *n, g_ffout, g_ffoutcap);
        if (g_ff_mode == 2) ff_ramp(g_ffout, *n, 1);
    } else {
        if (g_ff_mode == 0) {  /* what was coming, faded out */
            for (i = 0; i < half; i++) g_ffout[2 * i] = s[2 * i], g_ffout[2 * i + 1] = s[2 * i + 1];
            ff_ramp(g_ffout, half, 0);
        } else {
            memset(g_ffout, 0, half * 2 * sizeof *g_ffout);
            if (g_ff_mode == 1) px_ffs_leave(g_ffout, half);
        }
        *n = half;
    }
    g_ff_mode = mode;
    return g_ffout;
}

static void on_signal(int s) { (void)s; g_stop = 1; }

static void usage(void)
{
    fprintf(stderr,
            "pixelado-core-" PX_SYS " " PX_VERSION "\n"
            "usage: pixelado-core-" PX_SYS " [options] ROM\n"
            "  --room host|join        a room's game: host it, or join --room-addr\n"
            "  --room-addr IP          the host (join)\n"
            "  --room-port N           the link's TCP port (7067)\n"
            "  --room-players N        the most players (host, 2-4)\n"
            "  --player N              this player's seat (0 the host)\n"
            "  --nickname NAME         shown to the others\n"
            "  --link auto             autodiscovery, no room (PA-EMU-026)\n"
            "  --link-key K            the compatibility key (with --link auto)\n"
            "  --link-players N        the most players by autodiscovery (2-4)\n"
            "  --link-name NAME        our name in the beacon (default: --nickname)\n"
            "  --party-fd FD           Pixelado Party's channel (PIXELADO_PARTY_FD)\n"
            "  --room-ctl SOCK         the room's socket (PIXELADO_ROOM_CTL)\n"
            "  --room-game GID         the room's game id (PIXELADO_ROOM_GAME)\n"
            "  --set key=value         party.fd, room.ctl, room.gid, link.port, screen.scale\n"
            "  --save-dir DIR          where the save goes (<save-dir>/<save-name>" PX_SAVE_EXT ")\n"
            "  --save-name NAME        the save's name (default: the ROM's, without its extension)\n"
            "  --system-dir DIR        the BIOS folder (optional)\n"
            "  --option key=value      a core option\n"
            "  --title TEXT            the game's name as shown\n"
            "  --scale fit|integer|stretch  the game's size: the largest that keeps its aspect ratio (default), whole numbers, or the whole panel\n"
            "  --screen top|bottom     the game's panel (top); the card on the other\n"
#ifdef PX_HAVE_FBDEV
            "  --video fbdev|kms|null  --null-size WxH (the null panels' size, tests)  --null-panels N (tests)  --audio alsa|null  --input evdev|none|script:FILE\n"
#else
            "  --video kms|null  --null-size WxH (the null panels' size, tests)  --null-panels N (tests)  --audio alsa|null  --input evdev|none|script:FILE\n"
#endif
            "  --frames N  --dump-frame N:FILE.ppm  --dump-second-frame N:FILE.ppm  --unpaced  --test-pause-ms N  --test-present-ms N  --log FILE  --fps  --hud  --stats\n"
            "  --link-query CODE [CODE ...]  first argument only: the link mode of each game code, on stdout (up to 256), no game\n");
}

/* --link-query CODE [CODE ...] (argv[1], the first thing main does): LINKQ, one LINK line per code in the order asked
 * (its link mode from px_link_mode; a code that is not 4 characters of [A-Z0-9] is none), LINK_END. Nothing else is
 * written and no display, sound, input, file or network is touched (common/README.md). */
#define PX_LINK_QUERY_MAX 256
static int link_query(int n, char **codes)
{
    char ver[128];
    int i;

    if (n < 1 || n > PX_LINK_QUERY_MAX) {
        fprintf(stderr, "pixelado-core-%s: --link-query takes 1 to %d codes\n", PX_SYS, PX_LINK_QUERY_MAX);
        return RC_ERROR;
    }
    px_line_esc(ver, sizeof ver, PX_VERSION);
    printf("LINKQ proto=1 core=%s version=%s\n", PX_CORE, ver);
    for (i = 0; i < n; i++) {
        const char *c = codes[i], *mode = "none";
        size_t len = strlen(c), k;
        int ok = len == 4;
        char *esc = malloc(3 * len + 1);
        if (!esc) return RC_ERROR;
        for (k = 0; ok && k < len; k++) ok = (c[k] >= 'A' && c[k] <= 'Z') || (c[k] >= '0' && c[k] <= '9');
        if (ok) mode = px_link_mode(c);
        px_line_esc(esc, 3 * len + 1, c);
        printf("LINK code=%s mode=%s\n", esc, mode);
        free(esc);
    }
    printf("LINK_END n=%d\n", n);
    return RC_QUIT;
}

/* ---- the card ---- */
/* the link's state for Party's second panel (PA-GAME-031): LINKST once per change, from the state and peers
 * card_update reads; only when the game has a link (a room, or autodiscovery). The channel dedupes repeats. */
static int g_linkst_on;   /* a non-off LINKST went out (so the way back to off says so once) */
static void linkst_track(void)
{
    const char *s;
    switch (px_link_state()) {
    case PX_LINK_CONNECTING: s = "connecting"; break;
    case PX_LINK_LISTENING: s = "waiting"; break;
    case PX_LINK_CONNECTED: s = "linked"; break;
    case PX_LINK_LOST: s = "lost"; break;
    case PX_LINK_FAILED: s = "failed"; break;
    default:   /* (off: say so once if a linked-ish state went out before, e.g. an auto session that stopped) */
        if (g_linkst_on) {
            g_linkst_on = 0;
            px_party_send_linkst("off", 0);
        }
        return;
    }
    if (!g_role && !px_link_is_auto()) return;
    g_linkst_on = 1;
    px_party_send_linkst(s, px_link_peers());
}

static void card_update(void)
{
    px_card k;
    px_canvas *c = px_video_card();
    const int st = px_link_state(), n = px_link_peers();
    /* Party's picture or our card (PA-GAME-031): the picture shows while the channel is up and Party has given
     * us the screen to it -- not before the first picture, not after PANEL_CLEAR or a closed channel (the
     * channel takes the picture away then), not with no Party, and not while our own pause without Party is up.
     * After SCREEN give (the repaint) the last picture is up again: card_update runs there (h_repaint) with the
     * channel up and no own pause. (px_party_up first: it is what notices a closed channel.) */
    const int up = px_party_up();
    const int want_pic = up && !g_own_pause_ui && pxpanel_has(px_party_panel());
    const int plain = up && !want_pic && !g_own_pause_ui && g_panel_wait_until && px_now_ms() < g_panel_wait_until
                      && pxpanel_changes(px_party_panel()) == g_panel_wait_seen;
    if (!plain) g_panel_wait_until = 0;   /* (once: after a PANEL_CLEAR the card shows at once) */
    px_video_panel_show(want_pic);
    g_panel_seen = pxpanel_changes(px_party_panel());
    linkst_track();
    memset(&k, 0, sizeof k);
    if (plain) {
        k.plain = 1;
        if (g_card_valid && g_card_shown.plain) return;
        g_card_shown = k;
        g_card_valid = 1;
        px_card_draw(c, &k);
        px_video_card_commit();
        return;
    }
    snprintf(k.title, sizeof k.title, "%s", g_title);
    if (g_role == 0) snprintf(k.line[0], sizeof k.line[0], "PLAYING ALONE");
    else snprintf(k.line[0], sizeof k.line[0], "PLAYER %d%s%s%s", g_player + 1, g_role == 1 ? " - HOST" : "",
                  g_nick[0] ? " - " : "", g_nick);
    k.line_col[0] = PX_INK;
    if (g_role) {
        switch (st) {
        case PX_LINK_CONNECTING: snprintf(k.line[1], sizeof k.line[1], "LINK: CONNECTING..."); break;
        case PX_LINK_LISTENING: snprintf(k.line[1], sizeof k.line[1], "LINK: WAITING FOR PLAYERS"); break;
        case PX_LINK_CONNECTED:
            snprintf(k.line[1], sizeof k.line[1], "LINK: %d PLAYERS", n);
            k.line_col[1] = PX_GOOD;
            break;
        case PX_LINK_LOST:
            snprintf(k.line[1], sizeof k.line[1], "LINK LOST");
            k.line_col[1] = PX_WARN;
            break;
        case PX_LINK_FAILED:
            snprintf(k.line[1], sizeof k.line[1], "LINK FAILED: %s", px_link_reason());
            k.line_col[1] = PX_WARN;
            break;
        }
    }
    if (g_pause_line[0]) {
        snprintf(k.line[2], sizeof k.line[2], "%s", g_pause_line);
        k.line_col[2] = PX_ACCENT;
    }
    snprintf(k.foot, sizeof k.foot, "%s", g_paused_ui ? "A: RESUME   F+START: QUIT" : "F: MENU   F+START: QUIT");
    /* (the counter stops while Party's picture is up: Pixelado's HUD is on the game's panel) */
    k.fps = g_fps_on && !g_hud_on && !want_pic ? g_fps : -1;
    if (g_card_valid && !memcmp(&k, &g_card_shown, sizeof k)) return;
    g_card_shown = k;
    g_card_valid = 1;
    px_card_draw(c, &k);   /* (the canvas is kept fresh either way: it is what shows when the picture goes) */
    if (!want_pic) px_video_card_commit();   /* (with the picture up the presenter owns the second panel) */
}

/* the audio follows the link session: linked while a host or guest has the session, solo when it ends */
static void audio_link_track(void)
{
    const int st = px_link_state();
    const int on = px_link_is_auto() ? px_link_using()
                                     : g_role != 0 && st != PX_LINK_OFF && st != PX_LINK_FAILED && st != PX_LINK_LOST;
    if (on == g_audio_linked) return;
    g_audio_linked = on;
    px_audio_linked(on);
}

/* ---- the room's link state, said to the room once per change ---- */
static int g_said_state = -1;
static void room_track(void)
{
    const int st = px_link_state();
    if (px_link_is_auto()) { audio_link_track(); return; }   /* (autodiscovery is no room's session) */
    audio_link_track();
    if (st == g_said_state) return;
    if (st == PX_LINK_LISTENING && g_said_state < 0) px_room_session("listening", NULL);
    else if (st == PX_LINK_CONNECTED && g_role == 2) px_room_session("connected", NULL);
    else if (st == PX_LINK_LOST) {
        if (!px_link_retrying()) px_room_session("lost", px_link_reason());   /* (while retrying, the room hears nothing: it reconnects or fails at the deadline) */
    }
    else if (st == PX_LINK_FAILED) px_room_session("failed", px_link_reason());
    g_said_state = st;
}

/* ---- Party's host ---- */
static int h_drop(void *c) { (void)c; return px_video_drop_master(); }
static int h_take(void *c, int ms) { (void)c; return px_video_take_master(ms); }
static void h_size(void *c, int *w, int *h) { (void)c; px_video_panel_size(w, h); }
static int h_grab(void *c, int p, uint32_t *d, int w, int h) { (void)c; return px_video_grab(p, d, w, h); }
static void h_repaint(void *c) { (void)c; g_card_valid = 0; card_update(); px_video_repaint(); }
static void h_hold(void *c, int on) { (void)c; px_link_hold(on); }
static int h_others(void *c, char *n, size_t cap) { (void)c; return px_link_holders(n, cap); }
/* the screen scale: fit or integer, live; kept in the core's own settings so the next game starts with it */
static void scale_apply(int mode, int save)
{
    px_video_scale_set(mode);
    if (save) px_sys_conf_set("screen.scale", mode == PX_SCALE_STRETCH ? "stretch" : mode == PX_SCALE_INTEGER ? "integer" : "fit");
}
/* a name (integer, fit, stretch) or its number (0, 1, 2); anything else is fit */
static int scale_parse(const char *v)
{
    if (!strcmp(v, "integer") || !strcmp(v, "int") || !strcmp(v, "0")) return PX_SCALE_INTEGER;
    if (!strcmp(v, "stretch") || !strcmp(v, "2")) return PX_SCALE_STRETCH;
    return PX_SCALE_FIT;
}
/* Pixelado's HUD (key=hud, Party's HUD row): kept in the core's own settings so the next game starts with it */
static void hud_apply(int on, int save)
{
    g_hud_on = on ? 1 : 0;
    px_video_hud(g_hud_on);
    if (save) px_sys_conf_set("hud", g_hud_on ? "on" : "off");
}
static void h_opts_open(void *c, int *v, int *b, int *f, int *sc)
{
    (void)c;
    *sc = px_video_scale_get();
    *v = px_sys_volume_get();
    *b = px_sys_brightness_get();
    *f = g_fps_on;
}
static void h_opt_set(void *c, const char *k, int v)
{
    (void)c;
    if (!strcmp(k, "volume")) px_sys_volume_set(v);
    else if (!strcmp(k, "ff.button")) {
        if (v >= PX_FF_NONE && v <= PX_FF_R3) {
            px_input_ff_button(v);
            px_log("[ff] button %s", FF_NAMES[v]);
        }
    }
    else if (!strcmp(k, "ff.sound")) g_ff_sound = v != 0;
    else if (!strcmp(k, "brightness")) px_sys_brightness_set(v);
    else if (!strcmp(k, "fps")) g_fps_on = v != 0;
    else if (!strcmp(k, "hud")) hud_apply(v != 0, 1);
    else if (!strcmp(k, "hud.items")) px_video_hud_items(v);   /* (Party keeps these; the core never saves them) */
    else if (!strcmp(k, "hud.column")) px_video_hud_column(v);
    else if (!strcmp(k, "hud.cpu")) px_video_hud_temp(0, v);
    else if (!strcmp(k, "hud.gpu")) px_video_hud_temp(1, v);
    else if (!strcmp(k, "hud.bat")) px_video_hud_temp(2, v);
    else if (!strcmp(k, "screen.scale")) scale_apply(v == PX_SCALE_INTEGER || v == PX_SCALE_STRETCH ? v : PX_SCALE_FIT, 1);
}
static int h_hud_get(void *c) { (void)c; return g_hud_on; }
/* Party's save states (PA-GAME-029): online = a link session with a peer; refused by states.c when online */
static int h_online_get(void *c) { (void)c; return px_states_on() ? (px_link_is_auto() ? px_link_using() : px_link_peers() > 1) : -1; }
static int h_state_save(void *c, int slot, const char **why) { int w = px_states_save(slot, NULL); *why = px_states_why_name(w); (void)c; return w == PX_STATES_OK; }
static int h_state_load(void *c, int slot, const char **why) { int w = px_states_load(slot, NULL); *why = px_states_why_name(w); (void)c; return w == PX_STATES_OK; }
static int h_tick(void *c, int *v, int *b) { (void)c; return px_sys_opts_tick(v, b); }
static void h_opts_close(void *c) { (void)c; px_sys_brightness_save(); }
static void h_sound(void *c, int id) { (void)c; px_sys_sound(id); }
static void h_quit(void *c) { (void)c; }
static int h_held(void *c) { (void)c; return px_input_menu_held_ms(); }
static int h_stopping(void *c) { (void)c; return g_stop || px_room_poll(); }
static void h_idle(void *c) { (void)c; px_link_service(0); px_autolink_service(); room_track(); }
static int h_lan(void *c, char *o, size_t cap) { (void)c; return px_link_lan_lines(o, cap); }
static void h_log(void *c, const char *l) { (void)c; px_log("%s", l); }

static px_party_host g_host = {NULL, h_drop, h_take, h_size, h_grab, h_repaint, h_hold, h_others, h_opts_open,
                               h_opt_set, h_tick, h_opts_close, h_sound, h_quit, h_held, h_stopping, h_idle, h_lan,
                               NULL, h_log, h_hud_get, h_online_get, h_state_save, h_state_load};

static void sleep_ms(int ms)
{
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}

/* the pause without Party (no channel, or Party failed): the card says it, the game panel keeps the last frame.
 * held: our own (A, B, Start or the menu button resumes); else others hold the group (wait until they let go).
 * Returns 0 to go on, 1 to quit */
static int g_test_pause_ms;
static int own_pause(int held)
{
    const long long t0 = px_now_ms();
    char names[256];
    int was_held = -1;
    g_own_pause_ui = 1;   /* (our card shows here, not Party's picture) */
    for (;;) {
        int n;
        if (g_stop || px_room_poll()) return 1;
        px_link_service(0);
        px_autolink_service();   /* (the away goes out and the unplug lands while we pause) */
        room_track();
        px_input_poll(-1);
        if (px_input_quit()) return 1;
        n = px_link_holders(names, sizeof names);
        if (held) {
            if (px_input_any_pressed((1u << RETRO_DEVICE_ID_JOYPAD_A) | (1u << RETRO_DEVICE_ID_JOYPAD_B) |
                                     (1u << RETRO_DEVICE_ID_JOYPAD_START)) || px_input_menu() ||
                (g_test_pause_ms > 0 && px_now_ms() - t0 >= g_test_pause_ms)) {
                held = 0;
                px_link_hold(0);
                px_log("[pause] our pause is over%s", n ? ": waiting for the others" : "");
            }
        } else {
            if (n == 0) return 0;
            if (px_input_menu()) {
                held = 1;
                px_link_hold(1);
                px_log("[pause] our menu too");
            }
        }
        if (held != was_held || held == 0) {
            char *nl = strchr(names, '\n');
            if (nl) *nl = 0;   /* (the first one's name on the card) */
            if (held) snprintf(g_pause_line, sizeof g_pause_line, "PAUSED");
            else snprintf(g_pause_line, sizeof g_pause_line, "%s IS IN THE MENU", names[0] ? names : "A PLAYER");
            g_paused_ui = held;
            card_update();
            was_held = held;
        }
        px_video_service();
        sleep_ms(16);
    }
}

/* a menu (ours) or the others' pause: Party's screens when Party is there, else our own. 0 go on, 1 quit */
static int pause_group(int ours)
{
    int quit = 0;
    char names[256];
    if (ours) px_link_hold(1);
    if (ours) px_autolink_set_away(1);   /* (autodiscovery: our pause unplugs both; in a room, no-op) */
    px_autolink_service();               /* (the AWAY goes out now; the pause loops above keep servicing) */
    px_audio_pause(1);
    px_log("[pause] %s (frame %lld)", ours ? "our menu" : "the others' menu", g_frame);
    if (px_link_holders(names, sizeof names) || ours) {
        if (!ours) {
            char *nl = strchr(names, '\n');
            if (nl) *nl = 0;
            snprintf(g_pause_line, sizeof g_pause_line, "%s IS IN THE MENU", names);
        } else
            snprintf(g_pause_line, sizeof g_pause_line, "PAUSED");
        card_update();
    }
    if (px_party_up()) {
        const px_party_menu_result r = px_party_menu(&g_host, ours);
        if (r == PX_PARTY_QUIT) quit = 1;
        else if (r != PX_PARTY_DONE) quit = own_pause(ours);   /* FALLBACK (our hold kept), UNAVAILABLE */
    } else
        quit = own_pause(ours);
    g_own_pause_ui = 0;
    if (!quit) px_link_hold(0);
    if (ours) px_autolink_set_away(0);
    g_pause_line[0] = 0;
    g_paused_ui = 0;
    card_update();
    px_input_regain();
    px_audio_pause(0);
    px_log("[pause] over (frame %lld)", g_frame);
    return quit;
}

static void sleep_until_us(long long t)
{
#if defined(__linux__)
    struct timespec ts;
    ts.tv_sec = (time_t)(t / 1000000);
    ts.tv_nsec = (long)(t % 1000000) * 1000;
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR && !g_stop) {}
#else
    long long d = t - px_now_us();
    if (d > 0) {
        struct timespec ts = {(time_t)(d / 1000000), (long)(d % 1000000) * 1000};
        nanosleep(&ts, NULL);
    }
#endif
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--link-query")) return link_query(argc - 2, argv + 2);
    const char *rom = NULL, *save_dir = NULL, *save_name = NULL, *system_dir = NULL, *title = NULL;
    const char *video = NULL, *audio = NULL, *input = NULL, *logf = NULL, *addr = NULL, *dump = NULL, *dump2 = NULL;
    const char *party_fd = getenv("PIXELADO_PARTY_FD"), *room_ctl = getenv("PIXELADO_ROOM_CTL");
    const char *auto_key = "", *auto_name = NULL;
    int auto_link = 0, auto_players = 2;
    char auto_mode[24] = "none", proto_buf[96];
    const char *gid = getenv("PIXELADO_ROOM_GAME"), *top = getenv("PIXELADO_CORE_TOP");
    const char *opts[32];
    char defopts[256], save_path[1024];
    int nopts = 0, port = 7067, players = 2, screen = 0, unpaced = 0, rc = RC_QUIT, i;
    long long frames = -1, dump_at = -1, dump2_at = -1;
    px_core_cfg cc;
    px_video_cfg vc;
    px_link_cfg lc;
    double fps;
    long long next, fps_t0, link_target = 0;
    int fps_n = 0, cli_scale = -1, null_w = 0, null_h = 0, null_panels = 0, test_present = 0;

#ifdef PX_MUOS
    /* muOS: ALSA's default PCM is PipeWire's plugin, whose socket lives in /run */
    if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/run", 0);
    if (!getenv("PIPEWIRE_RUNTIME_DIR")) setenv("PIPEWIRE_RUNTIME_DIR", "/run", 0);
#endif
    if (!top || !*top) top = getenv("BANANADS_TOP");
    if (getenv("PIXELADO_ROOM_PLAYER")) g_player = atoi(getenv("PIXELADO_ROOM_PLAYER"));
    {   /* the fast-forward button: none, l2, r2, l3 or r3; missing or unknown: r2 */
        const char *ffb = getenv("PIXELADO_FF_BUTTON");
        int b;
        for (b = 0; ffb && b <= PX_FF_R3; b++)
            if (!strcmp(ffb, FF_NAMES[b])) break;
        px_input_ff_button(ffb && b <= PX_FF_R3 ? b : PX_FF_R2);
    }
    if (getenv("PIXELADO_FF_SOUND")) g_ff_sound = atoi(getenv("PIXELADO_FF_SOUND")) != 0;
    /* the build's own option defaults first, the command line's over them */
    snprintf(defopts, sizeof defopts, "%s", PX_DEFAULT_OPTIONS);
    {
        char *save = NULL, *t;
        for (t = strtok_r(defopts, " ", &save); t && nopts < 16; t = strtok_r(NULL, " ", &save)) opts[nopts++] = t;
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
#define TAKE(name) (!strcmp(a, name) && v && (i++, 1))
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else if (!strcmp(a, "--version")) { printf("pixelado-core-%s %s\n", PX_SYS, PX_VERSION); return 0; }
        else if (TAKE("--room")) g_role = !strcmp(v, "host") ? 1 : !strcmp(v, "join") ? 2 : 0;
        else if (TAKE("--room-addr")) addr = v;
        else if (TAKE("--room-port")) port = atoi(v);
        else if (TAKE("--room-players")) players = atoi(v);
        else if (TAKE("--player")) g_player = atoi(v);
        else if (TAKE("--nickname")) snprintf(g_nick, sizeof g_nick, "%s", v);
        else if (TAKE("--link")) auto_link = !strcmp(v, "auto");
        else if (TAKE("--link-key")) auto_key = v;
        else if (TAKE("--link-players")) auto_players = atoi(v);
        else if (TAKE("--link-name")) auto_name = v;
        else if (TAKE("--party-fd")) party_fd = v;
        else if (TAKE("--room-ctl")) room_ctl = v;
        else if (TAKE("--room-game")) gid = v;
        else if (TAKE("--save-dir")) save_dir = v;
        else if (TAKE("--save-name")) save_name = v;
        else if (TAKE("--system-dir")) system_dir = v;
        else if (TAKE("--option")) { if (nopts < 32) opts[nopts++] = v; }
        else if (TAKE("--title")) title = v;
        else if (TAKE("--null-size")) { null_w = atoi(v); null_h = strchr(v, 'x') ? atoi(strchr(v, 'x') + 1) : 0; }
        else if (TAKE("--null-panels")) null_panels = atoi(v);
        else if (TAKE("--scale")) { cli_scale = scale_parse(v); }
        else if (TAKE("--screen")) screen = !strcmp(v, "bottom");
        else if (TAKE("--top")) top = v;
        else if (TAKE("--video")) video = v;
        else if (TAKE("--audio")) audio = v;
        else if (TAKE("--input")) input = v;
        else if (TAKE("--frames")) frames = atoll(v);
        else if (TAKE("--dump-frame")) { dump_at = atoll(v); dump = strchr(v, ':') ? strchr(v, ':') + 1 : NULL; }
        else if (TAKE("--dump-second-frame")) { dump2_at = atoll(v); dump2 = strchr(v, ':') ? strchr(v, ':') + 1 : NULL; }
        else if (TAKE("--log")) logf = v;
        else if (TAKE("--test-pause-ms")) g_test_pause_ms = atoi(v);
        else if (TAKE("--test-present-ms")) test_present = atoi(v);
        else if (!strcmp(a, "--unpaced")) unpaced = 1;
        else if (!strcmp(a, "--fps")) g_fps_on = 1;
        else if (!strcmp(a, "--hud")) cli_hud = 1;
        else if (!strcmp(a, "--stats")) g_st.on = 1;
        else if (TAKE("--set")) {
            if (!strncmp(v, "party.fd=", 9)) party_fd = v + 9;
            else if (!strncmp(v, "room.ctl=", 9)) room_ctl = v + 9;
            else if (!strncmp(v, "room.gid=", 9)) gid = v + 9;
            else if (!strncmp(v, "link.port=", 10)) port = atoi(v + 10);
            else if (!strncmp(v, "screen.scale=", 13)) cli_scale = scale_parse(v + 13);
            else if (!strcmp(v, "stats=on")) g_st.on = 1;
            else if (!strcmp(v, "stats=off")) g_st.on = 0;
            else if (!strncmp(v, "cable.ahead=", 12)) {
                if (!strcmp(v + 12, "off")) { g_cab_mode = 0; g_cab_cli = 1; }
                else if (!strcmp(v + 12, "ab")) { g_cab_mode = 2; g_cab_cli = 1; }
                else if (!strcmp(v + 12, "on")) { g_cab_mode = 1; g_cab_cli = 1; }
                else fprintf(stderr, "pixelado-core-%s: --set %s ignored\n", PX_SYS, v);
            }
            else fprintf(stderr, "pixelado-core-%s: --set %s ignored\n", PX_SYS, v);
        } else if (a[0] == '-' && a[1] == '-') {
            fprintf(stderr, "pixelado-core-%s: unknown option %s\n", PX_SYS, a);
            usage();
            return RC_ERROR;
        } else
            rom = a;
#undef TAKE
    }
    if (!rom) { usage(); return RC_ERROR; }
    if (g_role == 2 && (!addr || !*addr)) { fprintf(stderr, "--room join needs --room-addr\n"); return RC_ERROR; }
    if (g_role == 1) g_player = 0;
    if (players < 2) players = 2;
    if (auto_link && g_role != 0) {   /* (autodiscovery is only without a room) */
        fprintf(stderr, "--link auto ignored with --room\n");
        auto_link = 0;
    }
    if (auto_players < 2) auto_players = 2;
    if (auto_players > 4) auto_players = 4;

    px_log_open(logf);
    px_video_stats(g_st.on);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGHUP, on_signal);
    px_log("pixelado-core-%s %s: %s (%s%s%s)", PX_SYS, PX_VERSION, rom, g_role == 1 ? "host" : g_role == 2 ? "join " : "alone",
           g_role == 2 ? addr : "", party_fd ? ", with Party" : "");

    /* the title: as given, else the ROM's name without its folder and extension */
    {
        const char *b = base_name(rom);
        const char *dot = strrchr(b, '.');
        size_t n = dot ? (size_t)(dot - b) : strlen(b);
        if (title) snprintf(g_title, sizeof g_title, "%s", title);
        else {
            if (n >= sizeof g_title) n = sizeof g_title - 1;
            memcpy(g_title, b, n);
            g_title[n] = 0;
        }
        /* the save: <save-dir>/<save-name>.srm, the save-name the ROM's (BananaOS's RetroArch and BananaFront name it so) */
        if (save_dir) {
            char sn[512];
            if (save_name) snprintf(sn, sizeof sn, "%s", save_name);
            else {
                if (n >= sizeof sn) n = sizeof sn - 1;
                memcpy(sn, b, n);
                sn[n] = 0;
            }
            mkdir(save_dir, 0755);
            snprintf(save_path, sizeof save_path, "%s/%s%s", save_dir, sn, PX_SAVE_EXT);
        } else {
            /* (no folder given: beside the ROM, as a standalone emulator does) */
            snprintf(save_path, sizeof save_path, "%.*s%s", (int)(strrchr(rom, '.') ? strrchr(rom, '.') - rom : (long)strlen(rom)),
                     rom, PX_SAVE_EXT);
        }
    }

    if (room_ctl && *room_ctl) {
        if (px_room_open(room_ctl, PX_SYS, gid, "pause-own")) px_log("[room] on the room's socket");
        else px_log("[room] no room socket at %s: playing without it", room_ctl);
    }

    memset(&vc, 0, sizeof vc);
    vc.kind = video;
    vc.top = top;
    vc.game_panel = screen;
    vc.null_w = null_w;
    vc.null_h = null_h;
    vc.null_panels = null_panels;
    vc.test_present_ms = test_present;
    {   /* the scale: the core's saved setting (default fit), the command line over it */
        char sv[16];
        if (px_sys_conf_get("screen.scale", sv, sizeof sv)) px_video_scale_set(scale_parse(sv));
        if (px_sys_conf_get("hud", sv, sizeof sv)) hud_apply(!strcmp(sv, "on") || !strcmp(sv, "1"), 0);
        if (cli_scale >= 0) px_video_scale_set(cli_scale);
        if (cli_hud) hud_apply(1, 0);
    }
    if (!px_video_open(&vc)) {
        px_log("no display");
        px_room_close("error");
        return RC_ERROR;
    }
    px_input_open(input);

    memset(&cc, 0, sizeof cc);
    cc.rom = rom;
    cc.system_dir = system_dir;
    cc.save_path = save_path;
    for (i = 0; i < nopts; i++) cc.options[cc.noptions++] = opts[i];
    if (!px_core_load(&cc)) {
        px_room_close("error");
        px_video_close();
        return RC_ERROR;
    }
    g_audio_linked = g_role != 0;   /* (the role is known now; a later session change reopens it in room_track) */
    px_audio_open(audio, px_core_sample_rate(), g_audio_linked);
    fps = px_core_fps();

    {   /* (Party's second panel, PA-GAME-031: offered only where there is one -- KMS with two panels, or null
         * pretending two; never fbdev/muOS or one panel. HELLO then carries caps=panel-image and PANEL) */
        int pw = 0, ph = 0;
        if (px_video_second_panel(&pw, &ph)) px_party_set_panel(1, pw, ph);
    }
    if (party_fd && *party_fd) {
        if (px_states_on()) px_party_set_states(1, (int)px_states_version());   /* (HELLO: caps=states, statever) */
        px_party_set_hud_items(1);   /* (HELLO: caps=hud-items; the HUD draws Party's chosen chips) */
        if (px_party_open(atoi(party_fd), PX_SYS,
                          "pause-own,screen,live-menu,toast-image,ff-sound",
                          g_title, 0, gid)) {
            int pw = 0, ph = 0;
            px_log("[party] on Party's channel (fd %s)", party_fd);
            if (px_video_second_panel(&pw, &ph)) {
                g_panel_wait_until = px_now_ms() + PANEL_WAIT_MS;
                g_panel_wait_seen = pxpanel_changes(px_party_panel());
            }
        } else
            px_log("[party] fd %s is no channel: our own pause", party_fd);
    }

    memset(&lc, 0, sizeof lc);
    lc.role = g_role;
    lc.addr = addr;
    lc.port = port;
    lc.players = players;
    lc.player = g_player;
    lc.name = g_nick;
    lc.retry_s = 15;
    {
        const struct retro_netpacket_callback *np = px_core_netpacket();
        snprintf(proto_buf, sizeof proto_buf, "%s", np && np->protocol_version ? np->protocol_version : px_core_version());
        lc.proto = proto_buf;
        if (g_role) px_link_start(&lc, np);
    }
    if (auto_link) {   /* (autodiscovery: beacon now, the link itself when the pick says so) */
        FILE *rf = fopen(rom, "rb");
        char code[8] = "";
        if (rf) {
            if (fseek(rf, 0xAC, SEEK_SET) == 0 && fread(code, 1, 4, rf) == 4) code[4] = 0;
            fclose(rf);
        }
        snprintf(auto_mode, sizeof auto_mode, "%s", code[0] ? px_link_mode(code) : "none");
        {
            px_auto_cfg ac;
            memset(&ac, 0, sizeof ac);
            ac.key = auto_key;
            ac.mode = auto_mode;
            ac.ver = px_core_version();
            ac.proto = proto_buf;
            ac.name = auto_name ? auto_name : g_nick;
            ac.max_players = auto_players;
            ac.netpacket = px_core_netpacket();
            px_autolink_start(&ac);
        }
    }
    card_update();

    /* a guest: the game starts once it is in the host's session (tried for 15 s) */
    while (g_role == 2 && px_link_state() == PX_LINK_CONNECTING && !g_stop) {
        px_link_service(0);
        if (px_room_poll()) break;
        px_input_poll(-1);
        if (px_input_quit()) { g_stop = 1; break; }
        if (px_party_up()) px_party_poll(&g_host);   /* (Party's picture of the second panel, while it connects) */
        card_update();
        sleep_ms(20);
    }
    room_track();
    if (px_room_ended()) rc = RC_END;
    else if (g_role && px_link_state() == PX_LINK_FAILED) {
        px_log("no session: %s", px_link_reason());
        rc = RC_NO_SESSION;
        g_stop = 1;
    }
    card_update();

    if (!g_cab_cli) {
        const char *e = getenv("PIXELADO_CABLE_AHEAD");
        if (e) {
            if (!strcmp(e, "off")) g_cab_mode = 0;
            else if (!strcmp(e, "ab")) g_cab_mode = 2;
            else if (!strcmp(e, "on")) g_cab_mode = 1;
        }
    }
    {
        unsigned long long probe[64];
        g_cab.active = px_core_cable_stats(probe, 64, 1) >= 0;
        g_cab.win_start_ms = px_now_ms();
        g_cab.win_index = 0;
        g_cab.win_ahead = cab_ahead_for(0);
        g_cab.under0 = px_audio_underruns_total();
        cab_tune_apply();
        if (g_cab.active)
            px_core_cable_set_ahead(g_cab.win_ahead);
    }

    next = px_now_us();
    fps_t0 = px_now_ms();
    while (!g_stop) {
        int menu, others;
        char names[256];
        px_link_service(1);
        px_autolink_service();
        {
            const int using = px_link_is_auto() && px_link_using();   /* (LINK is autodiscovery's; a room's is LINKST) */
            if (using != g_was_using) {
                g_was_using = using;
                px_party_send_link(using, using ? px_autolink_peer_name() : "");
                if (using) px_log("[autolink] using: on (%s)", px_autolink_peer_name());
                else px_log("[autolink] using: off");
            }
        }
        room_track();
        if (px_room_poll()) { rc = RC_END; break; }
        if (g_live) {
            const int lr = px_party_live_poll(&g_host);
            if (lr == PX_PARTY_LIVE_GIVEN) {
                g_live = 0;
                px_input_neutral(0);
                px_input_regain();
                px_audio_duck(1.0f);
                px_log("[menu] live menu closed (frame %lld)", g_frame);
            } else if (lr == PX_PARTY_LIVE_QUIT) {
                g_live = 0;
                px_input_neutral(0);
                px_audio_duck(1.0f);
                rc = px_room_ended() ? RC_END : RC_QUIT;
                break;
            } else if (lr == PX_PARTY_LIVE_LOST) {
                g_live = 0;
                px_input_neutral(0);
                px_input_regain();
                px_audio_duck(1.0f);
                px_log("[menu] live menu failed (frame %lld): our own pause", g_frame);
                if (pause_group(1)) {
                    rc = px_room_ended() ? RC_END : RC_QUIT;
                    break;
                }
                next = px_now_us();
                continue;
            }
        } else if (px_party_up()) {
            px_party_poll(&g_host);   /* (the channel read every frame; nothing waits to be read) */
        }
        if (!g_live) {
            /* Party's picture changed (or the channel went: the card is back): the second panel follows now */
            const int up = px_party_up();
            if (g_party_was_up && !up) { g_card_valid = 0; card_update(); }
            g_party_was_up = up;
            if (pxpanel_changes(px_party_panel()) != g_panel_seen ||
                (g_panel_wait_until && px_now_ms() >= g_panel_wait_until)) card_update();
        }
        linkst_track();   /* (once per change; also from card_update, which reads the same state) */
        if (g_cab.active) g_cab.iter_start_us = px_now_us();
        px_input_poll(g_frame);
        if (px_input_quit()) { rc = RC_QUIT; break; }
        if (frames >= 0 && g_frame >= frames) break;
        menu = px_input_menu();
        others = px_link_holders(names, sizeof names);
        if (!g_live && menu && session_active() && px_party_up()) {
            if (px_party_live_begin(&g_host)) {
                g_live = 1;
                px_input_neutral(1);
                px_audio_duck(0.35f);
                px_log("[menu] live menu: Party has the screen, the game goes on (frame %lld)", g_frame);
                menu = 0;
            }
        }
        if (!g_live && (menu || others)) {
            if (pause_group(menu)) {
                rc = px_room_ended() ? RC_END : RC_QUIT;
                break;
            }
            next = px_now_us();
            continue;
        }
        if (px_input_ff_pressed()) {
            if (g_ff_on) ff_set(0);
            else if (!ff_blocked(room_ctl)) ff_set(1);
        }
        if (g_ff_on && ff_blocked(room_ctl)) ff_set(0);
        px_autolink_set_away(g_ff_on);   /* (fast-forwarding also unplugs both, PA-EMU-026) */
        {
            /* one core run, or two with fast-forward: the first one's picture is not shown, the sound of both runs is
             * halved to one buffer's length (ff_add), so the pace stays one period a loop */
            const int runs = g_ff_on ? 2 : 1;
            int k;
            g_ffn = 0;
            for (k = 0; k < runs; k++) {
                const long long t0 = (g_st.on || g_cab.active) ? px_now_us() : 0;
                int w, h, pitch;
                size_t n;
                const int16_t *s;
                px_core_run();
                if (g_st.on) st_add(&g_st.core_sum, &g_st.core_max, px_now_us() - t0);
                if (g_cab.active) {
                    const long long us = px_now_us() - t0;
                    g_cab.frames++;
                    g_cab.core_sum += us;
                    if (us > g_cab.core_max) g_cab.core_max = us;
                    g_cab.core_us = us;
                }
                g_frame++;
                g_st.n++;
                fps_n++;
                s = px_core_samples(&n);
                if (runs == 2) ff_add(s, n);
                if (k + 1 < runs) continue;
                if (runs == 2) {
                    s = g_ffbuf;
                    n = g_ffn;
                }
                {
                    const uint16_t *f = px_core_frame(&w, &h, &pitch);
                    if (f) {
                        const long long tv = (g_st.on || g_cab.active) ? px_now_us() : 0;
                        px_video_frame(f, w, h, pitch);
                        if (g_st.on) st_add(&g_st.loop_sum, &g_st.loop_max, px_now_us() - tv);
                        if (g_cab.active) g_cab.video_us = px_now_us() - tv;
                    }
                }
                if (s && n) s = ff_output(s, &n, runs == 2 ? (g_ff_sound ? 1 : 2) : 0);
                if (s && n) {
                    const long long ta = g_cab.active ? px_now_us() : 0;
                    px_audio_write(s, n);
                    if (g_cab.active) g_cab.audio_us = px_now_us() - ta;
                    g_st.samples += n;
                }
            }
        }
        if (dump && g_frame == dump_at) {
            px_video_dump_ppm(dump);
            px_log("[test] frame %lld dumped to %s", g_frame, dump);
        }
        if (dump2 && g_frame == dump2_at) {
            px_video_dump_second_ppm(dump2);
            px_log("[test] frame %lld second panel dumped to %s", g_frame, dump2);
        }
        px_core_save(0);
        {
            const long long now_ms = px_now_ms();
            if (now_ms - fps_t0 >= 1000) {
                const long long dt_ms = now_ms - fps_t0;
                g_fps10 = (int)(fps_n * 10000 / dt_ms);
                px_video_hud_fps(g_fps10);
                g_fps = g_fps10 / 10;
                fps_n = 0;
                fps_t0 = now_ms;
                st_line(dt_ms);
                if (g_fps_on) card_update();
                else if (g_role) card_update();   /* (the link's state) */
            }
        }
        /* the pace: the core's own rate (the GBA's 59.73 Hz), nudged by at most 0.5% to keep the sound buffer
         * near 40 ms (the panels' 60 Hz shows a frame twice every ~4 s: no tear, no drop) */
        if (!unpaced) {
            double period = 1e6 / fps;
            const int fill = g_audio_linked ? -1 : px_audio_fill_ms();
            const long long now = px_now_us();
            if (fill >= 0) {
                double adj = (fill - 40) / 40.0 * 0.005;
                if (adj > 0.005) adj = 0.005;
                if (adj < -0.005) adj = -0.005;
                period *= 1.0 + adj;
            }
            if (g_cab.active && px_core_cable_want_next()) {
                /* the guest wants the next frame now (its next word is not ready yet): this
                 * frame was just presented above; run the next at once. The parent-grid
                 * targets below take the time back over the following frames, so the mean
                 * rate stays the parent's and no frame is skipped on screen */
                next = now;
                link_target = next;
            } else if (g_role == 2 && px_core_link_child() && px_link_using()) {
                /* a real-time cable guest runs its frame when the host starts its next one; wait for it,
                 * polling the link so the host's next-frame tick lands as soon as it arrives. A target that
                 * does not advance by half a frame belongs to the frame already scheduled (the host's tick
                 * came late): ignore it, or the guest would run that frame twice. */
                const long long when = px_core_link_frame_us();
                const long long adv = (long long)(period / 2);
                if (when > 0 && when > link_target + adv && when > now - 100000) {
                    next = when;
                    link_target = when;
                } else {
                    next += (long long)period;
                    link_target = next;
                }
            } else
                next += (long long)period;
            if (g_st.on && now > next) g_st.late++;   /* (the frame's work ended after its deadline) */
            if (g_cab.active && now > next) g_cab.late++;
            if (next < now - 100000) {   /* (late by much: a stop, a sleep; started again from now) */
                next = now;
                link_target = next;
            }
            {
                const long long t0 = g_st.on ? px_now_us() : 0;
                const long long ts0 = g_cab.active ? px_now_us() : 0;
                if (g_role == 2 && px_core_link_child() && px_link_using()) {
                    for (;;) {
                        long long now2 = px_now_us(), when;
                        if (now2 >= next) break;
                        now2 = (next - now2 > 500) ? now2 + 500 : next;
                        sleep_until_us(now2);
                        px_link_service(1);
                        when = px_core_link_frame_us();
                        {
                            const long long adv = (long long)(period / 2);
                            if (when > 0 && when > link_target + adv && when > px_now_us() - 100000) {
                                next = when;
                                link_target = when;
                            }
                        }
                    }
                } else
                    sleep_until_us(next);
                if (g_st.on) st_add(&g_st.sleep_sum, &g_st.sleep_max, px_now_us() - t0);
                if (g_cab.active) g_cab.sleep_us = px_now_us() - ts0;
            }
            px_video_service();
            if (g_cab.active) {
                const long long iter_us = px_now_us() - g_cab.iter_start_us;
                if (iter_us > 50000 && g_cab.slow_n < 10) {
                    unsigned long long v[64];
                    g_cab.slow_n++;
                    if (px_core_cable_stats(v, 64, 0) >= 0) {
                        const int child = px_core_link_child();
                        px_log("[cable] slow %.1f ms | core %.1f (word wait %.1f, guest wait %.1f, pred %.1f) | video %.1f | audio %.1f | sleep %.1f | seq %llu",
                               iter_us / 1000.0, g_cab.core_us / 1000.0,
                               child ? 0.0 : v[54] / 1000.0, child ? v[54] / 1000.0 : 0.0, v[55] / 1000.0,
                               g_cab.video_us / 1000.0, g_cab.audio_us / 1000.0, g_cab.sleep_us / 1000.0, v[53]);
                    }
                }
                {
                    const long long now_ms = px_now_ms();
                    if (now_ms - g_cab.win_start_ms >= 10000)
                        cab_roll(now_ms);
                }
            }
        }
    }

    px_log("quitting (frame %lld, code %d)", g_frame, rc);
    px_autolink_stop();   /* (the beacon socket closes with the process, not after it) */
    px_link_stop();
    px_core_unload();
    px_room_close(rc == RC_END ? "end" : rc == RC_QUIT ? "quit" : "error");
    px_party_close();
    px_audio_close();
    px_input_close();
    px_video_close();
    free(g_ffbuf);
    free(g_ffout);
    return rc;
}
