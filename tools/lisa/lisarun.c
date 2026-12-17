/* SPDX-License-Identifier: MPL-2.0
 *
 * lisarun.c — runs the Lisa board (emu68/src/lisa/lisa_board.c) on the host from the user's ROMs and writes its
 * screen, for bring-up and tests (docs/28-lisa.md).
 *
 * Backstory (13 December 2026): the first Lisa boot happened here, before any Pi kernel. Usage:
 *   lisarun --hi 341-0175-H --lo 341-0176-H [--io 341-0290-B] [--vsrom FILE] [--seconds S] [--screen out.pbm]
 *           [--speed X] [--trace N] [--log]     (--speed: the 68000 at X times the Lisa's own, the rest as it was)
 *           [--prom 342-0172-A] [--floppy IMAGE [--insert-at S]] [--every S] [--key S:CODE[+CODE...]]...
 * --drive-400k (15 December 2026): the drive says it is single-sided, as a Lisa 2/5's or 2/10's, so that the
 * Office System initialises a blank disk as the 400 KB kind those read (it formats for the drive it finds).
 * The disk is writable in memory (--floppy-ro: write-protected); --save FILE writes it out at the end if it
 * changed, the image given is never written.
 * (--key: at S seconds press the keys, codes in hex as the Hardware Reference Manual numbers them, e.g. 7f+71 for
 * Apple-2, and let them go 0.2 s later)
 * The ROMs are the user's; nothing here carries any.
 * Later the same day: --prom gives the floppy state machine its PROM and --floppy puts a disk (DiskCopy 4.2 or
 * a bare 400 KB image, read only here) in the drive; --every writes the screen every S seconds as well.
 * Then the ProFile: --profile FILE puts a DiskCopy 4.2 hard disk image on the parallel port (a new, empty 5 MB
 * one if FILE does not exist, or 10 MB with --profile-size 10), written back to FILE at the end if Lisa OS wrote
 * to it; --click S:X,Y moves the mouse to screen pixel X,Y (to the top left corner first, then a few pixels at a
 * time) and clicks there.
 * --floppy may be given up to eight times: the disks go in one after another, each 2 s after Lisa OS ejects the
 * one before (--save writes the first; a disk named twice is the same disk).
 * --pm FILE keeps the 64 bytes of parameter memory (the floppy controller's battery-backed RAM, $FCC181) in FILE
 * from one run to the next, as the Lisa's battery does: Lisa OS finds its boot disk's driver there.
 * 14 December 2026: --date YYYY-MM-DD[THH:MM] (or --date now, the host's local time) sets the COPS clock to
 * that date's stand-in in 1981-1995 (lisa_date.h); without it the clock reads as never set, as with a flat
 * battery. --years real gives the COPS the real year instead, for a Lisa OS built with real years
 * (tools/lisa/edits/years.edits; 2021-2036), and --years YYYY for one built for the sixteen years from YYYY
 * (tools/lisa/edits/years-from.edits).
 * --cpu 68010|68020|68030 puts that CPU in the 68000's place, a test (lisa_board.h, lisaSetCpu); --cpu-compat
 * gives it the 68000's exception frames and MOVE from SR in user mode (lisaSetCpuCompat), and --halt-watch N
 * reports where the first N halts came from. (14 December 2026: --cpu-compat=frames,sr,loader picks them one by
 * one; loader is the 68000's frames only until the kernel takes the bus error vector, for a Lisa OS built for
 * the 68020, tools/lisa/edits/cpu020.edits.)
 * --ram N gives the Lisa N megabytes, 2 (a Lisa's most, and the default) to 128, for a Lisa OS built with the
 * memory rules (tools/lisa/edits/mem.edits to 15 MB, mem128.edits past it; lisa_board.h, lisaSetRamSize); the
 * run then ends by saying whether the kernel switched the wide mode on, how much of the memory it took and how
 * much of the memory past 2 MB holds anything.
 * Later the same day: --script FILE drives the Lisa from a script (lisascript.c: wait for the disks or the
 * screen, click, type, change disks); the run ends with the script, with status 0, or 1 if a command failed or
 * --seconds (an hour by default with a script) ran out first.
 * --native takes the Lisa's native calls (lisa_board.h, LISA_CALL_NATIVE) with a stand-in, for testing the Lisa
 * side of a program on a PC, which has no ARM: any image loads, and its selector 1 is the Mandelbrot tool's
 * (tools/lisa/a68mand/mandcore.h), run by this computer's own processor (and from 15 December 2026 selector 2,
 * the same picture a byte a pixel, for colour). Without it every block is answered
 * "no native calls here", as on any host that has none.
 * --card COMMAND runs the network card's program as a process and --net BASE gives it a network through the
 * files BASE.tx and BASE.rx (emu68/src/lisa/lisacard.h; the card's program is Riptide's, built in its tree).
 * 15 December 2026: with --card, LisaTCP's exchange call (lisa_board.h, LISA_CALL_LTCP) runs the card as the
 * host's own when a Lisa program first makes it, as the Pi kernel does.
 * 14 December 2026, for the owner's "simulation of original Lisa speeds": --ram-speed X keeps the memory to X
 * times a Lisa's own however fast the 68000 is (lisa_board.h, lisaSetRamSpeed) and --disk-speed X the ProFile to
 * X times a ProFile's own seeks and turning (lisa_profile.h, lisaProfileSetSpeed); "max", the default of both,
 * is as it was: memory as fast as the CPU and a disk with no mechanism to wait for. A Lisa program can ask for
 * either through the information call and gets it at once, as with the CPU's speed.
 * The same day, for the owner's "people could use our build on a real Lisa": --stock takes away what a Lisa
 * never had, the information call and the probe for it (lisa_board.h), so that a program finds here what it
 * would find on a real one. It goes with a 68000 and 2 MB only. And without --vsrom, the file named by the
 * environment's LISA_VSROM is the video state ROM: tools/lisa/build-lisa-os.sh --vsrom sets it for every run
 * of a build, so that what Apple's Office System ties to a serial number is tied to the owner's Lisa's.
 * That night, for the owner's "Let's try the larger desktop": --desktop WxH offers a screen of that size
 * (lisa_board.h, lisaSetDesktop) to a Lisa OS built to take one; any other system leaves the offer alone and
 * has the Lisa's 720 by 364. The pictures lisarun writes are then of that size, a pixel of the Lisa's a pixel
 * of the picture; WxH,tall says that the pixels are the Lisa's shape, half as tall again as wide (which is how
 * a screen should then show them, and how fast the Lisa's drivers move the pointer down them).
 * 17 December 2026, for the owner's "Native 1440x720" on the LisaFPGA board: --fpga-desktop is --stock (no
 * information call, no probe, a 68000 and 2 MB) as the owner's LisaFPGA is with its larger screen on: the four
 * words of --desktop and, while a screen is offered, the board's signature at $FCF8E8 ('LF') and $FCF8EA ('DS'),
 * which a Lisa OS built for the larger screen asks after the probe has failed (lisa_board.h, fpga_desktop;
 * docs/28-lisa.md, section 41.8). With --desktop 1440x720,tall it is the board at 1080p.
 * 15 December 2026, for the owner's SLIP to "a linux machine with serial interface": --serial-b pty gives
 * the Lisa's Serial B a pseudo-terminal (its name is printed; slattach or a test's peer opens it), and
 * --serial-b PATH a terminal device of the host's, such as a USB serial adapter. Bytes come in at the rate
 * --serial-baud says (19200 by default), one at a time as the Lisa's time goes by, since the SCC holds only
 * three; what the Lisa sends goes out at once. Lisa OS's own serial driver does the rest.
 * 15 December 2026, for the owner's Lisa Store and LisaFuji with no board on Serial B: --fujinet (with --card)
 * gives Serial B to the card's FujiNet, as lisa.serialb=fujinet does on the Pi (lisa_board.h, lisaSerialTick):
 * a megabyte for a diskette the FujiNet mounts (M:), in memory only, and the host's time for its clock. Serial B
 * then is the FujiNet's, so --serial-b goes without it. Its bytes are paced by the Lisa's time, a character's
 * time (1042 us at 9600 baud) between two looks, since lisarun runs faster than the wall clock.
 * 16 December 2026: --serialb fast, as lisa.serialb=fast on the Pi (lisa_board.h, LISA_SERIALB_FAST_CPU): the bytes
 * go in as fast as the Lisa takes them, put in by lisaRun itself, in steps of a millisecond of the Lisa's time with a
 * look at the card (lisaCardIdle) after each, as the Pi looks after each slice; that look goes by the wall clock, as
 * lisarun's always has, so the card's every-10-ms turns come by the wall and a request's turn at once; --serialb
 * wire is --fujinet. The summary says how long bytes waited for the Lisa and gives a
 * hash of those it was given (the same for both paces when the card's answers are).
 */
#define _GNU_SOURCE                     /* posix_openpt and ptsname (--serial-b pty) */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "lisa_board.h"
#include "lisacard.h"
#include "lisa_date.h"
#include "lisascript.h"
#include "musashi/m68k.h"
#include "a68mand/mandcore.h"

static int load(const char *path, uint8_t *buf, size_t size)
{
    FILE *f = fopen(path, "rb");
    size_t n;

    if (!f) {
        fprintf(stderr, "lisarun: cannot open %s\n", path);
        return -1;
    }
    n = fread(buf, 1, size, f);
    fclose(f);
    if (n != size) {
        fprintf(stderr, "lisarun: %s: %zu bytes, wanted %zu\n", path, n, size);
        return -1;
    }
    return 0;
}

static int log_on;
static long trace_left;
static uint32_t pc_ring[64];
static unsigned pc_pos;

static void logLine(struct LisaMachine *m, const char *fmt, unsigned a, unsigned b)
{
    (void)m;
    if (log_on) {
        printf(fmt, a, b);
        printf("\n");
    }
}

static int rom_watch;
static int halt_watch;
static unsigned halts_seen;
static unsigned user_sr_reads;
static unsigned left_reports;
static int vector_watch;
static unsigned vector_hits[16];
static uint32_t vector_last_from[16];
static uint64_t vector_last_cycle[16];
static uint32_t good_ring[64];    /* the last PCs inside the 68000's 16 MB, for --halt-watch */
static unsigned good_pos;

static void onInstruction(struct LisaMachine *m, uint32_t pc)
{
    static uint32_t last_pc;

    if (rom_watch && (pc & 0xffc000) == 0xfe0000 && (last_pc & 0xffc000) != 0xfe0000 && last_pc != 0) {
        int k;

        fprintf(stderr, "into the boot ROM at %06x from %06x, cycle %llu, D0 %08x D1 %08x D7 %08x SR %04x\n", pc,
                last_pc, (unsigned long long)m->cycles, m68k_get_reg(0, M68K_REG_D0), m68k_get_reg(0, M68K_REG_D1),
                m68k_get_reg(0, M68K_REG_D7), m68k_get_reg(0, M68K_REG_SR));
        fprintf(stderr, "  PCs:");
        for (k = 0; k < 64; k++) {
            fprintf(stderr, " %06x", pc_ring[(pc_pos + k) & 63]);
        }
        fprintf(stderr, "\n");
        rom_watch--;
    }
    if (m->halt_resets != halts_seen) {
        int k;

        /* the 68000 halted (a fault while it stacked a fault) and the board reset the Lisa: where it was */
        halts_seen = m->halt_resets;
        if (halt_watch > 0) {
            fprintf(stderr, "halt reset %u at cycle %llu, last bus error at %06x; the PCs before it:",
                    m->halt_resets, (unsigned long long)m->cycles, m->last_bus_error_address);
            for (k = 0; k < 64; k++) {
                fprintf(stderr, " %06x", pc_ring[(pc_pos + k) & 63]);
            }
            fprintf(stderr, "\n  the last inside 16 MB:");
            for (k = 0; k < 64; k++) {
                fprintf(stderr, " %06x", good_ring[(good_pos + k) & 63]);
            }
            fprintf(stderr, "\n");
            halt_watch--;
        }
    }
    if (pc >= 0x1000000 && last_pc < 0x1000000 && halt_watch > 0 && left_reports < 3) {
        int k;

        /* the PC's top byte set (Lisa OS runs some code there, harmless on a 68000; on a 68020 without
         * lisaSetCpuCompat, a sign of a wrong return): the instructions that took it there, while the MMU still
         * maps them; three times at most */
        left_reports++;
        fprintf(stderr, "PC %08x from %06x at cycle %llu; A7 %08x SR %04x; the last instructions:\n", pc, last_pc,
                (unsigned long long)m->cycles, m68k_get_reg(0, M68K_REG_A7), m68k_get_reg(0, M68K_REG_SR));
        for (k = 52; k < 64; k++) {
            char buf[100];
            uint32_t at = good_ring[(good_pos + k) & 63];

            m68k_disassemble(buf, at, M68K_CPU_TYPE_68020);
            fprintf(stderr, "  %06x  %s\n", at, buf);
        }
        for (k = 0; k < 8; k++) {
            uint32_t sp = m68k_get_reg(0, M68K_REG_A7) + 2 * (uint32_t)k;

            fprintf(stderr, " %04x", m68k_read_disassembler_16(sp));
        }
        fprintf(stderr, " (the stack)\n");
    }
    if (halt_watch > 0 && pc < 0x1000000 && (m68k_read_disassembler_16(pc) & 0xffc0) == 0x40c0 &&
        !(m68k_get_reg(0, M68K_REG_SR) & 0x2000)) {
        /* MOVE from SR in user mode: allowed on a 68000, a privilege violation on a 68010 and later */
        if (user_sr_reads++ < 4) {
            fprintf(stderr, "MOVE from SR in user mode at %06x, cycle %llu\n", pc, (unsigned long long)m->cycles);
        }
    }
    if (vector_watch > 0 && (m68k_get_reg(0, M68K_REG_SR) & 0x2000)) {
        unsigned v;

        /* entering the handler of one of the processor's own exceptions (2 to 15) */
        for (v = 2; v < 16; v++) {
            uint32_t handler = m68k_read_disassembler_32(v * 4) & 0xffffff;

            if (handler == (pc & 0xffffff) && (last_pc & 0xffffff) != handler) {
                vector_hits[v]++;
                vector_last_from[v] = last_pc;
                vector_last_cycle[v] = m->cycles;
                if (v == 2 && vector_hits[v] <= (unsigned)vector_watch) {
                    char buf[100];
                    int k;

                    m68k_disassemble(buf, last_pc, m->cpu_model >= 68020 ? M68K_CPU_TYPE_68020 : M68K_CPU_TYPE_68000);
                    fprintf(stderr, "bus error %u from %06x (%s), fault at %06x; frame:", vector_hits[v], last_pc, buf,
                            m->last_bus_error_address);
                    for (k = 0; k < 8; k++) {
                        fprintf(stderr, " %04x", m68k_read_disassembler_16(m68k_get_reg(0, M68K_REG_A7) + 2 * (uint32_t)k));
                    }
                    fprintf(stderr, "\n");
                }
            }
        }
    }
    last_pc = pc;
    pc_ring[pc_pos++ & 63] = pc;
    if (pc < 0x1000000 && good_ring[(good_pos - 1) & 63] != pc) {
        good_ring[good_pos++ & 63] = pc;
    }
    if (trace_left > 0) {
        char buf[100];

        m68k_disassemble(buf, pc, M68K_CPU_TYPE_68000);
        printf("%10llu %06x  %s\n", (unsigned long long)(m->cycles), pc, buf);
        trace_left--;
    }
}

static void writeScreen(const struct LisaMachine *m, const char *path)
{
    int w, h, y;
    const uint8_t *p = lisaScreen(m, &w, &h);
    FILE *f = fopen(path, "wb");

    if (!f) {
        return;
    }
    fprintf(f, "P4\n%d %d\n", w, h);
    for (y = 0; y < h; y++) {
        fwrite(p + (size_t)y * (size_t)(w / 8), 1, (size_t)(w / 8), f);
    }
    fclose(f);
}

struct KeyPress {
    double at;
    int n;
    uint8_t code[4];
    int state;          /* 0 waiting, 1 down, 2 done */
};

struct Click {
    double at;
    int x, y;
    int state;          /* 0 waiting, 1 to the corner, 2 to the point, 3 button down, 4 done */
    int left_x, left_y;
    double until;
};

static int parseClick(const char *arg, struct Click *c)
{
    char *end;

    c->at = strtod(arg, &end);
    if (*end != ':') {
        return 0;
    }
    c->x = (int)strtol(end + 1, &end, 10);
    if (*end != ',') {
        return 0;
    }
    c->y = (int)strtol(end + 1, &end, 10);
    return *end == 0;
}

/* one 10 ms step of a click: small moves, so no mouse scaling comes into it */
static void stepClick(struct LisaMachine *m, struct Click *c, double now)
{
    int dx, dy;

    switch (c->state) {
    case 0:
        if (now >= c->at) {
            c->state = 1;
            c->left_x = 800;
            c->left_y = 400;
        }
        break;
    case 1:
        dx = c->left_x > 4 ? 4 : c->left_x;
        dy = c->left_y > 4 ? 4 : c->left_y;
        lisaCopsMouseMove(&m->cops, -dx, -dy);
        c->left_x -= dx;
        c->left_y -= dy;
        if (!c->left_x && !c->left_y) {
            c->state = 2;
            c->left_x = c->x;
            c->left_y = c->y * 3 / 2;   /* Lisa OS moves the pointer 2 pixels down for 3 counts: tall pixels */
        }
        break;
    case 2:
        dx = c->left_x > 2 ? 2 : c->left_x;
        dy = c->left_y > 2 ? 2 : c->left_y;
        lisaCopsMouseMove(&m->cops, dx, dy);
        c->left_x -= dx;
        c->left_y -= dy;
        if (!c->left_x && !c->left_y) {
            c->state = 3;
            c->until = now + 0.3;
        }
        break;
    case 3:
        if (now >= c->until) {
            lisaCopsMouseButton(&m->cops, 1);
            c->state = 5;
            c->until = now + 0.15;
        }
        break;
    case 5:
        if (now >= c->until) {
            lisaCopsMouseButton(&m->cops, 0);
            c->state = 4;
        }
        break;
    }
}

/* --ram-speed and --disk-speed: X times the Lisa's own in 16ths, 0 for "max" or "0"; -1 not a speed */
static long paceWord(const char *text)
{
    double x;
    char *end;

    if (!strcmp(text, "max")) {
        return 0;
    }
    x = strtod(text, &end);
    if (end == text || *end != 0 || x < 0 || x > 4096 || (x != 0 && x < 1)) {
        return -1;
    }
    return (long)(x * 16);
}

static int parseKey(const char *arg, struct KeyPress *k)
{
    char *end;

    k->at = strtod(arg, &end);
    k->n = 0;
    k->state = 0;
    if (*end != ':') {
        return 0;
    }
    do {
        k->code[k->n++] = (uint8_t)strtoul(end + 1, &end, 16);
    } while (*end == '+' && k->n < 4);
    return *end == 0;
}

/* --native: the stand-in for the Pi's ARM (above). The block is the Macintosh's struct a68n_block, in the
   68000's byte order: magic 0, operation 4, status 6, handle 8, selector 12, six arguments from 16, the result's
   high and low longs 40 and 44, the microseconds 48. */
static uint32_t blockLong(const uint8_t *block, unsigned at)
{
    return (uint32_t)block[at] << 24 | (uint32_t)block[at + 1] << 16 | (uint32_t)block[at + 2] << 8 | block[at + 3];
}

static void blockPutLong(uint8_t *block, unsigned at, uint32_t value)
{
    block[at] = (uint8_t)(value >> 24);
    block[at + 1] = (uint8_t)(value >> 16);
    block[at + 2] = (uint8_t)(value >> 8);
    block[at + 3] = (uint8_t)value;
}

/* --card COMMAND and --net BASE: the network card (emu68/src/lisa/lisacard.h). 14 December 2026: the owner
   asked for TCP/IP on the Lisa from Riptide, which on the Pi is an ARM program the Lisa's terminal loads as a
   card's own. A PC has no ARM, so here the card is a process: COMMAND is run by the shell when a Lisa program
   loads the card, each turn sends it the terminal's exchange block on its standard input and reads the block
   back from its standard output, and its standard error is ours. The network is a pair of files as the Pi
   kernel's test bed has them (mac.net=): frames sent are added to BASE.tx and frames to receive are read from
   BASE.rx as they are added there, each a length of two bytes and the frame; a helper joins them to a network. */
#define CARD_HANDLE 0x4c430001u
static const char *card_command;
static pid_t card_pid;
static int card_to = -1, card_from = -1;
static FILE *net_tx;
static int net_rx = -1;
static off_t net_rx_at;
static const uint8_t net_hwaddr[6] = { 0x02, 0x4c, 0x49, 0x53, 0x41, 0x01 };

static void cardStop(void)
{
    if (card_to >= 0) {
        close(card_to);
    }
    if (card_from >= 0) {
        close(card_from);
    }
    card_to = card_from = -1;
    if (card_pid > 0) {
        int tries;

        for (tries = 0; tries < 50 && waitpid(card_pid, 0, WNOHANG) == 0; tries++) {
            struct timespec nap = { 0, 20000000 };

            nanosleep(&nap, 0);
            if (tries == 25) {
                kill(card_pid, SIGTERM);        /* it did not end with its input */
            }
        }
        fprintf(stderr, "lisarun: card: the card's process has ended\n");
    }
    card_pid = 0;
}

static int cardStart(void)
{
    int to[2], from[2];

    if (card_pid > 0) {
        return 1;
    }
    if (pipe(to) != 0) {
        return 0;
    }
    if (pipe(from) != 0) {
        close(to[0]);
        close(to[1]);
        return 0;
    }
    signal(SIGPIPE, SIG_IGN);
    card_pid = fork();
    if (card_pid == 0) {
        dup2(to[0], 0);
        dup2(from[1], 1);
        close(to[0]);
        close(to[1]);
        close(from[0]);
        close(from[1]);
        execl("/bin/sh", "sh", "-c", card_command, (char *)0);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    if (card_pid < 0) {
        close(to[1]);
        close(from[0]);
        card_pid = 0;
        return 0;
    }
    card_to = to[1];
    card_from = from[0];
    fprintf(stderr, "lisarun: card: started \"%s\"\n", card_command);
    return 1;
}

/* all n bytes to or from the card's process within two seconds, the Pi's limit for a turn: 1 if so */
static int cardBytes(int fd, uint8_t *bytes, size_t n, int out)
{
    size_t done = 0;

    while (done < n) {
        struct pollfd wait = { fd, (short)(out ? POLLOUT : POLLIN), 0 };
        ssize_t got;

        if (poll(&wait, 1, 2000) <= 0) {
            return 0;
        }
        got = out ? write(fd, bytes + done, n - done) : read(fd, bytes + done, n - done);
        if (got <= 0) {
            return 0;
        }
        done += (size_t)got;
    }
    return 1;
}

/* one turn of the card: the block's status */
static int cardTurn(struct LisaMachine *m, uint8_t *block, unsigned op)
{
    /* 15 December 2026: the process always takes LISACARD_FILES_BYTES (lisacard.h); a file-service terminal
       (Lagoon's tool) says at the run call (its second argument) that its block is that long, any other has
       zeros in the extension's place and gets back only its own block */
    static uint8_t out[LISACARD_FILES_BYTES], back[LISACARD_FILES_BYTES];
    static uint32_t bytes = LISACARD_BYTES;
    uint32_t offset;

    blockPutLong(block, 40, 0);
    blockPutLong(block, 44, 0);
    if (card_pid <= 0) {
        return -5;
    }
    if (op == 4 && blockLong(block, 16) == LISACARD_END) {
        cardStop();
        return 0;
    }
    if (op == 2) {
        bytes = blockLong(block, 20) >= LISACARD_FILES_BYTES ? LISACARD_FILES_BYTES : LISACARD_BYTES;
    }
    if (m->card_block == 0 || !lisaGuestSpan(m, m->card_block, bytes, 1, &offset)) {
        cardStop();
        blockPutLong(block, 40, 0xffffffffu);
        blockPutLong(block, 44, (uint32_t)-1001);       /* a bad address, as an image answers it */
        return 0;
    }
    memcpy(out, m->ram + offset, bytes);
    memset(out + bytes, 0, sizeof(out) - bytes);
    if (!cardBytes(card_to, out, sizeof(out), 1) || !cardBytes(card_from, back, sizeof(back), 0)) {
        fprintf(stderr, "lisarun: card: the card's process did not answer the turn\n");
        cardStop();
        return -6;
    }
    memcpy(m->ram + offset, back, bytes);
    blockPutLong(block, 44, LISACARD_ASK_EXCHANGE);
    return 1;
}

static uint32_t netState(struct LisaMachine *m, uint8_t *hwaddr)
{
    (void)m;
    if (net_tx == 0 || net_rx < 0) {
        return 0;
    }
    memcpy(hwaddr, net_hwaddr, 6);
    return LISACARD_H_NET | LISACARD_H_LINK;
}

static uint32_t netRecv(struct LisaMachine *m, uint8_t *frame, uint32_t max)
{
    (void)m;
    for (;;) {
        struct stat st;
        uint8_t head[2];
        uint32_t len;

        if (net_rx < 0 || fstat(net_rx, &st) != 0 || st.st_size < net_rx_at + 2 ||
                pread(net_rx, head, 2, net_rx_at) != 2) {
            return 0;
        }
        len = (uint32_t)head[0] << 8 | head[1];
        if (st.st_size < net_rx_at + 2 + (off_t)len) {
            return 0;           /* the frame is still being written */
        }
        if (len < 14 || len > max || pread(net_rx, frame, len, net_rx_at + 2) != (ssize_t)len) {
            net_rx_at += 2 + (off_t)len;
            continue;
        }
        net_rx_at += 2 + (off_t)len;
        if ((frame[0] & 1) != 0 || memcmp(frame, net_hwaddr, 6) == 0) {
            return len;         /* ours, or to everybody or a group */
        }
    }
}

static int netSend(struct LisaMachine *m, const uint8_t *frame, uint32_t len)
{
    uint8_t head[2] = { (uint8_t)(len >> 8), (uint8_t)len };

    (void)m;
    if (net_tx == 0) {
        return 0;
    }
    fwrite(head, 1, 2, net_tx);
    fwrite(frame, 1, len, net_tx);
    fflush(net_tx);
    return 1;
}

static int netOpen(const char *base)
{
    char name[1024];

    snprintf(name, sizeof(name), "%s.tx", base);
    net_tx = fopen(name, "ab");
    snprintf(name, sizeof(name), "%s.rx", base);
    net_rx = open(name, O_RDONLY | O_CREAT, 0644);
    if (net_tx == 0 || net_rx < 0) {
        return 0;
    }
    net_rx_at = lseek(net_rx, 0, SEEK_END);     /* from now on, as the kernel's test bed reads its own */
    return 1;
}

/* --serial-b: the Lisa's Serial B on a host terminal (above) */
static int ser_fd = -1;
static int ser_hold = -1;              /* a pty's other side, held open so that reads see no hang-up */
static uint8_t ser_in[512], ser_out[4096];
static size_t ser_in_at, ser_in_n, ser_out_n;
static unsigned long ser_bytes_in, ser_bytes_out;

static void serTransmit(struct LisaScc *scc, int channel, uint8_t byte)
{
    (void)scc;
    if (channel == LISA_SCC_B && ser_out_n < sizeof(ser_out)) {
        ser_out[ser_out_n++] = byte;
    }
}

static void serRaw(int fd, unsigned baud)
{
    struct termios t;

    if (tcgetattr(fd, &t) == 0) {
        cfmakeraw(&t);
        t.c_cflag |= CLOCAL | CREAD;
        cfsetspeed(&t, baud == 9600 ? B9600 : baud == 4800 ? B4800 : baud == 2400 ? B2400 :
                   baud == 1200 ? B1200 : baud == 38400 ? B38400 : B19200);
        tcsetattr(fd, TCSANOW, &t);
    }
}

static int serOpen(const char *what, unsigned baud)
{
    if (!strcmp(what, "pty")) {
        const char *name;

        ser_fd = posix_openpt(O_RDWR | O_NOCTTY);
        if (ser_fd < 0 || grantpt(ser_fd) || unlockpt(ser_fd) || (name = ptsname(ser_fd)) == 0) {
            return 0;
        }
        ser_hold = open(name, O_RDWR | O_NOCTTY);
        if (ser_hold >= 0) {
            serRaw(ser_hold, baud);
        }
        printf("lisarun: Serial B is %s\n", name);
        fflush(stdout);
    } else {
        ser_fd = open(what, O_RDWR | O_NOCTTY);
        if (ser_fd < 0) {
            return 0;
        }
        serRaw(ser_fd, baud);
    }
    fcntl(ser_fd, F_SETFL, fcntl(ser_fd, F_GETFL) | O_NONBLOCK);
    return 1;
}

/* one byte to Serial B's receiver, if one is waiting and the SCC has room */
static void serFeed(struct LisaMachine *m)
{
    if (ser_in_at == ser_in_n) {
        ssize_t n = read(ser_fd, ser_in, sizeof(ser_in));

        ser_in_at = 0;
        ser_in_n = n > 0 ? (size_t)n : 0;
    }
    if (ser_in_at < ser_in_n && lisaSccReceive(&m->scc, LISA_SCC_B, ser_in[ser_in_at])) {
        ser_in_at++;
        ser_bytes_in++;
    }
}

static void serFlush(void)
{
    size_t at = 0;

    while (at < ser_out_n) {
        ssize_t n = write(ser_fd, ser_out + at, ser_out_n - at);

        if (n <= 0) {
            break;                      /* nobody reads the other side: the bytes are lost, as on a line */
        }
        at += (size_t)n;
    }
    ser_bytes_out += ser_out_n;
    ser_out_n = 0;
}

static int nativeStandIn(struct LisaMachine *m, uint8_t *block)
{
    static uint32_t loaded;
    const uint32_t handle = 0x0101;
    unsigned op = (unsigned)block[4] << 8 | block[5];
    int status = 0;

    if (blockLong(block, 0) != 0x4136384eu) {
        status = -1;
    } else if (op == 1 && blockLong(block, 16) == LISACARD_ROM) {       /* the network card's program */
        if (card_command == 0) {
            status = -8;
        } else if (!cardStart()) {
            status = -3;
        } else {
            blockPutLong(block, 8, CARD_HANDLE);
        }
    } else if ((op == 2 || op == 4) && blockLong(block, 8) == CARD_HANDLE) {
        status = cardTurn(m, block, op);
    } else if (op == 3 && blockLong(block, 8) == CARD_HANDLE) {
        cardStop();
    } else if (op == 0) {           /* info: the version, images loaded, their bytes; calls are on */
        blockPutLong(block, 16, 3);
        blockPutLong(block, 20, loaded);
        blockPutLong(block, 24, 0);
        blockPutLong(block, 40, 0);
        blockPutLong(block, 44, 1);
    } else if (op == 1) {           /* load: the image's header must be an image's */
        uint8_t header[32];

        if (!lisaGuestCopy(m, blockLong(block, 16), header, sizeof(header), 0)) {
            fprintf(stderr, "lisarun: native: no image to load at %08x\n", (unsigned)blockLong(block, 16));
            status = -8;
        } else if (blockLong(header, 0) != 0x41363841u || blockLong(block, 20) < sizeof(header)) {
            status = -4;
        } else {
            loaded++;
            blockPutLong(block, 8, handle);
            fprintf(stderr, "lisarun: native: an image of %u bytes loaded (the stand-in runs in its place)\n",
                    (unsigned)blockLong(block, 20));
        }
    } else if (op == 2) {           /* call */
        if (blockLong(block, 8) != handle || loaded == 0) {
            status = -5;
        } else {
            uint32_t width = blockLong(block, 20) & 0xffffu;
            uint32_t height = blockLong(block, 20) >> 16;
            uint64_t result = (uint64_t)(int64_t)-1000;     /* a selector not known */
            struct timespec t0, t1;
            uint32_t offset;

            clock_gettime(CLOCK_MONOTONIC, &t0);
            if (blockLong(block, 12) == 1) {
                result = (uint64_t)(int64_t)-1001;          /* a bad address */
                if (width != 0 && (width & 7u) == 0 && height != 0 &&
                        lisaGuestSpan(m, blockLong(block, 16), width / 8 * height, 1, &offset)) {
                    mandRows(m->ram + offset, width, height, (int32_t)blockLong(block, 24),
                             (int32_t)blockLong(block, 28), (int32_t)blockLong(block, 32), blockLong(block, 36));
                    result = 0;
                }
            } else if (blockLong(block, 12) == 2) {         /* 15 December 2026: a byte a pixel, for colour */
                result = (uint64_t)(int64_t)-1001;
                if (width != 0 && height != 0 &&
                        lisaGuestSpan(m, blockLong(block, 16), width * height, 1, &offset)) {
                    mandCounts(m->ram + offset, width, height, (int32_t)blockLong(block, 24),
                               (int32_t)blockLong(block, 28), (int32_t)blockLong(block, 32), blockLong(block, 36));
                    result = 0;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            blockPutLong(block, 40, (uint32_t)(result >> 32));
            blockPutLong(block, 44, (uint32_t)result);
            blockPutLong(block, 48, (uint32_t)((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000));
        }
    } else if (op == 3) {           /* free */
        if (blockLong(block, 8) != handle || loaded == 0) {
            status = -5;
        } else {
            loaded--;
        }
    } else {
        status = -2;
    }
    block[6] = (uint8_t)((unsigned)status >> 8);
    block[7] = (uint8_t)status;
    return status;
}

/* 15 December 2026: LISA_CALL_ZONE (lisa_board.h, level 7) with --date now: the host's own zone, summer time
 * included, in minutes east of UTC */
static int hostZone(struct LisaMachine *m)
{
    time_t host = time(0);
    struct tm local;

    (void)m;
    localtime_r(&host, &local);
    return (int)(local.tm_gmtoff / 60);
}

/* --fujinet: the host's time for the card (struct LisaMachine, unix_time) */
static uint32_t hostUnixTime(struct LisaMachine *m)
{
    time_t now = time(0);

    (void)m;
    return now > 0 && (uint64_t)now <= 0xffffffffu ? (uint32_t)now : 0;
}

/* --fujinet: the Lisa's time in microseconds, the clock lisaSerialTick paces Serial B's bytes by */
static uint64_t machineMicros(const struct LisaMachine *m)
{
    return m->cycles / LISA_CPU_HZ * 1000000u + m->cycles % LISA_CPU_HZ * 1000000u / LISA_CPU_HZ;
}

int main(int argc, char **argv)
{
    static struct KeyPress keys[16];
    static struct Click clicks[16];
    int nkeys = 0, nclicks = 0;
    const char *profile_path = 0;
    uint32_t profile_blocks = LISA_PROFILE_BLOCKS_5MB;
    const char *pm_path = 0;
    const char *date = 0;
    unsigned cpu = 68000;
    unsigned ram_mb = LISA_RAM_MAX >> 20;
    int cpu_compat = 0;
    uint8_t *profile_file = 0;
    size_t profile_size = 0;
    int floppy_ro = 0;
    int drive_400k = 0;
    const char *save_path = 0;
    static uint8_t hi[8192], lo[8192], rom[16384], io[4096], vs[256];
    static struct LisaMachine m;
    static uint8_t prom[256];
    static uint8_t *disks[8];
    static uint32_t disk_sizes[8];
    static int disk_sides[8];
    static uint8_t *disk_datas[8], *disk_tagss[8];
    int ndisks = 0, next_disk = 0;
    uint64_t eject_seen = 0;
    uint8_t *disk = 0;
    const char *hi_path = 0, *lo_path = 0, *io_path = 0, *vs_path = 0, *screen = "lisa-screen.pbm";
    int vs_from_env = 0;
    const char *prom_path = 0, *floppy_paths[8];
    double seconds = 5, speed = 1, every = 0, insert_at = 0;
    uint64_t next_shot = 0;
    size_t floppy_size = 0;
    int shot = 0;
    uint8_t *ram;
    int i;
    uint64_t total;
    uint32_t speed_asks = 0, pace_asks = 0;
    long ram_speed = 0, disk_speed = 0;
    struct LisaScript *script = 0;
    const char *net_base = 0;
    const char *serial_b = 0;
    unsigned serial_baud = 19200;
    int fujinet = 0, fujinet_fast = 0;
    uint64_t sb_busy = 0, sb_busy_ns = 0, sb_first = 0, sb_last = 0;    /* --fujinet: the time bytes waited for the Lisa */
    uint32_t sb_hash = 2166136261u;                     /* --fujinet: FNV-1a of the bytes put into its receiver */
    uint8_t *media = 0;
    int seconds_given = 0, status = 0, native_on = 0, stock = 0, fpga_desktop = 0;
    unsigned desk_w = 0, desk_h = 0;
    int desk_tall = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--hi") && i + 1 < argc) {
            hi_path = argv[++i];
        } else if (!strcmp(argv[i], "--lo") && i + 1 < argc) {
            lo_path = argv[++i];
        } else if (!strcmp(argv[i], "--io") && i + 1 < argc) {
            io_path = argv[++i];
        } else if (!strcmp(argv[i], "--vsrom") && i + 1 < argc) {
            vs_path = argv[++i];
        } else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
            seconds = atof(argv[++i]);
            seconds_given = 1;
        } else if (!strcmp(argv[i], "--screen") && i + 1 < argc) {
            screen = argv[++i];
        } else if (!strcmp(argv[i], "--trace") && i + 1 < argc) {
            trace_left = atol(argv[++i]);
        } else if (!strcmp(argv[i], "--speed") && i + 1 < argc) {
            speed = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--ram-speed") && i + 1 < argc) {
            ram_speed = paceWord(argv[++i]);
        } else if (!strcmp(argv[i], "--disk-speed") && i + 1 < argc) {
            disk_speed = paceWord(argv[++i]);
        } else if (!strcmp(argv[i], "--prom") && i + 1 < argc) {
            prom_path = argv[++i];
        } else if (!strcmp(argv[i], "--floppy") && i + 1 < argc && ndisks < 8) {
            floppy_paths[ndisks++] = argv[++i];
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc && nkeys < 16) {
            if (!parseKey(argv[++i], &keys[nkeys++])) {
                fprintf(stderr, "lisarun: --key S:CODE[+CODE...]\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--click") && i + 1 < argc && nclicks < 16) {
            if (!parseClick(argv[++i], &clicks[nclicks++])) {
                fprintf(stderr, "lisarun: --click S:X,Y\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--profile") && i + 1 < argc) {
            profile_path = argv[++i];
        } else if (!strcmp(argv[i], "--profile-size") && i + 1 < argc) {
            unsigned megabytes = (unsigned)atoi(argv[++i]);

            profile_blocks = LISA_PROFILE_BLOCKS_FOR(megabytes);
            if (profile_blocks == 0) {
                fprintf(stderr, "lisarun: --profile-size is 5, 10, 15, or 16 to %d (MB; above 15 for a Lisa OS "
                        "with the bigdisk driver)\n", LISA_PROFILE_MB_BIG);
                return 2;
            }
        } else if (!strcmp(argv[i], "--cpu") && i + 1 < argc) {
            cpu = (unsigned)atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--ram") && i + 1 < argc) {
            ram_mb = (unsigned)atoi(argv[++i]);
            if (ram_mb < LISA_RAM_MAX >> 20 || ram_mb > LISA_RAM_LIMIT >> 20) {
                fprintf(stderr, "lisarun: --ram %s: megabytes, %u to %u\n", argv[i], LISA_RAM_MAX >> 20,
                        LISA_RAM_LIMIT >> 20);
                return 2;
            }
        } else if (!strcmp(argv[i], "--date") && i + 1 < argc) {
            date = argv[++i];
        } else if (!strcmp(argv[i], "--years") && i + 1 < argc) {
            i++;
            if (lisaDateYearsWord(argv[i]) < 0) {
                fprintf(stderr, "lisarun: --years real, --years stand-in or --years YYYY (%d to %d)\n",
                        LISA_YEARS_FIRST, LISA_YEARS_FIRST_MAX);
                return 2;
            }
            lisaDateRealYears(lisaDateYearsWord(argv[i]));
        } else if (!strcmp(argv[i], "--pm") && i + 1 < argc) {
            pm_path = argv[++i];
        } else if (!strcmp(argv[i], "--rom-watch") && i + 1 < argc) {
            rom_watch = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--cpu-compat")) {
            cpu_compat = LISA_COMPAT_ALL;
        } else if (!strncmp(argv[i], "--cpu-compat=", 13)) {
            /* a list: frames, sr, loader (the frames until the kernel takes the bus error vector) */
            const char *c = argv[i] + 13;

            cpu_compat = 0;
            while (*c) {
                size_t n = strcspn(c, ",");

                if (n == 6 && !strncmp(c, "frames", 6)) {
                    cpu_compat |= LISA_COMPAT_FRAMES;
                } else if (n == 2 && !strncmp(c, "sr", 2)) {
                    cpu_compat |= LISA_COMPAT_SR;
                } else if (n == 6 && !strncmp(c, "loader", 6)) {
                    cpu_compat |= LISA_COMPAT_LOADER;
                } else {
                    fprintf(stderr, "lisarun: --cpu-compat=frames,sr,loader (any of them)\n");
                    return 2;
                }
                c += n + (c[n] == ',');
            }
        } else if (!strcmp(argv[i], "--vector-watch") && i + 1 < argc) {
            vector_watch = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--halt-watch") && i + 1 < argc) {
            halt_watch = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--floppy-ro")) {
            floppy_ro = 1;
        } else if (!strcmp(argv[i], "--drive-400k")) {
            drive_400k = 1;
        } else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
            script = lisaScriptLoad(argv[++i]);
            if (!script) {
                return 2;
            }
        } else if (!strcmp(argv[i], "--save") && i + 1 < argc) {
            save_path = argv[++i];
        } else if (!strcmp(argv[i], "--insert-at") && i + 1 < argc) {
            insert_at = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--every") && i + 1 < argc) {
            every = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--log")) {
            log_on = 1;
        } else if (!strcmp(argv[i], "--stock")) {
            stock = 1;
        } else if (!strcmp(argv[i], "--fpga-desktop")) {
            stock = 1;
            fpga_desktop = 1;
        } else if (!strcmp(argv[i], "--desktop") && i + 1 < argc) {
            const char *shape = strchr(argv[i + 1], ',');

            if (sscanf(argv[++i], "%ux%u", &desk_w, &desk_h) != 2 || (shape && strcmp(shape, ",tall") &&
                strcmp(shape, ",square"))) {
                fprintf(stderr, "lisarun: --desktop takes WIDTHxHEIGHT, as in 1024x768, or WIDTHxHEIGHT,tall for "
                        "pixels of the Lisa's shape, as in 1024x512,tall\n");
                return 2;
            }
            desk_tall = shape && !strcmp(shape, ",tall");
        } else if (!strcmp(argv[i], "--native")) {
            native_on = 1;
        } else if (!strcmp(argv[i], "--card") && i + 1 < argc) {
            card_command = argv[++i];
            native_on = 1;
        } else if (!strcmp(argv[i], "--net") && i + 1 < argc) {
            net_base = argv[++i];
        } else if (!strcmp(argv[i], "--serial-b") && i + 1 < argc) {
            serial_b = argv[++i];
        } else if (!strcmp(argv[i], "--serial-baud") && i + 1 < argc) {
            serial_baud = (unsigned)atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--fujinet")) {
            fujinet = 1;
        } else if (!strcmp(argv[i], "--serialb") && i + 1 < argc && (!strcmp(argv[i + 1], "fast") ||
                   !strcmp(argv[i + 1], "wire"))) {
            fujinet = 1;
            fujinet_fast = !strcmp(argv[++i], "fast");
        } else {
            fprintf(stderr, "lisarun: unknown argument %s\n", argv[i]);
            return 2;
        }
    }
    if (ram_speed < 0 || disk_speed < 0) {
        fprintf(stderr, "lisarun: --ram-speed and --disk-speed take 1 or more (times the Lisa's own) or max\n");
        return 2;
    }
    if (!hi_path || !lo_path || load(hi_path, hi, sizeof(hi)) || load(lo_path, lo, sizeof(lo))) {
        fprintf(stderr, "usage: lisarun --hi HI --lo LO [--io IOROM] [--vsrom VSROM] [--seconds S]\n");
        fprintf(stderr, "       [--native] [--card COMMAND] [--net BASE] [--serial-b pty|DEVICE] [--serial-baud N]\n");
        fprintf(stderr, "       [--fujinet] [--serialb fast|wire] (with --card: Serial B is the card's FujiNet; fast: as\n");
        fprintf(stderr, "       fast as the Lisa takes its bytes, wire (as --fujinet): at the rate the Lisa sets)\n");
        fprintf(stderr, "       [--speed X] [--ram-speed X|max] [--disk-speed X|max] [--drive-400k]\n");
        fprintf(stderr, "       [--stock | --fpga-desktop] [--desktop WxH[,tall]] (--fpga-desktop: --stock as the\n");
        fprintf(stderr, "       owner's LisaFPGA with its larger screen: no probe, its signature and four words)\n");
        return 2;
    }
    for (i = 0; i < 8192; i++) {
        rom[2 * i] = hi[i];
        rom[2 * i + 1] = lo[i];
    }
    if (io_path && load(io_path, io, sizeof(io))) {
        return 2;
    }
    if (!vs_path) {
        const char *given = getenv("LISA_VSROM");

        if (given && given[0]) {    /* build-lisa-os.sh --vsrom: every run of a build is the same Lisa */
            vs_path = given;
            vs_from_env = 1;
            fprintf(stderr, "lisarun: the video state ROM, and with it the serial number, from LISA_VSROM\n");
        }
    }
    if (vs_path && load(vs_path, vs, sizeof(vs))) {
        return 2;
    }
    if (fujinet && serial_b != 0) {
        fprintf(stderr, "lisarun: --fujinet and --serial-b both want Serial B: give one of them\n");
        return 2;
    }
    if (fujinet && card_command == 0) {
        fprintf(stderr, "lisarun: --fujinet is the card's FujiNet: it needs --card COMMAND\n");
        return 2;
    }
    if (stock && (ram_mb != LISA_RAM_MAX >> 20 || cpu != 68000 || native_on)) {
        fprintf(stderr, "lisarun: --stock is a Lisa as Apple made it: not with --ram, --cpu, --native, --card or --net\n");
        return 2;
    }
    /* 15 December 2026: and the host's own card's block after the Lisa's RAM (lisacard.h, LISACARD_SERVICE) */
    ram = calloc(1, ((size_t)ram_mb << 20) + LISACARD_SERVICE_BYTES);
    if (!ram) {
        return 1;
    }
    lisaInit(&m, ram, rom, io_path ? io : 0, vs_path ? vs : 0);
    /* 16 December 2026: a VSROM that gives no serial number leaves the made-up one, and whatever Apple's
     * protection ties would be tied to that and not to the ROM's Lisa: said loudly, and fatal for a build's
     * runs (LISA_VSROM) */
    if (vs_path) {
        long sn = lisaVideoSerialNumber(&m.video);

        if (!m.video.serial_from_rom) {
            fprintf(stderr, "lisarun: WARNING: the video state ROM %s gives no serial number (its frame or its"
                    " serial blocks are not a VSROM's); this Lisa has the made-up number %03ld-%05ld\n", vs_path,
                    sn / 100000, sn % 100000);
            if (vs_from_env) {
                fprintf(stderr, "lisarun: a build as that Lisa (LISA_VSROM) cannot go on\n");
                return 2;
            }
        } else {
            fprintf(stderr, "lisarun: the serial number from the video state ROM: %03ld-%05ld (Lisa OS's %ld)\n",
                    sn / 100000, sn % 100000, (sn / 100000) << 16 | (sn % 100000));
        }
    }
    m.fdc.drive.one_side = (uint8_t)drive_400k;
    m.stock = (uint8_t)stock;
    m.fpga_desktop = (uint8_t)fpga_desktop;
    /* 15 December 2026: the colour plane (lisa_board.h, LISA_CALL_COLOUR), offered unless --stock; the script's
     * cshot shows it */
    if (!stock) {
        static uint32_t colour[LISA_COLOUR_BYTES / 4];

        lisaSetColour(&m, colour, sizeof(colour));
    }
    if (desk_w != 0 && !lisaSetDesktop(&m, desk_w, desk_h, desk_tall)) {
        fprintf(stderr, "lisarun: --desktop %ux%u is not on offer: the width must be a multiple of 16 from 736 to 2048,\n"
                "  the height 365 to 1536, and the screen at most %u bytes (1024x768 is 98304).\n"
                "  Not with plain --stock: --fpga-desktop is the stock Lisa that has one (the LisaFPGA)\n", desk_w, desk_h, LISA_DESKTOP_MAX_BYTES);
        return 2;
    }
    if (ram_mb != LISA_RAM_MAX >> 20) {
        lisaSetRamSize(&m, ram_mb);
        fprintf(stderr, "lisarun: %u MB of memory; the boot ROM and Apple's Lisa OS see 2 MB of it\n", ram_mb);
    }
    m.log = logLine;
    m.on_instruction = onInstruction;
    if (prom_path) {
        if (load(prom_path, prom, sizeof(prom))) {
            return 2;
        }
        lisaFdcSetProm(&m.fdc, prom);
    }
    for (i = 0; i < ndisks; i++) {
        FILE *f;
        int j;

        for (j = 0; j < i && strcmp(floppy_paths[j], floppy_paths[i]); j++) {
        }
        if (j < i) {
            /* the same disk again: the same copy, with what was written to it */
            disks[i] = disks[j];
            disk_sizes[i] = disk_sizes[j];
            disk_sides[i] = disk_sides[j];
            disk_datas[i] = disk_datas[j];
            disk_tagss[i] = disk_tagss[j];
            continue;
        }
        f = fopen(floppy_paths[i], "rb");
        disks[i] = malloc(900000);
        if (!f || !disks[i]) {
            perror(floppy_paths[i]);
            return 2;
        }
        disk_sizes[i] = (uint32_t)fread(disks[i], 1, 900000, f);
        fclose(f);
        disk_sides[i] = lisaSonyImage(disks[i], disk_sizes[i], &disk_datas[i], &disk_tagss[i]);
        if (!disk_sides[i]) {
            fprintf(stderr, "lisarun: %s is not a 400 or 800 KB disk image\n", floppy_paths[i]);
            return 2;
        }
    }
    if (ndisks) {
        disk = disks[0];
        floppy_size = disk_sizes[0];
    }
    if (ndisks && insert_at <= 0) {
        lisaSonyInsert(&m.fdc.drive, disk_datas[0], disk_tagss[0], disk_sides[0], !floppy_ro);
        next_disk = 1;
    }
    if (profile_path) {
        FILE *f = fopen(profile_path, "rb");
        uint8_t *data, *tags;
        uint32_t blocks;

        if (f) {
            fseek(f, 0, SEEK_END);
            profile_size = (size_t)ftell(f);
            fseek(f, 0, SEEK_SET);
            profile_file = malloc(profile_size);
            if (!profile_file || fread(profile_file, 1, profile_size, f) != profile_size) {
                fprintf(stderr, "lisarun: cannot read %s\n", profile_path);
                return 2;
            }
            fclose(f);
        } else {
            profile_size = 84 + (size_t)profile_blocks * (512 + LISA_PROFILE_TAG);
            profile_file = calloc(1, profile_size);
            if (!profile_file) {
                return 1;
            }
            lisaProfileHeader(profile_file, profile_blocks);
        }
        if (!lisaProfileImage(profile_file, (uint32_t)profile_size, &data, &tags, &blocks)) {
            fprintf(stderr, "lisarun: %s is not a ProFile image (DiskCopy 4.2, 532-byte blocks)\n", profile_path);
            return 2;
        }
        lisaProfileAttach(&m.profile, data, tags, blocks);
    }
    if (pm_path) {
        FILE *f = fopen(pm_path, "rb");

        if (f) {
            if (fread(&m.fdc.ram[LISA_PM_OFFSET], 1, LISA_PM_SIZE, f) != LISA_PM_SIZE) {
                fprintf(stderr, "lisarun: %s is short; parameter memory left as it was\n", pm_path);
            }
            fclose(f);
        }
    }
    if (cpu != 68000) {
        if (!lisaSetCpu(&m, cpu)) {
            fprintf(stderr, "lisarun: --cpu %u: 68000, 68010, 68020 or 68030\n", cpu);
            return 2;
        }
        lisaSetCpuCompat(&m, cpu_compat);
        fprintf(stderr, "lisarun: a %u in the 68000's place%s%s%s\n", cpu,
                cpu_compat & LISA_COMPAT_LOADER ?
                ", with the 68000's exception frames until the kernel takes the bus error vector" :
                cpu_compat & LISA_COMPAT_FRAMES ? ", with the 68000's exception frames" : "",
                cpu_compat & LISA_COMPAT_SR ? ", MOVE from SR in user mode" : "",
                cpu_compat ? "" : ", as it is");
    }
    if (date) {
        int64_t t;
        unsigned nibble, day, hour, minute, second;

        if (!strcmp(date, "now")) {
            time_t host = time(0);
            struct tm local;

            localtime_r(&host, &local);
            t = lisaDateSeconds(local.tm_year + 1900, (unsigned)local.tm_mon + 1, (unsigned)local.tm_mday,
                                (unsigned)local.tm_hour, (unsigned)local.tm_min, (unsigned)local.tm_sec);
            /* a Lisa OS built for sixteen years that today is not in (built ahead, for the years after 2036) is
             * given the same day and time in the first of its years, so that the builds' own runs can be made */
            if (lisaDateRealYearsOn() && (local.tm_year + 1900 < lisaDateRealYearsOn() ||
                                          local.tm_year + 1900 > lisaDateRealYearsOn() + 15)) {
                unsigned mday = local.tm_mon == 1 && local.tm_mday == 29 ? 28 : (unsigned)local.tm_mday;

                t = lisaDateSeconds(lisaDateRealYearsOn(), (unsigned)local.tm_mon + 1, mday, (unsigned)local.tm_hour,
                                    (unsigned)local.tm_min, (unsigned)local.tm_sec);
                fprintf(stderr, "lisarun: --date now: today is outside %d-%d, so the Lisa is given today's day in %d\n",
                        lisaDateRealYearsOn(), lisaDateRealYearsOn() + 15, lisaDateRealYearsOn());
            }
        } else {
            t = lisaDateParse(date, 0);
        }
        if (t <= 0 || !lisaDateToClock(t, &nibble, &day, &hour, &minute, &second)) {
            if (lisaDateRealYearsOn()) {
                fprintf(stderr, "lisarun: --date %s: with these --years, a date in %d-%d\n", date,
                        lisaDateRealYearsOn(), lisaDateRealYearsOn() + 15);
            } else {
                fprintf(stderr, "lisarun: --date %s: give YYYY-MM-DD or YYYY-MM-DDTHH:MM, 1981 or later\n", date);
            }
            return 2;
        }
        lisaCopsSetClock(&m.cops, nibble, day, hour, minute, second);
        if (lisaDateRealYearsOn()) {
            unsigned first = (unsigned)lisaDateRealYearsOn();

            fprintf(stderr, "lisarun: the clock at %u, day %u, %02u:%02u:%02u (--years: %u-%u)\n",
                    first + (nibble + 16 - (first - 1980) % 16) % 16, day, hour, minute, second, first, first + 15);
        } else {
            fprintf(stderr, "lisarun: the clock at %u, day %u, %02u:%02u:%02u (the stand-in for %s)\n", 1980 + nibble,
                    day, hour, minute, second, date);
        }
    }
    lisaReset(&m);
    lisaSetSpeed(&m, (uint32_t)(speed * 16));
    m.speed_wanted = m.speed16;
    lisaSetRamSpeed(&m, (uint32_t)ram_speed);
    lisaProfileSetSpeed(&m.profile, (uint32_t)disk_speed);
    if (ram_speed != 0 || disk_speed != 0) {
        fprintf(stderr, "lisarun: the memory at %u/16 of the Lisa's own, the ProFile at %u/16 of its own "
                "(0: no limit)\n", (unsigned)m.ram16, (unsigned)m.profile.speed16);
    }
    m.host_kind = LISA_HOST_PC;
    if (date != 0 && !strcmp(date, "now")) {
        m.zone = hostZone;          /* the clock is the host's local time, so the host's zone is the Lisa's */
    }
    m.host_name = "lisarun on a PC";
    m.host_version = "lisarun";
    if (net_base != 0 && !netOpen(net_base)) {
        fprintf(stderr, "lisarun: --net: %s.tx and %s.rx cannot be opened\n", net_base, net_base);
        return 1;
    }
    if (card_command != 0) {
        m.host_card = (uint16_t)(LISA_CARD_PROGRAM | (net_base != 0 ? LISA_CARD_NET : 0));
    }
    if (card_command != 0 || net_base != 0) {   /* 15 December 2026: --net alone gives frames (LISA_CALL_FRAME) */
        m.net_state = netState;
        m.net_recv = netRecv;
        m.net_send = netSend;
    }
    if (native_on) {
        m.native = nativeStandIn;
        m.host_native = 1;
        m.service_room = 1;     /* LisaTCP's exchange call (lisa_board.h, LISA_CALL_LTCP) with --card */
    }
    if (serial_b != 0) {
        if (serial_baud < 300 || serial_baud > 38400 || !serOpen(serial_b, serial_baud)) {
            fprintf(stderr, "lisarun: --serial-b %s cannot be opened (or --serial-baud is not 300 to 38400)\n",
                    serial_b);
            return 1;
        }
        m.scc.transmit = serTransmit;
    }
    if (fujinet) {
        media = malloc(LISA_MEDIA_MIN);
        if (media == 0) {
            return 1;
        }
        m.media_mem = media;
        m.media_max = LISA_MEDIA_MIN;
        m.unix_time = hostUnixTime;
        m.serialb_fujinet = 1;
        m.serialb_fast = (uint8_t)fujinet_fast;
        lisaSerialTick(&m, machineMicros(&m));
        fprintf(stderr, "lisarun: Serial B is the card's FujiNet (M: diskettes of up to %u bytes, in memory), %s\n",
                (unsigned)LISA_MEDIA_MIN, fujinet_fast ? "as fast as the Lisa takes its bytes (--serialb fast)" :
                "at the rate the Lisa sets");
    }
    if (script && !seconds_given) {
        seconds = 3600;
    }
    total = (uint64_t)(seconds * LISA_CPU_HZ);
    next_shot = (uint64_t)(every * LISA_CPU_HZ);
    while (m.cycles < total) {
        if (ser_fd >= 0) {
            /* 10 ms of the Lisa's time in steps of one character's time (ten bits), a byte offered at each */
            uint32_t step = LISA_CPU_HZ * 10u / serial_baud, done;

            for (done = 0; done < LISA_CPU_HZ / 100; done += step) {
                serFeed(&m);
                lisaRun(&m, step);
            }
            serFlush();
        } else if (fujinet) {
            /* 10 ms of the Lisa's time in steps of one character's time at the rate the Lisa has set (9600 baud
               if none), Serial B's FujiNet looked at before each by the Lisa's own clock: the pace its driver
               sees, however fast lisarun runs. With --serialb fast, steps of a millisecond of the Lisa's time, each
               with a look at the card (by the wall clock, below). The time
               the ring to the Lisa had bytes in it is counted (in the Lisa's time and lisarun's own), and the bytes
               put into the receiver hashed, to compare the two paces */
            uint32_t step, done;

            for (done = 0; done < LISA_CPU_HZ / 100; done += step) {
                struct timespec t0, t1;
                uint32_t head = m.serialb_lisa_head, out = m.serialb_out;
                int busy;

                lisaSerialTick(&m, machineMicros(&m));
                /* fast (lisa.serialb=fast): lisaRun puts the bytes in itself, so a step is a millisecond, not a
                   character, with a look at the card after it (a turn at once on a request or MORE) */
                step = fujinet_fast ? LISA_CPU_HZ / 1000u :
                       (uint32_t)((uint64_t)LISA_CPU_HZ * lisaSerialByteUs(&m) / 1000000u);
                step = LISA_CPU_HZ / 100 - done < step ? LISA_CPU_HZ / 100 - done : step;
                busy = m.serialb_lisa_count != 0;
                if (busy) {
                    sb_first = sb_busy == 0 ? m.cycles : sb_first;
                    clock_gettime(CLOCK_MONOTONIC, &t0);
                }
                lisaRun(&m, step);
                /* what went in this step, from where the ring's head was (the card adds only at its tail) */
                for (; out != m.serialb_out; out++) {
                    sb_hash = (sb_hash ^ m.serialb_to_lisa[head]) * 16777619u;
                    head = (head + 1) % LISA_SERIALB_TO_LISA;
                }
                if (busy) {
                    clock_gettime(CLOCK_MONOTONIC, &t1);
                    sb_busy += step;
                    sb_busy_ns += (uint64_t)(t1.tv_sec - t0.tv_sec) * 1000000000u + (uint64_t)t1.tv_nsec - (uint64_t)t0.tv_nsec;
                    sb_last = m.cycles;
                }
                if (fujinet_fast && m.card_service) {
                    clock_gettime(CLOCK_MONOTONIC, &t1);
                    lisaCardIdle(&m, (uint32_t)(t1.tv_sec * 1000 + t1.tv_nsec / 1000000));
                }
            }
        } else {
            lisaRun(&m, LISA_CPU_HZ / 100);
        }
        if (m.card_service && !fujinet_fast) {     /* fast: looked at after each millisecond's step, above */
            struct timespec now_ts;

            clock_gettime(CLOCK_MONOTONIC, &now_ts);
            lisaCardIdle(&m, (uint32_t)(now_ts.tv_sec * 1000 + now_ts.tv_nsec / 1000000));
        }
        if (m.speed_asks != speed_asks) {
            /* a Lisa program asked for a speed through the information call (lisa_board.h); "the host's best"
               is 16 times the Lisa's here, where nothing keeps the Lisa to the wall clock */
            speed_asks = m.speed_asks;
            lisaSetSpeed(&m, m.speed_asked == 0 ? 256 : m.speed_asked > 256 ? 256 : m.speed_asked);
            m.speed_wanted = m.speed_asked == 0 ? 0 : m.speed16;
            fprintf(stderr, "lisarun: %.1f s: a Lisa program set the 68000's speed to %u/16 of the Lisa's own%s\n",
                    (double)m.cycles / LISA_CPU_HZ, (unsigned)m.speed16, m.speed_asked == 0 ? " (asked: the best)" : "");
        }
        if (m.pace_asks != pace_asks) {
            pace_asks = m.pace_asks;
            if (m.pace_waiting & LISA_PACE_RAM) {
                lisaSetRamSpeed(&m, m.ram_asked);
            }
            if (m.pace_waiting & LISA_PACE_DISK) {
                lisaProfileSetSpeed(&m.profile, m.disk_asked);
            }
            m.pace_waiting = 0;
            fprintf(stderr, "lisarun: %.1f s: a Lisa program set the memory to %u/16 of the Lisa's own and the ProFile "
                    "to %u/16 of its own (0: no limit)\n",
                    (double)m.cycles / LISA_CPU_HZ, (unsigned)m.ram16, (unsigned)m.profile.speed16);
        }
        for (i = 0; i < nkeys; i++) {
            struct KeyPress *k = &keys[i];
            double now = (double)m.cycles / LISA_CPU_HZ;
            int j;

            if (k->state == 0 && now >= k->at) {
                for (j = 0; j < k->n; j++) {
                    lisaCopsKey(&m.cops, k->code[j], 1);
                }
                k->state = 1;
            } else if (k->state == 1 && now >= k->at + 0.2) {
                for (j = k->n - 1; j >= 0; j--) {
                    lisaCopsKey(&m.cops, k->code[j], 0);
                }
                k->state = 2;
            }
        }
        for (i = 0; i < nclicks; i++) {
            stepClick(&m, &clicks[i], (double)m.cycles / LISA_CPU_HZ);
        }
        if (next_disk == 0 && ndisks && m.cycles >= (uint64_t)(insert_at * LISA_CPU_HZ)) {
            lisaSonyInsert(&m.fdc.drive, disk_datas[0], disk_tagss[0], disk_sides[0], !floppy_ro);
            next_disk = 1;
        } else if (next_disk > 0 && next_disk < ndisks && !m.fdc.drive.inserted) {
            if (!eject_seen) {
                eject_seen = m.cycles;
                printf("lisarun: disk %d ejected at %.1f s\n", next_disk, (double)m.cycles / LISA_CPU_HZ);
            } else if (m.cycles - eject_seen >= 2 * (uint64_t)LISA_CPU_HZ) {
                lisaSonyInsert(&m.fdc.drive, disk_datas[next_disk], disk_tagss[next_disk], disk_sides[next_disk], 1);
                printf("lisarun: disk %d in at %.1f s\n", next_disk + 1, (double)m.cycles / LISA_CPU_HZ);
                next_disk++;
                eject_seen = 0;
            }
        }
        if (script) {
            int r = lisaScriptStep(script, &m);

            if (r != 0) {
                status = r < 0;
                break;
            }
        }
        if (every > 0 && m.cycles >= next_shot) {
            char name[512];

            snprintf(name, sizeof(name), "%s.%03d.pbm", screen, shot++);
            writeScreen(&m, name);
            next_shot += (uint64_t)(every * LISA_CPU_HZ);
        }
    }
    if (script && m.cycles >= total) {
        fprintf(stderr, "lisarun: the script had not ended after %.0f s\n", seconds);
        status = 1;
    }
    writeScreen(&m, screen);
    if (script) {
        lisaScriptFinish(script, &m);
    }
    lisaSonyFlush(&m.fdc.drive);
    if (save_path && m.fdc.drive.changed) {
        FILE *f = fopen(save_path, "wb");

        if (f) {
            if (disk && disk[0] < 64 && disk[82] == 1) {
                lisaSonyDc42Checksums(disk);
            }
            fwrite(disk, 1, floppy_size, f);
            fclose(f);
        }
    }
    printf("lisarun: floppy %s\n", m.fdc.drive.changed ? "written to (in memory)" : "not written to");
    if (pm_path) {
        FILE *f = fopen(pm_path, "wb");

        if (!f || fwrite(&m.fdc.ram[LISA_PM_OFFSET], 1, LISA_PM_SIZE, f) != LISA_PM_SIZE) {
            fprintf(stderr, "lisarun: cannot write %s\n", pm_path);
        }
        if (f) {
            fclose(f);
        }
    }
    if (m.ram_size > LISA_RAM_MAX) {
        uint32_t page, used = 0, highest = 0;

        for (page = LISA_RAM_MAX >> 9; page < m.ram_size >> 9; page++) {
            uint32_t k;

            for (k = 0; k < 512 && ram[(page << 9) + k] == 0; k++) {
            }
            if (k < 512) {
                used++;
                highest = page;
            }
        }
        printf("lisarun: memory: %u MB, the wide mode %s (%u MB taken, split at page %u), "
               "%u of %u pages past 2 MB hold something",
               m.ram_size >> 20, m.mmu.wide ? "on" : "off", m.mmu.wide ? (LISA_RAM_MAX + m.mmu.taken) >> 20 : 2,
               m.mmu.split, used, (m.ram_size - LISA_RAM_MAX) >> 9);
        if (used != 0) {
            /* where the highest of them is, in megabytes of the memory itself: that the top of it is reached */
            printf(", the highest %.2f MB up", (double)((highest + 1) << 9) / (1024 * 1024));
        }
        printf("\n");
    }
    if (profile_path) {
        printf("lisarun: ProFile: %u blocks read, %u written\n", m.profile.reads, m.profile.writes);
        if (m.profile.changed) {
            FILE *f = fopen(profile_path, "wb");

            lisaSonyDc42Checksums(profile_file);
            if (!f || fwrite(profile_file, 1, profile_size, f) != profile_size) {
                fprintf(stderr, "lisarun: cannot write %s\n", profile_path);
            }
            if (f) {
                fclose(f);
            }
        }
    }
    if (vector_watch > 0) {
        unsigned v;

        for (v = 2; v < 16; v++) {
            if (vector_hits[v] != 0) {
                printf("lisarun: vector %u entered %u times, last from %06x at cycle %llu\n", v, vector_hits[v],
                       vector_last_from[v], (unsigned long long)vector_last_cycle[v]);
            }
        }
    }
    printf("lisarun: %.2f s emulated, PC %06x, SETUP %d, bus errors %u (last %06x), halt resets %u, 6504 cycles %llu, COPS commands %u\n",
           (double)m.cycles / LISA_CPU_HZ, lisaCpuPc(), m.mmu.setup, m.bus_errors, m.last_bus_error_address, m.halt_resets,
           (unsigned long long)m.fdc.cycles, m.cops.commands);
    if (ser_fd >= 0) {
        printf("lisarun: Serial B: %lu bytes in, %lu out\n", ser_bytes_in, ser_bytes_out);
    }
    if (fujinet) {
        printf("lisarun: Serial B's FujiNet: %u bytes from the Lisa, %u to it, %u lost; %u diskettes mounted\n",
               (unsigned)m.serialb_in, (unsigned)m.serialb_out, (unsigned)m.serialb_dropped,
               (unsigned)m.media_mounts);
        printf("lisarun: Serial B's FujiNet: bytes waited for the Lisa %.3f s of its time (%.3f s of lisarun's), between "
               "%.1f s and %.1f s; FNV-1a of those bytes %08x\n", (double)sb_busy / LISA_CPU_HZ, (double)sb_busy_ns / 1e9,
               (double)sb_first / LISA_CPU_HZ, (double)sb_last / LISA_CPU_HZ, (unsigned)sb_hash);
    }
    if (m.cops.clock_unset) {
        printf("lisarun: COPS clock: never set\n");
    } else {
        printf("lisarun: COPS clock: year bits %u, day %u, %02u:%02u:%02u; set by the Lisa %u times\n", m.cops.year,
               m.cops.day, m.cops.hour, m.cops.minute, m.cops.second, m.cops.clock_sets);
    }
    printf("lisarun: floppy: track %d, motor %d, sense reads", m.fdc.drive.track, m.fdc.drive.motor);
    for (i = 0; i < 16; i++) {
        printf(" %x:%u", i, m.fdc.sense_reads[i]);
    }
    printf("; strobes");
    for (i = 0; i < 16; i++) {
        printf(" %x:%u", i, m.fdc.strobes[i]);
    }
    printf("\n");
    printf("lisarun: floppy RAM:");
    for (i = 0; i < 0x40; i++) {
        printf("%s%02x", (i & 15) ? " " : "\n  ", m.fdc.ram[i]);
    }
    printf("\n");
    printf("lisarun: last PCs:");
    for (i = 0; i < 16; i++) {
        printf(" %06x", pc_ring[(pc_pos - 16 + i) & 63]);
    }
    printf("\n");
    cardStop();
    free(ram);
    free(media);
    return status;
}
