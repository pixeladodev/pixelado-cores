/* Four Swords-like bench ROM for the real-time cable, interrupt driven like the MultiSio library in the console
 * capture (workspace/reviews/gba-link-20261226/trace-fs.txt):
 *  - the parent starts each of 13 transfers per frame from timer 0 (~18,800 cycles apart, the first 18,800 after
 *    VBlank), leaving the long ~55,700 cycle gap around VBlank until the next frame's first transfer;
 *  - both ends handle the serial interrupt after every transfer (read the four SIOMULTIx, load the next word of the
 *    send buffer into SIOMLT_SEND);
 *  - the send buffer (13 words) is composed and swapped once per VBlank from the buttons, a frame counter and a
 *    running hash of the words received in complete packets; word 0 is the packet head (0xFEFE from the parent,
 *    0x0000 from children), word 1 is the checksum over words 2..12 so that words 1..12 sum to 0xFFF1 (as measured
 *    on the console in every packet), words 2..12 are data. A swap that a VBlank asks for while a burst is still
 *    under way takes effect at the end of that burst, so the words of a packet never change in mid-flight even if
 *    this console's VBlank drifts against the parent's transfers.
 * Every console checks every other player's packet: after the first ten complete packets, each bad checksum counts.
 * Counts in SRAM (preset by the harness like main.c's bench: byte 0 'H'/'C', byte 3 players, byte 4 'F'):
 *   byte 1: 'K' ran its target frames, 'X' still running when the frontend stopped (counts are what matter)
 *   bytes 8-9: complete packets seen, 10-11: bad checksums, 12-13: incomplete/missing packets, 14-15: timeouts
 *   bytes 16-19: RAM hash of the game state at complete packet 240 (for the look-ahead exactness test)
 *   bytes 20-23: running hash, 24-27: frame counter, 28-31: stale RAM translations executed (2861bc9 regression,
 *   must stay 0)
 * The code the serial interrupt and its helpers run is copied to IWRAM/EWRAM at start (fs.ld) and runs from
 * there. No libc, no data or bss sections (state lives at a fixed EWRAM address). GPL-3.0-or-later like the rest
 * of this repository. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define REG16(a) (*(volatile u16 *)(a))
#define REG32(a) (*(volatile u32 *)(a))
#define DISPCNT REG16(0x04000000)
#define DISPSTAT REG16(0x04000004)
#define TM0CNT_L REG16(0x04000100)
#define TM0CNT_H REG16(0x04000102)
#define SIOMULTI0 REG16(0x04000120)
#define SIOMULTI1 REG16(0x04000122)
#define SIOMULTI2 REG16(0x04000124)
#define SIOMULTI3 REG16(0x04000126)
#define SIOCNT REG16(0x04000128)
#define SIOMLT_SEND REG16(0x0400012A)
#define KEYINPUT REG16(0x04000130)
#define RCNT REG16(0x04000134)
#define REG_IE REG16(0x04000200)
#define REG_IF REG16(0x04000202)
#define REG_IME REG16(0x04000208)
#define VRAM ((volatile u16 *)0x06000000)
#define SRAM ((volatile u8 *)0x0E000000)

#define BLUE 0x7C00
#define GREEN 0x03E0
#define RED 0x001F
#define GREY 0x4210

#define TRANSFERS 13
#define TARGET_PACKETS 240
#define WARMUP_PACKETS 10
/* transfer spacing: 13 transfers leave a gap before VBlank with the serial paths in RAM */
#define TIMER_PERIOD 17000u
#define CKSUM_CONST 0xFFF1u
#define HEAD_PARENT 0xFEFEu
#define HEAD_CHILD 0x0000u
#define DET_MARK 0x5A3Cu     /* exactness mode: word 12 of the parent's start packet */

#define IRQ_VBLANK 0x0001
#define IRQ_TIMER0 0x0008
#define IRQ_SERIAL 0x0080

/* (the state struct lives at 0x02000000; no .data/.bss) */
typedef struct {
    u16 tx[2][TRANSFERS];
    u16 rx[4][TRANSFERS];
    u32 act;             /* send buffer in use */
    u32 pend;            /* buffer composed at VBlank while a burst was under way (+1), 0 if none */
    u32 in_burst;        /* a burst is under way */
    u32 expect;          /* child: transfer index expected next; parent: index of the transfer in flight */
    u32 started;         /* parent: transfers started this burst */
    u32 frame;           /* frame counter (one per VBlank) */
    u32 hash;            /* running hash of received complete packets */
    u32 complete;        /* complete packets seen */
    u32 badck;           /* checksums wrong after the warmup */
    u32 missing;         /* incomplete packets */
    u32 timedout;
    u32 parent;          /* 1 on the host console */
    u32 nplayers;
    u32 hash_done;       /* exactness hash sampled at TARGET_PACKETS */
    u32 hashed;
    u32 drew;
    u32 det;             /* exactness mode (SRAM[5] = 'D'): packets composed per burst, no VBlank timing */
    u32 det_live;        /* both ends agreed on the starting burst */
    u32 det_start;       /* parent: a full child packet has been seen */
    u32 det_mark;        /* parent: this packet announces the start */
    u32 det_reset_pending;
    u32 det_saw_go;      /* child: parent's start marker was seen */
    /* 2861bc9 regression: RAM code translated for the first time during the child's burst prediction
     * must not stay reachable through the stale RAM tag table after the snapshot restore. */
    u32 corrupt;         /* stale RAM translations executed (must stay 0) */
    u32 fn1, fn2, ow;    /* interwork call targets for the prediction-first ARM/Thumb paths */
    u32 owpend;          /* child: main loop delays then calls ow (after the look-ahead restore) */
} bench_state;
#define S (*(volatile bench_state *)0x02000000)

/* Code the serial interrupt runs is copied to IWRAM (the helpers it calls) and EWRAM (save_counts and
 * state_hash) at start; .iwram/.ewram are linked at their RAM addresses (fs.ld). */
#define RAMFUNC __attribute__((section(".iwram"), noinline))
#define EWRAMFUNC __attribute__((section(".ewram"), noinline))
extern void fs_irq_entry(void);
RAMFUNC void fs_irq_c(void);
extern void ram_dual_a(void);   /* ARM/Thumb polyglot: Thumb is bx lr, ARM returns 0x42 */
extern void ram_dual_c(void);   /* ARM/Thumb polyglot: ARM is harmless, Thumb returns 0x43 */
extern void ram_b_arm(void);    /* ARM block the main loop translates after the restore */
extern void ram_b_thumb(void);  /* Thumb block the main loop translates after the restore */
extern void ram_noop(void);
RAMFUNC u32 interwork_call(u32 fn, u32 arg);
RAMFUNC void fs_ram_main(void);
static void fs_main_loop(void);
extern unsigned char __iwram_start[], __iwram_end[], __iwram_load[];
extern unsigned char __ewram_start[], __ewram_end[], __ewram_load[];

static RAMFUNC u32 my_id(void)
{
    u32 id;
    if (S.parent)
        return 0;
    id = (SIOCNT >> 4) & 3;
    return id ? id : 1;
}

static EWRAMFUNC void save_counts(void)
{
    SRAM[8] = (u8)S.complete;  SRAM[9] = (u8)(S.complete >> 8);
    SRAM[10] = (u8)S.badck;    SRAM[11] = (u8)(S.badck >> 8);
    SRAM[12] = (u8)S.missing;  SRAM[13] = (u8)(S.missing >> 8);
    SRAM[14] = (u8)S.timedout; SRAM[15] = (u8)(S.timedout >> 8);
    SRAM[16] = (u8)S.hash_done;         SRAM[17] = (u8)(S.hash_done >> 8);
    SRAM[18] = (u8)(S.hash_done >> 16); SRAM[19] = (u8)(S.hash_done >> 24);
    /* diagnostic copies of the game hash and packet counter (SRAM bytes 20-27) */
    SRAM[20] = (u8)S.hash;              SRAM[21] = (u8)(S.hash >> 8);
    SRAM[22] = (u8)(S.hash >> 16);      SRAM[23] = (u8)(S.hash >> 24);
    SRAM[24] = (u8)S.frame;             SRAM[25] = (u8)(S.frame >> 8);
    SRAM[26] = (u8)(S.frame >> 16);     SRAM[27] = (u8)(S.frame >> 24);
    /* stale RAM translations executed (regression test for 2861bc9), SRAM bytes 28-31 */
    SRAM[28] = (u8)S.corrupt;           SRAM[29] = (u8)(S.corrupt >> 8);
    SRAM[30] = (u8)(S.corrupt >> 16);   SRAM[31] = (u8)(S.corrupt >> 24);
}

static void band(u16 col, int y0, int y1)
{
    int x, y;
    for (y = y0; y < y1; y++)
        for (x = 0; x < 240; x++) VRAM[y * 240 + x] = col;
}

static RAMFUNC u16 fold_checksum(volatile u16 *w)
{
    u32 k, sum = 0;
    for (k = 2; k < TRANSFERS; k++)
        sum += w[k];
    return (u16)(CKSUM_CONST - (sum & 0xFFFF));
}

/* 0xFFFF is what an empty console slot reads and 0xFEFE is the parent's packet head: keep them out of the data
 * words so that a word on the wire is never mistaken for either */
static RAMFUNC u16 safe_word(u16 v)
{
    if (v == 0xFFFF || v == 0xFEFE)
        v = (u16)(v ^ 1);
    return v;
}

/* compose a packet from the buttons, the frame counter and the running hash */
static RAMFUNC void compose_packet(u32 buf)
{
    volatile u16 *w = S.tx[buf];
    const u16 keys = (u16)(~KEYINPUT & 0x3FF);
    const u32 f = S.frame;
    const u32 h = S.hash;
    u32 k;
    w[0] = S.parent ? HEAD_PARENT : HEAD_CHILD;
    for (k = 2; k < TRANSFERS; k++) {
        u32 x = h ^ (h >> 15) ^ (f * 0x9E3779B1u) ^ ((u32)keys << 9) ^ (k * 0x45D9u);
        w[k] = safe_word((u16)(x ^ (x >> 16)));
    }
    if (S.det && S.det_mark)
        w[12] = DET_MARK;
    w[1] = fold_checksum(w);
    for (k = 0; w[1] == 0xFFFF || w[1] == 0xFEFE; k++) {
        w[2] = safe_word((u16)(w[2] + 1));
        w[1] = fold_checksum(w);
    }
}

/* the game state hash for the exactness test: everything this ROM keeps in EWRAM */
static EWRAMFUNC u32 state_hash(void)
{
    const volatile u8 *p = (const volatile u8 *)0x02000000;
    u32 i, h = 0x811C9DC5u;
    for (i = 0; i < sizeof(bench_state); i++)
        h = (h ^ p[i]) * 0x01000193u;
    return h;
}

static RAMFUNC void complete_packet(void)
{
    const u32 id = my_id();
    u32 p, bad = 0, missing = 0;

    if (S.det && !S.det_live) {
        u32 ok = 1;
        for (p = 0; p < S.nplayers; p++) {
            volatile u16 *rx = S.rx[p];
            const u16 head = (p == 0) ? HEAD_PARENT : HEAD_CHILD;
            u32 k;
            if (p == id)
                continue;
            if (rx[0] != head)
                ok = 0;
            for (k = 1; k < TRANSFERS; k++)
                if (rx[k] == 0xFFFF)
                    ok = 0;
        }
        if (ok) {
            if (S.parent)
                S.det_start = 1;
            else if (S.rx[0][12] == DET_MARK)
                S.det_saw_go = 1;
        }
        return;
    }

    /* A peer slot that reads 0xFFFF is a console that is not on the cable (yet): nothing was expected from it. */
    for (p = 0; p < S.nplayers; p++) {
        volatile u16 *rx = S.rx[p];
        const u16 head = (p == 0) ? HEAD_PARENT : HEAD_CHILD;
        u32 k, sum = 0;
        if (p == id)
            continue;
        if (rx[0] == 0xFFFF)
            return;
        if (rx[0] != head) {
            missing = 1;
            continue;
        }
        for (k = 1; k < TRANSFERS; k++) {
            if (rx[k] == 0xFFFF)
                missing = 1;    /* a console that left in the middle of the burst */
            sum += rx[k];
        }
        if (!missing && (sum & 0xFFFF) != CKSUM_CONST)
            bad++;
    }
    if (missing) {
        S.missing++;
        interwork_call((u32)save_counts | 1u, 0);
        return;
    }
    /* the running hash covers every word of every complete packet */
    for (p = 0; p < S.nplayers; p++) {
        volatile u16 *rx = S.rx[p];
        u32 k;
        if (p == id)
            continue;
        for (k = 1; k < TRANSFERS; k++)
            S.hash = (S.hash * 33u) ^ rx[k];
    }
    S.complete++;
    if (S.complete > WARMUP_PACKETS)
        S.badck += bad;
    if (S.complete == TARGET_PACKETS && !S.hashed) {
        S.hash_done = interwork_call((u32)state_hash | 1u, 0);
        S.hashed = 1;
        SRAM[1] = 'K';
    }
    interwork_call((u32)save_counts | 1u, 0);
}

/* VBlank: compose the next packet; it becomes the send buffer now if no burst is under way, or when the burst ends */
static void vblank_irq(void)
{
    u32 nxt = S.pend ? (S.pend - 1) : (S.act ^ 1);

    /* Exactness runs (SRAM[5] = 'D'): VBlank timing depends on host scheduling, so do not touch the
     * game state here; packets are composed at burst ends instead (burst_finished). */
    if (S.det) {
        if (S.parent && !S.in_burst) {
            S.started = 0;
            TM0CNT_H = 0;
            if (SIOCNT & 0x0008) {      /* everybody is ready: start this frame's burst */
                TM0CNT_L = (u16)(0x10000u - TIMER_PERIOD);
                TM0CNT_H = 0x00C0;
            }
        }
        return;
    }

    S.frame++;
    /* The 2861bc9 regression paths (first ten frames only, so a long benchmark is not perturbed):
     *  - fn1: ram_dual_a called in Thumb frames 1-4, then in ARM at frame 5 (first ARM translation during
     *    the child's prediction); afterwards a no-op.
     *  - fn2: ram_dual_c called in ARM frames 1-8, then in Thumb at frame 9 (first Thumb translation during
     *    the prediction); afterwards a no-op.
     *  - ow:  ram_b_arm at frame 5 and ram_b_thumb at frame 9: the main loop translates it after the
     *    restore, over the cache offset the predicted block occupied (it delays longer than the prediction's
     *    settle window so the predicted run stops before the call). */
    if (S.frame <= 10) {
        if (S.frame < 5)
            S.fn1 = (u32)&ram_dual_a | 1u;
        else if (S.frame == 5)
            S.fn1 = (u32)&ram_dual_a & ~1u;
        else
            S.fn1 = (u32)&ram_noop | 1u;
        if (S.frame < 9)
            S.fn2 = (u32)&ram_dual_c & ~1u;
        else if (S.frame == 9)
            S.fn2 = (u32)&ram_dual_c | 1u;
        else
            S.fn2 = (u32)&ram_noop | 1u;
        if (S.frame == 5)
            S.ow = (u32)&ram_b_arm;
        else if (S.frame == 9)
            S.ow = (u32)&ram_b_thumb | 1u;
        else
            S.ow = (u32)&ram_noop | 1u;
    }
    compose_packet(nxt);
    if (!S.in_burst) {
        S.act = nxt;
        S.pend = 0;
        SIOMLT_SEND = S.tx[S.act][0];
    } else {
        S.pend = nxt + 1;
    }
    if (S.parent && !S.in_burst) {
        S.started = 0;
        TM0CNT_H = 0;
        if (SIOCNT & 0x0008) {          /* everybody is ready: start this frame's burst */
            TM0CNT_L = (u16)(0x10000u - TIMER_PERIOD);
            TM0CNT_H = 0x00C0;          /* IRQ on overflow, /1 prescale, start (auto reload) */
        }
    }
}

/* Timer 0 overflow: the parent starts one multiplayer transfer */
static void timer_irq(void)
{
    if (!S.parent)
        return;
    if (S.started < TRANSFERS) {
        if (!(SIOCNT & 0x0080)) {
            S.expect = S.started;       /* index of the transfer this one starts */
            S.started++;
            S.in_burst = 1;
            SIOCNT = (u16)(SIOCNT | 0x0080);
        }
        if (S.started >= TRANSFERS)
            TM0CNT_H = 0;               /* the long gap starts after the 13th */
    } else
        TM0CNT_H = 0;
}

/* the end of the last word of the burst: every console switches to the buffer VBlank composed meanwhile */
static RAMFUNC void det_reset(void)
{
    u32 i, j;
    S.frame = 0;
    S.hash = 0;
    S.complete = 0;
    S.badck = 0;
    S.missing = 0;
    S.timedout = 0;
    S.act = 0;
    S.pend = 0;
    S.expect = 0;
    S.started = S.parent ? 0 : TRANSFERS;
    S.hash_done = 0;
    S.hashed = 0;
    S.drew = 0;
    S.det_start = 0;
    S.det_mark = 0;
    S.det_reset_pending = 0;
    S.det_saw_go = 0;
    S.corrupt = 0;
    S.fn1 = (u32)&ram_noop | 1u;
    S.fn2 = (u32)&ram_noop | 1u;
    S.ow = (u32)&ram_noop | 1u;
    S.owpend = 0;
    for (i = 0; i < 2; i++)
        for (j = 0; j < TRANSFERS; j++)
            S.tx[i][j] = 0;
    for (i = 0; i < 4; i++)
        for (j = 0; j < TRANSFERS; j++)
            S.rx[i][j] = 0;
}

static RAMFUNC void burst_finished(void)
{
    if (S.pend) {
        S.act = S.pend - 1;
        S.pend = 0;
    }
    SIOMLT_SEND = S.tx[S.act][0];
    S.in_burst = 0;
    complete_packet();
    if (S.det) {
        /* One packet composed per burst, from the state after the one before: no VBlank timing in it. */
        if (!S.det_live) {
            if (S.parent) {
                if (S.det_reset_pending) {
                    det_reset();
                    S.det_live = 1;
                } else if (S.det_start) {
                    S.det_mark = 1;
                    S.det_reset_pending = 1;
                }
            } else if (S.det_saw_go) {
                det_reset();
                S.det_live = 1;
            }
            S.frame = 0;
            S.hash = 0;
            S.act = 0;
            S.pend = 0;
            compose_packet(0);
            SIOMLT_SEND = S.tx[0][0];
            return;
        }
        S.act = 0;
        S.pend = 0;
        S.frame++;
        compose_packet(0);
        SIOMLT_SEND = S.tx[0][0];
    }
}

/* Serial interrupt: read the four SIOMULTIx and load the next word of the send buffer */
static RAMFUNC void serial_irq(void)
{
    const u32 id = my_id();
    const u16 w[4] = { SIOMULTI0, SIOMULTI1, SIOMULTI2, SIOMULTI3 };
    u32 k, p;

    if (S.parent) {
        k = S.expect;
        for (p = 0; p < S.nplayers; p++)
            if (p != id)
                S.rx[p][k] = w[p];
        S.expect = k + 1;
        if (k + 1 < TRANSFERS) {
            SIOMLT_SEND = S.tx[S.act][k + 1];
        } else {
            burst_finished();
            S.expect = 0;
        }
        return;
    }

    /* child: the parent's head word marks the first transfer of a burst */
    if (S.expect == 0) {
        if (w[0] != HEAD_PARENT)
            return;
        k = 0;
    } else if (w[0] == HEAD_PARENT) {
        S.missing++;
        k = 0;
    } else {
        k = S.expect;
    }
    for (p = 0; p < S.nplayers; p++)
        if (p != id)
            S.rx[p][k] = w[p];
    S.expect = k + 1;
    if (k == 0) {
        S.in_burst = 1;
        if (!S.det && S.frame <= 10)
            S.owpend = 1;   /* the main loop has to translate ow after the look-ahead restore */
    }
    if (k == 1 && !S.det && S.frame <= 10) {
        /* First reached during the burst prediction at the selected frames (see vblank_irq). A stale
         * translation of the alternate mode jumps into the block ow translated after the restore; that
         * block returns its own magic instead of the polyglot's, which is what we count. */
        u32 r1 = interwork_call(S.fn1, 0);
        u32 r2 = interwork_call(S.fn2, 0);
        if (S.frame == 5 && r1 != 0x42u)
            S.corrupt++;
        if (S.frame == 9 && r2 != 0x43u)
            S.corrupt++;
    }
    if (k + 1 < TRANSFERS) {
        SIOMLT_SEND = S.tx[S.act][k + 1];
    } else {
        burst_finished();
        S.expect = 0;
    }
}

RAMFUNC void fs_irq_c(void)
{
    u16 flags = (u16)(REG_IF & REG_IE);
    REG_IF = flags;
    if (flags & IRQ_VBLANK)
        vblank_irq();
    if (flags & IRQ_TIMER0)
        timer_irq();
    if (flags & IRQ_SERIAL)
        serial_irq();
}

/* RAM helpers for the 2861bc9 regression:
 * - ram_dual_a: in ARM, 0xE1A04770 is `ror r4, r0, r7` (harmless) followed by mov r0,#0x42; in Thumb the
 *   first halfword 0x4770 is bx lr, returning r0 unchanged.
 * - ram_dual_c: bytes 43 20 a0 e1: in Thumb `mov r0,#0x43` then a branch to the bx lr trampoline at
 *   +0x346 (imm11 = 0x1A0); as one ARM word 0xE1A02043 is `asr r2, r3, #32` (harmless) followed by the
 *   ARM return path. Calling the same address in one mode first and the other mode later gives one RAM
 *   tag with two cached translations, the second one made during the look-ahead prediction.
 * - ram_b_arm / ram_b_thumb: blocks the main loop translates after the restore, at the cache offset the
 *   predicted block occupied; each returns its own magic so a stale call is detected.
 * - interwork_call(fn, arg): calls fn with r0=arg in the state its address's bit 0 selects and returns r0.
 * - ram_noop: a pre-translated Thumb target. */
__asm__(
    ".pushsection .iwram,\"ax\",%progbits\n"
    ".align 2\n"
    ".arm\n"
    ".global ram_dual_a\n"
    ".type ram_dual_a, %function\n"
    "ram_dual_a:\n"
    "  .word 0xE1A04770\n"
    "  mov r0, #0x42\n"
    "  bx lr\n"
    ".size ram_dual_a, .-ram_dual_a\n"
    ".align 2\n"
    ".global ram_dual_c\n"
    ".type ram_dual_c, %function\n"
    "ram_dual_c:\n"
    "  .word 0xE1A02043\n"
    "  mov r0, #0x44\n"
    "  bx lr\n"
    "  .space 0x346 - 12\n"
    ".thumb\n"
    "  bx lr\n"
    ".arm\n"
    ".size ram_dual_c, .-ram_dual_c\n"
    ".align 2\n"
    ".global ram_b_arm\n"
    ".type ram_b_arm, %function\n"
    "ram_b_arm:\n"
    "  mov r0, #0xB1\n"
    "  bx lr\n"
    ".size ram_b_arm, .-ram_b_arm\n"
    ".thumb\n"
    ".align 1\n"
    ".thumb_func\n"
    ".global ram_b_thumb\n"
    ".type ram_b_thumb, %function\n"
    "ram_b_thumb:\n"
    "  mov r0, #0xB2\n"
    "  bx lr\n"
    ".size ram_b_thumb, .-ram_b_thumb\n"
    ".align 1\n"
    ".thumb_func\n"
    ".global ram_noop\n"
    ".type ram_noop, %function\n"
    "ram_noop:\n"
    "  bx lr\n"
    ".size ram_noop, .-ram_noop\n"
    ".align 2\n"
    ".thumb_func\n"
    ".global interwork_call\n"
    ".type interwork_call, %function\n"
    "interwork_call:\n"
    "  push {r4, lr}\n"
    "  mov r4, r0\n"
    "  mov r0, r1\n"
    "  ldr r3, .Liw_ret_addr\n"
    "  mov lr, r3\n"
    "  bx r4\n"
    ".Liw_ret:\n"
    "  pop {r4}\n"
    "  pop {r3}\n"
    "  bx r3\n"
    ".align 2\n"
    ".Liw_ret_addr:\n"
    "  .word .Liw_ret + 1\n"
    ".size interwork_call, .-interwork_call\n"
    ".popsection\n"
);

/* ARM IRQ entry (the BIOS vector loads pc from 0x03FFFFFC, so it must be ARM code; it is copied to IWRAM
 * with the rest): save the caller's registers, call the Thumb C dispatcher, restore them and return to the
 * BIOS vector. */
__asm__(
    ".pushsection .iwram,\"ax\",%progbits\n"
    ".arm\n"
    ".align 2\n"
    ".global fs_irq_entry\n"
    ".type fs_irq_entry, %function\n"
    "fs_irq_entry:\n"
    "  stmdb sp!, {r0-r3, r12, lr}\n"
    "  ldr r0, =fs_irq_c\n"
    "  mov lr, pc\n"
    "  bx r0\n"
    "  ldmia sp!, {r0-r3, r12, lr}\n"
    "  bx lr\n"
    ".ltorg\n"
    ".size fs_irq_entry, .-fs_irq_entry\n"
    ".thumb\n"
    ".popsection\n"
);

RAMFUNC void fs_ram_main(void)
{
    u32 i, j;
    S.parent = (SRAM[0] == 'H') ? 1 : 0;
    S.nplayers = (u32)(SRAM[3] - '0');
    if (S.nplayers < 2 || S.nplayers > 4)
        S.nplayers = 2;
    S.act = 0;
    S.pend = 0;
    S.in_burst = 0;
    S.expect = 0;
    S.started = TRANSFERS;
    S.frame = 0;
    S.hash = 0;
    S.complete = 0;
    S.badck = 0;
    S.missing = 0;
    S.timedout = 0;
    S.hash_done = 0;
    S.hashed = 0;
    S.drew = 0;
    S.det = (SRAM[5] == 'D') ? 1 : 0;
    S.det_live = 0;
    S.det_start = 0;
    S.det_mark = 0;
    S.det_reset_pending = 0;
    S.det_saw_go = 0;
    S.corrupt = 0;
    S.fn1 = (u32)&ram_noop | 1u;
    S.fn2 = (u32)&ram_noop | 1u;
    S.ow = (u32)&ram_noop | 1u;
    S.owpend = 0;
    for (i = 0; i < 2; i++)
        for (j = 0; j < TRANSFERS; j++)
            S.tx[i][j] = 0;
    for (i = 0; i < 4; i++)
        for (j = 0; j < TRANSFERS; j++)
            S.rx[i][j] = 0;
    DISPCNT = 0x0403;   /* mode 3, BG2 */
    DISPSTAT = 0x0008;  /* VBlank interrupt enabled */
    SRAM[1] = 'X';
    interwork_call((u32)save_counts | 1u, 0);

    /* Pre-translate the interwork wrapper and the no-op before the first interrupt. */
    interwork_call(S.ow, 1);
    /* the IRQ handler the built-in BIOS calls through [0x03007FFC] */
    *(volatile u32 *)0x03007FFC = (u32)fs_irq_entry;
    REG_IME = 0;
    REG_IE = IRQ_VBLANK | IRQ_TIMER0 | IRQ_SERIAL;
    compose_packet(0);
    SIOMLT_SEND = S.tx[0][0];
    RCNT = 0;
    SIOCNT = 0x6003;    /* multiplayer, serial IRQ enabled, 115200 bps */
    REG_IF = 0xFFFF;
    REG_IME = 1;

    interwork_call((u32)&fs_main_loop | 1u, 0);
}

/* ROM idle loop (runs from ROM like the bench's original loop; the serial interrupt and its helpers are
 * the part moved to IWRAM/EWRAM). The regression's ow call runs only during the first ten frames, in a
 * separate loop so a long benchmark runs the original check-free loop afterwards. */
static void fs_main_loop(void)
{
    band(BLUE, 0, 150);
    band(GREY, 150, 160);
    while (!S.det && S.frame <= 10) {
        if (S.owpend) {
            /* Longer than the prediction's settle window: the predicted run stops before
             * this call, while the normal gap until the next transfer is long enough to make it. The
             * path is exercised every frame with ram_noop so its blocks are already translated. */
            u32 n;
            for (n = 0; n < 700; n++)
                __asm__ volatile("" ::: "memory");
            interwork_call(S.ow, 1);
            S.owpend = 0;
        }
    }
    for (;;) {
        if (S.hashed && !S.drew) {
            S.drew = 1;
            band((S.badck || S.missing) ? RED : GREEN, 0, 150);
        }
    }
}

/* ROM entry: copy the RAM code blobs from their ROM load addresses, then run from IWRAM. */
int main(void)
{
    u32 i, n;
    n = (u32)(__iwram_end - __iwram_start);
    for (i = 0; i < n; i++)
        __iwram_start[i] = __iwram_load[i];
    n = (u32)(__ewram_end - __ewram_start);
    for (i = 0; i < n; i++)
        __ewram_start[i] = __ewram_load[i];
    __asm__ volatile(
        "ldr r0, =fs_ram_main\n"
        "mov r1, #1\n"
        "orr r0, r1\n"
        "bx r0\n"
        ::: "r0");
    return 0;
}

RAMFUNC void *memset(void *d, int c, unsigned long n)
{
    u8 *p = d;
    while (n--) *p++ = (u8)c;
    return d;
}
RAMFUNC void *memcpy(void *d, const void *s, unsigned long n)
{
    u8 *p = d;
    const u8 *q = s;
    while (n--) *p++ = *q++;
    return d;
}
