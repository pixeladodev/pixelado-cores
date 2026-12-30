/* PIXELADO_CABLE_TUNE parser (src/cable_tune.c) over a fake core option entry point that mirrors the real
 * one's contract and ranges (serialcable_tune in gpSP's serial_cable.c, patch 0009; ranges in
 * cores/gba/gpsp/docs/OPTIONS.md): 1 when the key is known and the value in range, 0 for an unknown key or an
 * out-of-range value (applied clamped). The parser must apply each well-formed pair once, count only the
 * accepted ones, report every rejected entry by key (never its value), and change nothing on garbage. */
#include "cable_tune.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

struct fake_key { const char *name; int lo, hi; int value; };
static struct fake_key fake_keys[] = {
    { "la_burst",          0, 64,        32 },
    { "la_slice",          1, 100000,    128 },
    { "early_streak",      0, 1000000,   256 },
    { "parent_timeout_us", 0, 60000000,  1000000 },
    { "ahead",             0, 1,        0 },
};
static int fake_ahead_calls;
static char rejected[1024];

static int fake_tune(const char *key, int value)
{
    unsigned i;
    if (!strcmp(key, "ahead"))
        fake_ahead_calls++;
    for (i = 0; i < sizeof(fake_keys) / sizeof(fake_keys[0]); i++) {
        if (strcmp(key, fake_keys[i].name))
            continue;
        if (value < fake_keys[i].lo || value > fake_keys[i].hi) {
            fake_keys[i].value = value < fake_keys[i].lo ? fake_keys[i].lo : fake_keys[i].hi;
            return 0;
        }
        fake_keys[i].value = value;
        return 1;
    }
    return 0;
}

static void on_reject(void *ctx, const char *key)
{
    (void)ctx;
    strcat(rejected, key);
    strcat(rejected, ";");
}

static int fake_value(const char *name)
{
    unsigned i;
    for (i = 0; i < sizeof(fake_keys) / sizeof(fake_keys[0]); i++)
        if (!strcmp(name, fake_keys[i].name))
            return fake_keys[i].value;
    return -999999;
}

static int apply(const char *s)
{
    rejected[0] = 0;
    fake_ahead_calls = 0;
    return px_cable_tune_apply(s, fake_tune, on_reject, NULL);
}

int main(void)
{
    /* well-formed pairs, with spaces */
    CHECK(apply("la_burst=16, early_streak = 32 ,ahead=1") == 3);
    CHECK(fake_value("la_burst") == 16);
    CHECK(fake_value("early_streak") == 32);
    CHECK(fake_value("ahead") == 1);
    CHECK(rejected[0] == 0);

    /* out of range: clamped and applied by the core, reported rejected by the parser */
    CHECK(apply("la_burst=1000") == 0);
    CHECK(fake_value("la_burst") == 64);
    CHECK(!strcmp(rejected, "la_burst;"));
    CHECK(apply("la_burst=-5") == 0);
    CHECK(fake_value("la_burst") == 0);          /* 0 = look-ahead off, never over the array size */
    CHECK(apply("la_slice=0") == 0);
    CHECK(fake_value("la_slice") == 1);
    CHECK(apply("parent_timeout_us=999999999") == 0);
    CHECK(fake_value("parent_timeout_us") == 60000000);
    CHECK(apply("ahead=7") == 0);
    CHECK(fake_value("ahead") == 1);
    CHECK(fake_ahead_calls == 1);

    /* unknown keys and malformed entries are rejected by key, nothing crashes */
    CHECK(apply("nope=1,la_burst") == 0);
    CHECK(!strcmp(rejected, "nope;la_burst;"));
    rejected[0] = 0;
    CHECK(apply("la_burst=,la_burst=12x,la burst=3,=5") == 0);
    CHECK(!strcmp(rejected, "la_burst;la_burst;la burst;;"));   /* the empty key is rejected as "" */
    CHECK(fake_value("la_burst") == 0);          /* unchanged by the malformed entries */

    /* missing/empty variable and stray separators apply nothing */
    CHECK(apply(NULL) == 0);
    CHECK(apply("") == 0);
    CHECK(apply(",, ,") == 0);
    CHECK(rejected[0] == 0);
    CHECK(apply("la_burst=8,") == 1);
    CHECK(fake_value("la_burst") == 8);

    /* huge numbers reach the core clamped to int range and are clamped again there */
    CHECK(apply("early_streak=99999999999999999999") == 0);
    CHECK(fake_value("early_streak") == 1000000);

    if (fails) {
        fprintf(stderr, "cable_tune_test: %d FAILURES\n", fails);
        return 1;
    }
    printf("cable_tune_test: ok\n");
    return 0;
}
