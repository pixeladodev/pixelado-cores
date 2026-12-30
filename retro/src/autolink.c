/* See autolink.h. The beacon is UDP 7061 broadcast (and unicast to a console heard for the first time or
 * that changed), every second and at once on change, bound with SO_REUSEADDR: several consoles on one
 * machine share it. No socket: autolink is off, logged once, the game plays alone. A console not heard for
 * 5 s is gone. Roles come from the pick; the TCP sessions, plugging and AWAY live in link.c (px_link_auto_*). */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "px.h"
#include "autolink.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PX_AUTO_PORT 7061
#define PX_AUTO_EXPIRE_MS 5000
#define PX_AUTO_BEACON_MS 1000
#define PX_AUTO_UNPLUG_MS 250
#define PX_AUTO_MAX_PEERS 16
#define PX_AUTO_FAIL_MS 5000

/* ---- the beacon line (pure) ---- */
static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void esc_into(char *o, size_t cap, const char *s)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t n = 0;
    if (!s) s = "";
    for (; *s && n + 1 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c <= 0x20 || c == '%' || c == '=' || c == 0x7F) {
            if (n + 3 >= cap) break;
            o[n++] = '%'; o[n++] = hx[c >> 4]; o[n++] = hx[c & 15];
        } else
            o[n++] = (char)c;
    }
    if (cap) o[n] = 0;
}

static void unesc_into(char *o, size_t cap, const char *s, size_t n)
{
    size_t k = 0;
    while (k + 1 < cap && n > 0) {
        if (s[0] == '%' && n >= 3 && hexv((unsigned char)s[1]) >= 0 && hexv((unsigned char)s[2]) >= 0) {
            o[k++] = (char)(hexv((unsigned char)s[1]) * 16 + hexv((unsigned char)s[2]));
            s += 3; n -= 3;
        } else {
            o[k++] = *s++;
            n--;
        }
    }
    if (cap) o[k] = 0;
}

int px_auto_build_beacon(char *out, size_t cap, const px_auto_beacon *b)
{
    char key[144], mode[72], ver[96], proto[192], name[144];
    const char *st = b->state == PX_AUTO_HOST ? "host" : b->state == PX_AUTO_GUEST ? "guest" : "lone";
    int n;
    esc_into(key, sizeof key, b->key);
    esc_into(mode, sizeof mode, b->mode);
    esc_into(ver, sizeof ver, b->ver);
    esc_into(proto, sizeof proto, b->proto);
    esc_into(name, sizeof name, b->name);
    n = snprintf(out, cap, "PXGBA1 id=%016llx key=%s mode=%s ver=%s proto=%s name=%s n=%d max=%d state=%s port=%d",
                 (unsigned long long)b->id, key, mode, ver, proto, name, b->n, b->max, st, b->port);
    return n >= 0 && (size_t)n < cap;
}

/* a bounded decimal (a hostile beacon's numbers are not atoi's problem: no overflow, no signs) */
static int parse_num(const char *p, size_t n, int *out)
{
    long v = 0;
    size_t i;
    if (!n || n > 6) return 0;
    for (i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') return 0;
        v = v * 10 + (p[i] - '0');
    }
    *out = (int)v;
    return 1;
}

int px_auto_parse_beacon(const char *line, px_auto_beacon *out)
{
    px_auto_beacon b;
    const char *p;
    int have_id = 0;
    if (!line || strncmp(line, "PXGBA1 ", 7)) return 0;
    memset(&b, 0, sizeof b);
    b.state = PX_AUTO_LONE;
    for (p = line + 7; *p;) {
        const char *eq, *end;
        size_t kn, vn;
        while (*p == ' ') p++;
        if (!*p) break;
        eq = strchr(p, '=');
        if (!eq) return 0;
        end = strchr(eq + 1, ' ');
        if (!end) end = eq + 1 + strlen(eq + 1);
        kn = (size_t)(eq - p);
        vn = (size_t)(end - (eq + 1));
        if (kn == 2 && !memcmp(p, "id", 2)) {
            uint64_t v = 0;
            size_t i;
            if (vn != 16) return 0;
            for (i = 0; i < 16; i++) {
                int h = hexv((unsigned char)eq[1 + i]);
                if (h < 0) return 0;
                v = v << 4 | (uint64_t)h;
            }
            b.id = v;
            have_id = 1;
        } else if (kn == 3 && !memcmp(p, "key", 3))
            unesc_into(b.key, sizeof b.key, eq + 1, vn);
        else if (kn == 4 && !memcmp(p, "mode", 4))
            unesc_into(b.mode, sizeof b.mode, eq + 1, vn);
        else if (kn == 3 && !memcmp(p, "ver", 3))
            unesc_into(b.ver, sizeof b.ver, eq + 1, vn);
        else if (kn == 5 && !memcmp(p, "proto", 5))
            unesc_into(b.proto, sizeof b.proto, eq + 1, vn);
        else if (kn == 4 && !memcmp(p, "name", 4))
            unesc_into(b.name, sizeof b.name, eq + 1, vn);
        else if (kn == 1 && !memcmp(p, "n", 1)) {
            if (!parse_num(eq + 1, vn, &b.n)) return 0;
        } else if (kn == 3 && !memcmp(p, "max", 3)) {
            if (!parse_num(eq + 1, vn, &b.max)) return 0;
        }
        else if (kn == 5 && !memcmp(p, "state", 5)) {
            if (vn == 4 && !memcmp(eq + 1, "lone", 4)) b.state = PX_AUTO_LONE;
            else if (vn == 4 && !memcmp(eq + 1, "host", 4)) b.state = PX_AUTO_HOST;
            else if (vn == 5 && !memcmp(eq + 1, "guest", 5)) b.state = PX_AUTO_GUEST;
            else return 0;
        } else if (kn == 4 && !memcmp(p, "port", 4)) {
            if (!parse_num(eq + 1, vn, &b.port)) return 0;
        }
        p = *end ? end + 1 : end;
    }
    /* (a beacon we would act on must be sane: no zero id, sane counts, a host with a real port) */
    if (!have_id || b.id == 0) return 0;
    if (b.n < 0 || b.n > 8 || b.max < 2 || b.max > 8 || b.port < 0 || b.port > 65535) return 0;
    if (b.state == PX_AUTO_HOST && b.port == 0) return 0;
    if (b.state != PX_AUTO_HOST) b.port = 0;
    *out = b;
    return 1;
}

/* ---- the pick (pure) ---- */
static int lower_id(const px_auto_beacon *a, const px_auto_beacon *b) { return a->id < b->id; }

px_auto_pick_t px_auto_pick(uint64_t my_id, int my_state, int my_n,
                            const char *my_key, const char *my_mode, const char *my_ver, const char *my_proto,
                            const px_auto_beacon *peers, size_t count)
{
    px_auto_pick_t none = {-1, PX_AUTO_PICK_NONE};
    int multi = -1, lower = -1;
    size_t i;
    if (my_state == PX_AUTO_GUEST || !peers) return none;   /* (a guest stays; a guest is never joined) */
    for (i = 0; i < count; i++) {
        const px_auto_beacon *h = &peers[i];
        if (h->id == my_id) continue;                                        /* (my own beacon) */
        if (strcmp(h->key, my_key) || strcmp(h->mode, my_mode) || strcmp(h->ver, my_ver) ||
            strcmp(h->proto, my_proto))
            continue;                                                        /* (another key/mode/version/protocol) */
        if (h->state == PX_AUTO_GUEST) continue;                             /* (a guest is never joined) */
        if (h->max <= 0 || h->n >= h->max) continue;                         /* (full, or no sane max) */
        if (h->state == PX_AUTO_HOST && h->n >= 2) {
            if (multi < 0 || lower_id(h, &peers[multi])) multi = (int)i;
        } else if (h->id < my_id && !(my_state == PX_AUTO_HOST && my_n >= 2)) {
            /* (hosting with a guest: a lone lower console never takes my session away) */
            if (lower < 0 || lower_id(h, &peers[lower])) lower = (int)i;
        }
    }
    if (multi >= 0) {
        if (my_state == PX_AUTO_HOST && my_n >= 2) return none;   /* (we both host with players: two groups) */
        px_auto_pick_t r = {multi, PX_AUTO_PICK_PLAYERS};
        return r;
    }
    if (lower >= 0) {
        px_auto_pick_t r = {lower, PX_AUTO_PICK_LOWER_ID};
        return r;
    }
    return none;
}

/* ---- the machine ---- */
typedef struct px_auto_peer_slot {
    int used;
    px_auto_beacon b;
    char ip[48];
    char line[1024];
    long long heard_ms, fail_until, reply_at;
} px_auto_peer_slot;

static px_auto_cfg g_cfg;
static uint64_t g_my_id;
static int g_fd = -1, g_on, g_no_socket_logged;
static long long g_next_beacon, g_host_retry_at;
static int g_away_local, g_away_sent = -1;
static long long g_unplug_until;
static uint64_t g_joining_id;
static char g_join_name[64];
static px_auto_peer_slot g_peers[PX_AUTO_MAX_PEERS];
static char g_last_line[512];

static uint64_t random_id(void)
{
    uint64_t v = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        if (fread(&v, 1, sizeof v, f) != sizeof v) v = 0;
        fclose(f);
    }
    if (!v) v = (uint64_t)px_now_us() ^ ((uint64_t)(unsigned)getpid() << 32) ^ 0x9E3779B97F4A7C15ULL;
    if (!v) v = 1;
    return v;
}

int px_autolink_start(const px_auto_cfg *cfg)
{
    struct sockaddr_in a;
    int one = 1;
    if (g_on) return 1;
    g_cfg = *cfg;
    g_my_id = random_id();
    g_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_fd >= 0) {
        setsockopt(g_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        setsockopt(g_fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);   /* (or the beacons never leave) */
#ifdef SO_REUSEPORT
        setsockopt(g_fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
        fcntl(g_fd, F_SETFL, fcntl(g_fd, F_GETFL) | O_NONBLOCK);
        fcntl(g_fd, F_SETFD, FD_CLOEXEC);
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(PX_AUTO_PORT);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(g_fd, (struct sockaddr *)&a, sizeof a) != 0) {
            close(g_fd);
            g_fd = -1;
        }
    }
    if (g_fd < 0) {
        if (!g_no_socket_logged) {
            px_log("[autolink] no beacon socket (port %d): playing alone", PX_AUTO_PORT);
            g_no_socket_logged = 1;
        }
        return 0;
    }
    g_on = 1;
    g_next_beacon = 0;   /* (the first beacon goes at once, in the first service) */
    px_log("[autolink] on: id=%016llx key=%s mode=%s", (unsigned long long)g_my_id, g_cfg.key, g_cfg.mode);
    return 1;
}

void px_autolink_stop(void)
{
    int i;
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    g_on = 0;
    for (i = 0; i < PX_AUTO_MAX_PEERS; i++) memset(&g_peers[i], 0, sizeof g_peers[i]);
    g_joining_id = 0;
    g_away_sent = -1;
    g_unplug_until = 0;
}

void px_autolink_set_away(int on)
{
    g_away_local = on ? 1 : 0;
}

const char *px_autolink_peer_name(void)
{
    if (px_link_is_auto() && px_link_auto_role() == 2 && g_join_name[0]) return g_join_name;
    return px_link_other_name();
}

static int my_state_now(int *n_out)
{
    const int role = px_link_auto_role();
    if (role == 1) {
        *n_out = px_link_peers();
        if (*n_out < 1) *n_out = 1;
        return PX_AUTO_HOST;
    }
    if (role == 2) {
        *n_out = px_link_peers();
        if (*n_out < 1) *n_out = 1;
        return PX_AUTO_GUEST;
    }
    *n_out = 0;
    return PX_AUTO_LONE;
}

static void build_my_beacon(char *out, size_t cap)
{
    px_auto_beacon b;
    int n = 0;
    memset(&b, 0, sizeof b);
    b.id = g_my_id;
    snprintf(b.key, sizeof b.key, "%s", g_cfg.key ? g_cfg.key : "");
    snprintf(b.mode, sizeof b.mode, "%s", g_cfg.mode ? g_cfg.mode : "");
    snprintf(b.ver, sizeof b.ver, "%s", g_cfg.ver ? g_cfg.ver : "");
    snprintf(b.proto, sizeof b.proto, "%s", g_cfg.proto ? g_cfg.proto : "");
    snprintf(b.name, sizeof b.name, "%s", g_cfg.name ? g_cfg.name : "");
    b.state = my_state_now(&n);
    b.n = n;
    b.max = g_cfg.max_players;
    b.port = b.state == PX_AUTO_HOST ? px_link_auto_port() : 0;
    px_auto_build_beacon(out, cap, &b);
}

static void send_beacon_to(const char *ip, int port)
{
    char line[512];
    struct sockaddr_in a;
    if (g_fd < 0) return;
    build_my_beacon(line, sizeof line);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) return;
    if (sendto(g_fd, line, strlen(line), 0, (struct sockaddr *)&a, sizeof a) < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
        px_log("[autolink] beacon to %s failed (%s)", ip, strerror(errno));
}

void px_autolink_service(void)
{
    long long now;
    int i, mystate, myn = 0, role;
    char line[512];
    px_auto_beacon cand[PX_AUTO_MAX_PEERS];
    int slot_of[PX_AUTO_MAX_PEERS];
    size_t ncand = 0;
    px_auto_pick_t pick;
    if (!g_on || g_fd < 0) return;
    now = px_now_ms();

    /* receive (non-blocking, bounded: a flood of beacons must not hold the game's frame): fresh or changed
     * consoles get an immediate unicast reply */
    for (i = 0; i < 64; i++) {
        char buf[1024], ip[48];
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t r = recvfrom(g_fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &fl);
        px_auto_beacon b;
        px_auto_peer_slot *slot = NULL;
        if (r < 0) break;
        buf[r] = 0;
        if (!px_auto_parse_beacon(buf, &b) || b.id == g_my_id) continue;
        for (i = 0; i < PX_AUTO_MAX_PEERS; i++)
            if (g_peers[i].used && g_peers[i].b.id == b.id) slot = &g_peers[i];
        if (!slot)
            for (i = 0; i < PX_AUTO_MAX_PEERS; i++)
                if (!g_peers[i].used) { slot = &g_peers[i]; break; }
        if (!slot) continue;
        if (!inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip)) continue;
        if (!slot->used || strcmp(slot->line, buf)) slot->reply_at = now;   /* (first heard, or changed: reply at once) */
        slot->used = 1;
        slot->b = b;
        snprintf(slot->ip, sizeof slot->ip, "%s", ip);
        snprintf(slot->line, sizeof slot->line, "%s", buf);
        slot->heard_ms = now;
    }

    /* expire the not-heard-for-5-s, and answer the fresh/changed ones by unicast */
    for (i = 0; i < PX_AUTO_MAX_PEERS; i++) {
        if (!g_peers[i].used) continue;
        if (now - g_peers[i].heard_ms > PX_AUTO_EXPIRE_MS) {
            px_log("[autolink] %s (%016llx) not heard for 5 s: gone", g_peers[i].b.name,
                   (unsigned long long)g_peers[i].b.id);
            memset(&g_peers[i], 0, sizeof g_peers[i]);
            continue;
        }
        if (g_peers[i].reply_at) {
            g_peers[i].reply_at = 0;
            send_beacon_to(g_peers[i].ip, PX_AUTO_PORT);
        }
    }

    /* the periodic broadcast, and an immediate one when our own line changed */
    build_my_beacon(line, sizeof line);
    if (strcmp(line, g_last_line) || now >= g_next_beacon) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(PX_AUTO_PORT);
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        (void)sendto(g_fd, line, strlen(line), 0, (struct sockaddr *)&a, sizeof a);
        snprintf(g_last_line, sizeof g_last_line, "%s", line);
        g_next_beacon = now + PX_AUTO_BEACON_MS;
    }

    /* a join that died (or a host that went away after we had joined): stop the session and be lone again --
     * never stay a guest of nobody, whatever g_joining_id still holds */
    if (px_link_state() == PX_LINK_FAILED || px_link_state() == PX_LINK_LOST) {
        for (i = 0; i < PX_AUTO_MAX_PEERS; i++)
            if (g_peers[i].used && g_peers[i].b.id == g_joining_id) g_peers[i].fail_until = now + PX_AUTO_FAIL_MS;
        px_log("[autolink] %s: lone again", g_joining_id ? "the join did not hold" : "the host is gone");
        px_link_auto_stop();
        g_joining_id = 0;
        g_away_sent = -1;
        g_unplug_until = 0;
    }

    /* connected with a peer? (the TCP session, whatever the roles) */
    mystate = my_state_now(&myn);
    role = px_link_auto_role();
    if (role == 2 && g_joining_id && px_link_state() == PX_LINK_CONNECTED) g_joining_id = 0;   /* (joined) */
    if (role == 2 && !g_joining_id && px_link_state() == PX_LINK_OFF) mystate = PX_AUTO_LONE;

    if (mystate != PX_AUTO_GUEST && !(role == 2 && (px_link_state() == PX_LINK_CONNECTING || px_link_state() == PX_LINK_CONNECTED))) {
        for (i = 0; i < PX_AUTO_MAX_PEERS; i++) {
            if (!g_peers[i].used || g_peers[i].fail_until > now) continue;
            slot_of[ncand] = i;
            cand[ncand++] = g_peers[i].b;
        }
        pick = px_auto_pick(g_my_id, mystate, myn, g_cfg.key, g_cfg.mode, g_cfg.ver, g_cfg.proto, cand, ncand);
        if (pick.index >= 0) {
            const px_auto_peer_slot *t = &g_peers[slot_of[pick.index]];
            if (t->b.state == PX_AUTO_HOST) {
                if (role == 1) px_link_auto_stop();   /* (step down, then join the host with players) */
                if (!px_link_auto_join(t->ip, t->b.port, g_cfg.proto, g_cfg.name, g_cfg.key, g_cfg.netpacket)) {
                    px_log("[autolink] can't join %s at %s:%d", t->b.name, t->ip, t->b.port);
                } else {
                    g_joining_id = t->b.id;
                    snprintf(g_join_name, sizeof g_join_name, "%s", t->b.name);
                    g_away_sent = -1;
                    px_log("[autolink] joining %s at %s:%d (%s)", t->b.name, t->ip, t->b.port,
                           pick.why == PX_AUTO_PICK_PLAYERS ? "it has players" : "the lower id: it hosts");
                }
            } else if (role == 1) {
                px_link_auto_stop();   /* (a lower-id lone console hosts: I step down and join it when it listens) */
                px_log("[autolink] %s has the lower id: it hosts, we wait to join it", t->b.name);
            }
            /* (lone and the target is lone: wait for it to host -- its own pick makes it host) */
        } else if (mystate == PX_AUTO_LONE && now >= g_host_retry_at) {
            const int port = px_link_auto_host(g_cfg.max_players, g_cfg.proto, g_cfg.name, g_cfg.key, g_cfg.netpacket);
            if (port > 0)
                px_log("[autolink] hosting on port %d (up to %d players)", port, g_cfg.max_players);
            else {
                px_log("[autolink] can't listen on any of 7067-7075: lone again in 5 s");
                g_host_retry_at = now + 5000;
            }
        }
    }

    /* plugging: AWAY (our pause/fast-forward, or the peer's) unplugs both; otherwise plug when we can change */
    {
        const int connected =
            (role == 1 && px_link_peers() >= 2) || (role == 2 && px_link_state() == PX_LINK_CONNECTED);
        const int away = g_away_local || px_link_peer_away();
        if (connected && away != g_away_sent) {
            px_link_away(away);
            g_away_sent = away;
            px_log("[autolink] away %s sent", away ? "on" : "off");
        }
        if (!connected) {
            g_unplug_until = 0;
            g_away_sent = -1;
            if (px_link_plugged() && px_core_link_can_change()) {   /* (the peer went: clean the protocol state) */
                px_link_unplug();
                px_log("[autolink] unplugged (the peer went)");
            }
        } else if (away) {
            if (px_link_plugged()) {
                if (!g_unplug_until) g_unplug_until = now + PX_AUTO_UNPLUG_MS;
                if (px_core_link_can_change()) {
                    px_link_unplug();
                    g_unplug_until = 0;
                    px_log("[autolink] unplugged (away)");
                } else if (now >= g_unplug_until) {
                    g_unplug_until = 0;   /* (250 ms at most: remain plugged until away ends) */
                    px_log("[autolink] can't unplug right now: the cable stays plugged");
                }
            }
        } else {
            g_unplug_until = 0;
            if (!px_link_plugged() && px_core_link_can_change()) {
                px_link_plug();
                if (px_link_plugged()) px_log("[autolink] plugged");
            }
        }
    }
}
