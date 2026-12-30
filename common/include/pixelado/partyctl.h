/* Pixelado Party's channel and the screen handover (common/README.md; ROOM-PROTOCOL §12.2, §12.5, §12.7).
 *
 * When Party runs a core as its child it hands it one end of a socketpair (--party-fd N, --set party.fd=N or
 * PIXELADO_PARTY_FD=N). The in-game menu and the "X is in the menu" screen are then Party's: at a menu (the player's,
 * or another player's holding the group) the core pauses, writes the last frame of both panels into a memfd (PXF1),
 * lets go of DRM master and says SCREEN state=released; Party draws over that frame and gives the screen back
 * (SCREEN state=give). The menu's settings come back as CMD lines and are done by the core through px_party_host.
 *
 * No channel, a channel that is gone, or a Party that doesn't answer in time: px_party_menu says so (UNAVAILABLE or
 * FALLBACK) and the core opens its own menu instead, so a game is never left without one.
 *
 * Nothing here knows the display or the emulator: the core gives them through px_party_host. C99 and POSIX; on Linux
 * the frame goes in a sealed memfd, elsewhere (tests on a computer) in an unlinked temporary file. */
#ifndef PIXELADO_PARTYCTL_H
#define PIXELADO_PARTYCTL_H

#include <stddef.h>
#include <stdint.h>

#include "pixelado/toast.h"
#include "pixelado/panel.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct px_party_host {
    void *ctx;
    /* DRM master: let go (1 ok); take it back, tried every 10 ms for up to ms (1 ok). NULL: nothing to do */
    int (*drop_master)(void *ctx);
    int (*take_master)(void *ctx, int ms);
    /* the panels as they were last shown (0 top, 1 bottom), at the panel's size: XRGB8888 rows of w pixels */
    void (*panel_size)(void *ctx, int *w, int *h);
    int (*grab)(void *ctx, int panel, uint32_t *dst, int w, int h);
    /* after the screen came back: the game's last frame on both panels again (a full modeset) */
    void (*repaint)(void *ctx);
    /* the group's pause: ours on or off; the others holding it (their names, '\n' between them, into names) */
    void (*hold_set)(void *ctx, int on);
    int (*hold_others)(void *ctx, char *names, size_t cap);
    /* the menu's settings: as the menu opens (fps -1: no FPS counter; scale -1: the core has no
     * screen scale setting, else 0 integer, 1 fit, 2 stretch, sent as OPT key=screen.scale type=enum), a change, a tick every 500 ms while it is open
     * (1: the handheld's own keys moved the volume or the brightness), and its close (the brightness saved) */
    void (*opts_open)(void *ctx, int *vol, int *bri, int *fps, int *scale);
    void (*opt_set)(void *ctx, const char *key, int value);
    int (*opts_tick)(void *ctx, int *vol, int *bri);
    void (*opts_close)(void *ctx);
    void (*sound)(void *ctx, int id);   /* 0 move, 1 select, 2 back: the menu's sounds on the core's audio device */
    void (*quit)(void *ctx);            /* the player quit from Party's menu (the core quits after it) */
    /* while Party has the screen: the core's own input read and thrown away; how long a menu button has been held,
     * ms (0: none). Informational only: a held MENU never quits the game (the core ignores the value) */
    int (*menu_held_ms)(void *ctx);
    int (*stopping)(void *ctx);         /* the process is shutting down (SIGTERM, the room's END) */
    /* called every ~10 ms while Party has the screen: what must not stop while the game is paused (a network link's
     * keepalive and its pause messages). May be NULL */
    void (*idle)(void *ctx);
    /* the multiplayer state as LAN/LANP/LAN_END lines ('\n' between them, no final one) into out; 0: none to send.
     * May be NULL */
    int (*lan_lines)(void *ctx, char *out, size_t cap);
    /* a CMD op=lan from Party's multiplayer page (mode, players, addr); NULL: answered ERR */
    int (*lan_set)(void *ctx, int mode, int players, const char *addr);
    void (*log)(void *ctx, const char *line);
    /* the HUD setting (OPT key=hud, CMD op=set key=hud; the core draws Pixelado's HUD while it is on): 1 on, 0 off,
     * -1 for a core without it. May be NULL */
    int (*hud_get)(void *ctx);
    /* save states (PA-GAME-029): online (OPT key=online: 1 in a session with a peer, 0 off, -1: no states) and
     * Party's save/load (CMD op=state_save/state_load, answered STATE; *why gets the refusal's word). NULL or a
     * refusal changes nothing. May be NULL */
    int (*online_get)(void *ctx);
    int (*state_save)(void *ctx, int slot, const char **why);
    int (*state_load)(void *ctx, int slot, const char **why);
} px_party_host;

/* the frontend says whether Party's save states exist (HELLO caps=states and statever=<n>; only with
 * PIXELADO_STATES_DIR): call before px_party_open */
void px_party_set_states(int on, int statever);

/* the frontend says whether it draws the HUD's extra chips (HELLO caps=hud-items): Party then sends the HUD keys
 * (hud.items, hud.column, hud.cpu, hud.gpu, hud.bat) as CMD op=set through opt_set, right after the HELLO and
 * whenever they change; the core keeps none of them. Call before px_party_open */
void px_party_set_hud_items(int on);

/* the second panel Party draws (PA-GAME-031): the frontend says whether it has one to show (a KMS core with two
 * panels; never fbdev/muOS or one panel) and its size in pixels: call before px_party_open, and again when the
 * size changes. HELLO then carries caps=panel-image and a PANEL w= h= line follows it (again when the size
 * changes). Off (the default, e.g. a core with no second panel): HELLO, the channel and every line are exactly as
 * before, and a PANEL_IMG is dropped. PANEL_IMG lines are received into this panel by the channel, PANEL_CLEAR
 * empties it, in every call that reads the channel (menu, live menu, poll); the picture also goes when the channel
 * closes or Party is gone, so the core's own card shows again. The core presents it from its presenter thread
 * (pxpanel_draw). It outlives nothing: when the channel dies the picture goes with it. */
void px_party_set_panel(int on, int w, int h);
pxpanel *px_party_panel(void);

/* the link's state for Party's second panel (PA-GAME-031): "LINKST state=connecting|waiting|linked|lost|failed
 * players=<n>", sent once per change (the first call sends). Distinct from the autodiscovery LINK line
 * (px_party_send_link), which is unchanged. Nothing without a channel. */
void px_party_send_linkst(const char *state, int players);

/* fd: the channel; engine: "ds", "gba"...; caps: e.g. "pause-own,screen"; title: the game's name as the menu shows it;
 * resume: the quit writes a resume state (Party says so); gid: the room's game id or NULL. Says HELLO.
 * 0: no channel (the fd isn't a stream socket) */
int px_party_open(int fd, const char *engine, const char *caps, const char *title, int resume, const char *gid);
int px_party_up(void);    /* the channel is there and Party hasn't gone */
void px_party_close(void);
int px_party_fd(void);    /* -1: none */

/* Party's floating notices (PA-NOTICE-007, pixelado/toast.h): TOAST_IMG lines are received into this queue by the
 * channel, TOAST_CLEAR empties it, in every call that reads the channel (menu, live menu, poll). The core draws it
 * over its picture (pxtoast_draw / pxtoast_draw_overlay) and calls pxtoast_tick once a frame. It outlives the channel:
 * toasts up leave on their own time. Caps: "toast-image" only where the core can show them. */
pxtoast_queue *px_party_toasts(void);

typedef enum px_party_menu_result {
    PX_PARTY_UNAVAILABLE,  /* no channel, or Party gone: the screen was never let go of; open the core's own menu */
    PX_PARTY_DONE,         /* Party gave the screen back (the menu closed, or the group's pause is over); repainted */
    PX_PARTY_QUIT,         /* the player quit in Party's menu: Party keeps the screen, the core quits */
    PX_PARTY_FALLBACK      /* Party didn't answer in time or went away while it had the screen: taken back */
} px_party_menu_result;

/* ours: the player's own menu (the group already held by us); else another player's menu holds the group (the wait
 * screen). Blocks the caller while Party has the screen. */
px_party_menu_result px_party_menu(const px_party_host *h, int ours);

/* the channel between handovers: reads what Party sent without blocking (answering PING, doing SOUND and any CMD),
 * so nothing is left unread while a game runs. Call it once a frame: 1 the channel is up; 0 there is none or Party
 * closed it */
int px_party_poll(const px_party_host *h);

/* The live menu (caps=live-menu, PA-GAME-016): in an active room session the player's menu does not pause the game.
 * Party draws its menu while the core keeps running behind it with neutral input and its audio ducked; no HOLD of
 * the group is asked for. live_begin writes the frame, says OPT/LAN and sends SCREEN state=released reason=menu
 * live=1, returning at once (1: live; 0: no channel, no frame, or Party gone). Call live_poll once a frame; it never
 * blocks:
 *   0 still live (Party has the screen; keep emulating with neutral input and the audio ducked)
 *   1 Party gave the screen back: the screen is back, repainted and SCREEN state=taken sent; restore input and audio
 *   2 the player quit in Party's menu: Party keeps the screen; the core quits
 *  -1 Party failed or went away: the screen was taken back and repainted; restore input and audio, then open the
 *     core's own menu (the blocking pause) */
enum { PX_PARTY_LIVE_STILL = 0, PX_PARTY_LIVE_GIVEN = 1, PX_PARTY_LIVE_QUIT = 2, PX_PARTY_LIVE_LOST = -1 };
int px_party_live_begin(const px_party_host *h);
int px_party_live_poll(const px_party_host *h);
int px_party_live_active(void);

/* autodiscovery (PA-EMU-026): the link's using state changed: "LINK state=on name=<peer>" / "LINK state=off
 * name=" on the channel, once per change. Nothing without a channel. */
void px_party_send_link(int on, const char *name);

/* the PXF1 frame (exposed for tests): header size and the fourcc of its pixels */
#define PX_PXF1_HEADER 128
#define PX_FOURCC_XR24 0x34325258u

#ifdef __cplusplus
}
#endif
#endif
