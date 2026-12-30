/* GBA autodiscovery's pure part (autolink.c): the beacon line and who hosts, without sockets.
 * The machine's link/core calls are stubbed to inert defaults; only parse/build/pick run here. */
#include "px.h"
#include "autolink.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* stubs for the machine half of autolink.c */
void px_log(const char *fmt, ...) { (void)fmt; }
long long px_now_ms(void) { return 0; }
long long px_now_us(void) { return 0; }
int px_link_auto_host(int m, const char *p, const char *n, const char *k, const struct retro_netpacket_callback *cb)
{ (void)m; (void)p; (void)n; (void)k; (void)cb; return 0; }
int px_link_auto_join(const char *a, int p, const char *pr, const char *n, const char *k,
                      const struct retro_netpacket_callback *cb)
{ (void)a; (void)p; (void)pr; (void)n; (void)k; (void)cb; return 0; }
void px_link_auto_stop(void) {}
int px_link_is_auto(void) { return 0; }
int px_link_auto_role(void) { return 0; }
int px_link_auto_port(void) { return 0; }
int px_link_state(void) { return PX_LINK_OFF; }
int px_link_peers(void) { return 0; }
void px_link_plug(void) {}
void px_link_unplug(void) {}
int px_link_plugged(void) { return 0; }
void px_link_away(int on) { (void)on; }
int px_link_peer_away(void) { return 0; }
const char *px_link_other_name(void) { return ""; }
int px_core_link_in_use(void) { return 0; }
int px_core_link_can_change(void) { return 1; }

static px_auto_beacon mk(uint64_t id, int n, int maxp, int state)
{
    px_auto_beacon b;
    memset(&b, 0, sizeof b);
    b.id = id;
    snprintf(b.key, sizeof b.key, "K1");
    snprintf(b.mode, sizeof b.mode, "rfu");
    snprintf(b.ver, sizeof b.ver, "1");
    snprintf(b.proto, sizeof b.proto, "fake v1");
    snprintf(b.name, sizeof b.name, "Ana Maria");
    b.n = n; b.max = maxp; b.state = state;
    b.port = state == PX_AUTO_HOST ? 7067 : 0;
    return b;
}
static px_auto_pick_t pick(uint64_t id, int state, int n, const px_auto_beacon *p, size_t c)
{
    return px_auto_pick(id, state, n, "K1", "rfu", "1", "fake v1", p, c);
}

int main(void)
{
    /* the beacon line: built field by field (name escaped), parsed back whole */
    {
        px_auto_beacon b = mk(0x0123456789ABCDEFULL, 2, 4, PX_AUTO_HOST), q;
        char line[512];
        CHECK(px_auto_build_beacon(line, sizeof line, &b));
        CHECK(!strncmp(line, "PXGBA1 id=0123456789abcdef key=K1 mode=rfu ver=1 proto=fake%20v1 name=Ana%20Maria n=2 max=4 state=host port=7067", strlen(line)) ||
              strstr(line, "name=Ana%20Maria") != NULL);
        CHECK(px_auto_parse_beacon(line, &q));
        CHECK(q.id == b.id && !strcmp(q.key, "K1") && !strcmp(q.mode, "rfu") && !strcmp(q.ver, "1") &&
              !strcmp(q.proto, "fake v1") && !strcmp(q.name, "Ana Maria") && q.n == 2 && q.max == 4 &&
              q.state == PX_AUTO_HOST && q.port == 7067);
        CHECK(!px_auto_parse_beacon("PXGBA1 id=xyz key=K1", &q));          /* (short/non-hex id) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=0000000000000000 key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=1 max=4 state=host port=7067", &q));  /* (id 0) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=1 max=4 state=host port=99999", &q));  /* (port out of range) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=1 max=4 state=host port=0", &q));      /* (a host without a port) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=-5 max=4 state=lone port=0", &q));     /* (negative n) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=99999 max=4 state=lone port=0", &q)); /* (n out of range) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=0 max=99999 state=lone port=0", &q)); /* (max out of range) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=00000000000000aa key=K1 mode=rfu ver=1 proto=fake%20v1 name=X n=0 max=4 state=lone port=9999999999", &q));  /* (huge port) */
        CHECK(!px_auto_parse_beacon("NOPE id=0123456789abcdef", &q));      /* (not our beacon) */
        CHECK(!px_auto_parse_beacon("PXGBA1 id=0123456789abcdef state=weird", &q));
    }
    /* two lone consoles: exactly one hosts (the lower id stays, the higher picks it) */
    {
        px_auto_beacon heard[1];
        heard[0] = mk(200, 0, 4, PX_AUTO_LONE);
        CHECK(pick(100, PX_AUTO_LONE, 0, heard, 1).index < 0);
        heard[0] = mk(100, 0, 4, PX_AUTO_LONE);
        px_auto_pick_t p = pick(200, PX_AUTO_LONE, 0, heard, 1);
        CHECK(p.index == 0 && p.why == PX_AUTO_PICK_LOWER_ID);
        /* same from the host side: a lone host steps down to a lower-id lone console it hears */
        heard[0] = mk(100, 0, 4, PX_AUTO_LONE);
        p = pick(200, PX_AUTO_HOST, 1, heard, 1);
        CHECK(p.index == 0);
    }
    /* three lone consoles: only the lowest id hosts, the other two pick it */
    {
        px_auto_beacon all[3] = {mk(100, 0, 4, PX_AUTO_LONE), mk(200, 0, 4, PX_AUTO_LONE), mk(300, 0, 4, PX_AUTO_LONE)};
        CHECK(pick(100, PX_AUTO_LONE, 0, all, 3).index < 0);
        CHECK(pick(200, PX_AUTO_LONE, 0, all, 3).index == 0);
        CHECK(pick(300, PX_AUTO_LONE, 0, all, 3).index == 0);
    }
    /* a host with players and room first, even with a higher id; among them the lowest id */
    {
        px_auto_beacon heard[2] = {mk(50, 1, 4, PX_AUTO_HOST), mk(900, 3, 4, PX_AUTO_HOST)};
        px_auto_pick_t p = pick(500, PX_AUTO_LONE, 0, heard, 2);
        CHECK(p.index == 1 && p.why == PX_AUTO_PICK_PLAYERS);
        px_auto_beacon heard2[2] = {mk(900, 2, 4, PX_AUTO_HOST), mk(700, 3, 4, PX_AUTO_HOST)};
        p = pick(500, PX_AUTO_LONE, 0, heard2, 2);
        CHECK(p.index == 1);   /* (lowest id among the hosts with players) */
        /* hosting with players myself: stay (two groups form) */
        CHECK(pick(500, PX_AUTO_HOST, 3, heard, 2).index < 0);
        /* hosting with a guest: a lone console with a lower id never takes the session away */
        {
            px_auto_beacon heard3[1] = {mk(50, 0, 4, PX_AUTO_LONE)};
            CHECK(pick(500, PX_AUTO_HOST, 2, heard3, 1).index < 0);
            CHECK(pick(500, PX_AUTO_HOST, 3, heard3, 1).index < 0);
            /* but lone hosting (n=1) still steps down to it */
            CHECK(pick(500, PX_AUTO_HOST, 1, heard3, 1).index == 0);
        }
        /* a lone host joins the host with players (stepping down) */
        p = pick(500, PX_AUTO_HOST, 1, heard, 2);
        CHECK(p.index == 1 && p.why == PX_AUTO_PICK_PLAYERS);
    }
    /* never: full, another key/mode/ver/proto, a guest, my own id; and a guest never picks */
    {
        px_auto_beacon full = mk(50, 4, 4, PX_AUTO_HOST);
        px_auto_beacon key = mk(60, 1, 4, PX_AUTO_HOST); snprintf(key.key, sizeof key.key, "K2");
        px_auto_beacon mode = mk(70, 1, 4, PX_AUTO_HOST); snprintf(mode.mode, sizeof mode.mode, "mul_aw1");
        px_auto_beacon ver = mk(80, 1, 4, PX_AUTO_HOST); snprintf(ver.ver, sizeof ver.ver, "2");
        px_auto_beacon proto = mk(90, 1, 4, PX_AUTO_HOST); snprintf(proto.proto, sizeof proto.proto, "other");
        px_auto_beacon guest = mk(95, 2, 4, PX_AUTO_GUEST);
        px_auto_beacon own = mk(100, 1, 4, PX_AUTO_HOST);
        px_auto_beacon all[7] = {full, key, mode, ver, proto, guest, own};
        CHECK(pick(100, PX_AUTO_LONE, 0, all, 7).index < 0);
        px_auto_beacon good[1] = {mk(50, 1, 4, PX_AUTO_HOST)};
        CHECK(pick(100, PX_AUTO_GUEST, 2, good, 1).index < 0);   /* (I am a guest: I stay joined) */
        CHECK(pick(100, PX_AUTO_LONE, 0, NULL, 0).index < 0);
    }
    /* the answer changes as the heard set changes (the machine re-decides every frame) */
    {
        px_auto_beacon both[2] = {mk(50, 1, 4, PX_AUTO_HOST), mk(60, 1, 4, PX_AUTO_HOST)};
        CHECK(pick(100, PX_AUTO_LONE, 0, both, 2).index == 0);
        CHECK(pick(100, PX_AUTO_LONE, 0, both + 1, 1).index == 0);
        CHECK(pick(100, PX_AUTO_LONE, 0, both, 2).index == 0);
    }
    if (fails) { fprintf(stderr, "autolink: %d failure(s)\n", fails); return 1; }
    printf("autolink: all passed\n");
    return 0;
}
