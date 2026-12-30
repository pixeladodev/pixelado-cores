/* pixelado-retro: the minimal libretro frontend the retro cores (pixelado-core-gpsp, later -snes) are built on. One
 * libretro core linked in statically, run as a program of its own that Pixelado Party launches (common/README.md).
 * This header is the frontend's own modules; nothing here is a public API. */
#ifndef PX_RETRO_H
#define PX_RETRO_H

#include <stddef.h>
#include <stdint.h>

#include "libretro.h"
#include "states.h"
#include "autolink.h"

/* ---- log.c ---- */
void px_log_open(const char *path);
void px_log(const char *fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;
long long px_now_ms(void);
long long px_now_us(void);

/* ---- card.c: the second panel's card, and text in a 5x7 pixel font ---- */
typedef struct px_canvas {
    uint32_t *px;
    int w, h, pitch;   /* pitch in pixels */
} px_canvas;
#define PX_BG 0xFF0B1530u
#define PX_BG2 0xFF13224Au
#define PX_INK 0xFFE6EEFFu
#define PX_MUTED 0xFF8FA3CCu
#define PX_ACCENT 0xFF3D7BFFu
#define PX_GOOD 0xFF3DDC84u
#define PX_WARN 0xFFFFB43Du
void px_fill(px_canvas *c, int x, int y, int w, int h, uint32_t col);
/* text at (x, y), each font pixel s x s; returns the width drawn */
int px_text(px_canvas *c, int x, int y, int s, uint32_t col, const char *t);
int px_text_w(int s, const char *t);
typedef struct px_card {
    char title[64];
    char line[4][64];
    uint32_t line_col[4];
    char foot[64];
    int fps;          /* -1: not shown */
    int plain;        /* only the background: Party's picture is on its way */
} px_card;
void px_card_draw(px_canvas *c, const px_card *k);

/* ---- video: the game on one panel, scaled (fit or whole numbers); the card on the other ---- */
typedef struct px_video_cfg {
    const char *kind;     /* "kms", "fbdev" (muOS) or "null" */
    const char *top;      /* the top panel's connector name (BANANADS_TOP: DSI-2 on the RG DS) */
    int game_panel;       /* 0 top, 1 bottom */
    int null_w, null_h;   /* "null": the panels' size */
    int null_panels;      /* "null": how many panels to pretend (0: two, as on the handheld) */
    int test_present_ms;  /* "null" (tests): each present sleeps this long, on the presenter thread (0: none) */
} px_video_cfg;
int px_video_open(const px_video_cfg *cfg);
void px_video_close(void);
/* a game frame (RGB565, pitch in pixels): kept, scaled and shown */
void px_video_frame(const uint16_t *src, int w, int h, int pitch);
/* the card panel: draw into the canvas, then commit */
px_canvas *px_video_card(void);
void px_video_card_commit(void);
/* the screen scale: 0 integer (whole numbers only), 1 fit (the largest size that keeps the game's aspect ratio), 2 stretch
 * (the whole panel, the aspect ratio not kept); any other value is fit */
enum { PX_SCALE_INTEGER = 0, PX_SCALE_FIT = 1, PX_SCALE_STRETCH = 2 };
void px_video_scale_set(int mode);
int px_video_scale_get(void);
void px_video_service(void);          /* page flips that finished */
void px_video_panel_size(int *w, int *h);
/* the second panel Party draws on (PA-GAME-031): 1 with its size (the card panel's buffer size) when there is one
 * to show (KMS with two panels, or null pretending two; never fbdev or one panel), else 0. px_video_panel_show
 * says whether Party's picture (px_party_panel) is the one to show there instead of the card: the presenter puts
 * it up from its own thread */
int px_video_second_panel(int *w, int *h);
void px_video_panel_show(int on);
/* Pixelado's HUD (common/include/pixelado/hud.h), drawn on the game's picture: on/off, and the frames a second x10
 * the core presented (-1: none). Kms: across the top of the game's video area on the game panel; fbdev: the top-right
 * corner of the panel. The counter card drops its own FPS while it is on. */
void px_video_hud(int on);
void px_video_hud_fps(int fps_x10);
/* Party's HUD items (keys hud.items, hud.column, hud.cpu, hud.gpu, hud.bat; common/README.md): the chosen chips and
 * layout (items: the PXHUD_ITEM_* bits, column flag) and a temperature (kind 0 CPU, 1 GPU, 2 battery; whole units,
 * < 0 unknown). Kept only here, never saved; until Party sends them: FPS alone in a row, no temperatures */
void px_video_hud_items(int items);
void px_video_hud_column(int column);
void px_video_hud_temp(int kind, int value);
int px_video_grab(int panel, uint32_t *dst, int w, int h);
int px_video_drop_master(void);
int px_video_take_master(int ms);
void px_video_repaint(void);
int px_video_dump_ppm(const char *path);   /* the game panel as shown, for tests */
int px_video_dump_second_ppm(const char *path);   /* the second panel as shown (Party's picture or the card), for tests */
/* --stats: the presenter's present time (sum and max, us) since the last take, and whether to measure it */
void px_video_stats(int on);
void px_video_stats_take(long long *sum_us, long long *max_us);

/* ---- audio ---- */
int px_audio_open(const char *kind, int rate, int linked);
void px_audio_close(void);
void px_audio_linked(int on);    /* a link session starts (128 ms buffer, 64 ms target, sample rate control) or ends */
void px_audio_write(const int16_t *stereo, size_t frames);
int px_audio_fill_ms(void);       /* how much is queued, -1: unknown */
void px_audio_pause(int on);      /* paused: nothing written, the device kept */
void px_audio_duck(float gain);   /* the game's sound at this gain (0..1, default 1): lowered under the live menu */
void px_audio_sfx(const int16_t *stereo, size_t frames, int rate);   /* a menu sound, mixed over the game or paused */
int px_audio_rate(void);
typedef struct px_audio_stats {
    unsigned long underruns, shortened;
    int fill_min_ms, fill_avg_ms, fill_max_ms;
} px_audio_stats;
void px_audio_stats_take(px_audio_stats *s);   /* since the last take, for --stats */
unsigned long px_audio_underruns_total(void);   /* cumulative underruns, for the cable diagnostics window */
/* tests/audio_test.c: the fake sink's virtual clock and the largest sample step it received */
void px_audio_test_advance(long long us);
long long px_audio_test_max_step(void);
long long px_audio_test_max_join_step(void);

/* ---- input ---- */
int px_input_open(const char *kind);   /* "evdev", "none", or "script:<file>" (tests) */
void px_input_close(void);
void px_input_poll(long long frame);
uint32_t px_input_pad(void);           /* RETRO_DEVICE_ID_JOYPAD_* bits */
int px_input_menu(void);               /* 1 once: a menu button let go (pressed while the game had the screen) */
int px_input_quit(void);               /* 1 once: F + Start */
int px_input_menu_held_ms(void);       /* a menu button held now, ms */
void px_input_regain(void);            /* the screen came back: keys down ignored until let go, menu keys quiet 250 ms */
void px_input_neutral(int on);         /* the game sees no buttons (the live menu: Party has the screen) */
int px_input_any_pressed(uint32_t mask);   /* 1 once per press of one of these pad bits (the own pause card) */
/* the fast-forward button: PX_FF_* (the live menu's ff.button, PIXELADO_FF_BUTTON; default R2). The game never sees it. */
enum { PX_FF_NONE, PX_FF_L2, PX_FF_R2, PX_FF_L3, PX_FF_R3 };
void px_input_ff_button(int b);
int px_input_ff_pressed(void);             /* 1 once per press of it (not while F is held, not in the live menu) */

/* ---- link.c: the libretro netpacket interface over TCP between the handhelds ---- */
enum { PX_LINK_OFF, PX_LINK_CONNECTING, PX_LINK_LISTENING, PX_LINK_CONNECTED, PX_LINK_FAILED, PX_LINK_LOST };
typedef struct px_link_cfg {
    int role;             /* 0 none, 1 host, 2 join */
    const char *addr;     /* join: the host's address */
    int port;             /* 7067 */
    int players;          /* the most players (host) */
    int player;           /* this one's index (0 host) */
    const char *name;     /* the nickname, shown to the others */
    int retry_s;          /* join: tried for this long */
    const char *proto;    /* the core's netpacket protocol (must match) */
} px_link_cfg;
int px_link_start(const px_link_cfg *cfg, const struct retro_netpacket_callback *cb);
void px_link_service(int deliver);    /* the sockets; deliver: packets to the core (between frames only) */
int px_link_state(void);
int px_link_retrying(void);   /* a lost room guest is retrying the host (no lost/failed to the room yet) */
const char *px_link_reason(void);
int px_link_peers(void);              /* players in the session, us included (0: no session) */
int px_link_id(void);
void px_link_hold(int on);            /* our menu holds the group */
int px_link_holders(char *names, size_t cap);   /* the others holding it (names '\n' between) */
int px_link_lan_lines(char *out, size_t cap);   /* the session as Party's LAN lines */
void px_link_stop(void);
/* autodiscovery sessions (autolink.c drives them; a room's px_link_start is untouched) */
int px_link_auto_host(int max_players, const char *proto, const char *name, const char *key,
                      const struct retro_netpacket_callback *cb);  /* port or 0 */
int px_link_auto_join(const char *addr, int port, const char *proto, const char *name, const char *key,
                      const struct retro_netpacket_callback *cb);
void px_link_auto_stop(void);
int px_link_is_auto(void);
int px_link_auto_role(void);          /* 0 none, 1 host, 2 guest (in an auto session) */
int px_link_auto_port(void);          /* our listening port (0: not hosting) */
void px_link_away(int on);            /* AWAY frame (type 9) to the peer */
int px_link_peer_away(void);
const char *px_link_other_name(void); /* the (first) present peer's name, "" none */
void px_link_plug(void);              /* start the core's netpacket session */
void px_link_unplug(void);
int px_link_plugged(void);
/* what depends on being in a session: in a room, as today; in autodiscovery, plugged with a peer and
 * the game using the link (px_core_link_in_use) */
int px_link_using(void);

/* ---- core.c: the libretro host ---- */
typedef struct px_core_cfg {
    const char *rom;
    const char *system_dir;
    const char *save_path;            /* the save RAM's file (.srm) */
    const char *options[32];          /* "key=value" over the core's defaults */
    int noptions;
} px_core_cfg;
int px_core_load(const px_core_cfg *cfg);
void px_core_run(void);
void px_core_unload(void);
double px_core_fps(void);
int px_core_sample_rate(void);
const struct retro_netpacket_callback *px_core_netpacket(void);
/* the real-time cable guest's pacer: the parent's next frame (monotonic us, 0 without one) and whether this is a cable guest */
long long px_core_link_frame_us(void);
int px_core_link_child(void);
/* the cable diagnostics counters (patch 0007: window since the last reset read, -1 without a
 * cable core) and the guest-ahead switch (patch 0006) */
int px_core_cable_stats(unsigned long long *vals, int n, int reset);
void px_core_cable_set_ahead(int on);
/* runtime cable options (patch 0009): one key by name, 1 = known and in range, 0 = unknown or clamped */
int px_core_cable_tune(const char *key, int value);
int px_core_cable_want_next(void);   /* the guest asks for the next frame right away (present this one first) */
/* the core's link lifecycle: the game is using the link, and a peer may be plugged/unplugged now (no transfer in flight);
 * weak in the core, as the cable pacer's: without them 0 and 1 */
int px_core_link_in_use(void);        /* 1: the game is using its link right now */
int px_core_link_can_change(void);    /* 1: the link port is idle, plugging/unplugging is safe */
const char *px_core_name(void);
const char *px_core_version(void);
void px_core_save(int force);          /* the save RAM written when it changed (force: whatever) */
/* save states (states.c): serialize through the core, its live save RAM, its save file's path */
size_t px_core_serialize_size(void);
int px_core_serialize(void *data, size_t len);
int px_core_unserialize(const void *data, size_t len);
uint8_t *px_core_save_ram(size_t *n);                    /* the live save RAM (NULL: the core has none) */
void px_core_save_dirty(void);
int px_core_save_ram_replace(const uint8_t *data, size_t n);  /* live RAM and its mirror, replaced whole */
const char *px_core_save_path(void);                     /* the game's own save file (.srm) */
/* the frame and the samples of the last px_core_run */
const uint16_t *px_core_frame(int *w, int *h, int *pitch);
const int16_t *px_core_samples(size_t *frames);

/* ---- system.c: the handheld (BananaOS): volume, brightness, the menu's sounds ---- */
int px_sys_volume_get(void);
void px_sys_volume_set(int v);
int px_sys_brightness_get(void);
void px_sys_brightness_set(int v);
void px_sys_brightness_save(void);
/* the core's own settings, `key=value` lines in /data/pixelado-cores/<sys>.conf (PIXELADO_CORE_CONFIG: the folder) */
int px_sys_conf_get(const char *key, char *out, size_t cap);   /* 1: found */
void px_sys_conf_set(const char *key, const char *value);
int px_sys_opts_tick(int *vol, int *bri);
void px_sys_sound(int id);

/* ---- link_<sys>.c: the core's answer to --link-query (common/README.md). A 4-character code, [A-Z0-9] checked by
 * the caller: the link mode gpsp_serial=auto gives a cartridge with it: "none", "rfu", "mul_poke", "mul_aw1" or
 * "mul_aw2". Prints nothing and changes no state. */
const char *px_link_mode(const char *code);

#endif
