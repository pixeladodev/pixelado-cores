/* Real-time link cable test ROM (patch 0002): counts wrong words on the cable, multiplayer and normal 8/32-bit.
 *
 * Every GBA runs this ROM. The save (.srm through SRAM) is preset by the harness:
 *   byte 0: 'H' host, 'C' guest (only for the log; the ROM trusts its SIOCNT id)
 *   byte 3: players, '2'..'4'
 *   byte 4: mode, 'M' multiplayer, '8' normal 8-bit, '3' normal 32-bit
 * The ROM writes back:
 *   byte 1: 'K' finished, 'X' gave up (timeout)
 *   byte 2: phase/step
 *   bytes 8-9: transfers counted (u16 LE), 10-11: wrong words, 12-13: timeouts/drops seen
 * Word patterns (seq is the parent's transfer number):
 *   multiplayer: player 0 sends 0xA000|seq; player i>0 sends ((seq*13 + i*0x111) ^ (0x5A5A + i*0x101)) & 0xFFFF
 *   normal 32:   0xC0FFEE00|seq (the parent's SI is grounded, so the parent expects 0 back)
 *   normal 8:    (seq*37+11) & 0xFF (the parent expects 0 back)
 * A child resyncs to the parent's word after a mismatch, so one dropped word counts once.
 * No libc, no interrupts, no data or bss sections. GPL-3.0-or-later like the rest of this repository. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define REG16(a) (*(volatile u16 *)(a))
#define REG32(a) (*(volatile u32 *)(a))
#define DISPCNT REG16(0x04000000)
#define VCOUNT REG16(0x04000006)
#define SIOMULTI0 REG16(0x04000120)
#define SIOMULTI1 REG16(0x04000122)
#define SIOMULTI2 REG16(0x04000124)
#define SIOMULTI3 REG16(0x04000126)
#define SIODATA8 REG16(0x0400012C)
#define SIODATA32 REG32(0x04000120)
#define SIOCNT REG16(0x04000128)
#define SIOMLT_SEND REG16(0x0400012A)
#define RCNT REG16(0x04000134)
#define VRAM ((volatile u16 *)0x06000000)
#define SRAM ((volatile u8 *)0x0E000000)

#define BLUE 0x7C00
#define GREEN 0x03E0
#define RED 0x001F
#define GREY 0x4210

#define TARGET_MULTI 200
#define TARGET_NORMAL 400

/* (no .bss in this ROM: the state lives at fixed EWRAM addresses) */
#define NPLAYERS (*(volatile u16 *)0x02000020)
#define MODE (*(volatile u16 *)0x02000022)
#define COUNTED (*(volatile u32 *)0x02000024)
#define WRONG (*(volatile u32 *)0x02000028)
#define TIMEOUTS (*(volatile u32 *)0x0200002C)
#define nplayers NPLAYERS
#define mode MODE
#define counted COUNTED
#define wrong WRONG
#define timeouts TIMEOUTS

static void vsync(void)
{
    while (VCOUNT >= 160) {}
    while (VCOUNT < 160) {}
}

static void band(u16 col, int y0, int y1)
{
    int x, y;
    for (y = y0; y < y1; y++)
        for (x = 0; x < 240; x++) VRAM[y * 240 + x] = col;
}

static void save_counts(void)
{
    SRAM[8] = (u8)counted; SRAM[9] = (u8)(counted >> 8);
    SRAM[10] = (u8)wrong; SRAM[11] = (u8)(wrong >> 8);
    SRAM[12] = (u8)timeouts; SRAM[13] = (u8)(timeouts >> 8);
}

static void finish(int ok)
{
    save_counts();
    SRAM[1] = ok ? 'K' : 'X';
    band(ok ? GREEN : RED, 0, 150);
    for (;;) vsync();
}

static u16 multi_word(u32 seq, u32 player)
{
    seq &= 0x0FFFu;
    if (!player)
        return (u16)(0xA000u | (seq & 0x0FFFu));
    return (u16)(((seq * 13u + player * 0x111u) ^ (0x5A5Au + player * 0x101u)) & 0xFFFFu);
}

/* the echo variant (mode 'E'): each child's word answers the parent word it just received, as in a handshake.
   It needs no prediction of the next seq, so it separates a stale-word fault of the cable from a misprediction
   of this ROM's seq variant (mode 'M'). */
static u16 echo_word(u32 prev_parent, u32 player)
{
    return (u16)(((prev_parent * 31u + player * 0x1111u) ^ 0x5A5Au) & 0xFFFFu);
}

static u32 normal_word32(u32 seq) { return 0xC0FFEE00u | (seq & 0xFFu); }
static u8 normal_word8(u32 seq) { return (u8)(seq * 37u + 11u); }

static u16 wslot(int i)
{
    switch (i) {
    case 0: return SIOMULTI0;
    case 1: return SIOMULTI1;
    case 2: return SIOMULTI2;
    default: return SIOMULTI3;
    }
}

static void run_multi(void)
{
    u32 seq = 0, next_seq = 0;
    int synced = 0, warmup = 0;
    const int echo = (mode == 'E');
    u32 prev_parent = 0x1234;   /* parent: word sent on the previous transfer; child: w0 of the previous transfer */
    SRAM[2] = 3;
    for (;;) {
        u16 c = SIOCNT;
        u32 id = (c >> 4) & 3;
        if (!id) {
            /* parent: start when everybody is ready and nothing is going on */
            if ((c & 0x0008) && !(c & 0x0080)) {
                u32 i, bad = 0, absent = 0;
                SIOMLT_SEND = multi_word(seq, 0);
                SIOCNT = c | 0x0080;
                while (SIOCNT & 0x0080) {}
                for (i = 0; i < nplayers; i++) {
                    u16 w = wslot((int)i);
                    if (w == 0xFFFF) absent++;
                    else if (w != (i == 0 ? multi_word(seq, 0) : echo ? echo_word(prev_parent, i) : multi_word(seq, i))) bad++;
                }
                prev_parent = multi_word(seq, 0);
                if (!absent) {
                    if (!synced) { synced = 1; warmup = 0; }
                    if (++warmup > 20) {
                        if (warmup == 21) { counted = 0; wrong = 0; timeouts = 0; }
                        counted++;
                        wrong += bad;
                        save_counts();
                        if (bad) timeouts++;
                        if (counted >= TARGET_MULTI)
                            finish(1);
                    }
                }
                seq++;
                {   /* a real game's IRQ handler reloads the next word and idles a moment: that spacing is
                       what lets the child load its answer in time (a zero-gap burst is a harder ROM than any game) */
                    volatile u32 spin;
                    for (spin = 3000; spin; spin--) {}
                }
            }
        } else {
            /* child: load the word for the next seq, wait for the transfer to come and go */
            u16 w0;
            u32 i, bad = 0, absent = 0, seen;
            SIOMLT_SEND = echo ? echo_word(prev_parent, id) : multi_word(next_seq, id);
            while (!(SIOCNT & 0x0080)) {
                if (!(SIOCNT & 0x0004))
                    break;            /* became the parent (id changed under us) */
            }
            if (!(SIOCNT & 0x0004))
                continue;
            while (SIOCNT & 0x0080) {}
            w0 = SIOMULTI0;
            if (w0 == 0xFFFF) {
                timeouts++;
                save_counts();
                continue;
            }
            seen = w0 & 0x0FFFu;
            for (i = 0; i < nplayers; i++) {
                u16 w = wslot((int)i);
                if (w == 0xFFFF) absent++;
                else if (w != (i == 0 ? multi_word(seen, 0) : echo ? echo_word(prev_parent, i) : multi_word(seen, i))) bad++;
            }
            prev_parent = w0;
            if (!absent && (echo || seen == next_seq)) {
                if (!synced) { synced = 1; warmup = 0; }
                if (++warmup <= 20) {
                    next_seq = (seen + 1) & 0x0FFFu;   /* (the echo variant does not predict a seq) */
                    continue;
                }
                if (warmup == 21) { counted = 0; wrong = 0; timeouts = 0; }
                counted++;
                wrong += bad;
                save_counts();
                if (bad) timeouts++;
                if (counted >= TARGET_MULTI)
                    finish(1);
            } else if (synced && warmup > 20 && !echo) {
                counted++;
                wrong += bad + (seen != next_seq);
                save_counts();
                if (counted >= TARGET_MULTI)
                    finish(1);
            }
            next_seq = (seen + 1) & 0x0FFFu;
        }
    }
}

static void run_normal(int bits32)
{
    u32 seq = 0, expect = 0;
    int have_expect = 0;
    SRAM[2] = bits32 ? 5 : 4;
    if (bits32) {
        /* SIOCNT bits: 32-bit (0x1000), external or internal clock below, 2 MHz (0x0002), start (0x0080) */
    }
    for (;;) {
        u16 c = SIOCNT;
        u32 id = SRAM[0] == 'H' ? 0 : 1;   /* normal-mode SIOCNT has no id field: the harness presets the role */
        if (!id) {
            /* parent: internal clock, one word at a time */
            u32 v = bits32 ? normal_word32(seq) : normal_word8(seq);
            volatile u32 spin;
            if (bits32)
                SIODATA32 = v;
            else
                SIODATA8 = (u16)(v & 0xFFu);
            SIOCNT = (bits32 ? 0x1000u : 0u) | 0x0083u;
            while (SIOCNT & 0x0080) {}
            if (bits32) {
                if (SIODATA32 != 0)
                    wrong++;
            } else {
                if ((SIODATA8 & 0xFFu) != 0)
                    wrong++;
            }
            counted++;
            save_counts();
            seq++;
            if (counted >= TARGET_NORMAL)
                finish(1);
            for (spin = 3000; spin; spin--) {}
        } else {
            /* child (player 1 only makes sense here): arm external clock, wait for the word */
            u32 got, spins = 0;
            SIOCNT = (bits32 ? 0x1000u : 0u) | 0x0080u;
            while (SIOCNT & 0x0080) {
                if (++spins > 200000000u) {
                    timeouts++;
                    save_counts();
                    spins = 0;
                }
            }
            got = bits32 ? SIODATA32 : (SIODATA8 & 0xFFu);
            if (have_expect && got != expect)
                wrong++;
            expect = bits32 ? normal_word32((got & 0xFFu) + 1u) : normal_word8(((got - 11u) * 173u & 0xFFu) + 1u);
            have_expect = 1;
            counted++;
            save_counts();
            seq++;
            if (counted >= TARGET_NORMAL)
                finish(1);
            (void)seq;
        }
    }
}

int main(void)
{
    nplayers = (u16)(SRAM[3] - '0');
    if (nplayers < 2 || nplayers > 4)
        nplayers = 2;
    mode = SRAM[4];
    DISPCNT = 0x0403;   /* mode 3, BG2 */
    band(BLUE, 0, 150);
    band(GREY, 150, 160);
    RCNT = 0;
    if (mode == '8' || mode == '3') {
        int f;
        for (f = 0; f < 60; f++)
            vsync();        /* let the session fill up: the parent must not send before the child is on the cable */
    }
    if (mode == '8') {
        SIOCNT = 0x2003;    /* placeholder, set per transfer below */
        SIOCNT = 0x0000;
        run_normal(0);
    } else if (mode == '3') {
        SIOCNT = 0x0000;
        run_normal(1);
    } else {
        SIOCNT = 0x2003;    /* multiplayer, 115200 bps */
        run_multi();
    }   /* mode 'M' (seq words) and 'E' (echo words) both run the multiplayer loop */
    finish(0);
    return 0;
}

/* (in case the compiler calls them) */
void *memset(void *d, int c, unsigned long n)
{
    u8 *p = d;
    while (n--) *p++ = (u8)c;
    return d;
}
void *memcpy(void *d, const void *s, unsigned long n)
{
    u8 *p = d;
    const u8 *q = s;
    while (n--) *p++ = *q++;
    return d;
}
