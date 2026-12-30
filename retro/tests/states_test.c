/* Party's save states in the retro frontend (states.c, PA-GAME-029) over a stub core: round trip, a cut
 * write, a full card, another version, a short state, refused online, the undo copy, and the .srm never
 * mixed. The stub's serialize is a header + counter + save RAM, like the fake core's. */
#include "px.h"
#include "states.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* the stub core's world */
static unsigned t_counter;
static uint8_t t_sram[8192];
static uint16_t t_fb[240 * 160];
static int t_peers = 1;
static char t_dir[512], t_save[600];

void px_log(const char *fmt, ...) { (void)fmt; }
long long px_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}
int px_link_peers(void) { return t_peers; }
int px_link_is_auto(void) { return 0; }        /* (the stub core is never in an auto session here) */
int px_link_using(void) { return 0; }

#define T_STATE_SIZE (4 + 4 + sizeof t_sram)
size_t px_core_serialize_size(void) { return T_STATE_SIZE; }
int px_core_serialize(void *d, size_t n)
{
    uint8_t *o = d;
    if (!d || n < T_STATE_SIZE) return 0;
    memcpy(o, "TSTS", 4);
    memcpy(o + 4, &t_counter, 4);
    memcpy(o + 8, t_sram, sizeof t_sram);
    return 1;
}
int px_core_unserialize(const void *d, size_t n)
{
    const uint8_t *p = d;
    if (!d || n < T_STATE_SIZE || memcmp(p, "TSTS", 4)) return 0;
    memcpy(&t_counter, p + 4, 4);
    memcpy(t_sram, p + 8, sizeof t_sram);
    return 1;
}
uint8_t *px_core_save_ram(size_t *n)
{
    *n = sizeof t_sram;
    return t_sram;
}
int px_core_save_ram_replace(const uint8_t *d, size_t n)
{
    if (!d || n != sizeof t_sram) return 0;
    memcpy(t_sram, d, n);
    return 1;
}
static int t_dirty;   /* the save RAM was marked to be written again */
void px_core_save_dirty(void) { t_dirty++; }
const char *px_core_save_path(void) { return t_save; }
const uint16_t *px_core_frame(int *w, int *h, int *pitch)
{
    *w = 240; *h = 160; *pitch = 240;
    return t_fb;
}

static void fill_sram(uint8_t v) { memset(t_sram, v, sizeof t_sram); }

static int file_eq(const char *path, const uint8_t *want, size_t n)
{
    FILE *f = fopen(path, "rb");
    uint8_t buf[8192];
    size_t got;
    int ok;
    if (!f) return 0;
    got = fread(buf, 1, sizeof buf, f);
    ok = got == n && !memcmp(buf, want, n) && fgetc(f) == EOF;
    fclose(f);
    return ok;
}
static int file_size_is(const char *path, size_t n)
{
    struct stat st;
    return stat(path, &st) == 0 && (size_t)st.st_size == n;
}
static void spath(char *o, size_t cap, const char *name, const char *ext)
{
    snprintf(o, cap, "%s/%s.%s", t_dir, name, ext);
}

int main(void)
{
    char tmpl[] = "/tmp/pxstates-test-XXXXXX";
    char p[700];
    px_states_fault fault;
    if (!mkdtemp(tmpl)) return 1;
    snprintf(t_dir, sizeof t_dir, "%s", tmpl);
    setenv("PIXELADO_STATES_DIR", t_dir, 1);
    snprintf(t_save, sizeof t_save, "%s/game.srm", t_dir);
    memset(t_fb, 0x5A5A, sizeof t_fb);
    fault.cut_after = -1;
    fault.no_space = 0;

    /* round trip: save at counter 5 with save pattern A, play on to 9/B, load back to 5/A everywhere */
    t_counter = 5;
    fill_sram(0xA1);
    {
        FILE *f = fopen(t_save, "wb");
        if (f) { fwrite(t_sram, 1, sizeof t_sram, f); fclose(f); }
    }
    CHECK(px_states_save(1, NULL) == PX_STATES_OK);
    spath(p, sizeof p, "1", "state");
    CHECK(file_size_is(p, T_STATE_SIZE));
    spath(p, sizeof p, "1", "srm");
    { uint8_t a[8192]; memset(a, 0xA1, sizeof a); CHECK(file_eq(p, a, sizeof a)); }
    spath(p, sizeof p, "1", "pic");
    CHECK(file_size_is(p, 32 + 240 * 160 * 4));
    t_counter = 9;
    fill_sram(0xB2);
    {   /* the game's own save file follows its RAM B, as the frontend would have written it */
        FILE *f = fopen(t_save, "wb");
        if (f) { fwrite(t_sram, 1, sizeof t_sram, f); fclose(f); }
    }
    CHECK(px_states_load(1, NULL) == PX_STATES_OK);
    CHECK(t_counter == 5);
    { uint8_t a[8192]; memset(a, 0xA1, sizeof a); CHECK(!memcmp(t_sram, a, sizeof a)); CHECK(file_eq(t_save, a, sizeof a)); }
    /* the undo copy holds the game as it was (counter 9, pattern B) */
    spath(p, sizeof p, "undo", "srm");
    { uint8_t b[8192]; memset(b, 0xB2, sizeof b); CHECK(file_eq(p, b, sizeof b)); }
    spath(p, sizeof p, "undo", "state");
    CHECK(file_size_is(p, T_STATE_SIZE));

    /* a cut write: the old slot stays whole, no .tmp left */
    t_counter = 12;
    fill_sram(0xC3);
    fault.cut_after = 40;   /* mid .pic */
    CHECK(px_states_save(1, &fault) == PX_STATES_IO);
    fault.cut_after = -1;
    t_counter = 5;
    fill_sram(0xA1);
    CHECK(px_states_load(1, NULL) == PX_STATES_OK);   /* (slot 1 still the round trip's) */
    CHECK(t_counter == 5);
    {
        struct stat st;
        spath(p, sizeof p, "1", "pic.tmp");
        CHECK(stat(p, &st) != 0);
        spath(p, sizeof p, "1", "state.tmp");
        CHECK(stat(p, &st) != 0);
    }

    /* a full card: refused as space, slot untouched */
    fault.no_space = 1;
    t_counter = 20;
    fill_sram(0xD4);
    CHECK(px_states_save(1, &fault) == PX_STATES_SPACE);
    fault.no_space = 0;
    t_counter = 5;
    fill_sram(0xA1);
    CHECK(px_states_load(1, NULL) == PX_STATES_OK && t_counter == 5);

    /* another version: the .pic's statever tampered; nothing loads, nothing changes */
    t_counter = 30;
    fill_sram(0xE5);
    {
        FILE *f;
        spath(p, sizeof p, "1", "pic");
        f = fopen(p, "r+b");
        CHECK(f != NULL);
        if (f) { fseek(f, 12, SEEK_SET); fputc(0xEE, f); fclose(f); }
    }
    CHECK(px_states_load(1, NULL) == PX_STATES_VERSION);
    CHECK(t_counter == 30);
    { uint8_t e[8192]; memset(e, 0xE5, sizeof e); CHECK(!memcmp(t_sram, e, sizeof e)); }

    /* a short state: truncated .state refuses as version, game untouched */
    CHECK(px_states_save(2, NULL) == PX_STATES_OK);   /* (a fresh slot 2 at counter 30) */
    spath(p, sizeof p, "2", "state");
    CHECK(truncate(p, 100) == 0);
    t_counter = 31;
    fill_sram(0xF6);
    CHECK(px_states_load(2, NULL) == PX_STATES_VERSION);
    CHECK(t_counter == 31);

    /* missing slot */
    CHECK(px_states_load(8, NULL) == PX_STATES_MISSING);

    /* a tampered .srm (as after a crash between the renames): crc in .meta refuses it, game untouched;
     * without .meta (a slot saved before it existed) the same file loads again */
    {
        FILE *f;
        t_counter = 30;
        fill_sram(0xE5);
        CHECK(px_states_save(5, NULL) == PX_STATES_OK);
        spath(p, sizeof p, "5", "srm");
        f = fopen(p, "r+b");
        CHECK(f != NULL);
        if (f) { fseek(f, 10, SEEK_SET); fputc(0x42, f); fclose(f); }
        t_counter = 33;
        fill_sram(0x24);
        CHECK(px_states_load(5, NULL) == PX_STATES_VERSION);
        CHECK(t_counter == 33);
        spath(p, sizeof p, "5", "meta");
        CHECK(remove(p) == 0);
        /* restore the byte first: without meta the (restored) srm is what loads, as before .meta existed */
        spath(p, sizeof p, "5", "srm");
        f = fopen(p, "r+b");
        if (f) { fseek(f, 10, SEEK_SET); fputc(0xE5, f); fclose(f); }
        CHECK(px_states_load(5, NULL) == PX_STATES_OK);
        CHECK(t_counter == 30);
    }

    /* refused online: save and load both, nothing written, game untouched */
    t_peers = 2;
    t_counter = 40;
    fill_sram(0x77);
    CHECK(px_states_save(3, NULL) == PX_STATES_ONLINE);
    CHECK(px_states_load(2, NULL) == PX_STATES_ONLINE);
    spath(p, sizeof p, "3", "state");
    { struct stat st; CHECK(stat(p, &st) != 0); }
    t_peers = 1;

    /* the .srm is never mixed: a cut while writing the game's save after applying rolls everything back --
     * live RAM, counter and the save file all end as they were (pattern G), whole */
    t_counter = 50;
    fill_sram(0x67);
    CHECK(px_states_save(4, NULL) == PX_STATES_OK);
    t_counter = 60;
    fill_sram(0x88);
    {
        FILE *f = fopen(t_save, "wb");
        uint8_t g[8192];
        memset(g, 0x88, sizeof g);
        if (f) { fwrite(t_sram, 1, sizeof t_sram, f); fclose(f); }
        fault.cut_after = 100;   /* cuts the undo .pic... use a cut that lands on the save write instead below */
        (void)g;
    }
    /* fault that lets the undo set through (its files are bigger than the cut) but cuts the save write:
     * undo .pic is 32+153600 bytes, undo .state T_STATE_SIZE -- a cut just under the save's 8192 would also
     * cut them, so instead cut in the .pic of the undo and check refusal-before-touch */
    fault.cut_after = 100;
    CHECK(px_states_load(4, &fault) == PX_STATES_IO);
    CHECK(t_counter == 60);
    { uint8_t g[8192]; memset(g, 0x88, sizeof g); CHECK(!memcmp(t_sram, g, sizeof g)); CHECK(file_eq(t_save, g, sizeof g)); }
    fault.cut_after = -1;
    CHECK(px_states_load(4, NULL) == PX_STATES_OK);
    CHECK(t_counter == 50);
    { uint8_t g[8192]; memset(g, 0x67, sizeof g); CHECK(!memcmp(t_sram, g, sizeof g)); CHECK(file_eq(t_save, g, sizeof g)); }

    /* and when the game's own save file cannot be written after applying, the rollback restores the live
     * RAM and the counter (the file write is the one that fails: its folder does not exist) */
    t_counter = 70;
    fill_sram(0x99);
    {
        char good[600];
        snprintf(good, sizeof good, "%s", t_save);
        snprintf(t_save, sizeof t_save, "%s/nope/game.srm", t_dir);
        t_dirty = 0;
        CHECK(px_states_load(4, NULL) == PX_STATES_IO);
        CHECK(t_counter == 70);
        CHECK(t_dirty == 1);   /* (its save is still owed to the card) */
        { uint8_t g[8192]; memset(g, 0x99, sizeof g); CHECK(!memcmp(t_sram, g, sizeof g)); }
        snprintf(t_save, sizeof t_save, "%s", good);
    }

    if (fails) { fprintf(stderr, "states: %d failure(s)\n", fails); return 1; }
    printf("states: all passed\n");
    return 0;
}
