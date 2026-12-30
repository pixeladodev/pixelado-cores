/* GBA autodiscovery (PA-EMU-026, DESIGN-gba-autodiscovery.md): consoles on the same Wi-Fi find each other by
 * a UDP beacon (port 7061) and connect the link cable by themselves, any start order. The top half is pure
 * (beacon line parse/build and the host pick -- unit-tested without sockets, like the DS core's
 * lan_auto_pick); the bottom half is the socket/state machine that drives link.c's auto sessions, plugging
 * and AWAY. Only without --room; a room's consoles neither beacon nor answer. */
#ifndef PX_AUTOLINK_H
#define PX_AUTOLINK_H

#include <stddef.h>
#include <stdint.h>

/* ---- the beacon (pure) ---- */
enum px_auto_state { PX_AUTO_LONE = 0, PX_AUTO_HOST, PX_AUTO_GUEST };
typedef struct px_auto_beacon {
    uint64_t id;            /* the console's random 64-bit number (16 hex in the line) */
    char key[48];           /* the compatibility key Party computed (unescaped here) */
    char mode[24];          /* the link mode (--link-query's answer for the game) */
    char ver[32];           /* the core's version */
    char proto[64];         /* the netpacket protocol version */
    char name[48];          /* the player's nickname */
    int n, max;             /* players in its session (itself included), at most */
    int state;              /* enum px_auto_state */
    int port;               /* its link TCP port (0 while lone) */
} px_auto_beacon;

/* "PXGBA1 id=.. key=.. mode=.. ver=.. proto=.. name=.. n=.. max=.. state=.. port=.." (values %XX-escaped
 * like PXROOM lines); 1: parsed, 0: not a beacon */
int px_auto_parse_beacon(const char *line, px_auto_beacon *out);
int px_auto_build_beacon(char *out, size_t cap, const px_auto_beacon *b);

/* ---- the pick (pure): which heard console to join, or none (I host, or stay joined) ---- */
enum px_auto_pick_why { PX_AUTO_PICK_NONE = 0, PX_AUTO_PICK_PLAYERS, PX_AUTO_PICK_LOWER_ID };
typedef struct px_auto_pick {
    int index;   /* into the caller's peers, or -1 */
    int why;     /* enum px_auto_pick_why */
} px_auto_pick_t;

/* mine: my id and state (n = my players, me included; a lone console has n 0). The peers: beacons heard
 * (the caller drops expired and recently-refused ones). Rules: a guest is never joined and a guest never
 * picks; full, another key/mode/ver/proto or my own id never; a host with players and room wins first
 * (lowest id among them); else the lone console with the lowest id hosts -- joining a lower-id lone/host
 * means: it hosts, I join it once it listens (its state in the beacon says so). */
px_auto_pick_t px_auto_pick(uint64_t my_id, int my_state, int my_n,
                            const char *my_key, const char *my_mode, const char *my_ver, const char *my_proto,
                            const px_auto_beacon *peers, size_t count);

/* ---- the machine (sockets; called once per frame from main, and from the pause's idle) ---- */
struct retro_netpacket_callback;
typedef struct px_auto_cfg {
    const char *key;        /* compatibility key ("" if none given) */
    const char *mode;       /* the link mode for this game */
    const char *ver;        /* the core's version */
    const char *proto;      /* the netpacket protocol */
    const char *name;       /* our nickname, in the beacon */
    int max_players;        /* 2..4 */
    const struct retro_netpacket_callback *netpacket;   /* the core's interface (NULL: never plugs) */
} px_auto_cfg;

/* start the beacon socket and send the first beacon at once; 1: on (a failed socket logs once and plays alone) */
int px_autolink_start(const px_auto_cfg *cfg);
void px_autolink_stop(void);
void px_autolink_service(void);
/* our game is paused by our own menu or fast-forwarding: both sides unplug while it lasts (AWAY) */
void px_autolink_set_away(int on);
/* the name of the console we are joined to ("" when none), for Party's LINK line */
const char *px_autolink_peer_name(void);

#endif
