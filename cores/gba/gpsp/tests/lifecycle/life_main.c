/* Link lifecycle bench ROM (patch 0005): uses the serial link continuously in one of gpSP's serial modes and
 * counts what the game sees when a netpacket peer is plugged/unplugged (as host or guest) while the game runs.
 *
 * SRAM, preset by the harness (lifecycle/run.py):
 *   byte 0: 'H' RFU host, 'C' RFU guest (RFU only; the other modes follow SIOCNT's own parent/child bits)
 *   byte 4: mode: 'C' real-time cable (multiplayer), 'R' wireless adapter, 'P' Pokemon, '1' AW1, '2' AW2, 'I' idle
 *   byte 6: 'I' the harness asks the ROM to stop using the link (to check the 10 s decay of link_in_use)
 * Written back:
 *   byte 1: 'K' running
 *   bytes 8..11: transfers started (parent) / exchanges (child)
 *   bytes 12..15: serial interrupts received
 *   bytes 16..19: serial interrupts expected (parent transfer or RFU command awaited)
 *   bytes 20..23: serial interrupts lost (timeout waiting for an IRQ)
 *   bytes 24..27: stuck start-bit events (SIOCNT bit 7 still set after > 2 frames)
 *   bytes 28..31: role changes seen in SIOCNT (parent <-> child)
 *   bytes 32..35: connections made (RFU) / transfers with a peer word (cable)
 *   bytes 36..39: VBlank frame counter
 *
 * No libc, no data or bss sections (state lives at a fixed EWRAM address). GPL-3.0-or-later like the rest of this
 * repository. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define REG16(a) (*(volatile u16 *)(a))
#define REG32(a) (*(volatile u32 *)(a))
#define DISPCNT REG16(0x04000000)
#define DISPSTAT REG16(0x04000004)
#define SIOMULTI0 REG16(0x04000120)
#define SIOMULTI1 REG16(0x04000122)
#define SIOMULTI2 REG16(0x04000124)
#define SIOMULTI3 REG16(0x04000126)
#define SIODATA32 REG32(0x04000120)
#define SIODATA8 REG16(0x0400012C)
#define SIOCNT REG16(0x04000128)
#define SIOMLT_SEND REG16(0x0400012A)
#define RCNT REG16(0x04000134)
#define REG_IE REG16(0x04000200)
#define REG_IF REG16(0x04000202)
#define REG_IME REG16(0x04000208)
#define SRAM ((volatile u8 *)0x0E000000)

#define IRQ_VBLANK 0x0001
#define IRQ_SERIAL 0x0080

#define HANDSHAKE_SLAVE  0xB9A0
#define HANDSHAKE_MASTER 0x8FFF
#define RFU_MAGIC 0x314C5850u

typedef struct {
    u32 frame;
    u32 transfers;
    u32 irqs_recvd;
    u32 irqs_wait;
    u32 irqs_lost;
    u32 stuck;
    u32 role_changes;
    u32 connects;
    u32 child_irqs;
    u32 words;

    u32 busy_seen;
    u32 busy_frame;
    u32 role_valid;
    u32 last_id;
    u32 last_child;

    u32 irq_flag;
    u32 xfer_flag;

    u32 parent_phase;
    u32 parent_seq;
    u32 parent_handshake_at;
    u32 guest_connected;
    u32 guest_seq;

    /* RFU game state */
    u32 rfu_state;      /* 0 search, 1 connecting, 2 connected */
    u32 rfu_searching;
    u32 rfu_connected;
    u32 rfu_hosting;
    u32 rfu_done;
} life_state;

#define S (*(volatile life_state *)0x02000000)

extern void life_irq_entry(void);
void life_irq_c(void);

static void put32(u32 off, u32 v)
{
    SRAM[off + 0] = (u8)v;
    SRAM[off + 1] = (u8)(v >> 8);
    SRAM[off + 2] = (u8)(v >> 16);
    SRAM[off + 3] = (u8)(v >> 24);
}

static void save_stats(void)
{
    SRAM[1] = 'K';
    put32(8, S.transfers);
    put32(12, S.irqs_recvd);
    put32(16, S.irqs_wait);
    put32(20, S.irqs_lost);
    put32(24, S.stuck);
    put32(28, S.role_changes);
    put32(32, S.connects);
    put32(36, S.frame);
    put32(40, S.child_irqs);
    put32(44, S.words);
    SRAM[48] = SRAM[0];
    SRAM[49] = SRAM[4];
    SRAM[50] = (u8)S.rfu_state;
    SRAM[51] = (u8)S.rfu_searching;
    SRAM[52] = (u8)S.rfu_connected;
    SRAM[53] = (u8)S.rfu_hosting;
}

static void serial_irq(void)
{
    S.irqs_recvd++;
    S.irq_flag = 1;
    S.xfer_flag = 1;
}

void life_irq_c(void)
{
    u16 flags = (u16)(REG_IF & REG_IE);
    REG_IF = flags;
    if (flags & IRQ_VBLANK) {
        S.frame++;
        save_stats();
    }
    if (flags & IRQ_SERIAL)
        serial_irq();
}

__asm__(
    ".pushsection .text.life_irq,\"ax\",%progbits\n"
    ".arm\n"
    ".align 2\n"
    ".global life_irq_entry\n"
    ".type life_irq_entry, %function\n"
    "life_irq_entry:\n"
    "  stmdb sp!, {r0-r3, r12, lr}\n"
    "  ldr r0, =life_irq_c\n"
    "  mov lr, pc\n"
    "  bx r0\n"
    "  ldmia sp!, {r0-r3, r12, lr}\n"
    "  bx lr\n"
    ".ltorg\n"
    ".size life_irq_entry, .-life_irq_entry\n"
    ".thumb\n"
    ".popsection\n"
);

/* RFU: one 32-bit transfer to the adapter, completing with a serial interrupt. */
static u32 rfu_xfer(u32 v)
{
    u32 f0 = S.frame;
    S.xfer_flag = 0;
    SIODATA32 = v;
    SIOCNT = 0x5003;   /* normal, 32-bit, internal clock, IRQ enabled */
    S.irqs_wait++;
    SIOCNT = 0x5083;   /* start */
    while (!S.xfer_flag) {
        if ((u32)(S.frame - f0) > 2) {
            S.irqs_lost++;
            if (SIOCNT & 0x0080)
                S.stuck++;
            SIOCNT = 0x5003;
            break;
        }
    }
    S.xfer_flag = 0;
    return SIODATA32;
}

static int rfu_cmd(u32 c, const u32 *args, int n, u32 *out, int max)
{
    int i, len;
    u32 r;
    rfu_xfer(0x99660000u | ((u32)n << 8) | c);
    for (i = 0; i < n; i++)
        rfu_xfer(args[i]);
    r = rfu_xfer(0x80000000u);
    if ((r >> 16) != 0x9966)
        return -1;
    if ((r & 0xFF) == 0xEE) {
        rfu_xfer(0x80000000u);
        return -2;
    }
    len = (int)((r >> 8) & 0xFF);
    for (i = 0; i < len; i++) {
        const u32 w = rfu_xfer(0x80000000u);
        if (i < max)
            out[i] = w;
    }
    return len;
}

static void rfu_init_adapter(void)
{
    u32 out[8];
    RCNT = 0x8000;
    RCNT = 0x80A0;
    RCNT = 0x0000;
    SIOCNT = 0x5003;
    rfu_xfer(0x0000494E);
    rfu_xfer(0xB0BB8001);
    if (!S.rfu_done) {
        rfu_cmd(0x10, 0, 0, out, 8);
        S.rfu_done = 1;
    }
}

static void rfu_host_step(void)
{
    u32 out[16], arg[6];
    int i, n;
    if (!S.rfu_hosting) {
        arg[0] = RFU_MAGIC;
        for (i = 1; i < 6; i++)
            arg[i] = 0x01010101u * (u32)i;
        if (rfu_cmd(0x16, arg, 6, out, 16) < 0)
            return;
        if (rfu_cmd(0x19, 0, 0, out, 16) < 0)
            return;
        S.rfu_hosting = 1;
        return;
    }
    n = rfu_cmd(0x1A, 0, 0, out, 16);   /* who is connected */
    if (n < 0) {
        S.rfu_hosting = 0;              /* adapter dropped out of host mode: start again */
        return;
    }
    if (n > 0 && !S.rfu_connected) {
        S.rfu_connected = 1;
        S.connects++;
    } else if (n == 0) {
        S.rfu_connected = 0;
        rfu_cmd(0x19, 0, 0, out, 16);   /* nobody connected: announce again so a new peer finds us */
    }
}

static void rfu_guest_step(void)
{
    u32 out[32], arg[4];
    int i, n;
    if (S.rfu_state == 0) {          /* search: read broadcasts */
        if (!S.rfu_searching) {
            if (rfu_cmd(0x1C, 0, 0, out, 32) < 0)
                return;
            S.rfu_searching = 1;
            return;
        }
        n = rfu_cmd(0x1D, 0, 0, out, 32);
        if (n <= 0)
            return;
        for (i = 0; i + 7 <= n && i + 7 <= 32; i += 7) {
            if (out[i + 1] == RFU_MAGIC) {
                const u32 dev = out[i] & 0xFFFFu;
                rfu_cmd(0x1E, 0, 0, out, 32);   /* broadcast read: stop */
                S.rfu_searching = 0;
                arg[0] = dev;
                if (rfu_cmd(0x1F, arg, 1, out, 32) < 0)
                    return;
                S.rfu_state = 1;
                return;
            }
        }
    } else if (S.rfu_state == 1) {   /* connecting */
        n = rfu_cmd(0x20, 0, 0, out, 32);
        if (n >= 1 && out[0] == 0x01000000u)   /* in progress */
            return;
        if (n < 1 || out[0] == 0x02000000u || out[0] == 0) {
            S.rfu_state = 0;
            S.rfu_searching = 0;
            return;
        }
        S.rfu_state = 2;
        S.rfu_connected = 1;
        S.connects++;
    } else {                          /* connected: keep using the link and watch for the host */
        n = rfu_cmd(0x26, 0, 0, out, 32);   /* receive data (also marks the link as used) */
        n = rfu_cmd(0x20, 0, 0, out, 32);   /* still connected? */
        if (n < 1 || out[0] == 0x02000000u || out[0] == 0 || out[0] == 0x01000000u) {
            S.rfu_state = 0;
            S.rfu_searching = 0;
            S.rfu_connected = 0;
        }
    }
}

static u16 peer_sig(void)
{
    if (SIOMULTI1 != 0xFFFF)
        return SIOMULTI1;
    if (SIOMULTI2 != 0xFFFF)
        return SIOMULTI2;
    if (SIOMULTI3 != 0xFFFF)
        return SIOMULTI3;
    return 0xFFFF;
}

static u16 parent_next_word(u32 mode)
{
    if (mode == 'P') {
        if (S.parent_phase == 0 || S.parent_phase == 1) {
            if ((u32)(S.transfers - S.parent_handshake_at) >= 120)
                S.parent_phase = 0;   /* re-handshake after a session reset (same role) */
            if (S.parent_phase == 0) {
                S.parent_phase = 1;
                return HANDSHAKE_SLAVE;
            }
            return HANDSHAKE_SLAVE;
        }
        if (S.parent_phase == 2) {
            S.parent_phase = 3;
            return HANDSHAKE_MASTER;
        }
        S.words++;
        return (u16)(0x2000u + (S.parent_seq++ & 0x0FFFu));
    }
    S.words++;
    return (u16)(0x2000u + (S.parent_seq++ & 0x0FFFu));
}

static void parent_observe_peer(u32 mode)
{
    const u16 sig = peer_sig();
    if (mode == 'P') {
        if (S.parent_phase == 1) {
            if (sig == HANDSHAKE_SLAVE) {
                S.parent_phase = 2;
                S.parent_handshake_at = S.transfers;
            }
        } else if (S.parent_phase == 3) {
            if (sig == 0xFFFF || (u32)(S.transfers - S.parent_handshake_at) >= 120) {
                S.parent_phase = 0;
                S.parent_handshake_at = S.transfers;
            } else
                S.connects++;
        }
        if (S.parent_phase != 2 && S.parent_phase != 3 && sig == HANDSHAKE_SLAVE)
            S.parent_phase = 2;
    } else if (sig != 0xFFFF)
        S.connects++;
}

static void parent_transfer(u32 mode)
{
    u16 c = SIOCNT;
    u32 f0;
    if (c & 0x0080)
        return;
    SIOMLT_SEND = parent_next_word(mode);
    S.irq_flag = 0;
    S.irqs_wait++;
    SIOCNT = (u16)(c | 0x0080);
    f0 = S.frame;
    while (!S.irq_flag) {
        if ((u32)(S.frame - f0) > 3) {
            S.irqs_lost++;
            if (SIOCNT & 0x0080) {
                S.stuck++;
                SIOCNT = (u16)(SIOCNT & ~0x0080);
            }
            break;
        }
    }
    S.irq_flag = 0;
    S.transfers++;
    parent_observe_peer(mode);
}

static void child_irq_work(u32 mode)
{
    if (!S.irq_flag)
        return;
    S.irq_flag = 0;
    S.child_irqs++;
    S.transfers++;
    if (mode == 'P') {
        if (!S.guest_connected) {
            if (SIOMULTI0 == HANDSHAKE_MASTER) {
                S.guest_connected = 1;
                S.words++;
                SIOMLT_SEND = (u16)(0x3000u + (S.guest_seq++ & 0x0FFFu));
            } else
                SIOMLT_SEND = HANDSHAKE_SLAVE;
        } else {
            if ((u32)(S.child_irqs & 0x7F) == 0) {
                S.guest_connected = 0;
                SIOMLT_SEND = HANDSHAKE_SLAVE;
            } else {
                S.words++;
                SIOMLT_SEND = (u16)(0x3000u + (S.guest_seq++ & 0x0FFFu));
            }
        }
    } else {
        S.words++;
        SIOMLT_SEND = (u16)(0x3000u + (S.guest_seq++ & 0x0FFFu));
    }
}

static void check_stuck_busy(void)
{
    if (SIOCNT & 0x0080) {
        if (!S.busy_seen) {
            S.busy_seen = 1;
            S.busy_frame = S.frame;
        } else if ((u32)(S.frame - S.busy_frame) > 2) {
            S.stuck++;
            S.busy_seen = 0;
        }
    } else
        S.busy_seen = 0;
}

static void observe_role(void)
{
    const u32 id = (SIOCNT >> 4) & 3;
    const u32 child = (SIOCNT & 0x0004) ? 1 : 0;
    if (!S.role_valid) {
        S.role_valid = 1;
        S.last_id = id;
        S.last_child = child;
        return;
    }
    if (id != S.last_id || child != S.last_child) {
        S.role_changes++;
        S.last_id = id;
        S.last_child = child;
        S.parent_phase = 0;
        S.parent_handshake_at = S.transfers;
        S.guest_connected = 0;
        S.irq_flag = 0;
    }
}

static void serial_mode_loop(u32 mode)
{
    RCNT = 0;
    SIOCNT = 0x6003;    /* multiplayer, IRQ enabled, 115200 bps */
    SIOMLT_SEND = HANDSHAKE_SLAVE;
    for (;;) {
        u32 child;
        check_stuck_busy();
        if (SRAM[6] == 'I') {
            S.irq_flag = 0;
            continue;
        }
        observe_role();
        child = (SIOCNT & 0x0004) ? 1 : 0;
        if (child) {
            child_irq_work(mode);
        } else {
            const u32 f = S.frame;
            parent_transfer(mode);
            /* One transfer per frame, like a game paced by VBlank. */
            while (S.frame == f && SRAM[6] != 'I') {}
        }
    }
}

int main(void)
{
    const u32 mode = SRAM[4];
    DISPCNT = 0x0403;
    DISPSTAT = 0x0008;
    SRAM[1] = 'X';

    S.frame = 0;
    S.transfers = 0;
    S.irqs_recvd = 0;
    S.irqs_wait = 0;
    S.irqs_lost = 0;
    S.stuck = 0;
    S.role_changes = 0;
    S.connects = 0;
    S.child_irqs = 0;
    S.words = 0;
    S.busy_seen = S.busy_frame = 0;
    S.role_valid = 0;
    S.last_id = S.last_child = 0;
    S.irq_flag = S.xfer_flag = 0;
    S.parent_phase = S.parent_seq = S.parent_handshake_at = 0;
    S.guest_connected = S.guest_seq = 0;
    S.rfu_state = S.rfu_searching = S.rfu_connected = S.rfu_hosting = S.rfu_done = 0;

    *(volatile u32 *)0x03007FFC = (u32)life_irq_entry;
    REG_IME = 0;
    REG_IE = IRQ_VBLANK | IRQ_SERIAL;
    REG_IF = 0xFFFF;
    REG_IME = 1;

    if (mode == 'I') {
        RCNT = 0;
        SIOCNT = 0x6003;   /* port bits set, no transfers at all */
        for (;;) {
            if (SRAM[6] == 'I') {
                S.irq_flag = 0;
            }
        }
    } else if (mode == 'R') {
        const u32 host = SRAM[0] == 'H';
        rfu_init_adapter();
        for (;;) {
            if (SRAM[6] == 'I')
                continue;
            if (host)
                rfu_host_step();
            else
                rfu_guest_step();
        }
    } else {
        serial_mode_loop(mode);
    }
    return 0;
}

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
