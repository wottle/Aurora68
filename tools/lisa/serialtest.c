/* SPDX-License-Identifier: MPL-2.0
 *
 * serialtest.c — the test of Serial B's FujiNet in the board (emu68/src/lisa/lisa_board.h, lisaSerialTick;
 * lisacard.h, struct lisacard_serial), on the host.
 *
 * Backstory (15 December 2026). The owner asked for a FujiNet on the Lisa's Serial B that runs in software: the
 * host's own card runs the FujiBus responder and the HTTPS client, and the board moves Serial B's bytes and the
 * M: device's diskette images between the SCC, the card's block and the Sony drive. As in cardtest.c, a stand-in
 * for the host's native call plays the card: it echoes what the Lisa sends (taking no more a turn than it is told
 * to), sends a long answer when asked, and posts M: operations one at a time through media_seq and media_ack, as
 * Riptide's card does. The Lisa's side is the SCC's channel B, written and read as a Lisa program would through
 * lisaSccWrite and lisaSccRead; a few 68000 instructions make the LisaTCP and native calls where a test needs them.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lisa_board.h"
#include "lisacard.h"
#include "musashi/m68k.h"

static int failures;
static int checks;

static void check(const char *what, long got, long want)
{
    checks++;
    if (got != want) {
        printf("FAILED: %s: %ld, wanted %ld\n", what, got, want);
        failures++;
    }
}

static uint32_t rdLong(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t rdWord(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static void wrLong(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void wrWord(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

#define SER(field) offsetof(struct lisacard_serial, field)

/* ---------------- the stand-in card ---------------- */

static uint32_t next_handle = 0x0301;
static int loads, frees, ends, turns, answered;
static int off_turns;                   /* turns that found the FujiNet off */
static unsigned take_limit = LISACARD_SB_DATA;  /* the most of to_card it takes a turn */
static int echo = 1;
static uint8_t from_lisa[16384];        /* all it took, in order */
static uint32_t from_lisa_len;
static uint8_t outbox[16384];           /* what it has for the Lisa */
static uint32_t outbox_len;
static unsigned room_most;              /* the largest to_lisa_room seen */
static uint32_t time_seen;
static int stale_taken;                 /* a turn began with to_card_taken not 0 */
/* the M: operation it posts: pending until posted, posted until acknowledged, then its result */
static int media_pending, media_posted, media_done;
static unsigned media_op_next, media_len_next;
static uint32_t media_total_next;
static uint8_t media_data_next[LISACARD_MEDIA_DATA];
static int media_result_got;
/* a hostile card: more given than there was room for, more taken than offered, a chunk longer than media[] */
static unsigned extra_lisa_len, extra_taken, media_len_override;

static void serialTurn(uint8_t *s)
{
    unsigned n, room, out;

    if (rdLong(s) != LISACARD_SERIAL_MAGIC || !(rdWord(s + SER(host_flags)) & LISACARD_SB_H_ON)) {
        off_turns++;
        return;
    }
    time_seen = rdLong(s + SER(host_time));
    if (rdWord(s + SER(to_card_taken)) != 0) {
        stale_taken++;
    }
    n = rdWord(s + SER(to_card_len));
    if (n > take_limit) {
        n = take_limit;
    }
    memcpy(from_lisa + from_lisa_len, s + SER(to_card), n);
    from_lisa_len += n;
    if (echo) {
        memcpy(outbox + outbox_len, s + SER(to_card), n);
        outbox_len += n;
    }
    wrWord(s + SER(to_card_taken), n + extra_taken);
    room = rdWord(s + SER(to_lisa_room));
    if (room > room_most) {
        room_most = room;
    }
    out = room < outbox_len ? room : outbox_len;
    out = out > LISACARD_SB_DATA ? LISACARD_SB_DATA : out;
    memcpy(s + SER(to_lisa), outbox, out);
    memmove(outbox, outbox + out, outbox_len - out);
    outbox_len -= out;
    wrWord(s + SER(to_lisa_len), out + extra_lisa_len);
    if (media_posted && rdWord(s + SER(media_ack)) == rdWord(s + SER(media_seq))) {
        media_result_got = (int16_t)rdWord(s + SER(media_result));
        media_posted = 0;
        media_done = 1;
    } else if (media_pending && !media_posted) {
        unsigned seq = (rdWord(s + SER(media_seq)) + 1) & 0xffffu;

        memcpy(s + SER(media), media_data_next, media_len_next);
        wrWord(s + SER(media_op), media_op_next);
        wrWord(s + SER(media_len), media_len_override ? media_len_override : media_len_next);
        wrLong(s + SER(media_total), media_total_next);
        wrWord(s + SER(media_seq), seq == 0 ? 1 : seq);
        media_pending = 0;
        media_posted = 1;
    }
}

static int standIn(struct LisaMachine *m, uint8_t *block)
{
    unsigned op = rdWord(block + 4);
    uint32_t offset;
    uint8_t *card, *ext;
    int status = 0;

    if (op == 1 && rdLong(block + 16) == LISACARD_ROM) {
        loads++;
        wrLong(block + 8, next_handle++);
    } else if (op == 3) {
        frees++;
    } else if (op == 2 || op == 4) {
        if (op == 4 && rdLong(block + 16) == LISACARD_END) {
            ends++;
        } else if (m->card_block == 0 || !lisaGuestSpan(m, m->card_block, LISACARD_FILES_BYTES, 1, &offset)) {
            status = -1001;
        } else {
            card = m->ram + offset;
            ext = card + LISACARD_BYTES;
            turns++;
            if (rdLong(ext) == LISACARD_LTCP_MAGIC && rdWord(ext + 4) != rdWord(ext + 6)) {
                answered++;
                wrWord(ext + 12 + 18, 0);
                wrWord(ext + 6, rdWord(ext + 4));
            }
            serialTurn(ext + offsetof(struct lisacard_ltcp, serial));
            wrWord(card + 24, outbox_len ? LISACARD_C_MORE : 0);
            wrLong(block + 44, LISACARD_ASK_EXCHANGE);
            status = 1;
        }
    }
    wrWord(block + 6, (uint32_t)status);
    return status;
}

static uint32_t unixTime(struct LisaMachine *m)
{
    (void)m;
    return 1797000000u;
}

/* ---------------- the Lisa's side ---------------- */

static uint8_t to_hook[64];
static int to_hook_len, to_hook_a;

static void hostHook(struct LisaScc *scc, int channel, uint8_t byte)
{
    (void)scc;
    if (channel == LISA_SCC_A) {
        to_hook_a++;
    }
    if (to_hook_len < (int)sizeof(to_hook)) {
        to_hook[to_hook_len++] = byte;
    }
}

static void sccRegister(struct LisaMachine *m, int channel, int reg, uint8_t v)
{
    lisaSccWrite(&m->scc, channel, 0, (uint8_t)reg);
    lisaSccWrite(&m->scc, channel, 0, v);
}

static void lisaSends(struct LisaMachine *m, const char *text)
{
    while (*text) {
        lisaSccWrite(&m->scc, LISA_SCC_B, 1, (uint8_t)*text++);
    }
}

static uint64_t clock_us = 1000000;

/* the host's loop for `us` microseconds in steps of `step`: ticks, the card's idle turns, and a Lisa that reads
   channel B when `reading` (into got[], with the time of each byte); the FIFO's most */
static uint8_t got[16384];
static uint64_t got_at[16384];
static uint32_t got_len;

static int hostLoop(struct LisaMachine *m, uint64_t us, uint64_t step, int reading)
{
    int fifo_most = 0;

    for (uint64_t end = clock_us + us; clock_us < end; clock_us += step) {
        lisaSerialTick(m, clock_us);
        lisaCardIdle(m, (uint32_t)(clock_us / 1000));
        if (m->scc.ch[LISA_SCC_B].rx_count > fifo_most) {
            fifo_most = m->scc.ch[LISA_SCC_B].rx_count;
        }
        while (reading && m->scc.ch[LISA_SCC_B].rx_count && got_len < sizeof(got)) {
            got_at[got_len] = clock_us;
            got[got_len++] = lisaSccRead(&m->scc, LISA_SCC_B, 1);
        }
    }
    return fifo_most;
}

/* channel B as Lisa OS programs it (OS/source-rs232, device control 5): x16, one stop bit, no parity, both clocks
   from the baud rate generator, which runs from RTxC's 3.6864 MHz oscillator; the time constant is 115200 / baud - 2 */
static int rate_lines, dtr_lines;
static void countLog(struct LisaMachine *m, const char *fmt, unsigned a, unsigned b)
{
    (void)m;
    (void)a;
    (void)b;
    if (strstr(fmt, "DTR")) {
        dtr_lines++;
    }
    if (strstr(fmt, "Serial B paced")) {
        rate_lines++;
    }
}

static void programB(struct LisaMachine *m, unsigned tc, unsigned wr4, unsigned wr11, unsigned wr14)
{
    sccRegister(m, LISA_SCC_B, 14, 0);
    sccRegister(m, LISA_SCC_B, 4, (uint8_t)wr4);
    sccRegister(m, LISA_SCC_B, 11, (uint8_t)wr11);
    sccRegister(m, LISA_SCC_B, 12, (uint8_t)tc);
    sccRegister(m, LISA_SCC_B, 13, (uint8_t)(tc >> 8));
    sccRegister(m, LISA_SCC_B, 14, (uint8_t)wr14);
}

/* 400 bytes from the card through the receiver at whatever rate is programmed: the time from the first to the last;
   *paced is 1 if all came, none sooner than its place in the run (k * us) allows, the FIFO never past 3 */
static uint64_t paceRun(struct LisaMachine *m, uint32_t us, uint64_t step, int *paced)
{
    int fifo;

    for (unsigned i = 0; i < 400; i++) {
        outbox[i] = (uint8_t)(i * 7 + 1);
    }
    outbox_len = 400;
    got_len = 0;
    m->service_more = 1;
    fifo = hostLoop(m, 400ull * us + 60000, step, 1);
    *paced = fifo <= 3 && got_len == 400;
    for (uint32_t i = 1; i < got_len; i++) {
        if (got_at[i] - got_at[0] < (uint64_t)i * us) {
            *paced = 0;
        }
    }
    return got_len == 400 ? got_at[399] - got_at[0] : 0;
}

/* 16 December 2026, lisa.serialb=fast: the host's loop for `cycles` of the Lisa's time in steps of `step` machine
   cycles, as the Pi's: a tick, the card's idle turn, then lisaRun, which puts the bytes in itself; the CPU idles with
   its interrupts masked. Between steps the Lisa reads channel B: reading 0 not at all, 1 all there is, 2 at
   irregular times (now and then a pause of up to 5 ms, otherwise 1 to 3 bytes). Each byte put in is timed (in_at[],
   machine cycles, at the end of its step); those put in while the receiver was off are counted in off_in. The
   FIFO's most is returned. clock_us goes on from where it was. */
static uint64_t in_at[16384];
static uint32_t in_len, off_in;
static uint32_t lcg = 12345;

static uint32_t random16(void)
{
    lcg = lcg * 1103515245u + 12345u;
    return (lcg >> 16) & 0x7fff;
}

static int fastLoop(struct LisaMachine *m, uint64_t cycles, uint32_t step, int reading)
{
    int fifo_most = 0;
    uint64_t end = m->cycles + cycles, pause_until = 0;

    while (m->cycles < end) {
        uint32_t out = m->serialb_out;
        int receiving = lisaSccReceiving(&m->scc, LISA_SCC_B);

        lisaSerialTick(m, clock_us);
        lisaCardIdle(m, (uint32_t)(clock_us / 1000));
        out = m->serialb_out < out ? m->serialb_out : out;     /* a tick in fast mode puts nothing in */
        lisaRun(m, step);
        clock_us += ((uint64_t)step * 1000000u + LISA_CPU_HZ / 2) / LISA_CPU_HZ;
        for (; out < m->serialb_out; out++) {
            if (!receiving || !lisaSccReceiving(&m->scc, LISA_SCC_B)) {
                off_in++;
            }
            if (in_len < sizeof(in_at) / sizeof(in_at[0])) {
                in_at[in_len++] = m->cycles;
            }
        }
        if (m->scc.ch[LISA_SCC_B].rx_count > fifo_most) {
            fifo_most = m->scc.ch[LISA_SCC_B].rx_count;
        }
        if (reading == 2 && m->cycles < pause_until) {
            continue;
        }
        if (reading == 2 && random16() % 50 == 0) {
            pause_until = m->cycles + random16() % (LISA_CPU_HZ / 200);
            continue;
        }
        for (unsigned n = reading == 2 ? random16() % 3 + 1 : 3; reading && n && m->scc.ch[LISA_SCC_B].rx_count &&
                got_len < sizeof(got); n--) {
            got_at[got_len] = m->cycles;
            got[got_len++] = lisaSccRead(&m->scc, LISA_SCC_B, 1);
        }
    }
    return fifo_most;
}

/* fast: n bytes of a pattern from the card; the counts and timings start afresh */
static void fastAnswer(struct LisaMachine *m, uint32_t n, uint32_t seed)
{
    for (uint32_t i = 0; i < n; i++) {
        outbox[i] = (uint8_t)(i * 13 + seed + (i >> 8));
    }
    outbox_len = n;
    got_len = 0;
    in_len = 0;
    off_in = 0;
    m->service_more = 1;
}

/* the bytes the Lisa read are the pattern's, all n of them, in order */
static int fastSame(uint32_t n, uint32_t seed)
{
    if (got_len != n) {
        return 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (got[i] != (uint8_t)(i * 13 + seed + (i >> 8))) {
            return 0;
        }
    }
    return 1;
}

/* the least time between two bytes put in, in machine cycles */
static uint64_t fastLeastGap(void)
{
    uint64_t least = UINT64_MAX;

    for (uint32_t i = 1; i < in_len; i++) {
        if (in_at[i] - in_at[i - 1] < least) {
            least = in_at[i] - in_at[i - 1];
        }
    }
    return least;
}

/* an M: operation through the card; its result, or -999 if it was never acknowledged */
static int mediaOp(struct LisaMachine *m, unsigned op, uint32_t total, const void *data, unsigned len)
{
    media_op_next = op;
    media_total_next = total;
    media_len_next = len;
    if (len) {
        memcpy(media_data_next, data, len);
    }
    media_pending = 1;
    media_done = 0;
    for (int i = 0; i < 20 && !media_done; i++) {
        clock_us += 10000;
        lisaCardIdle(m, (uint32_t)(clock_us / 1000));
    }
    return media_done ? media_result_got : -999;
}

/* an image of `size` bytes from `image` through BEGIN, DATA... and END(1); END's result, or the first failure */
static int mount(struct LisaMachine *m, const uint8_t *image, uint32_t size)
{
    int r = mediaOp(m, LISACARD_MEDIA_BEGIN, size, "disk.dc42", 10);

    if (r != LISACARD_MEDIA_OK) {
        return 100 + r;
    }
    for (uint32_t at = 0; at < size; at += LISACARD_MEDIA_DATA) {
        uint32_t n = size - at < LISACARD_MEDIA_DATA ? size - at : LISACARD_MEDIA_DATA;

        r = mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image + at, n);
        if (r != LISACARD_MEDIA_OK) {
            return 200 + r;
        }
    }
    return mediaOp(m, LISACARD_MEDIA_END, 1, 0, 0);
}

/* ---------------- 68000 code in RAM (cardtest.c's way) ---------------- */

#define CODE 0x1000u
#define EXCH 0x2000u
#define NBLOCK 0x3000u

static uint8_t *ram;

static long run(struct LisaMachine *m, const uint16_t *code, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        wrWord(ram + CODE + 2 * i, code[i]);
    }
    wrWord(ram + CODE + 2 * n, 0x60fe);
    m68k_set_reg(M68K_REG_SR, 0x2700);
    m68k_set_reg(M68K_REG_PC, CODE);
    lisaRun(m, 2000);
    return (long)(int16_t)(m68k_get_reg(NULL, M68K_REG_D0) & 0xffffu);
}

static long exchange(struct LisaMachine *m)
{
    const uint16_t code[] = { 0x303c, 0x8000 | LISA_CALL_LTCP, 0x323c, 64,
                              0x41f9, (uint16_t)(EXCH >> 16), (uint16_t)EXCH, 0x71a6 };

    memset(ram + EXCH, 0, 64);
    wrLong(ram + EXCH, 0x4c544350u);
    wrWord(ram + EXCH + 4, 1);
    wrWord(ram + EXCH + 6, 3);
    return run(m, code, 8);
}

static long nativeCall(struct LisaMachine *m, unsigned op, uint32_t handle, uint32_t arg0)
{
    const uint16_t code[] = { 0x303c, 0x8000 | LISA_CALL_NATIVE, 0x41f9, (uint16_t)(NBLOCK >> 16),
                              (uint16_t)NBLOCK, 0x71a6 };

    memset(ram + NBLOCK, 0, LISA_NATIVE_BLOCK);
    wrLong(ram + NBLOCK, 0x4136384eu);
    wrWord(ram + NBLOCK + 4, op);
    wrLong(ram + NBLOCK + 8, handle);
    wrLong(ram + NBLOCK + 16, arg0);
    return run(m, code, 6);
}

/* a DiskCopy 4.2 image of a 400 KB diskette: header, data, tags */
#define DC42_BYTES (84u + 409600u + 9600u)

static void makeDc42(uint8_t *f)
{
    memset(f, 0, DC42_BYTES);
    f[0] = 9;
    memcpy(f + 1, "FujiTest", 8);
    wrLong(f + 64, 409600);
    wrLong(f + 68, 9600);
    f[80] = 0;              /* GCR CLV ssdd */
    f[81] = 0x02;
    f[82] = 0x01;
    f[83] = 0x00;
    for (uint32_t i = 0; i < 409600; i++) {
        f[84 + i] = (uint8_t)(i * 7 + (i >> 9));
    }
}

int main(void)
{
    static uint8_t rom[16384];
    static uint8_t image[DC42_BYTES];
    static uint8_t big[4096];
    struct LisaMachine *m = calloc(1, sizeof(*m));
    struct LisaSegment *s;
    uint8_t *serial;
    uint8_t *media = malloc(LISA_MEDIA_MIN);
    int ok;

    ram = calloc(1, LISA_RAM_MAX + LISACARD_SERVICE_BYTES);
    if (m == 0 || ram == 0 || media == 0) {
        return 1;
    }
    lisaInit(m, ram, rom, 0, 0);
    m->scc.transmit = hostHook;     /* the host's own serial port, as lisarun's --serial-b */
    lisaReset(m);
    m->mmu.setup = 0;
    s = &m->mmu.segment[0][0];
    *s = (struct LisaSegment){ .base = 0, .wrap = 0x1fffff, .first_page = 0, .last_page = 255,
                               .kind = LISA_SEG_RAM_RW, .writable = 1 };
    serial = ram + LISA_RAM_MAX + LISACARD_BYTES + offsetof(struct lisacard_ltcp, serial);
    sccRegister(m, LISA_SCC_B, 3, 0xc1);    /* receiver on, 8 bits */
    sccRegister(m, LISA_SCC_B, 5, 0x68);    /* transmitter on, 8 bits */
    sccRegister(m, LISA_SCC_A, 5, 0x68);
    sccRegister(m, LISA_SCC_B, 14, 0x00);   /* no local loopback */
    sccRegister(m, LISA_SCC_A, 14, 0x00);

    /* off: Serial B is the host's port as before */
    hostLoop(m, 1000, 100, 0);
    lisaSends(m, "hi");
    check("off: the host's hook has channel B's bytes", to_hook_len, 2);
    check("off: no trace", (long)m->serialb_in, 0);
    check("off: the hook is the host's", m->scc.transmit == hostHook, 1);

    /* on, no card's program: the bytes are lost, nothing hangs */
    m->serialb_fujinet = 1;
    m->media_mem = media;
    m->media_max = LISA_MEDIA_MIN;
    m->unix_time = unixTime;
    hostLoop(m, 1000, 100, 0);
    to_hook_len = 0;
    lisaSends(m, "ABC");
    check("no card: counted", (long)m->serialb_in, 3);
    check("no card: lost", (long)m->serialb_dropped, 3);
    check("no card: not the host's port", to_hook_len, 0);
    lisaSccWrite(&m->scc, LISA_SCC_A, 1, 'a');
    check("channel A still the host's", to_hook_a, 1);
    hostLoop(m, 20000, 1000, 1);
    check("no card: nothing comes back", (long)got_len, 0);

    /* an echo card: the first byte starts it, "ABC" comes back no faster than 9600 baud */
    m->native = standIn;
    m->host_native = 1;
    m->host_card = LISA_CARD_PROGRAM;
    m->service_room = 1;
    m->serialb_dropped = 0;
    lisaSends(m, "ABC");
    check("the first byte starts the card", loads, 1);
    check("the host's card runs", m->card_service, 1);
    check("a turn at once", m->service_more, 1);
    got_len = 0;
    hostLoop(m, 50000, 100, 1);
    check("echo: the card had ABC", from_lisa_len == 3 && memcmp(from_lisa, "ABC", 3) == 0, 1);
    check("echo: ABC came back", got_len == 3 && memcmp(got, "ABC", 3) == 0, 1);
    check("echo: B no sooner than a byte's time after A", got_len == 3 && got_at[1] - got_at[0] >= LISA_SERIALB_BYTE_US, 1);
    check("echo: C no sooner than two after A", got_len == 3 && got_at[2] - got_at[0] >= 2 * LISA_SERIALB_BYTE_US, 1);
    check("echo: nothing lost", (long)m->serialb_dropped, 0);
    check("echo: counted out", (long)m->serialb_out, 3);
    check("the host's time reached the card", (long)time_seen, 1797000000L);
    check("to_card_taken is 0 at each turn's start", stale_taken, 0);
    check("never more room than a turn's data", room_most <= LISACARD_SB_DATA, 1);

    /* a card that takes one byte a turn: the rest is sent again, none lost, none twice */
    take_limit = 1;
    from_lisa_len = 0;
    got_len = 0;
    lisaSends(m, "12345678");
    hostLoop(m, 100000, 100, 1);
    check("one a turn: all of it, in order", from_lisa_len == 8 && memcmp(from_lisa, "12345678", 8) == 0, 1);
    check("one a turn: back in order", got_len == 8 && memcmp(got, "12345678", 8) == 0, 1);
    take_limit = LISACARD_SB_DATA;

    /* a 4 KB answer at a Lisa that reads at once: complete, in order, at 9600 baud, the FIFO never past 3 */
    for (unsigned i = 0; i < sizeof(big); i++) {
        big[i] = (uint8_t)(i * 13 + (i >> 8));
    }
    memcpy(outbox, big, sizeof(big));
    outbox_len = sizeof(big);
    got_len = 0;
    m->service_more = 1;
    ok = hostLoop(m, 4096ull * LISA_SERIALB_BYTE_US + 50000, 1000, 1);
    check("4 KB: all of it", (long)got_len, 4096);
    check("4 KB: in order", memcmp(got, big, sizeof(big)), 0);
    check("4 KB: never more than the FIFO", ok <= 3, 1);
    ok = 1;
    for (uint32_t i = 1; i < got_len; i++) {
        if (got_at[i] - got_at[0] < (uint64_t)i * LISA_SERIALB_BYTE_US) {
            ok = 0;
        }
    }
    check("4 KB: no faster than 9600 baud", ok, 1);
    check("4 KB: the time it takes, about 4.3 s", got_len > 0 && got_at[got_len - 1] - got_at[0] < 4096ull * LISA_SERIALB_BYTE_US + 20000, 1);

    /* 17 December 2026: the pace is the rate the Lisa programs. Lisa OS sets time constant 10 for 9600 baud and 4 for
       19200 (115200 / baud - 2) with WR4 $44 and WR11 $D0, WR14 1; a character is ten bits */
    {
        int paced;
        uint64_t t9600, t19200;

        m->log = countLog;
        hostLoop(m, 2000000, 10000, 0);
        check("an unchanged rate is not told again", rate_lines, 0);
        programB(m, 4, 0x44, 0xd0, 1);
        hostLoop(m, 2000000, 10000, 0);
        programB(m, 10, 0x44, 0xd0, 1);
        hostLoop(m, 2000000, 10000, 0);
        check("each change told once (19200, then 9600 again)", rate_lines, 2);
        programB(m, 14, 0x44, 0xd0, 1);
        hostLoop(m, 100000, 1000, 0);
        programB(m, 10, 0x44, 0xd0, 1);
        hostLoop(m, 100000, 1000, 0);
        check("a change again within a second waits to be told", rate_lines, 3);
        hostLoop(m, 2000000, 10000, 0);
        check("and is told when the second is up", rate_lines, 4);
        sccRegister(m, LISA_SCC_B, 14, 0);
        check("not programmed: 9600 baud's character time", (long)lisaSerialByteUs(m), 1042);
        programB(m, 10, 0x44, 0xd0, 1);
        check("TC 10: 1042 us a character (9600 baud)", (long)lisaSerialByteUs(m), 1042);
        t9600 = paceRun(m, lisaSerialByteUs(m), 100, &paced);
        check("9600 programmed: 400 bytes paced", paced, 1);
        programB(m, 4, 0x44, 0xd0, 1);
        check("TC 4: 521 us a character (19200 baud)", (long)lisaSerialByteUs(m), 521);
        t19200 = paceRun(m, lisaSerialByteUs(m), 100, &paced);
        check("19200 programmed: 400 bytes paced", paced, 1);
        check("19200 takes about half the time of 9600", t9600 > 0 && t19200 > 0 &&
              t9600 > 19 * t19200 / 10 && t9600 < 21 * t19200 / 10, 1);
        check("the last byte of 400 at 19200: no sooner than 399 characters", t19200 >= 399ull * 521, 1);
        check("19200: nothing lost", (long)m->serialb_dropped, 0);
        /* the Pi looks once a millisecond (SLICE_CYCLES): at 19200 baud that is two characters a look */
        t19200 = paceRun(m, lisaSerialByteUs(m), 1000, &paced);
        check("19200, a look a millisecond: paced and never past the FIFO", paced, 1);
        check("19200, a look a millisecond: the rate kept (within 3%)", t19200 >= 399ull * 521 &&
              t19200 <= 399ull * 521 * 103 / 100, 1);
        /* a stall: the Lisa does not read for 50 ms with the line busy, then reads: no more than the FIFO's 3 at the
           first look, and the paced rate after */
        {
            uint32_t us = lisaSerialByteUs(m), first;
            int fifo, ok;

            for (unsigned i = 0; i < 400; i++) {
                outbox[i] = (uint8_t)(i * 3 + 5);
            }
            outbox_len = 400;
            got_len = 0;
            m->service_more = 1;
            fifo = hostLoop(m, 50000, 1000, 0);
            check("stall: the FIFO holds 3", fifo, 3);
            fifo = hostLoop(m, 1000, 1000, 1);
            first = got_len;
            check("stall: at most 3 bytes at the first look", first >= 3 && first <= 4, 1);
            check("stall: the burst is the FIFO's, not more", fifo <= 3, 1);
            hostLoop(m, 400ull * us, 1000, 1);
            /* from the burst on, no faster than the line: the bytes after the first look, less the FIFO's 3 */
            ok = got_len > first + 10 && got_at[got_len - 1] - got_at[first] + 1000 >= (uint64_t)(got_len - 1 - first - 3) * us;
            check("stall: after it the paced rate", ok, 1);
            check("stall: the rest arrives", got_len >= 300, 1);
        }
        programB(m, 10, 0x4c, 0xd0, 1);     /* two stop bits: eleven bits */
        check("TC 10, two stop bits: 1146 us", (long)lisaSerialByteUs(m), 1146);
        programB(m, 10, 0x47, 0xd0, 1);     /* parity on, 1 stop: eleven bits */
        check("TC 10, parity: 1146 us", (long)lisaSerialByteUs(m), 1146);
        programB(m, 10, 0x04, 0xd0, 1);     /* x1 clock: 153600 baud, out of range */
        check("x1 clock at TC 10 (153600 baud): 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 0, 0x44, 0xd0, 1);      /* 57600 baud, the fastest taken */
        check("TC 0 (57600 baud): 174 us", (long)lisaSerialByteUs(m), 174);
        programB(m, 0, 0x04, 0xd0, 1);      /* x1: 921600 baud */
        check("TC 0, x1 clock (921600 baud): 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 11, 0x44, 0xd0, 1);     /* 8861 baud, between the usual */
        check("TC 11 (8862 baud): 1129 us", (long)lisaSerialByteUs(m), 1129);
        programB(m, 0xffff, 0x44, 0xd0, 1); /* under 2 baud */
        check("TC 65535 (about 2 baud): 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 4, 0x44, 0xd0, 0);      /* generator off */
        check("generator off: 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 4, 0x44, 0x08, 1);      /* the receiver's clock not the generator's */
        check("receive clock not the generator: 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 4, 0x40, 0xd0, 1);      /* WR4 sync mode */
        check("sync mode: 9600's", (long)lisaSerialByteUs(m), 1042);
        programB(m, 40, 0x44, 0xd0, 3);     /* PCLK (5.09376 MHz) as the generator's source: TC 40 is 3790 baud */
        check("PCLK source, TC 40: 2639 us", (long)lisaSerialByteUs(m), 2639);
        sccRegister(m, LISA_SCC_B, 14, 0);  /* and back as a reset leaves it */
        sccRegister(m, LISA_SCC_B, 4, 0x04);
        sccRegister(m, LISA_SCC_B, 11, 0x08);
        check("back to unprogrammed: 9600's", (long)lisaSerialByteUs(m), 1042);
    }

    /* a Lisa that does not read: the FIFO fills to 3, the rest waits, nothing lost */
    memcpy(outbox, big, 1000);
    outbox_len = 1000;
    got_len = 0;
    m->service_more = 1;
    ok = hostLoop(m, 200000, 1000, 0);
    check("not reading: the FIFO holds 3", ok, 3);
    check("not reading: the rest waits", (long)m->serialb_lisa_count, 997);
    hostLoop(m, 1200000, 1000, 1);
    check("then reading: all 1000", got_len == 1000 && memcmp(got, big, 1000) == 0, 1);
    check("nothing lost on the way", (long)m->serialb_dropped, 0);

    /* The final review (16 December 2026): nothing keeps the card hurried while no program talks. A Lisa that
       switches its receiver off with an answer on the way (a program quit in the middle of one): the bytes are
       lost, as on a wire, and the card goes back to a turn each LISA_LTCP_EVERY_MS */
    memcpy(outbox, big, 1000);
    outbox_len = 1000;
    got_len = 0;
    m->service_more = 1;
    hostLoop(m, 20000, 1000, 1);
    check("receiver off: some of the answer still on its way", m->serialb_lisa_count > 0, 1);
    {
        uint32_t dropped = m->serialb_dropped, waiting = m->serialb_lisa_count;
        int before;

        sccRegister(m, LISA_SCC_B, 3, 0xc0);    /* receiver off */
        before = turns;
        hostLoop(m, 100000, 1000, 0);
        check("receiver off: the ring to the Lisa emptied", (long)m->serialb_lisa_count, 0);
        check("receiver off: its bytes counted lost", (long)(m->serialb_dropped - dropped), (long)waiting);
        check("receiver off: no hurried turns (about one each 10 ms)", turns - before <= 12, 1);
        check("receiver off: no turn asked for at once", m->service_more, 0);
        sccRegister(m, LISA_SCC_B, 3, 0xc1);    /* on again */
        got_len = 0;
        hostLoop(m, 100000, 1000, 1);
        check("receiver on again: nothing stale arrives", (long)got_len, 0);
    }
    /* a card that never takes what the Lisa sends (an older card's program, without the FujiNet): the bytes wait,
       with no hurried turns after the first */
    take_limit = 0;
    from_lisa_len = 0;
    lisaSends(m, "XYZ");
    hostLoop(m, 2000, 1000, 1);
    {
        int before = turns;

        hostLoop(m, 100000, 1000, 1);
        check("never taken: the bytes wait", (long)m->serialb_card_count, 3);
        check("never taken: no hurried turns (about one each 10 ms)", turns - before <= 12, 1);
    }
    take_limit = LISACARD_SB_DATA;
    got_len = 0;
    hostLoop(m, 50000, 1000, 1);
    check("taken at last: all of it", from_lisa_len == 3 && memcmp(from_lisa, "XYZ", 3) == 0, 1);
    check("taken at last: and back", got_len == 3 && memcmp(got, "XYZ", 3) == 0, 1);

    /* 16 December 2026, lisa.serialb=fast: the owner asked for Serial B's FujiNet as fast as the emulated Lisa takes
       its bytes. Channel B as Lisa Store sets it (19200 baud, 521 us a character), DTR on as Lisa OS has it (WR5 $E8),
       the CPU idling, the bytes put in by lisaRun */
    {
        const uint64_t gap = LISA_SERIALB_FAST_CPU;                 /* machine cycles at the Lisa's own speed */
        const uint64_t wire = 4000ull * 521 * LISA_CPU_HZ / 1000000;  /* 4000 bytes at 19200 baud */
        uint32_t step = 64, dropped = m->serialb_dropped, waiting;
        int fifo, before;

        wrWord(ram + CODE, 0x60fe);                 /* bra.s * */
        m68k_set_reg(M68K_REG_SR, 0x2700);
        m68k_set_reg(M68K_REG_PC, CODE);
        programB(m, 4, 0x44, 0xd0, 1);
        sccRegister(m, LISA_SCC_B, 5, 0xe8);
        m->serialb_fast = 1;

        fastAnswer(m, 4000, 1);
        fifo = fastLoop(m, wire, step, 1);
        check("fast: all 4000, in order", fastSame(4000, 1), 1);
        check("fast: never past the FIFO", fifo <= 3, 1);
        check("fast: nothing lost", (long)(m->serialb_dropped - dropped), 0);
        check("fast: in less than half of 19200 baud's time", in_len == 4000 && in_at[3999] - in_at[0] < wire / 2, 1);
        check("fast: no two bytes closer than LISA_SERIALB_FAST_CPU", fastLeastGap() + step > gap, 1);
        check("fast: no faster than that on the whole", in_len == 4000 && in_at[3999] - in_at[0] + step > 3999 * gap, 1);
        check("fast: the ticks pace nothing (no rate change told)", m->serialb_quiet, 1);

        /* a Lisa that does not read: 3 in the FIFO, the rest waits; then one that reads at irregular times */
        fastAnswer(m, 1000, 2);
        fifo = fastLoop(m, LISA_CPU_HZ / 10, step, 0);
        check("fast, not reading: the FIFO holds 3", fifo, 3);
        check("fast, not reading: no more put in", (long)in_len, 3);
        check("fast, not reading: the rest waits", (long)m->serialb_lisa_count, 997);
        fastLoop(m, LISA_CPU_HZ, step, 2);
        check("fast, then reading now and then: all 1000 in order", fastSame(1000, 2), 1);

        /* a long stream through the 8 KB ring, read at irregular times */
        lcg = 99;
        fastAnswer(m, 12000, 3);
        fifo = fastLoop(m, 20ull * LISA_CPU_HZ, step, 2);
        check("fast, a long stream read now and then: all 12000 in order", fastSame(12000, 3), 1);
        check("fast, a long stream: never past the FIFO", fifo <= 3, 1);
        check("fast, a long stream: nothing lost", (long)(m->serialb_dropped - dropped), 0);
        check("fast, a long stream: never closer than the gap", fastLeastGap() + step > gap, 1);

        /* the receiver off: nothing put in; the ring emptied by the tick, counted lost, as on a wire */
        fastAnswer(m, 1000, 4);
        fastLoop(m, LISA_CPU_HZ / 100, step, 0);
        while (m->scc.ch[LISA_SCC_B].rx_count) {
            lisaSccRead(&m->scc, LISA_SCC_B, 1);
        }
        sccRegister(m, LISA_SCC_B, 3, 0xc0);
        waiting = m->serialb_lisa_count;
        in_len = 0;
        lisaRun(m, LISA_CPU_HZ / 100);
        check("fast, receiver off: lisaRun puts nothing in", (long)m->scc.ch[LISA_SCC_B].rx_count, 0);
        check("fast, receiver off: answer still waiting before a tick", m->serialb_lisa_count == waiting && waiting > 0, 1);
        dropped = m->serialb_dropped;
        fastLoop(m, LISA_CPU_HZ / 10, step, 1);
        check("fast, receiver off: nothing put in", (long)in_len + (long)off_in, 0);
        check("fast, receiver off: the ring emptied", (long)m->serialb_lisa_count, 0);
        check("fast, receiver off: its bytes counted lost", (long)(m->serialb_dropped - dropped), (long)waiting);
        sccRegister(m, LISA_SCC_B, 3, 0xc1);
        dropped = m->serialb_dropped;

        /* DTR off (Lisa OS's receive handshake: its buffer is nearly full): the bytes wait; on again, they come */
        sccRegister(m, LISA_SCC_B, 5, 0x68);
        fastAnswer(m, 500, 5);
        fastLoop(m, LISA_CPU_HZ / 10, step, 1);
        check("fast, DTR off: nothing put in", (long)in_len, 0);
        check("fast, DTR off: the answer waits", (long)m->serialb_lisa_count, 500);
        m->log = countLog;
        dtr_lines = 0;
        fastLoop(m, LISA_CPU_HZ / 2, step, 1);
        check("fast, DTR off half a second: not told yet", dtr_lines, 0);
        fastLoop(m, LISA_CPU_HZ, step, 1);
        check("fast, DTR off over a second: told once", dtr_lines, 1);
        fastLoop(m, 2ull * LISA_CPU_HZ, step, 1);
        check("fast, DTR off longer: not told again", dtr_lines, 1);
        check("fast, DTR off all that time: still nothing put in", (long)in_len, 0);
        sccRegister(m, LISA_SCC_B, 5, 0xe8);
        fastLoop(m, LISA_CPU_HZ / 2, step, 1);
        check("fast, DTR on again: all 500 in order", fastSame(500, 5), 1);
        check("fast, DTR: nothing lost", (long)(m->serialb_dropped - dropped), 0);

        /* a 68000 four times the Lisa's: a quarter of the gap in machine time */
        lisaSetSpeed(m, 64);
        fastAnswer(m, 2000, 6);
        fastLoop(m, LISA_CPU_HZ / 2, 16, 1);
        check("fast at speed 4: all 2000 in order", fastSame(2000, 6), 1);
        check("fast at speed 4: a quarter of the gap", fastLeastGap() + 16 > gap / 4 && fastLeastGap() < gap, 1);
        lisaSetSpeed(m, 16);

        /* fast off: the wire's pace again, and lisaRun alone puts nothing in */
        m->serialb_fast = 0;
        fastAnswer(m, 100, 7);
        lisaCardIdle(m, (uint32_t)(clock_us / 1000));
        before = (int)m->serialb_out;
        lisaRun(m, LISA_CPU_HZ / 100);
        check("wire: lisaRun alone puts nothing in", (long)m->serialb_out - before, 0);
        while (m->serialb_lisa_count) {
            lisaSerialTick(m, clock_us += 1000);
            while (m->scc.ch[LISA_SCC_B].rx_count) {
                lisaSccRead(&m->scc, LISA_SCC_B, 1);
            }
        }
        {
            int paced;
            uint64_t t = paceRun(m, 521, 1000, &paced);

            check("wire after fast: 19200 baud's pace kept", paced, 1);
            check("wire after fast: 400 bytes in about 0.21 s", t >= 399ull * 521 && t < 399ull * 521 + 3000, 1);
            sccRegister(m, LISA_SCC_B, 5, 0x68);    /* DTR off: the wire's pace does not look at it */
            t = paceRun(m, 521, 1000, &paced);
            check("wire ignores DTR: 400 bytes paced in", paced, 1);
            check("wire ignores DTR: in about 0.21 s", t >= 399ull * 521 && t < 399ull * 521 + 3000, 1);
            check("wire ignores DTR: nothing told", dtr_lines, 1);
        }
        programB(m, 0, 0x04, 0x08, 0);              /* back as a reset leaves it */
        sccRegister(m, LISA_SCC_B, 5, 0x68);
        got_len = 0;
    }

    /* M: a valid 400 KB DiskCopy 4.2 image goes in the drive */
    makeDc42(image);
    check("status: no diskette", mediaOp(m, LISACARD_MEDIA_STATUS, 0, 0, 0), 0);
    check("a mount of a 400 KB image", mount(m, image, DC42_BYTES), LISACARD_MEDIA_OK);
    check("the Sony has a diskette", m->fdc.drive.inserted, 1);
    check("one side", m->fdc.drive.sides, 1);
    check("its data from the image", m->fdc.drive.data == media + 84 && m->fdc.drive.data[1000] == image[84 + 1000], 1);
    check("nothing of it written back anywhere", m->fdc.drive.written == 0, 1);
    check("counted", (long)m->media_mounts, 1);
    check("status: a diskette", mediaOp(m, LISACARD_MEDIA_STATUS, 0, 0, 0), 1);
    check("a BEGIN while it is in the drive: busy", mediaOp(m, LISACARD_MEDIA_BEGIN, DC42_BYTES, "x", 2),
          LISACARD_MEDIA_E_BUSY);
    check("and the diskette is untouched", m->fdc.drive.inserted && media[84 + 1000] == image[84 + 1000], 1);

    /* a mount with a diskette in: refused at END */
    check("a mount with a diskette in: not now", mount(m, image, DC42_BYTES), 100 + LISACARD_MEDIA_E_BUSY);
    {
        static uint8_t other[DC42_BYTES];
        uint8_t *data, *tags;
        int sides;

        memcpy(other, image, DC42_BYTES);
        sides = lisaSonyImage(other, DC42_BYTES, &data, &tags);
        lisaSonyEject(&m->fdc.drive);
        lisaSonyInsert(&m->fdc.drive, data, tags, sides, 1);     /* the host's own floppy */
        check("a mount with the host's floppy in: E_INSERT", mount(m, image, DC42_BYTES), LISACARD_MEDIA_E_INSERT);
        check("the host's floppy stays", m->fdc.drive.data == data, 1);
        check("eject", mediaOp(m, LISACARD_MEDIA_EJECT, 0, 0, 0), LISACARD_MEDIA_OK);
        check("ejected", m->fdc.drive.inserted, 0);
        check("eject with none: E_NODISK", mediaOp(m, LISACARD_MEDIA_EJECT, 0, 0, 0), LISACARD_MEDIA_E_NODISK);
    }

    /* 400 KB of zeros: refused at END, the drive stays empty */
    memset(big, 0, sizeof(big));
    {
        static uint8_t zeros[409600];

        check("zeros: E_FORMAT at END", mount(m, zeros, sizeof(zeros)), LISACARD_MEDIA_E_FORMAT);
        check("zeros: the drive is empty", m->fdc.drive.inserted, 0);
    }
    /* too large: refused at BEGIN */
    check("BEGIN past media_max: E_SIZE", mediaOp(m, LISACARD_MEDIA_BEGIN, LISA_MEDIA_MIN + 1, "big", 4),
          LISACARD_MEDIA_E_SIZE);
    check("DATA with nothing open: refused", mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image, 100) != 0, 1);
    check("END(1) with nothing open: refused, not mounted", mediaOp(m, LISACARD_MEDIA_END, 1, 0, 0),
          LISACARD_MEDIA_E_FORMAT);
    check("END(0) with nothing open: fine", mediaOp(m, LISACARD_MEDIA_END, 0, 0, 0), LISACARD_MEDIA_OK);
    check("the drive is still empty", m->fdc.drive.inserted, 0);
    /* a partial image, then END(0): discarded */
    mediaOp(m, LISACARD_MEDIA_BEGIN, DC42_BYTES, "a", 2);
    mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image, 2048);
    check("END(0) of a partial image", mediaOp(m, LISACARD_MEDIA_END, 0, 0, 0), LISACARD_MEDIA_OK);
    check("END(1) after it: nothing open", mediaOp(m, LISACARD_MEDIA_END, 1, 0, 0), LISACARD_MEDIA_E_FORMAT);
    check("not mounted", m->fdc.drive.inserted, 0);
    /* a short image at END(1): refused */
    mediaOp(m, LISACARD_MEDIA_BEGIN, DC42_BYTES, "a", 2);
    mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image, 2048);
    check("END(1) of a short image: E_FORMAT", mediaOp(m, LISACARD_MEDIA_END, 1, 0, 0), LISACARD_MEDIA_E_FORMAT);
    /* more DATA than BEGIN said: refused */
    mediaOp(m, LISACARD_MEDIA_BEGIN, 1000, "a", 2);
    check("DATA past the total: E_SIZE", mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image, 2048), LISACARD_MEDIA_E_SIZE);
    /* a BEGIN while one is open: the old one is discarded, the new one mounts */
    mediaOp(m, LISACARD_MEDIA_BEGIN, DC42_BYTES, "old", 4);
    mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, big, 2048);
    check("a second BEGIN, then the whole image", mount(m, image, DC42_BYTES), LISACARD_MEDIA_OK);
    check("it is in the drive", m->fdc.drive.inserted && m->fdc.drive.data[0] == image[84], 1);
    check("two mounts", (long)m->media_mounts, 2);

    /* Fix round 1: a hostile card. Each turn's counts are held to what the host gave */
    check("eject the M: diskette", mediaOp(m, LISACARD_MEDIA_EJECT, 0, 0, 0), LISACARD_MEDIA_OK);
    hostLoop(m, 1200000, 1000, 1);              /* nothing waits either way */
    {
        uint32_t dropped = m->serialb_dropped;

        extra_lisa_len = 600;                   /* to_lisa_len 600 past what it has, with 512 of room */
        m->service_more = 1;
        clock_us += 1000;
        lisaCardIdle(m, (uint32_t)(clock_us / 1000));
        extra_lisa_len = 0;
        check("to_lisa_len past the room: only the room taken", (long)m->serialb_lisa_count, LISACARD_SB_DATA);
        check("to_lisa_len past the room: the rest counted lost", (long)(m->serialb_dropped - dropped), 600 - 512);
        hostLoop(m, 1200000, 1000, 1);
    }
    echo = 0;
    extra_taken = 50;                           /* to_card_taken 50 past what it was offered */
    from_lisa_len = 0;
    lisaSends(m, "AB");
    hostLoop(m, 20000, 1000, 0);
    extra_taken = 0;
    check("to_card_taken past the offer: only the offer dropped", (long)m->serialb_card_count, 0);
    lisaSends(m, "C");
    hostLoop(m, 20000, 1000, 0);
    check("and the ring is sound after it", from_lisa_len == 3 && memcmp(from_lisa, "ABC", 3) == 0, 1);
    echo = 1;
    check("a BEGIN for the long chunk", mediaOp(m, LISACARD_MEDIA_BEGIN, 10000, "a", 2), LISACARD_MEDIA_OK);
    media_len_override = 4000;                  /* media_len past media[] */
    check("media_len past media[]: taken as 2048", mediaOp(m, LISACARD_MEDIA_DATA_OP, 0, image, 2048),
          LISACARD_MEDIA_OK);
    media_len_override = 0;
    check("media_len past media[]: 2048 received", (long)m->media_got, LISACARD_MEDIA_DATA);
    mediaOp(m, LISACARD_MEDIA_END, 0, 0, 0);
    {
        static uint8_t wrap[84 + 409600];

        memcpy(wrap, image, sizeof(wrap));
        wrLong(wrap + 64, 819200);              /* an 800 KB disk in a 400 KB file ... */
        wrLong(wrap + 68, (uint32_t)(0x100000000ull - (84 + 819200) + 100));  /* ... its sizes summing to 100 */
        {
            uint8_t *data, *tags;

            check("lisaSonyImage: sizes that wrap are refused", lisaSonyImage(wrap, sizeof(wrap), &data, &tags), 0);
        }
        check("a header whose sizes wrap: E_FORMAT", mount(m, wrap, sizeof(wrap)), LISACARD_MEDIA_E_FORMAT);
        check("and the drive is empty", m->fdc.drive.inserted, 0);
    }
    m->media_max = LISA_MEDIA_MIN - 1;
    check("media_max below LISA_MEDIA_MIN: E_SIZE", mediaOp(m, LISACARD_MEDIA_BEGIN, 1000, "a", 2),
          LISACARD_MEDIA_E_SIZE);
    m->media_max = LISA_MEDIA_MIN;
    check("mounted again", mount(m, image, DC42_BYTES), LISACARD_MEDIA_OK);
    /* an op left in the block while the FujiNet is off is answered, never carried out */
    m->serialb_fujinet = 0;
    hostLoop(m, 1000, 1000, 0);
    {
        unsigned seq = (rdWord(serial + SER(media_seq)) + 1) & 0xffffu;

        wrWord(serial + SER(media_op), LISACARD_MEDIA_EJECT);
        wrWord(serial + SER(media_len), 0);
        wrWord(serial + SER(media_seq), seq);
        hostLoop(m, 30000, 1000, 0);
        check("off: a stale op is acknowledged", (long)rdWord(serial + SER(media_ack)), (long)seq);
        check("off: with E_BUSY", (long)(int16_t)rdWord(serial + SER(media_result)), LISACARD_MEDIA_E_BUSY);
        check("off: and not carried out", m->fdc.drive.inserted, 1);
        m->serialb_fujinet = 1;
        hostLoop(m, 30000, 1000, 0);
        check("on again: it never runs late", m->fdc.drive.inserted, 1);
    }

    /* the turns LisaTCP's call drives acknowledge an op too */
    media_op_next = LISACARD_MEDIA_STATUS;
    media_len_next = 0;
    media_pending = 1;
    media_done = 0;
    answered = 0;
    check("an exchange", exchange(m), LISA_LTCP_DONE);
    check("it was answered", answered, 1);
    check("the op it posted was acknowledged in the same call",
          media_posted && rdWord(serial + SER(media_ack)) == rdWord(serial + SER(media_seq)), 1);
    if (!media_done) {
        check("an exchange", exchange(m), LISA_LTCP_DONE);
    }
    check("STATUS answered through the exchange's turns", media_done && media_result_got == 1, 1);

    /* a tool takes the card: the rings are emptied, Serial B's bytes lost until the host's card runs again */
    memset(outbox, 'X', 100);
    outbox_len = 100;
    m->service_more = 1;
    hostLoop(m, 2000, 1000, 0);
    check("the card's answer waits in the ring", m->serialb_lisa_count > 0, 1);
    ends = 0;
    check("a tool's load", nativeCall(m, 1, 0, LISACARD_ROM), 0);
    check("the host's card ended", ends, 1);
    check("the ring to the Lisa emptied", (long)m->serialb_lisa_count, 0);
    m->serialb_dropped = 0;
    lisaSends(m, "QQ");
    check("while the tool has it: lost", (long)m->serialb_dropped, 2);
    check("and not started again", m->card_service, 0);
    check("the tool's free", nativeCall(m, 3, m->card_handle, 0), 0);
    outbox_len = 0;
    from_lisa_len = 0;
    lisaSends(m, "R");
    check("the next byte starts the host's card", m->card_service, 1);
    hostLoop(m, 20000, 100, 1);
    check("and reaches it", from_lisa_len == 1 && from_lisa[0] == 'R', 1);

    /* switched off: the card is told, Serial B is the host's port again */
    m->serialb_fujinet = 0;
    off_turns = 0;
    hostLoop(m, 30000, 1000, 0);
    check("off: the card's turns see it off", off_turns > 0, 1);
    check("off: the host's hook back", m->scc.transmit == hostHook, 1);
    to_hook_len = 0;
    lisaSends(m, "z");
    check("off: channel B to the host's hook", to_hook_len, 1);

    /* a reset leaves the image in the drive alone (it is the drive's) and stops the card */
    lisaReset(m);
    check("a reset stops the card", m->card_service, 0);

    printf("serialtest: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
