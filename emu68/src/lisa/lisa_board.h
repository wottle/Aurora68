/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_board.h — the Lisa 2/5 as one machine: the 68000 (Musashi), the MMU, RAM, the boot ROM, the CPU board's
 * latches, video, the two VIAs, the COPS and the floppy controller (docs/28-lisa.md, sections 3 to 7).
 *
 * Backstory (13 December 2026). The owner asked for the Lisa mode to be implemented and to boot. This is the
 * machine as plain C: the host runner (tools/lisa/lisarun.c) and, later, the Pi kernel both drive it with
 * lisaRun(), give it keys and mouse movement through the COPS, and draw its screen from lisaScreen().
 *
 * Time is the 68000's cycle count at 5.09376 MHz. Every device is brought up to the CPU's cycle before the
 * CPU touches it and at the end of each slice; slices end at the next thing a device does by itself (a VIA
 * timer, the retrace interrupt, the COPS), so interrupts arrive on the cycle they are due. Each instruction
 * starts on a 4-cycle boundary: the CPU has the RAM only in alternate slots with the video (docs/28 section 4).
 *
 * The memory map (I/O space addresses, the boot ROM maps I/O space at logical $FC0000):
 *   $0000-$BFFF expansion slots (empty: $FF)       $C000-$C7FF floppy controller RAM, odd bytes
 *   $D240-$D247 SCC (a stub for now)               $D900-$D97F parallel-port VIA, odd bytes, registers 8 apart
 *   $DD80-$DD9F keyboard VIA, odd bytes            $E000-$E01F CPU board latches (diag, SEG, SETUP, errors, VTMSK)
 *   $E800 video base latch                         $F000 parity error address       $F800 status
 */
#ifndef LISA_BOARD_H
#define LISA_BOARD_H

#include <stdint.h>

#include "lisa_cops.h"
#include "lisa_fdc.h"
#include "lisa_mmu.h"
#include "lisa_profile.h"
#include "lisa_scc.h"
#include "lisa_via.h"
#include "lisa_video.h"

#define LISA_CPU_HZ 5093760u
#define LISA_RAM_MAX (2u * 1024 * 1024)      /* the Lisa's most, and what lisaInit sets */
#define LISA_RAM_LIMIT (128u * 1024 * 1024)  /* the most lisaSetRamSize takes (15 MiB until a kernel had 32-bit page numbers) */
#define LISA_SERIALB_TO_CARD 4096u           /* Serial B's FujiNet (lisaSerialTick): its two rings */
#define LISA_SERIALB_TO_LISA 8192u

/* 16 December 2026, level 12 (below, LISA_CALL_COLOUR_DRAW; lisa_board.c, colourDraw): a BitMap named by a
 * drawing call of LisaGraf's, as the board found it. base: the logical address; phys: where that is in RAM;
 * row_bytes and the bounds as LisaGraf has them; screen: 1 when it is the screen, the bounds' top left being at
 * x0, y0 on it; stash: the pairs kept for it (colour_stash), or -1 */
struct LisaColourBits {
    uint32_t base, phys;
    int16_t row_bytes, top, left, bottom, right;
    int16_t x0, y0;
    int8_t screen, stash;
};
/* a call begun: its parameters (at most RgnBlt's 34 bytes) and thePort, the mode and the pair it draws in,
 * the source and destination, where it can draw (clip, in the destination's coordinates), the regions it is
 * clipped to (handles, 0 none), whether the bits there were kept (snap: 1 the screen's in colour_last, 2 the
 * bitmap's in colour_kept_bits) and whether the source's pairs are taken (src_pairs) */
struct LisaColourDraw {
    uint32_t params, port;
    uint64_t at;
    uint8_t kind, mode, snap, src_pairs;
    uint16_t pair;
    struct LisaColourBits src, dst;
    int16_t src_rect[4], dst_rect[4], clip[4];  /* top, left, bottom, right */
    uint32_t rgn[3];
};
/* the pairs of a bitmap off the screen (a menu's saved bits, a program's picture drawn before it is shown):
 * found again by where it is in RAM, its row length and bounds, and trusted while its bits hash to `hash` */
#define LISA_COLOUR_STASHES 24
struct LisaColourStash {
    uint32_t phys, pool, hash;
    int16_t row_bytes, top, left, bottom, right;
    uint8_t used;
};

struct LisaMachine {
    uint8_t *ram;                   /* ram_size bytes, big-endian words */
    uint32_t ram_size;
    uint8_t rom[16384];             /* the boot ROM, hi and lo interleaved */
    uint8_t vsrom[256];
    uint8_t have_vsrom;
    uint8_t stock;                  /* 1: a Lisa as Apple made it, with no information call and no probe (below) */
    struct LisaMmu mmu;
    struct LisaVia via_kbd;         /* $DD80: COPS, FDIR, CRDY, speaker */
    struct LisaVia via_par;         /* $D900: parallel port (ProFile) */
    struct LisaProfile profile;     /* on the parallel port; attached by the caller */
    struct LisaCops cops;
    struct LisaVideo video;
    struct LisaFdc fdc;
    uint64_t cycles;                /* machine cycles (5.09376 MHz) at the start of the current slice */
    /* The 68000's speed against the machine's (lisaSetSpeed): 16 is the Lisa's own. The devices keep machine
     * time; the CPU's cycles are turned into machine cycles from the last change of speed on. */
    uint32_t speed16;
    /* The memory's speed (lisaSetRamSpeed): 16 the Lisa's own, 0 as fast as the CPU; and the CPU cycles that
     * adds to each access of the RAM at the CPU's present speed */
    uint32_t ram16;
    uint32_t ram_extra;
    unsigned cpu_model;             /* 0 or 68000: the 68000; lisaSetCpu */
    int cpu_compat;                 /* lisaSetCpuCompat: LISA_COMPAT_* */
    int cpu_frames_now;             /* the CPU's compat bits now (LISA_COMPAT_LOADER drops the frames) */
    uint64_t cpu_cycles;            /* the CPU's own cycles run, at any speed */
    uint64_t speed_base_cpu;
    uint64_t speed_base_cycles;
    uint64_t synced;                /* the devices are up to this cycle */
    uint8_t fc;                     /* the 68000's function code for the access in progress */
    uint8_t irq_level;
    uint8_t executing;              /* inside m68k_execute */
    /* parity, as the CPU board's diagnostic latches test it */
    uint8_t parity_force;           /* DIAG2: writes store bad parity */
    uint8_t parity_mask;            /* HERR latch: 1 masks the hard error */
    uint8_t hard_error;
    uint32_t bad_parity_address;    /* the one address with bad parity, or ~0 */
    uint32_t parity_error_address;
    uint8_t soft_error;
    uint8_t diag1;
    struct LisaScc scc;
    uint8_t powered;
    /* debugging: called before each instruction when set */
    void (*on_instruction)(struct LisaMachine *m, uint32_t pc);
    /* a printf format with at most two unsigned values: the host or kernel formats it */
    void (*log)(struct LisaMachine *m, const char *fmt, unsigned a, unsigned b);
    uint32_t bus_errors;
    uint32_t halt_resets;       /* resets after the 68000 halted (lisa_board.c, haltReset) */
    uint32_t last_bus_error_address;
    /* the information call (below): the speed a Lisa program asked for (0 the host's best) and how often one
     * was asked; and what the host says of itself */
    uint32_t speed_asked;
    uint32_t speed_asks;
    uint32_t speed_wanted;          /* what the host means to run: 16ths, 0 its best */
    /* level 4: the memory's and the disk's speed a Lisa program asked for, how often either was asked, and
     * which is waiting for the host (LISA_PACE_*; the host clears the bits it has taken) */
    uint32_t ram_asked;
    uint32_t disk_asked;
    uint32_t pace_asks;
    uint32_t pace_waiting;
    uint16_t host_kind;             /* LISA_HOST_* */
    uint16_t host_model;            /* the Pi's model number (3, 4), or 0 */
    uint16_t host_busy;             /* per cent of the host's time the Lisa takes, or LISA_CALL_UNKNOWN */
    const char *host_name;          /* "Raspberry Pi 3": at most LISA_CALL_TEXT characters are read */
    const char *host_version;       /* "git:1234567" */
    /* the native call (below): the host's, which carries out the block's operation and returns its status, or 0
     * for a host with no ARM to offer; and how often it was called */
    int (*native)(struct LisaMachine *m, uint8_t *block);
    uint16_t host_native;           /* 1 while the host takes native calls */
    uint32_t native_calls;
    /* 15 December 2026: a call the host set aside part-way (LISA_NATIVE_SLICED, below) so that the Lisa takes its
     * interrupts. native_more goes on with it, block 0 forgets it; the host may set it aside only while
     * native_slice is 1, and tells in native_us how long the ARM ran, which the board counts as the 68000's
     * time (native_charge, in the CPU's cycles). The parked call's block is the board's copy. */
    int (*native_more)(struct LisaMachine *m, uint8_t *block);
    uint8_t native_slice;
    uint8_t native_parked;
    uint32_t native_us;
    uint32_t native_parked_at;      /* A0 and the instruction's address when it was set aside */
    uint32_t native_parked_pc;
    uint8_t native_parked_block[64];    /* LISA_NATIVE_BLOCK */
    uint32_t native_slices;         /* turns the Lisa took in the middle of calls, all told */
    uint64_t native_charge;
    /* the network card (below, and lisacard.h): what the host has of it, the card's image and its block in the
     * Lisa's memory while a terminal runs it, the host's network, and counts */
    uint16_t host_card;             /* LISA_CARD_* */
    uint32_t card_handle;           /* the handle LOAD gave for the card's program, or 0 */
    uint32_t card_block;            /* the exchange block's address while the card runs, or 0 */
    uint32_t card_seen_ms;          /* a program's card: when the program last called it (LISA_CARD_LEASE_MS) */
    uint32_t (*net_state)(struct LisaMachine *m, uint8_t *hwaddr);                      /* LISACARD_H_* */
    uint32_t (*net_recv)(struct LisaMachine *m, uint8_t *frame, uint32_t max);          /* a frame's length, or 0 */
    int (*net_send)(struct LisaMachine *m, const uint8_t *frame, uint32_t len);         /* 1 taken */
    uint32_t card_turns, card_frames_in, card_frames_out;
    /* LisaTCP's T1 (below, LISA_CALL_LTCP): the host's own card. service_room is set by a host whose ram has
     * LISACARD_SERVICE_BYTES after the Lisa's RAM for it; card_service is 1 while the card running is that one;
     * service_reach lets the card's turns reach the hidden block by LISACARD_SERVICE (only during them). */
    uint16_t service_room;
    uint16_t card_service;
    uint16_t service_reach;
    uint16_t service_more;          /* the last turn said there is more to do at once */
    uint32_t service_last_ms;       /* the host's clock at the last turn (lisaCardIdle) */
    uint32_t service_starts, ltcp_calls, ltcp_fails;
    uint32_t frame_calls, frames_in, frames_out;        /* level 6: LISA_CALL_FRAME */
    uint32_t frame_owner, frame_seen_ms;                /* who has claimed the frames, and when it last used them */
    /* Serial B's FujiNet (below, lisaSerialTick). The host's: serialb_fujinet 1 to offer it; media_mem and
     * media_max the room for an M: diskette image (at least LISA_MEDIA_MIN bytes, the host's memory only: nothing
     * of it is written to a disk); unix_time the time now in Unix seconds (UTC), 0 if unknown, or no function.
     * Counts: bytes the Lisa sent on Serial B while it was offered, bytes it was given, bytes lost (no card, a
     * full ring, a tool holding the card), images put in the drive. The rest is the board's own. */
    uint16_t serialb_fujinet;
    uint32_t dns_server;            /* the host's lisa.dns=: a name server for the card to ask first (IPv4, host order), or 0 */
    uint8_t *media_mem;
    uint32_t media_max;
    uint32_t (*unix_time)(struct LisaMachine *m);
    uint32_t serialb_in, serialb_out, serialb_dropped, media_mounts;
    void (*serialb_chain)(struct LisaScc *scc, int channel, uint8_t byte);   /* the host's hook, for channel A */
    uint32_t serialb_card_head, serialb_card_count;     /* the ring to the card */
    uint32_t serialb_lisa_head, serialb_lisa_count;     /* the ring to the Lisa */
    uint16_t serialb_offered;                           /* to_card_len given in this turn */
    uint16_t serialb_room;                              /* to_lisa_room given in this turn */
    uint8_t serialb_failed;                             /* the last start of the card failed, at serialb_failed_at */
    uint8_t media_open;                                 /* an image is being received: media_got of media_total */
    uint32_t media_got, media_total;
    uint64_t serialb_now, serialb_due, serialb_failed_at;   /* lisaSerialTick's clock, in microseconds */
    uint64_t serialb_rate_at;                           /* when the rate in force was last told, and what it was */
    uint32_t serialb_baud;
    uint8_t serialb_quiet;                              /* the ring to the Lisa was empty at the last look */
    /* 16 December 2026, lisa.serialb=fast (below, lisaSerialTick): the host's, 1 for bytes to the Lisa as fast as it
       takes them; the board's: the machine cycle before which the next may not go in */
    uint8_t serialb_fast;
    uint64_t serialb_fast_due;
    uint64_t serialb_dtr_since;                         /* fast: since when bytes have waited for DTR, 0 if not */
    uint8_t serialb_dtr_told;                           /* and that wait has been told */
    uint8_t serialb_to_card[LISA_SERIALB_TO_CARD];
    uint8_t serialb_to_lisa[LISA_SERIALB_TO_LISA];
    /* level 7: the host's time zone now, in minutes east of UTC, or LISA_ZONE_UNKNOWN; 0 for a host with none */
    int (*zone)(struct LisaMachine *m);
    /* level 13 (below, LISA_CALL_ZONE_RULE): the zone the Lisa chose. set 1: name ("Region/City", at most 31
     * characters) and rule (a POSIX TZ string, at most 47) are the Lisa's, 1 if taken, 2 if taken and the host
     * sets the clock itself; set 0: the host's zone
     * into name[32] and rule[48], 1 if it has one. 0: the call is not offered */
    int (*zone_rule)(struct LisaMachine *m, int set, char *name, char *rule);
    /* level 8: the colour plane (below, lisaSetColour): a pair a pixel (level 9: two bytes, LISA_COLOUR_WIDE),
     * the screen's width a line; the screen's bits at the last scan; a count a line, raised when its pairs change.
     * on: in use since the last reset, scanned at each retrace; pair: what pixels that change are given; the
     * screen the plane is for; the retrace last scanned at; when a pair other than the default lapses (machine
     * cycles). Level 9: the palette, $RRGGBB for each of the 256 colours */
    uint16_t *colour_plane;
    uint8_t *colour_last;
    uint32_t *colour_rows;
    uint8_t colour_offered;
    uint8_t colour_on;
    uint16_t colour_pair;
    uint32_t colour_rgb[256];
    /* an interrupt taken while a pair other than the default is set: its supervisor stack pointer before, and
     * when (lisa_board.c, colourInterrupt) */
    uint32_t colour_mouse;      /* the COPS's mouse reports at the last scan, and when they last changed */
    uint64_t colour_mouse_at;
    uint8_t colour_in_int;
    uint32_t colour_int_sp;
    uint64_t colour_int_at;
    uint32_t colour_int_proc;   /* where the interrupted process's user stack is in memory: which process it was */
    const uint8_t *colour_screen;
    int colour_w, colour_h;
    uint64_t colour_vint;
    uint64_t colour_until;
    uint32_t colour_calls;
    uint8_t colour_hidden;      /* level 10: the program has hidden the pointer (LISA_CALL_COLOUR_HIDDEN) */
    uint8_t colour_off;         /* level 11: colour switched off (LISA_CALL_COLOUR_ON) */
    /* 15 December 2026, later: colours that black-and-white drawing covered or moved (lisa_board.c, colourKeep
     * and colourFollow). kept: the pair a pixel had; kept_on: 1 bit a pixel, kept holds one; kept_bits: the
     * pixel's bit then; moved: 1 bit a pixel, given its pair in this scan by colourFollow; src: 1 bit a pixel,
     * read for the move being followed and not yet written by it (what the window leaves); under, under_on,
     * under_bits: one pair more, kept when a kept pixel's colour is covered again (an icon under a colour
     * program's picture, which black-and-white drawing then covers); tiles and queue:
     * colourFollow's 8 by 8 tiles. held: kept while the mouse button was down (a menu, a dragged outline), which
     * alone may be put back. bx0..by1: where pairs other than the default can be (empty when bx0 > bx1) */
    uint16_t *colour_kept;
    uint8_t *colour_kept_on;
    uint8_t *colour_kept_bits;
    uint8_t *colour_moved;
    uint8_t *colour_src;
    uint16_t *colour_under;
    uint8_t *colour_under_on;
    uint8_t *colour_under_bits;
    uint8_t *colour_held;
    uint8_t *colour_tiles;
    uint16_t *colour_queue;
    int colour_bx0, colour_bx1, colour_by0, colour_by1;
    uint8_t colour_any_kept;
    uint8_t colour_following;
    uint32_t colour_follows;    /* how many times a picture was followed (moved, or put back where it was) */
    int colour_move_dx, colour_move_dy;     /* the last move followed, and when */
    uint64_t colour_move_at;
    /* 16 December 2026 (lisa_board.c, colourFind): coloured, the tiles (y / 8 * tiles across + x / 8) in which
     * an 8 by 8 block starting there can hold a pair other than the default, coloured_n of them, listed at most
     * once a scan (coloured_scan); scans counts the scans; finds, the searches made in this scan, at most
     * COLOUR_ANCHORS (a tile's search costs a look at every place where there is colour). button: the mouse
     * button at the last scan, and when it last changed */
    uint16_t *colour_coloured;
    uint32_t colour_coloured_n;
    uint32_t colour_scans;
    uint32_t colour_finds;
    uint32_t colour_coloured_scan;
    uint8_t colour_button;
    uint64_t colour_button_at;
    /* 16 December 2026, level 12 (lisa_board.c, colourDraw): LisaGraf says what it draws. exact: it has, since
     * the plane started, and the scans are not made; draw: the calls begun and not yet ended (a second only
     * inside DrawLine); stash: the pairs of bitmaps off the screen that hold colour, in colour_under from pool
     * on; draws, the calls followed */
    uint8_t colour_exact;
    uint8_t colour_depth;
    struct LisaColourDraw colour_draw[2];
    struct LisaColourStash colour_stash[LISA_COLOUR_STASHES];
    uint32_t colour_pool;
    uint32_t colour_draws;
};

/* 14 December 2026: the information call. The owner had the Lisa starting on a Pi 3 and asked for a Lisa
 * program that shows the CPU, the memory and so on, and that can slow the CPU down and speed it up. A Lisa has
 * nowhere to ask such things. A port in I/O space was tried first and is no use: Lisa OS gives its programs no
 * way into I/O space (the Workshop stopped the test program with a bus error at the port). So this machine's
 * CPU has one instruction of its own, LISA_CALL_OPCODE, a word no 68000, 68010, 68020 or 68030 has an
 * instruction for (a MOVEQ with bit 8 set), which works the same in user and supervisor mode:
 *   D0.W the number of a register; D0.L comes back as its value (0 for a number not known);
 *   with bit 15 of D0.W set, D1.W is written to the register first.
 * Only LISA_CALL_SPEED_WANTED is written: a speed in 16ths of the Lisa's own, or 0 for as fast as the host
 * goes. The board counts the asking in speed_asks, and the host, between calls of lisaRun, sets the speed and
 * speed_wanted (the Pi kernel as its speed panel does, lisarun at once). Texts are read two characters a
 * register, from LISA_CALL_NAME and LISA_CALL_VERSION on, to a zero. On a real Lisa, or an emulator without
 * the call, the word is an illegal instruction and Lisa OS ends the program that ran it.
 *
 * 14 December 2026, level 2: the native call. The owner asked that Lisa programs reach the Pi's ARM as Macintosh
 * programs do (psmac_native.h, sdk/native). With D0.W = LISA_CALL_WRITE | LISA_CALL_NATIVE, A0 is the address of a
 * parameter block of LISA_NATIVE_BLOCK bytes in the program's memory, the Macintosh's struct a68n_block byte for
 * byte: the host carries out its operation (load an ARM image, call it, free it) while the 68000 waits, the
 * answers are in the block, and D0.W is the block's status. The block and all an image is given must be memory
 * that is in RAM now: nothing is paged in for the call. Read, the register is 1 while the host takes such
 * calls. A host with no ARM (lisarun) answers every block with LISA_NATIVE_OFF, and a program then runs its own
 * 68000 code, as a Macintosh program built for both does.
 * 15 December 2026: the Pi's kernel runs a call in turns of lisa.native.slice ms; between them the instruction is
 * run again, the 68000 having taken its interrupts first, and the board goes on with the same call (native_more,
 * LISA_NATIVE_SLICED). A program sees nothing of it but a call that takes as long as before while the pointer,
 * the keys and the clock go on.
 *
 * 14 December 2026, level 4: the memory's and the disk's speed. The owner asked that Aurora68's tool "also set
 * the RAM speed and disk speed to allow simulation of original Lisa speeds". LISA_CALL_RAM_SPEED and
 * LISA_CALL_DISK_SPEED read what is running (lisaSetRamSpeed, lisaProfileSetSpeed: 16ths of the Lisa's own
 * memory and of a ProFile's own pace, 0 for no limit) and are written to ask, as the processor's speed is:
 * the board notes what was asked (ram_asked, disk_asked, pace_waiting, pace_asks) and the host sets it between calls of
 * lisaRun.
 *
 * 14 December 2026, the probe. The owner: "Would be good if people could use our build on a real Lisa. So we
 * need to consider that all apps or OS patches could be using real hardware". The call above ends a program on
 * a real Lisa, so a program had no way to ask whether it may make it. The probe is the way: an instruction
 * every 68000 has and that changes nothing, EXG D0,D0 (LISA_PROBE_OPCODE). Run with LISA_PROBE_ASK in D0.L,
 * this machine leaves LISA_PROBE_ANSWER there; a real Lisa leaves D0 as it was. A program asks once, and
 * makes the call only after the answer. (A program that happens to exchange D0 with itself while D0 holds
 * the four letters 'A68?' would see them become 'A68!'; no compiler writes that instruction.) With `stock`
 * set by the host (lisarun --stock) the machine has neither the probe nor the call, and is, to a program, a
 * Lisa as Apple made it: what the tools are tried on. */
#define LISA_CALL_OPCODE 0x71a6u
#define LISA_PROBE_OPCODE 0xc140u
#define LISA_PROBE_ASK 0x4136383fu      /* 'A68?' */
#define LISA_PROBE_ANSWER 0x41363821u   /* 'A68!' */
#define LISA_CALL_LEVEL 13u
#define LISA_PACE_RAM 1u
#define LISA_PACE_DISK 2u
#define LISA_NATIVE_BLOCK 64
/* Later the same day, level 3: the network card. The owner asked for TCP/IP on the Lisa from Riptide, the
 * owner's own stack; lisacard.h tells why it runs on the Pi's ARM as a card's program and how a Lisa program,
 * the terminal, talks to it through the native call. The board's part is the host's errand between turns: when
 * a block is the card's LOAD, CALL, RESUME or FREE it notes the card's handle and where the terminal's exchange
 * block is, puts the frames the host's network received into the block before the card runs, and sends the
 * frames the card left there afterwards. A host offers the card by setting host_card and the three net_
 * functions; register LISA_CALL_CARD tells a program what is there. */
/* 15 December 2026, level 5: LisaTCP's T1. The owner asked for "the card program kept by the kernel and run on
 * its own, and an exchange call for any number of Lisa programs" (Riptide's docs/LISATCP.md, section 9.1). With
 * D0.W = LISA_CALL_WRITE | LISA_CALL_LTCP, A0 is a LisaTCP exchange in the program's memory (the 64-byte header
 * and its data) and D1.W its length, 64 to LISACARD_LTCP_EXCH bytes: the board starts the host's own card if it
 * is not running (lisacard.h, LISACARD_SERVICE), hands it the exchange, runs its turns until it has answered
 * (it answers in the turn that sees the request, and never waits for the network: section 6.3) and copies the
 * answer back, at most the length given. D0.W is LISA_LTCP_DONE or one of the faults below; LisaTCP's own
 * result is in the answer's header. Read, the register is 1 when the call is offered. Between calls the host
 * calls lisaCardIdle so that the card's connections go on. A program that loads the card itself takes it from
 * the host's copy (lisacard.h); while it holds it the call answers LISA_LTCP_TAKEN. */
#define LISA_LTCP_DONE 0
#define LISA_LTCP_NONE (-1)         /* no card's program here, or no native calls */
#define LISA_LTCP_BAD (-2)          /* the exchange is not in RAM, or its length is not 64 to LISACARD_LTCP_EXCH */
#define LISA_LTCP_TAKEN (-3)        /* a tool has loaded the card itself */
#define LISA_LTCP_FAILED (-4)       /* the card could not be started, or stopped (the Pi's log says why) */
#define LISA_LTCP_TURNS 8           /* turns the board waits for an answer */
#define LISA_LTCP_EVERY_MS 10u      /* lisaCardIdle: a turn at least this often while the host's card runs */
/* 15 December 2026, level 6: frames for a stack on the Lisa's own 68000. The owner asked for LisaTCP's native
 * provider, "detect if ARM is available and use it, otherwise ... keeps working", and for it to be "highly
 * optimised for use on stock Lisa": Riptide built for the 68000 and loaded by the LisaTCP unit when T1 is not
 * offered. It needs only an Ethernet: with D0.W = LISA_CALL_WRITE | LISA_CALL_FRAME, D1.W is the operation and
 * A0 a buffer in the program's memory. LISA_FRAME_INFO writes the host's LISACARD_H_* flags (a word) and its
 * hardware address (6 bytes) there and answers the flags; LISA_FRAME_SEND sends the frame of D2.W bytes there
 * (1 taken, 0 dropped); LISA_FRAME_RECV puts the next frame received there, at most D2.W bytes, and answers its
 * length or 0. The same host network a card uses (net_state, net_recv, net_send), so while a card or the host's
 * own card (T1) runs the call answers LISA_FRAME_TAKEN. Read, the register is 1 when frames are offered.
 * The same day: each program that runs the stack has a stack of its own, and two of them would take each other's
 * frames, so a program claims the frames first: LISA_FRAME_CLAIM with a token of its own in D3 (1 claimed,
 * LISA_FRAME_TAKEN if another token has them), LISA_FRAME_RELEASE when it ends. While they are claimed, every
 * call must carry the claiming token in D3 or is answered LISA_FRAME_TAKEN. A claim lapses after
 * LISA_FRAME_LEASE_MS without a call from its owner, so a program that ended without releasing holds nothing. */
#define LISA_FRAME_INFO 1
#define LISA_FRAME_SEND 2
#define LISA_FRAME_RECV 3
#define LISA_FRAME_CLAIM 4
#define LISA_FRAME_RELEASE 5
#define LISA_FRAME_LEASE_MS 10000u
/* 16 December 2026: the owner's Network window answered "another tool has the network" to a telnet, a moment
 * after a ping had worked, with no other tool using the network. A card a program loaded itself (LISA_LTCP_TAKEN,
 * LISA_FRAME_TAKEN) was held until that program let it go, or until a reset: a program that ended without letting
 * go kept every LisaTCP program off the network. A program's card now lapses as a claim on the frames does: after
 * LISA_CARD_LEASE_MS without a call from it, the next LisaTCP exchange or frame call frees it (the Pi's log says so)
 * and goes on. A tool that uses the card calls it many times a second. */
#define LISA_CARD_LEASE_MS 10000u
#define LISA_FRAME_NONE (-1)        /* the host has no network for frames */
#define LISA_FRAME_BAD (-2)         /* the buffer is not in RAM, a length is wrong, or no such operation */
#define LISA_FRAME_TAKEN (-3)       /* a card has the network */
/* 15 December 2026, level 7: the time zone. The owner asked for network time in Aurora68's Clock, "to validate
 * using the stack": the Clock asks an NTP server through LisaTCP and sets the Lisa's clock. NTP gives UTC, and Lisa
 * OS keeps no zone of its own (its local difference is never set, so the time it calls GMT is the place's), so the
 * Clock asks the host: LISA_CALL_ZONE is the zone's offset now, summer time included, in minutes east of UTC as a
 * signed word, or LISA_ZONE_UNKNOWN when the host was told none (the Pi kernel's lisa.tz=, lisarun's host zone with
 * --date now). */
#define LISA_ZONE_UNKNOWN (-32768)
/* 15 December 2026, level 8: colour. The owner asked how colour could be added to Lisa OS "without breaking any
 * existing software", and then for a prototype. The Lisa's screen is one bit a pixel and stays so: every program
 * draws as it always did, and a real Lisa shows what it always showed. Beside it the host keeps a colour plane, a
 * pair (foreground, background) for each pixel: a pixel that is 1 shows its pair's foreground, one that is 0 its
 * background. A program that wants colour tells the host the pair it is about to draw with, LisaGraf's own
 * ForeColor and BackColor (GrafPort's fgColor and bkColor, eight colours since 1983, which the Lisa printed with
 * and never showed): with D0.W = LISA_CALL_WRITE | LISA_CALL_COLOUR, D1.W is LISA_COLOUR_PAIR(fg, bg) and D0 the
 * answer, 1 taken, 0 not (not offered, or a code past 7; past 15 from level 9). The host compares the screen with its copy of the last
 * scan and gives the pixels that changed the pair that was set while they changed: at each such call, before
 * the pair changes, and at each vertical retrace. So a program sets a pair, draws, and sets LISA_COLOUR_DEFAULT
 * again; what other programs draw meanwhile takes the pair too, and bits a program puts back without drawing them
 * (a menu's saved bits) take the pair that is set then. While the pair is the default, changes that fit in two
 * boxes of 16 by 16 pixels (the pointer, which Lisa OS draws into the screen, at its old place and its new; a
 * character typed) leave the pairs as they were, so that the pointer does not wipe colours away. Nothing is scanned until a pair other than the default
 * is first set; from then on until a reset, at each retrace. A pair other than the default lapses LISA_COLOUR_LEASE
 * seconds of the Lisa's time after it was set, so that a program that stops without setting the default back does
 * not leave the screen drawing in colour. A change of the screen's place or size starts the plane again, every
 * pixel black on white. Read, the register is 1 when the plane is offered. The codes are LisaGraf's colours in
 * the order of their constants (whiteColor 30 is 0, blackColor 33 is 1, on to blueColor 409, 7). */
#define LISA_COLOUR_WHITE 0
#define LISA_COLOUR_BLACK 1
#define LISA_COLOUR_YELLOW 2
#define LISA_COLOUR_MAGENTA 3
#define LISA_COLOUR_RED 4
#define LISA_COLOUR_CYAN 5
#define LISA_COLOUR_GREEN 6
#define LISA_COLOUR_BLUE 7
#define LISA_COLOUR_PAIR(fg, bg) ((uint8_t)((fg) | (bg) << 4))
#define LISA_COLOUR_DEFAULT LISA_COLOUR_PAIR(LISA_COLOUR_BLACK, LISA_COLOUR_WHITE)
#define LISA_COLOUR_LEASE 2
/* 15 December 2026, level 9: more colours. The owner asked "can we do more than 8 colours?". Each pixel's pair is
 * now two bytes, the foreground's colour in the low byte and the background's in the high, from a palette of 256.
 * LISA_CALL_COLOUR takes codes 0 to 15 in its two nibbles (8 to 15 are the other eight of the sixteen colours a
 * colour Macintosh had at four bits a pixel: orange, purple, dark green, brown, tan and three greys);
 * LISA_CALL_COLOURS takes the wide pair in D1.W, any of the 256 (read, it is 256 when the plane is offered);
 * LISA_CALL_PALETTE sets colour D1 >> 24 to D1's $RRGGBB, for colours 8 to 255 (0 to 7 keep LisaGraf's meaning).
 * The palette is the whole screen's, as a colour Macintosh's was; a reset sets it back: 0 to 15 as above, 16 to
 * 231 a cube of six levels of red, green and blue ($00, $33 .. $FF; colour 16 + 36r + 6g + b), 232 to 255 greys
 * from $08 to $EE. A pair whose two colours are the same shows that colour whatever the pixel's bit. */
#define LISA_COLOUR_ORANGE 8
#define LISA_COLOUR_PURPLE 9
#define LISA_COLOUR_DARK_GREEN 10
#define LISA_COLOUR_BROWN 11
#define LISA_COLOUR_TAN 12
#define LISA_COLOUR_LIGHT_GREY 13
#define LISA_COLOUR_GREY 14
#define LISA_COLOUR_DARK_GREY 15
#define LISA_COLOUR_WIDE(fg, bg) ((uint16_t)((fg) | (bg) << 8))
#define LISA_COLOUR_PLAIN LISA_COLOUR_WIDE(LISA_COLOUR_BLACK, LISA_COLOUR_WHITE)
/* 15 December 2026, level 10: the pointer hidden. The owner asked for colour icons on the desktop. The Desktop
 * Manager's icons are small, and a layer of one colour drawn within a tenth of a second of the mouse moving fell
 * under the pointer's rule (lisa_board.c, colourBoxes): a change no bigger than two pointers keeps the pairs it had,
 * whatever pair is set, since LisaGraf may draw the pointer meanwhile. A program that has hidden the pointer
 * (LisaGraf's HideCursor) knows better: with D0.W = LISA_CALL_WRITE | LISA_CALL_COLOUR_HIDDEN and D1.W 1, while a
 * pair other than the default is set, every change takes the pair until the default is set again (or the pair's
 * time is over); D1.W 0 ends it sooner. D0 comes back 1 when taken, 0 when not (no plane, or the default pair set).
 * Read, the register is 1 when the plane is offered. The Tetris preview's flaw (docs/28-lisa.md, section 60) has
 * the same cause; a program that hides the pointer around its colour can use this too. */
/* 16 December 2026, level 11: colour switched off. The owner asked, of the Aurora68 tool, for "the ability to
 * disable colour also". LISA_CALL_COLOUR_ON reads 0 when there is no plane, 1 when there is one, 2 when it has been
 * switched off. Written with D1.W 0, the plane is put away and the whole screen is black and white again; with 1,
 * programs may use it again (what they draw from then on is in colour; what is on the screen stays as it is until
 * they draw it again). D0 comes back 1 when taken, 0 when not. While it is off, the colour calls (LISA_CALL_COLOUR,
 * COLOURS, COLOUR_HIDDEN) still come back 1, so that a program carries on as before, in black and white, and the
 * other registers read as before: a program cannot tell, and needs nothing new. The switch outlasts a reset of the
 * Lisa (the owner's choice, not the program's), but not a restart of the Pi; lisa.colour=off is for that. */
/* 16 December 2026, level 12: LisaGraf reports its drawing. The owner, of the pairs guessed from what changed on
 * the screen: "Copies are still messed up. I think you need to go deep into the display manager and implement
 * colour fully". Every change LisaGraf makes to a bitmap is made by one of four routines (RgnBlt, StretchBits,
 * DrawArc, DrawLine); tools/lisa/edits/colour-lib.edits has each call LISA_CALL_COLOUR_DRAW before and after
 * it runs. Written with D1.W = kind (LISA_DRAW_*) | phase << 8 (1 begun, 2 ended, 3 again), A0 the routine's own
 * parameters on the stack and A1 thePort: begun, D0 comes back 1 when the board wants the end call, 0 when not
 * (no plane, switched off, nothing in colour to follow, or a call inside one already followed). From the first
 * such call the plane is exact: copies move their source's pairs (the screen's, or a bitmap's off the screen kept
 * since it was copied or drawn in colour), the copy modes give what they cover the pair drawn in (the program's,
 * LISA_CALL_COLOUR, or else thePort's fgColor and bkColor), OR gives a pixel it sets the foreground, BIC one it
 * clears the background, XOR keeps them unless a pair is set; the screen is not scanned any more. Read, the
 * register is 1 when the plane is offered and not switched off: LisaGraf's ColorMap then leaves the mode as it
 * is, so that a coloured ink is drawn as black and the plane shows it. 17 December 2026: DrawArc in a pattern copy
 * mode, where a pair is set or under it, comes back 2: the library draws the shape once with the pattern turned
 * over (the mode's bit 2), writes phase 3 (the bits now are what the call starts from), and draws it again, so
 * that every pixel of the shape changes and takes the pair (docs/28 section 89). A library that knows only 1 draws
 * it once. */
#define LISA_DRAW_RGNBLT 1
#define LISA_DRAW_STRETCH 2
#define LISA_DRAW_ARC 3
#define LISA_DRAW_LINE 4
/* Later on 16 December 2026: the Office System's desktop drew Aurora68's icons in colour when a disk's window
 * opened, and in black and white when a window moved off them. The Window Manager records what a window draws as a
 * Picture (WmOpenPicture) and plays it back when the window needs drawing again; a call to the board is not in the
 * Picture, a port's fgColor and bkColor are. So an ink may be any colour of the palette: fgColor or bkColor set to
 * LISA_COLOUR_INK(i) is palette colour i (0 to 255). Bit 0 is set, as in blackColor (33), so a Lisa without the
 * plane draws such an ink as black and as it draws black. */
#define LISA_COLOUR_INK(i) (0x41360001u | ((uint32_t)(i) & 0xffu) << 8)
/* 16 December 2026, level 13: the zone chosen on the Lisa. The owner asked for "a settings screen for the Aurora
 * clock with the ability to set the timezone using same breakdown as Linux uses". Aurora68 Clock lists the tz
 * database's zones (tools/lisa/mkzones.py) and tells the host the one chosen, so that the host's own network time
 * and LISA_CALL_ZONE follow it from then on, and from the next start (the Pi keeps it on the card). With D0.W =
 * LISA_CALL_WRITE | LISA_CALL_ZONE_RULE, A0 is a block of LISA_ZONE_BLOCK bytes in the program's memory: the zone's
 * name as a Pascal string in 32 bytes, its POSIX TZ rule as one in 48. D1.W 1: the host takes the zone, D0 1 if it
 * understood the rule, 2 if it also sets the Lisa's clock
 * to the new zone itself (it has network time; the program must then leave the clock alone), else 0; D1.W 0: the host writes the zone it uses into the block (a zone from lisa.tz= alone
 * has an empty name), D0 1, or 0 if it has none. Read, the register is 1 when the call is offered. */
#define LISA_ZONE_BLOCK 80
#define LISA_COLOUR_INK_MASK 0xffff00ffu
#define LISA_COLOUR_CUBE 16
#define LISA_COLOUR_GREYS 232
#define LISA_CARD_PROGRAM 1         /* host_card: the host has the card's program */
#define LISA_CARD_NET 2             /* host_card: and a network for it */
#define LISA_NATIVE_BAD_BLOCK (-1)  /* the block is not in RAM (psmac_native.h, A68N_E_BLOCK) */
#define LISA_NATIVE_OFF (-7)        /* no native calls here (A68N_E_OFF) */
#define LISA_NATIVE_SLICED 2        /* the host's own (psmac_native.h, A68N_SLICED), never given to a program: the
                                     * call was set aside, and the program's instruction runs again to go on */
#define LISA_CALL_WRITE 0x8000u
#define LISA_CALL_UNKNOWN 0xffffu
#define LISA_CALL_TEXT 62
enum {
    LISA_CALL_VERSION_LEVEL = 0,    /* LISA_CALL_LEVEL: what this list is */
    LISA_CALL_CPU = 1,              /* the CPU less 68000: 0, 10, 20 or 30 */
    LISA_CALL_SPEED = 2,            /* the speed running, in 16ths of the Lisa's own */
    LISA_CALL_SPEED_WANTED = 3,     /* the speed asked for (0 the host's best); written to ask */
    LISA_CALL_RAM = 4,              /* the memory, in 128 KiB segments */
    LISA_CALL_WIDE = 5,             /* 1 while the MMU's wide mode is on */
    LISA_CALL_HOST = 6,             /* LISA_HOST_* */
    LISA_CALL_HOST_MODEL = 7,
    LISA_CALL_BUSY = 8,
    LISA_CALL_SECONDS = 9,          /* seconds the machine has run, the low word and at 10 the high word */
    LISA_CALL_READS = 11,           /* blocks read from the ProFile, low and high word */
    LISA_CALL_WRITES = 13,          /* blocks written to it */
    LISA_CALL_NATIVE = 16,          /* 1 while the host takes native calls; written (A0 the block), it makes one */
    LISA_CALL_MILLIS = 17,          /* milliseconds the machine has run, the low word and at 18 the high word */
    LISA_CALL_CARD = 19,            /* level 3: the network card, LISA_CARD_* (0 none) */
    LISA_CALL_RAM_SPEED = 20,       /* level 4: the memory's speed in 16ths of the Lisa's own, 0 as fast as the
                                       CPU; written to ask */
    LISA_CALL_DISK_SPEED = 21,      /* level 4: the ProFile's in 16ths of a ProFile's own, 0 no mechanism to
                                       wait for; written to ask */
    LISA_CALL_LTCP = 22,            /* level 5: 1 if LisaTCP's exchange call is offered; written (A0 the
                                       exchange, D1 its length), it makes one */
    LISA_CALL_FRAME = 23,           /* level 6: 1 if frames are offered; written (D1 the operation), one */
    LISA_CALL_ZONE = 24,            /* level 7: minutes east of UTC now, LISA_ZONE_UNKNOWN as $8000 */
    LISA_CALL_COLOUR = 25,          /* level 8: 1 if the colour plane is offered; written (D1 a pair), 1 taken */
    LISA_CALL_COLOURS = 26,         /* level 9: 256 if offered; written (D1 a wide pair), 1 taken */
    LISA_CALL_PALETTE = 27,         /* level 9: written (D1 colour << 24 | $RRGGBB), 1 taken */
    LISA_CALL_COLOUR_HIDDEN = 28,   /* level 10: 1 if offered; written (D1 1: the pointer is hidden), 1 taken */
    LISA_CALL_COLOUR_ON = 29,       /* level 11: 0 no plane, 1 on, 2 switched off; written (D1 1 or 0), 1 taken */
    LISA_CALL_COLOUR_DRAW = 30,     /* level 12: 1 if LisaGraf may report; written (D1 kind | phase << 8,
                                       A0 the routine's parameters, A1 thePort), 1 when the end is wanted */
    LISA_CALL_ZONE_RULE = 31,       /* level 13: 1 if offered; written (A0 the block, D1 1 set or 0 get), 1 done */
    LISA_CALL_NAME = 32,            /* the host's name, 32 registers */
    LISA_CALL_VERSION = 64          /* the host's version, 32 registers */
};
#define LISA_HOST_UNKNOWN 0
#define LISA_HOST_PC 1              /* lisarun */
#define LISA_HOST_PI 2              /* the Pi kernel */
#define LISA_HOST_FPGA 3            /* an FPGA Lisa with tools/lisa/fpga/ (15 December 2026); no board here */

/* rom: 16 KiB, interleaved (even bytes from the "hi" chip); io_rom: 4 KiB or 0; vsrom: 256 bytes or 0 */
int lisaInit(struct LisaMachine *m, uint8_t *ram, const uint8_t *rom, const uint8_t *io_rom, const uint8_t *vsrom);
void lisaReset(struct LisaMachine *m);
/* run at least `cycles` CPU cycles; returns the cycles run */
uint64_t lisaRun(struct LisaMachine *m, uint64_t cycles);
/* The 68000 at speed16/16 of 5.09376 MHz, the rest of the machine as it was: 16 the Lisa's own, 32 twice it.
 * Faster than 16, instructions no longer wait for the video's memory slots. Not inside lisaRun. */
void lisaSetSpeed(struct LisaMachine *m, uint32_t speed16);
/* 14 December 2026: the memory's speed, apart from the CPU's. A Lisa's memory answers in slots of four cycles
 * of its 5.09376 MHz clock, which it shares with the video (docs/28-lisa.md, section 5), and a faster CPU on
 * a Lisa's own memory waits for them: with ram16 = 16 each access of the RAM takes such a slot whatever the
 * CPU's speed, with 32 half of one, and with 0 (the default, and what it was before) the memory is as fast as
 * the CPU. A CPU no faster than the memory is not held back. The disk's pace is the ProFile's own setting
 * (lisaProfileSetSpeed on m->profile). Not inside lisaRun. */
void lisaSetRamSpeed(struct LisaMachine *m, uint32_t ram16);
/* 14 December 2026: more memory than a Lisa had, for a Lisa OS built from source with the memory rules
 * (docs/29-lisa-source.md, section 5). megabytes is 2 (the Lisa, and the default) to 128; the caller's ram must
 * be that long. Past 2, the MMU's wide mode is there for the kernel to switch on (lisa_mmu.h): its latch at $E0E0
 * (off) and $E0E2 (on), where a read gives the memory's size in 128 KiB segments (120 at most), its split at
 * $E0E4, the size as a word at $E0E6 and the origins' high bits at $E400; and the top byte of an address reaches
 * the MMU, which no 68000's pins could carry. A kernel built for 3 to 15 MiB uses 15 MiB of a larger machine;
 * past that it takes a kernel built with tools/lisa/edits/mem128.edits. The boot ROM, the boot loader and
 * Apple's own Lisa OS see the first 2 MiB only. After lisaInit and before lisaReset; 0 for a size not offered. */
int lisaSetRamSize(struct LisaMachine *m, unsigned megabytes);
/* 14 December 2026: the CPU, 68000 (the Lisa's own and the default), 68010, 68020 or 68030, given as that
 * number, for a test of what Lisa OS makes of a later CPU (docs/29-lisa-source.md). The 68020 and 68030 stack
 * their own bus error frame (format $B) and RTE runs the faulting instruction again; the 68030's MMU is not
 * there (the Lisa's own MMU is). Before lisaReset; 0 for a model not offered. */
int lisaSetCpu(struct LisaMachine *m, unsigned model);
/* With a 68010, 68020 or 68030, what of the 68000 it keeps (docs/28-lisa.md, sections 15 and 21): its exception
 * frames, MOVE from SR in user mode, or its frames only until the kernel takes the bus error vector (a Lisa OS
 * built for the 68020 still starts from Apple's boot loader, which needs them). No real chip of those does any
 * of it; 0 is the chip as it is, LISA_COMPAT_ALL what the stock Lisa OS needs. */
#define LISA_COMPAT_FRAMES 1        /* m68k.h's M68K_COMPAT_FRAMES */
#define LISA_COMPAT_SR 2            /* M68K_COMPAT_SR */
#define LISA_COMPAT_LOADER 4        /* the frames until a RAM address is written to the bus error vector */
#define LISA_COMPAT_ALL (LISA_COMPAT_FRAMES | LISA_COMPAT_SR)
void lisaSetCpuCompat(struct LisaMachine *m, int flags);
/* A Lisa program's memory as the CPU sees it at this moment, for the native call's host. lisaGuestSpan: 1 if the
 * len bytes at logical are RAM in one run (and, with write, may be written), *offset their place in the machine's
 * ram. lisaGuestCopy: len bytes from the Lisa to buf, or with to_lisa from buf to the Lisa; 1 if all of them were
 * RAM (nothing is copied otherwise). Neither changes the machine: no bus error, nothing paged in. */
int lisaGuestSpan(struct LisaMachine *m, uint32_t logical, uint32_t len, int write, uint32_t *offset);
int lisaGuestCopy(struct LisaMachine *m, uint32_t logical, void *buf, uint32_t len, int to_lisa);
/* 15 December 2026: the host's own card (LISA_CALL_LTCP). lisaCardIdle, between calls of lisaRun with the host's
 * clock in milliseconds: a turn of that card if it runs and it is time (LISA_LTCP_EVERY_MS, or at once when it
 * has more to do). lisaCardStop: that card is ended and let go (a reset of the Lisa does the same). */
void lisaCardIdle(struct LisaMachine *m, uint32_t ms);
void lisaCardStop(struct LisaMachine *m);
/* 15 December 2026: a FujiNet on Serial B, in software (lisacard.h, struct lisacard_serial). The owner asked for
 * a FujiNet on the Lisa's Serial B that runs on the Pi: the host's own card (above) runs its FujiBus responder and
 * HTTPS client, and the board is the wire. With serialb_fujinet 1, what the Lisa sends on channel B goes into a
 * ring of LISA_SERIALB_TO_CARD bytes (the host's own transmit hook keeps channel A); the first byte starts the
 * host's card if it is not running, as LisaTCP's call does, and asks for a turn at once. Each turn of that card
 * (lisaCardIdle's and those LisaTCP's call drives) carries what waits for the card and the room in a ring of
 * LISA_SERIALB_TO_LISA bytes for its answer, takes the answer, and serves the card's M: operation: an image of at
 * most media_max bytes is collected in media_mem and, if it is a DiskCopy 4.2 image the Sony drive can use and no
 * diskette is in, put in the drive (writable, in memory only); with media_max below LISA_MEDIA_MIN every image is
 * refused (E_SIZE). While serialb_fujinet is 0 an op the card left is answered E_BUSY and not carried out. Bytes
 * wait in either ring; the card is given a turn at every lisaCardIdle while it is taking what waits for it (or
 * says it has more), and otherwise every LISA_LTCP_EVERY_MS. While a Lisa program holds the card itself
 * (lisacard.h), Serial B's bytes are lost. lisaSerialTick, as often as lisaCardIdle or more, with the host's
 * clock in microseconds: the ring's bytes into channel B's receiver at the rate the Lisa has set (lisa_scc.h,
 * lisaSccCharUs; 9600 baud, 1042 us a character, if it has set none or one outside 300..57600), the k-th byte of a
 * run no sooner than k characters' times after the first, as many as are due at each call, never into a full FIFO.
 * The one exception: after a stall (a full FIFO, a host that did not look) up to 3 characters, the FIFO's depth, may
 * arrive in one look. While the receiver is off (WR3 bit 0) the ring is emptied and its bytes counted lost, as on a wire (16 December 2026). */
#define LISA_SERIALB_BYTE_US 1042u      /* ten bits at 9600 baud: the pace when the Lisa has set none */
/* 16 December 2026: with serialb_fast 1 (lisa.serialb=fast, for emulation only: no FujiNet on a wire keeps up) the
 * Lisa's rate is not kept. lisaRun itself puts the ring's bytes into channel B's receiver, one at a time, each at
 * least LISA_SERIALB_FAST_CPU of the CPU's cycles after the last (in machine time, that over the speed: faster
 * at a faster 68000), never into a full FIFO, never while the receiver is off, and never while the Lisa holds DTR
 * off (WR5 bit 7: Lisa OS's receive handshake, its buffer nearly full); a byte that cannot go in waits.
 * lisaSerialTick then does the rest of its work (the receiver off empties the ring) but paces nothing, and says
 * once in the log when bytes have waited a second for DTR with the receiver on: a program that drives the SCC
 * itself and never raises DTR gets nothing in fast mode (lisa.serialb=wire ignores DTR). */
#define LISA_SERIALB_FAST_CPU 1000u
#define LISA_MEDIA_MIN (1024u * 1024u)  /* what media_max should be: the card's largest image (FUJI_MEDIA_MAX) */
void lisaSerialTick(struct LisaMachine *m, uint64_t micros);
/* 17 December 2026: a character's time on Serial B in microseconds, from channel B as the Lisa has set it (below) */
uint32_t lisaSerialByteUs(const struct LisaMachine *m);
/* 14 December 2026: a larger screen than a Lisa had. The owner: "Let's try the larger desktop". The Lisa's
 * video is its state ROM's 720 by 364 and nothing else, at one of 64 places 32 KiB apart; a larger screen is
 * memory the video cannot count through, so it is Aurora68's alone, and a kernel built for it (the rules of
 * tools/lisa/edits/desktop.edits) asks for it after the probe has said that this is Aurora68. Four words in I/O
 * space beside the wide mode's:
 *   $E0E8  read: the width on offer in pixels, 0 if no larger screen is offered
 *   $E0EA  read: the height on offer
 *   $E0EC  write: where the kernel has put the larger screen in RAM, in 32 KiB pages; read: the shape of the
 *          pixels on offer, 1 the Lisa's own (half as tall again as wide), 0 square
 *   $E0EE  write: 1 switches the larger screen on (if one is on offer and it lies in RAM), 0 off; read: 1 if on
 * A word is taken when its low byte is written. While it is on, lisaScreen gives that memory at that size, a
 * line being width / 8 bytes; the retrace, its interrupt and the base latch at $E800 go on as they were, and
 * the latch is what the video shows again when the larger screen goes off. It goes off at reset and when the
 * boot ROM comes back over low memory (a restart, or Lisa OS handing a failure to the ROM, which draws on the
 * screen it knows). width is a multiple of 16 from 736 to 2048, height from 365 to 1536, and the two together
 * no more than 195,584 bytes. Up to 130,048 bytes one MMU segment holds the screen beside the 512 bytes Lisa OS
 * keeps below it and the 512 mapped after it (LisaGraf reads a few bytes past a screen's end, and the Lisa's own
 * 32,760 bytes have eight after them; 1024 by 768 is 98,304). A larger one (16 December 2026, the owner:
 * "1920x1080"; 1920 by 720 with the Lisa's pixels is 172,800) has its block end where the I/O space begins and
 * its first part seen at the top of segment 124 (lisaMmuSetBelow), and a kernel built for it maps it so
 * (docs/28-lisa.md section 84). 0, 0 withdraws the offer, which is how a machine starts. Not with `stock`. Not
 * inside lisaRun; 0 for a size not offered. */
int lisaSetDesktop(struct LisaMachine *m, unsigned width, unsigned height, int tall);
#define LISA_DESKTOP_MAX_BYTES 195584u
/* the screen as the video sees it now: 1 bit a pixel, 1 is black, width / 8 bytes a line (90 on the Lisa's
 * own); width and height out */
const uint8_t *lisaScreen(const struct LisaMachine *m, int *width, int *height);
/* and the shape of its pixels: 1 the Lisa's (three rows of a square-pixel display for two of its own), which
 * the Lisa's own screen always has, 0 square */
int lisaScreenTall(const struct LisaMachine *m);
/* 15 December 2026: the colour plane (above, LISA_CALL_COLOUR). lisaSetColour: the host's buffer for it, at
 * least LISA_COLOUR_BYTES, which the machine keeps; 0 withdraws the offer, which is how a machine starts. 0 with
 * `stock` or a buffer too small. Not inside lisaRun. lisaColourPlane: the pairs for lisaScreen's pixels, width
 * bytes a line, when the plane is for a screen of width by height pixels and in use; 0 while every pixel is
 * black on white. lisaColourRow: a count for each line that changes when the line's pairs change (and at a
 * reset, or when the palette changes), for a host that draws only the lines that changed; read it before the
 * pairs. lisaColourPalette: the 256 colours as $RRGGBB. Another core may call these while lisaRun runs: at worst
 * it sees a line's pairs a scan late. */
#define LISA_COLOUR_ROWS 1536u
#define LISA_COLOUR_PIXELS (LISA_DESKTOP_MAX_BYTES * 8u)
#define LISA_COLOUR_TILES (LISA_DESKTOP_MAX_BYTES / 8u + 256u)
#define LISA_COLOUR_BYTES (LISA_COLOUR_PIXELS * 6u + LISA_DESKTOP_MAX_BYTES * 8u + LISA_COLOUR_ROWS * 4u \
                           + LISA_COLOUR_TILES * 5u)
int lisaSetColour(struct LisaMachine *m, void *buffer, uint32_t bytes);
const uint16_t *lisaColourPlane(const struct LisaMachine *m, int width, int height);
uint32_t lisaColourRow(const struct LisaMachine *m, unsigned row);
const uint32_t *lisaColourPalette(const struct LisaMachine *m);
static inline uint32_t lisaColourOf(const uint32_t *palette, uint16_t pair, int bit)
{
    return palette[bit ? pair & 0xffu : pair >> 8];
}
/* the 68000's registers for diagnostics */
uint32_t lisaCpuPc(void);

#endif
