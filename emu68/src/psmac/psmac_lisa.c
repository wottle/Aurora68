/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_lisa.c — the Lisa mode of the Aurora68 kernel (mac.cpu=lisa): an Apple Lisa 2/5 on the bare Pi, in
 * place of the 68k Macintosh (docs/28-lisa.md, section 11).
 *
 * Backstory (13 December 2026). The owner wants the Lisa and the Lisa Office System first and foremost (the
 * Macintosh is already there, so MacWorks matters little), bare metal, and the 68000's speed set from inside
 * the Lisa. The board (src/lisa/, Musashi for the 68000) first booted on the host (tools/lisa/lisarun.c); this
 * runs it in the kernel the way AuroraPPC runs its PowerPC (psmac_ppc.cpp): core 0 runs the machine, paced
 * to real time; core 1 starts USB; core 2 sends the serial log and a heartbeat; core 3 polls USB and
 * Bluetooth and draws the Lisa's screen on HDMI. F12 opens a panel over the Lisa's screen that sets the
 * 68000's speed (1x, 2x, 4x, 8x or as fast as the Pi goes) while the rest of the Lisa keeps its own time;
 * lisa.speed= in cmdline.txt sets it at the start, and the panel's last choice (lisa-speed.txt) while that is unchanged.
 * (14 December 2026: and the memory's and the ProFile's pace, lisa.ramspeed= and lisa.diskspeed=, so that a Lisa
 * as slow as a Lisa can be had: see ram_wanted below.)
 *
 * The ROMs are the user's, in the initramfs container (tools/mkcontainer.py) or in the SD card's root: the boot
 * ROM's two halves 341-0175 (high bytes) and 341-0176 (low bytes), the floppy controller's 341-0290, the floppy
 * state machine's PROM 342-0172 and, if there, the video state ROM 341-0229, found by their part numbers in the
 * file names. Nothing here carries any.
 *
 * Later the same day: the Lisa's disks from the card. The floppies (DiskCopy 4.2 or raw 400 KB and 800 KB images,
 * lisa.floppy= or every one in the root, by name) are read into memory and go into the drive one after another,
 * the next two seconds after each eject, as an installation asks for them; what Lisa OS writes to them stays in
 * memory. The ProFile (lisa.profile=, lisa-profile.dc42 by default: a DiskCopy 4.2 image of 532-byte blocks) is
 * read whole and each block Lisa OS writes goes back to the card from core 3. The 64 bytes of parameter memory,
 * which a Lisa's battery keeps, are kept in lisa-pm.bin.
 *
 * 14 December 2026: with lisa.floppywrite=card what Lisa OS writes to a floppy goes back to its image on the
 * card too, the way the ProFile's blocks do (the drive names each block a decoded track changed; core 3 writes
 * those sectors of the file and then a DiskCopy 4.2 header's checksums). It is asked for, not the rule, because
 * Lisa OS writes to every disk it mounts and the images on a card are often the only copies of master disks.
 *
 * The same day: the remote control (psmac_remote.c, tools/aurora68.py, docs/13-remote-control.md), asked for by the
 * owner so that a disk image built on a PC reaches the Lisa without the card leaving the Pi, as files reach the
 * Macintosh. With remote=on core 3 runs Aurora68's network and the remote control beside its other work; the
 * Lisa's picture, its state and its disk images are served from here (the section "the remote control" below),
 * and the remote's clicks and keys go in through the COPS like a person's.
 *
 * 15 December 2026: Serial B's FujiNet (lisa.serialb=, the section "Serial B" below), for Lisa Store and LisaFuji
 * with no board on Serial B: the card's program (lisa-net.a68) answers FujiBus there, and a diskette it mounts
 * (M:) goes into the drive from memory.
 */
#include <stdint.h>

#include "support.h"
#include "version.h"
#include "psmac.h"

#include "psmac_native.h"
#include "psmac_restart.h"
#include "psmac_ip.h"
#include "psmac_ntp.h"
#include "../lisa/lisa_board.h"
#include "../lisa/lisa_date.h"
#include "../lisa/lisa_patch.h"
#include "../lisa/lisacard.h"
#include "../alice/alice_net.h"

#define KERNEL_ALIAS 0xffffff9000000000ull

/* Aurora68's card window (as psmac_ppc.cpp keeps it): Bluetooth keeps its state in the network board there */
#define CARD_WINDOW_BYTES 0x100000u
#define NET_BOARD_OFFSET 0x20000u
#define STATUS_PAGE_OFFSET 0x50000u

#define SLICE_CYCLES (LISA_CPU_HZ / 1000)       /* machine time between two looks at the input: 1 ms */
#define MAX_LAG_MS 50                           /* further behind than this is given up, not caught up */
#define HEARTBEAT_SECONDS 5
#define SPEED_MAX_16 (16u * 64)                 /* "as fast as the Pi goes" stops at 64 times the Lisa's own */
#define RING_SLOTS 256

/* The picture: the Lisa's pixels are taller than wide (720 by 364 on a screen of about 3:2), so each row is
 * shown once or twice in turn, 364 rows making 546 */
#define LISA_W 720
#define LISA_H 364
#define OUT_H 546
#define ROW_BYTES (LISA_W / 8)

/* The larger screen (14 December 2026; emu68/src/lisa/lisa_board.h, lisaSetDesktop): lisa.screen=WxH in
 * cmdline.txt offers the Lisa a screen of that size, and a Lisa OS built to ask (tools/lisa/edits/desktop.edits)
 * switches to it when it starts. Its pixels are shown square, one row each, or with WxH,tall in the Lisa's
 * shape, three rows for two as the Lisa's own screen is shown. The HDMI buffer is made large
 * enough for either picture at the start, and the one the Lisa is showing sits in its middle: the Lisa's own
 * until Lisa OS switches, and again whenever the boot ROM has the screen. */
#define VIEW_ROWS_MAX 1536
#define VIEW_BYTES_MAX LISA_DESKTOP_MAX_BYTES

/* The speed panel, in the picture's pixels */
#define PANEL_W 432
#define PANEL_H 112
#define PANEL_X ((view_w - PANEL_W) / 2)
#define PANEL_Y 160

enum LisaEvent {
    EVENT_KEY = 1,          /* alice_psmac.h: a HID usage (0: the modifiers in c), b 1 down 0 up 2 repeat */
    EVENT_MOUSE = 2,        /* a, b movement, c buttons or -1 */
    EVENT_POINT = 4,        /* the remote control: a, b a point of the Lisa's screen, c buttons or -1 */
    EVENT_MACKEY = 5,       /* the remote control: a Macintosh virtual key code, b 1 down 0 up, c the modifiers */
};

struct InputEvent {
    uint32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
};

/* kernel functions this file uses */
int memcmp(const void *a, const void *b, size_t size);
const char *psmac_option(const char *key);
int psmac_card_idle(void);                                     /* psmac_card.c: nothing left to write */
void psmac_card_flush_soon(const char *why);                  /* psmac_card.c: write everything waiting now */
void psmac_boot_mark(const char *format, ...);
void psmac_splash_status(const char *format, ...);
void psmac_splash_alert(int kind, const char *format, ...);
void psmac_hdmi_early(const void *initramfs, uint32_t length);
void psmac_hdmi_init(uint32_t width, uint32_t height);
extern uint32_t fb_width;
extern uint32_t fb_height;
uint32_t psmac_vc_setup(uint32_t width, uint32_t height, uint32_t depth, void **frame, uint32_t *pitch);
void psmac_display_recovery(void);
extern uint32_t psmac_vc_pixel_order;
void psmac_usb_start(void);
void psmac_usb_core1(void) __attribute__((noreturn));
void psmac_usb_poll(void);
void psmac_usb_report(void);
void psmac_card_poll(void);
void psmac_button_init(void);
void psmac_button_poll(int lisa_on);
void bt_pi_poll(void);
void bt_pi_uart_pump(void);
void bt_pi_report(void);
void alice_net_attach(void *base);
void alice_status_attach(void *page);
int alice_fw_preload(const char *name, const uint8_t *data, uint32_t length);
void psmac_log_attach(uint8_t *window);
extern const uint8_t topaz8_chardata[];
extern const uint32_t topaz8_charloc[];
extern const int modulo;

static int active = -1;
static struct LisaMachine *machine;
static uint8_t *card_window;
static volatile uint32_t services_ready;
static const char *volatile park_reason;

/* input: core 3 (and core 1 at an enumeration) put events in, core 0 takes them out */
static struct InputEvent ring[RING_SLOTS];
static volatile uint32_t ring_head;
static volatile uint32_t ring_tail;
static volatile uint8_t producer_busy;
static uint8_t hid_modifiers;
static uint8_t alpha_lock;
static uint32_t keys_given;
static uint32_t mouse_given;
static uint32_t dropped;

/* speed: what was asked (16 the Lisa's own, 0 as fast as the Pi goes) and what runs */
static volatile uint32_t speed_wanted = 16;
static volatile uint32_t speed_running = 16;
static volatile uint32_t panel_open;
static volatile int power_pressed;          /* F10, the Lisa's soft power switch: core 0 acts on it */
void psmac_lisa_power_switch(void) { power_pressed = 1; }   /* the same switch, from the front panel's button (psmac_button.c) */
static volatile uint32_t panel_sequence;    /* changes whenever the panel's look changes */
static volatile uint32_t busy_percent;      /* the share of real time core 0 spends running the Lisa */
static volatile uint64_t lost_ms;
static const uint32_t speed_choices[5] = {16, 32, 64, 128, 0};
static const char *const speed_words[5] = {"1x", "2x", "4x", "8x", "max"};
static volatile int speed_save_now;         /* the panel changed the speed: core 3 writes lisa-speed.txt */
static char speed_option_text[16];          /* lisa.speed= as cmdline.txt gives it ("" when not given) */
/* 14 December 2026, the owner's "simulation of original Lisa speeds": the memory's and the ProFile's pace beside
 * the 68000's (lisa_board.h, lisaSetRamSpeed; lisa_profile.h, lisaProfileSetSpeed). 16 is the Lisa's own, 0 no
 * limit, which is the default and what there was before; the choices are the 68000's five. lisa.ramspeed= and
 * lisa.diskspeed= in cmdline.txt, the panel's M and D keys (O: all three the Lisa's own), a Lisa program through
 * the information call, and the remote control's /lisa/speed set them; core 0 puts them into the machine. */
static volatile uint32_t ram_wanted;
static volatile uint32_t disk_wanted;
static char ram_option_text[16];
static char disk_option_text[16];

/* the display, core 3's */
static uint8_t *frame;
static uint32_t frame_pitch;
static uint32_t frame_depth;
static uint32_t frame_x;
static uint32_t frame_y;
static int frame_swap;
static uint32_t frame_w;                    /* the buffer */
static uint32_t frame_h;
static uint32_t desk_w;                     /* lisa.screen=: the larger screen on offer, 0 for none */
static uint32_t desk_h;
static int desk_tall;                       /* its pixels the Lisa's shape, not square */
static uint32_t view_w = LISA_W;            /* what the Lisa shows now */
static uint32_t view_h = LISA_H;
static uint32_t view_bytes = ROW_BYTES;     /* a line of it */
/* what core 0's loop is doing, for the heartbeat (18 December 2026: the Pi 4's Lisa stopped at 238 s with its clock at +0 ms a second
 * and nothing to say whether the Lisa had turned itself off or the loop slept for good): 1 running the 68000, 2 sleeping until
 * real time catches up, 3 the Lisa is off (the power switch), 0 not yet */
static volatile uint32_t loop_state;
static volatile uint64_t pace_ahead_us;     /* how far ahead of real time machine time was when core 0 last went to sleep for it */
static volatile uint32_t pace_wakes;        /* and how many times that sleep has woken up (a count that stops: no wake-up events) */
static int view_filter;                     /* lisa.vfilter (default on): the stretched rows are averages (below, renderRow) */
static int view_tall = 1;                   /* the Lisa's own tall pixels: three rows for two */
static uint8_t shown[VIEW_BYTES_MAX];
static uint8_t row_valid[VIEW_ROWS_MAX];
/* 15 December 2026: the colour plane (lisa_board.h, LISA_CALL_COLOUR): the machine's buffer for it, and each
 * row's count (lisaColourRow) when it was last drawn */
static uint32_t colour_buffer[LISA_COLOUR_BYTES / 4];
static uint32_t row_colour[VIEW_ROWS_MAX];
static uint32_t panel_drawn = ~0u;
static uint64_t next_frame;
static uint32_t frames;

static inline uint64_t counterFrequency(void)
{
    uint64_t value;

    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(value));
    return value;
}

static int textEqual(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static int optionIs(const char *key, const char *value)
{
    const char *option = psmac_option(key);

    return option != 0 && textEqual(option, value);
}

/* Takes `size` bytes of the Pi's memory away from the kernel's pool, in 2 MiB granules (psmac_ppc.cpp's) */
static uintptr_t carve(uintptr_t size)
{
    uintptr_t base = (sys_memory[0].mb_Base + 0x1fffff) & ~(uintptr_t)0x1fffff;
    uintptr_t end = (base + size + 0x1fffff) & ~(uintptr_t)0x1fffff;

    if (end > sys_memory[0].mb_Base + sys_memory[0].mb_Size) {
        return 0;
    }
    sys_memory[0].mb_Size -= end - sys_memory[0].mb_Base;
    sys_memory[0].mb_Base = end;
    return base;
}

static void park(const char *why) __attribute__((noreturn));
static void park(const char *why)
{
    kprintf("[LISA] %s\n", why);
    psmac_splash_alert(0, "%s", why);
    park_reason = why;
    for (;;) {
        __asm__ volatile("wfe");
    }
}

/* ---------------- the ROMs from the container ---------------- */

struct LisaRoms {
    const uint8_t *hi;
    const uint8_t *lo;
    const uint8_t *io;
    const uint8_t *vsrom;
    const uint8_t *prom;
};

static uint32_t hex8(const uint8_t *p)
{
    uint32_t value = 0;

    for (int i = 0; i < 8; i++) {
        uint8_t c = p[i];
        value = value * 16 + (uint32_t)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return value;
}

/* Whether the name holds the part number's four digits (341-0175-H, 3410175H.BIN, ...) */
static int hasPart(const char *name, const char *digits)
{
    for (const char *p = name; *p; p++) {
        int i = 0;
        while (digits[i] && p[i] == digits[i]) {
            i++;
        }
        if (digits[i] == 0) {
            return 1;
        }
    }
    return 0;
}

static char lowerCase(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static int hasWord(const char *name, const char *word)
{
    for (const char *p = name; *p; p++) {
        int i = 0;
        while (word[i] && lowerCase(p[i]) == word[i]) {
            i++;
        }
        if (word[i] == 0) {
            return 1;
        }
    }
    return 0;
}

static int endsWith(const char *name, const char *ending)
{
    uint32_t n = 0;
    uint32_t e = 0;

    while (name[n]) {
        n++;
    }
    while (ending[e]) {
        e++;
    }
    if (e > n) {
        return 0;
    }
    return hasWord(name + n - e, ending);
}

/* The floppy state machine's PROM, 342-0172, as MAME and others name it */
static int isProm(const char *name)
{
    return hasPart(name, "0172") || hasWord(name, "statprom") || hasWord(name, "stateprom");
}

static int findRoms(const uint8_t *image, uint32_t size, struct LisaRoms *roms)
{
    uint32_t offset = 0;

    if (image == 0 || size < 110 || memcmp(image, "070701", 6) != 0) {
        return 0;
    }
    while (offset + 110 <= size && memcmp(image + offset, "070701", 6) == 0) {
        const uint8_t *header = image + offset;
        uint32_t file_size = hex8(header + 54);
        uint32_t name_size = hex8(header + 94);
        const char *name = (const char *)header + 110;
        uint32_t data = (offset + 110 + name_size + 3) & ~3u;
        const char *base = name;

        if (data + file_size > size || (name_size == 11 && memcmp(name, "TRAILER!!!", 10) == 0)) {
            break;
        }
        for (const char *p = name; *p; p++) {
            if (*p == '/') {
                base = p + 1;
            }
        }
        if (hasPart(base, "0175") && file_size == 8192) {
            roms->hi = image + data;
            kprintf("[LISA] container: %s, the boot ROM's high bytes\n", base);
        } else if (hasPart(base, "0176") && file_size == 8192) {
            roms->lo = image + data;
            kprintf("[LISA] container: %s, the boot ROM's low bytes\n", base);
        } else if (hasPart(base, "0290") && file_size == 4096) {
            roms->io = image + data;
            kprintf("[LISA] container: %s, the floppy controller's ROM\n", base);
        } else if (hasPart(base, "0229") && file_size == 256) {
            roms->vsrom = image + data;
            kprintf("[LISA] container: %s, the video state ROM\n", base);
        } else if (isProm(base) && file_size == 256) {
            roms->prom = image + data;
            kprintf("[LISA] container: %s, the floppy state machine's PROM\n", base);
        } else if (file_size != 0) {
            alice_fw_preload(base, image + data, file_size);
        }
        offset = (data + file_size + 3) & ~3u;
    }
    return roms->hi != 0 && roms->lo != 0;
}

/* ---------------- the SD card: ROMs, floppies, the ProFile, parameter memory ---------------- */

#define MAX_CARD_FILES 64
#define MAX_FLOPPIES 8
#define FLOPPY_BYTES (84 + 819200 + 1600 * 12 + 512)    /* an 800 KB DiskCopy 4.2 image, with room to spare */
#define FLOPPY_SECTORS ((FLOPPY_BYTES + 511) / 512)
/* a 10 MB ProFile's image is 10.4 MB. The evening of 14 December 2026 the bound went from 21 MB to 140: a
   Lisa OS whose ProFile driver is built with tools/lisa/edits/bigdisk.edits takes a drive of up to 262,136
   blocks, and the build makes disks of up to 127 MB, an image of 138.4 MB. The image is held in memory whole. */
#define PROFILE_MAX_BYTES (140u << 20)
#define PROFILE_SECTORS (PROFILE_MAX_BYTES / 512)
#define PM_SAVE_SECONDS 2
#define FLOPPY_GAP_MS 2000

int psmac_card_root_files(void (*cb)(const char *name, uint32_t size));
uint32_t psmac_card_root_newest(void);
int32_t psmac_card_read_file(const char *name, uint8_t *buf, uint32_t max);
int psmac_card_ppc_file(const char *name, int writable, uint32_t *size, char *found, uint32_t found_max);
int psmac_card_img_io(int h, int write, uint32_t lba, uint32_t n, void *buf, int wait);
int psmac_card_put_file(const char *name, const char *text, uint32_t len);
int psmac_card_writable(void);

struct CardFile {
    char name[64];
    uint32_t size;
};

static struct CardFile card_files[MAX_CARD_FILES];
static uint32_t card_file_count;

struct Floppy {
    char name[64];
    uint8_t *file;
    uint8_t *data;
    uint8_t *tags;
    int sides;
    int handle;                 /* the image's file on the card, to write to; -1: changes stay in memory */
    uint32_t bytes;
    uint32_t word;              /* core 3: where its search for a written sector goes on */
    uint8_t sums_due;           /* core 3: sectors went to the card since the header's checksums were made */
    uint32_t dirty[(FLOPPY_SECTORS + 31) / 32];
};

static struct Floppy floppies[MAX_FLOPPIES];
static uint32_t floppy_count;
static uint32_t floppy_next;            /* the disk that goes in after the next eject */
static volatile int32_t floppy_in = -1; /* the disk in the drive, -1 none */
static uint64_t floppy_out_at;          /* the counter at the last eject, 0 none waiting */
static volatile int floppy_manual;      /* the remote control has asked about floppies: a disk goes in only when asked */
static volatile int32_t floppy_asked = -1;  /* the disk the remote control asked for, -1 none */
static volatile int32_t floppy_held = -1;   /* the disk whose image the remote control is replacing, -1 none */
static int floppy_save;                 /* lisa.floppywrite=card: what Lisa OS writes to a disk goes to its image */
static int floppy_fujinet;              /* the FujiNet's diskette (M:, in media_mem) is in the drive */
static int floppy_left;                 /* it came out: the drive is the FujiNet's, no disk of the card's goes in */
static uint32_t floppy_written_back;
static uint32_t floppy_failed;

static char profile_name[64];
static int profile_handle = -1;
static uint8_t *profile_file;
static uint32_t profile_bytes;
static uint32_t profile_dirty[PROFILE_SECTORS / 32];
static uint32_t profile_written_back;
static uint32_t profile_failed;

static uint8_t pm_saved[LISA_PM_SIZE];
static uint8_t pm_seen[LISA_PM_SIZE];
static uint64_t pm_next;
static uint32_t pm_saves;

static void copyName(char *out, const char *name, uint32_t max)
{
    uint32_t i = 0;

    while (name[i] && i + 1 < max) {
        out[i] = name[i];
        i++;
    }
    out[i] = 0;
}

static void noteCardFile(const char *name, uint32_t size)
{
    if (card_file_count < MAX_CARD_FILES) {
        copyName(card_files[card_file_count].name, name, sizeof(card_files[0].name));
        card_files[card_file_count].size = size;
        card_file_count++;
    }
}

/* the same name without regard to case (FAT's way) */
static int sameName(const char *a, const char *b)
{
    while (*a && lowerCase(*a) == lowerCase(*b)) {
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

/* name order without regard to case, for the floppies */
static int nameBefore(const char *a, const char *b)
{
    while (*a && lowerCase(*a) == lowerCase(*b)) {
        a++;
        b++;
    }
    return lowerCase(*a) < lowerCase(*b);
}

/* The ROMs the container did not give, from the card's root */
static void cardRoms(struct LisaRoms *roms)
{
    static uint8_t hi[8192];
    static uint8_t lo[8192];
    static uint8_t io[4096];
    static uint8_t vsrom[256];
    static uint8_t prom[256];
    int hi_from = -1;
    int lo_from = -1;
    int hi_given = roms->hi != 0;
    int lo_given = roms->lo != 0;

    /* the boot ROM: of several revisions (3410175F, 3410175H, ...) the latest, the one whose name sorts last */
    for (uint32_t i = 0; i < card_file_count; i++) {
        const char *name = card_files[i].name;

        if (card_files[i].size == 8192 && hasPart(name, "0175") && !hi_given &&
            (hi_from < 0 || nameBefore(card_files[hi_from].name, name))) {
            hi_from = (int)i;
        } else if (card_files[i].size == 8192 && hasPart(name, "0176") && !lo_given &&
                   (lo_from < 0 || nameBefore(card_files[lo_from].name, name))) {
            lo_from = (int)i;
        }
    }
    for (uint32_t i = 0; i < card_file_count; i++) {
        const char *name = card_files[i].name;
        uint32_t size = card_files[i].size;
        const uint8_t **slot = 0;
        uint8_t *buffer = 0;
        const char *what = 0;

        if ((int)i == hi_from) {
            slot = &roms->hi, buffer = hi, what = "the boot ROM's high bytes";
        } else if ((int)i == lo_from) {
            slot = &roms->lo, buffer = lo, what = "the boot ROM's low bytes";
        } else if (hasPart(name, "0175") || hasPart(name, "0176")) {
            continue;
        } else if (hasPart(name, "0290") && size == 4096 && roms->io == 0) {
            slot = &roms->io, buffer = io, what = "the floppy controller's ROM";
        } else if (hasPart(name, "0229") && size == 256 && roms->vsrom == 0) {
            slot = &roms->vsrom, buffer = vsrom, what = "the video state ROM";
        } else if (isProm(name) && size == 256 && roms->prom == 0) {
            slot = &roms->prom, buffer = prom, what = "the floppy state machine's PROM";
        }
        if (slot != 0) {
            if (psmac_card_read_file(name, buffer, size) == (int32_t)size) {
                *slot = buffer;
                kprintf("[LISA] card: %s, %s\n", name, what);
            } else {
                kprintf("[LISA] card: %s could not be read\n", name);
            }
        }
    }
}

static int isFloppyName(const char *name, uint32_t size)
{
    if (size < 409600 || size > FLOPPY_BYTES || textEqual(name, profile_name)) {
        return 0;
    }
    return endsWith(name, ".dc42") || endsWith(name, ".image") || endsWith(name, ".img") || endsWith(name, ".dsk") ||
           endsWith(name, ".dc") || endsWith(name, ".diskcopy");
}

static void addFloppy(const char *name, uint32_t size)
{
    struct Floppy *f = &floppies[floppy_count];
    uintptr_t base;
    int32_t got;

    if (floppy_count >= MAX_FLOPPIES) {
        kprintf("[LISA] card: %s left out (%u floppies at most)\n", name, MAX_FLOPPIES);
        return;
    }
    base = size <= FLOPPY_BYTES ? carve(FLOPPY_BYTES) : 0;
    if (base == 0) {
        kprintf("[LISA] card: no memory for %s\n", name);
        return;
    }
    f->file = (uint8_t *)(KERNEL_ALIAS + base);
    got = psmac_card_read_file(name, f->file, FLOPPY_BYTES);
    f->sides = got > 0 ? lisaSonyImage(f->file, (uint32_t)got, &f->data, &f->tags) : 0;
    if (f->sides == 0) {
        kprintf("[LISA] card: %s is not a 400 KB or 800 KB disk image (%d bytes read)\n", name, (int)got);
        return;
    }
    copyName(f->name, name, sizeof(f->name));
    f->bytes = (uint32_t)got;
    f->handle = -1;
    if (floppy_save) {
        uint32_t size_now = 0;

        f->handle = psmac_card_ppc_file(name, 1, &size_now, 0, 0);
        if (f->handle >= 0 && size_now != f->bytes) {
            f->handle = -1;
        }
    }
    kprintf("[LISA] card: floppy %u, %s (%s)%s\n", floppy_count + 1, name, f->sides == 2 ? "800 KB" : "400 KB",
            !floppy_save ? "" : f->handle < 0 ? "; its changes stay in memory (no room to serve one more file)" :
            psmac_card_writable() ? "; what Lisa OS writes goes back to the card" :
            "; what Lisa OS writes would go back to the card (but the card is read only)");
    floppy_count++;
}

/* lisa.floppy=A,B,... in that order, or else every disk image in the root by name */
static void cardFloppies(void)
{
    const char *option = psmac_option("lisa.floppy");

    floppy_save = optionIs("lisa.floppywrite", "card");
    if (option != 0 && textEqual(option, "none")) {
        kprintf("[LISA] lisa.floppy=none: the drive stays empty\n");
        return;
    }
    if (option != 0) {
        char list[128];
        char *p = list;

        copyName(list, option, sizeof(list));
        while (*p) {
            char *start = p;
            while (*p && *p != ',') {
                p++;
            }
            if (*p == ',') {
                *p++ = 0;
            }
            int found = 0;
            for (uint32_t i = 0; i < card_file_count && !found; i++) {
                if (sameName(card_files[i].name, start)) {
                    addFloppy(card_files[i].name, card_files[i].size);
                    found = 1;
                }
            }
            if (!found && *start) {
                kprintf("[LISA] lisa.floppy: %s is not in the card's root\n", start);
            }
        }
        return;
    }
    for (;;) {
        int best = -1;

        for (uint32_t i = 0; i < card_file_count; i++) {
            if (card_files[i].size != 0 && isFloppyName(card_files[i].name, card_files[i].size) &&
                (best < 0 || nameBefore(card_files[i].name, card_files[best].name))) {
                best = (int)i;
            }
        }
        if (best < 0) {
            break;
        }
        addFloppy(card_files[best].name, card_files[best].size);
        card_files[best].size = 0;      /* taken */
    }
}

/* the file's sectors that hold bytes [offset, offset + length) are to go to the card */
static void markSectors(uint32_t *dirty, uint32_t offset, uint32_t length)
{
    for (uint32_t s = offset / 512; s <= (offset + length - 1) / 512; s++) {
        __atomic_fetch_or(&dirty[s / 32], 1u << (s % 32), __ATOMIC_RELEASE);
    }
}

/* Core 0: the ProFile's block went into the file's copy in memory; its sectors are to go to the card */
static void profileWritten(void *context, uint32_t block)
{
    struct LisaProfile *p = context;

    markSectors(profile_dirty, (uint32_t)(p->data - profile_file) + block * 512, 512);
    markSectors(profile_dirty, (uint32_t)(p->tags - profile_file) + block * LISA_PROFILE_TAG, LISA_PROFILE_TAG);
}

/* Core 0: a track the Lisa wrote was decoded into the disk image's copy in memory and changed this block */
static void floppyWritten(void *context, uint32_t block)
{
    struct Floppy *f = context;

    if (f->handle < 0) {
        return;
    }
    markSectors(f->dirty, (uint32_t)(f->data - f->file) + block * 512, 512);
    if (f->tags != 0) {
        markSectors(f->dirty, (uint32_t)(f->tags - f->file) + block * 12, 12);
    }
}

static void cardProfile(struct LisaMachine *m)
{
    const char *option = psmac_option("lisa.profile");
    uint32_t size = 0;
    uint8_t *data;
    uint8_t *tags;
    uint32_t blocks;

    copyName(profile_name, option != 0 ? option : "lisa-profile.dc42", sizeof(profile_name));
    if (textEqual(profile_name, "none")) {
        return;
    }
    profile_handle = psmac_card_ppc_file(profile_name, 1, &size, 0, 0);
    if (profile_handle < 0) {
        kprintf("[LISA] card: no %s: the Lisa has no ProFile (copy the empty one from the package to the card)\n",
                profile_name);
        return;
    }
    if (size > PROFILE_MAX_BYTES) {
        kprintf("[LISA] card: %s is too big for a ProFile (%u bytes)\n", profile_name, size);
        profile_handle = -1;
        return;
    }
    uintptr_t base = carve((size + 511) & ~511u);
    if (base == 0) {
        kprintf("[LISA] card: no memory for %s\n", profile_name);
        profile_handle = -1;
        return;
    }
    profile_file = (uint8_t *)(KERNEL_ALIAS + base);
    profile_bytes = size;
    uint32_t sectors = (size + 511) / 512;
    if (psmac_card_img_io(profile_handle, 0, 0, sectors, profile_file, 1) != (int)sectors) {
        kprintf("[LISA] card: %s could not be read\n", profile_name);
        profile_handle = -1;
        return;
    }
    if (!lisaProfileImage(profile_file, size, &data, &tags, &blocks)) {
        kprintf("[LISA] card: %s is not a ProFile image (DiskCopy 4.2 of 532-byte blocks)\n", profile_name);
        profile_handle = -1;
        return;
    }
    lisaProfileAttach(&m->profile, data, tags, blocks);
    m->profile.written = profileWritten;
    m->profile.written_context = &m->profile;
    kprintf("[LISA] card: the ProFile is %s, %u blocks (%u MB); what Lisa OS writes goes back to the card%s\n",
            profile_name, blocks, (blocks * 512 + (1u << 19)) >> 20, psmac_card_writable() ? "" : " (but the card is read only)");
}

static void cardParameterMemory(struct LisaMachine *m)
{
    uint8_t pm[LISA_PM_SIZE];

    if (psmac_card_read_file("lisa-pm.bin", pm, sizeof(pm)) == LISA_PM_SIZE) {
        memcpy(&m->fdc.ram[LISA_PM_OFFSET], pm, LISA_PM_SIZE);
        kprintf("[LISA] card: parameter memory from lisa-pm.bin (the boot device %u)\n", pm[4] >> 4);
    } else {
        kprintf("[LISA] card: no lisa-pm.bin: parameter memory starts empty, as with a flat battery\n");
    }
    memcpy(pm_saved, &m->fdc.ram[LISA_PM_OFFSET], LISA_PM_SIZE);
    memcpy(pm_seen, pm_saved, LISA_PM_SIZE);
}

/* Core 0, between slices: a disk goes in at the start and two seconds after each eject, the next in turn.
 * 15 December 2026: not after the FujiNet's diskette (M:) comes out. The FujiNet mounts into an empty drive, so
 * a disk of the card's would take the place the user is about to mount the next one into; the drive is left to
 * the FujiNet from then on, and only the remote control (which asks for a disk by name) puts one of the card's in. */
static void floppyService(void)
{
    struct LisaSony *drive = &machine->fdc.drive;

    if (__atomic_load_n(&floppy_count, __ATOMIC_ACQUIRE) == 0 || !machine->fdc.have_prom) {
        return;
    }
    if (drive->inserted && machine->media_mem != 0 && drive->data >= machine->media_mem &&
            drive->data < machine->media_mem + machine->media_max) {
        if (floppy_in >= 0) {           /* the card's disk went out and the FujiNet's came in between two looks */
            kprintf("[LISA] %s ejected\n", floppies[floppy_in].name);
            floppy_in = -1;
        }
        floppy_fujinet = 1;
        return;
    }
    if (drive->inserted) {
        return;
    }
    if (floppy_fujinet) {
        floppy_fujinet = 0;
        floppy_left = 1;
        kprintf("[LISA] the FujiNet's diskette ejected: the drive is left to the FujiNet (no disk of the card's "
                "goes in by itself until the next start)\n");
        return;
    }
    if (floppy_in >= 0) {
        kprintf("[LISA] %s ejected\n", floppies[floppy_in].name);
        floppy_in = -1;
        floppy_out_at = psmac_counter();
        return;
    }
    if (floppy_out_at != 0 && psmac_counter() - floppy_out_at < counterFrequency() * FLOPPY_GAP_MS / 1000) {
        return;
    }
    if (floppy_left && !floppy_manual) {
        return;
    }
    if (floppy_manual) {
        int32_t asked = floppy_asked;

        if (asked < 0 || asked == floppy_held || (uint32_t)asked >= floppy_count) {
            return;
        }
        floppy_next = (uint32_t)asked;
        floppy_asked = -1;
    }
    struct Floppy *f = &floppies[floppy_next];
    lisaSonyInsert(drive, f->data, f->tags, f->sides, 1);
    drive->written = floppyWritten;     /* after the insert: that decodes the last disk's last track first */
    drive->written_context = f;
    floppy_in = (int32_t)floppy_next;
    floppy_out_at = 0;
    kprintf("[LISA] %s in the drive (disk %u of %u)\n", f->name, floppy_next + 1, floppy_count);
    floppy_next = (floppy_next + 1) % floppy_count;
}

/* Core 3: sectors of a file's copy in memory that are marked go to the card, at most *budget of them, the search
 * going on from *word. 0: the card is busy or refused, no more this turn */
static int writeBack(int handle, const uint8_t *file, uint32_t bytes, uint32_t *dirty, uint32_t *word, int *budget,
                     uint32_t *written, uint32_t *failed)
{
    static uint8_t sector[512];
    uint32_t words = ((bytes + 511) / 512 + 31) / 32;

    for (uint32_t n = 0; n < words && *budget > 0; n++, *word = (*word + 1) % words) {
        while (*budget > 0 && __atomic_load_n(&dirty[*word], __ATOMIC_ACQUIRE) != 0) {
            uint32_t bits = __atomic_load_n(&dirty[*word], __ATOMIC_ACQUIRE);
            uint32_t bit = (uint32_t)__builtin_ctz(bits);
            uint32_t s = *word * 32 + bit;

            __atomic_fetch_and(&dirty[*word], ~(1u << bit), __ATOMIC_ACQ_REL);
            memcpy(sector, file + (size_t)s * 512, 512);
            int done = psmac_card_img_io(handle, 1, s, 1, sector, 0);
            if (done != 1) {
                if (done < 0) {
                    (*failed)++;
                }
                __atomic_fetch_or(&dirty[*word], 1u << bit, __ATOMIC_RELEASE);
                return 0;           /* again on the next turn */
            }
            (*written)++;
            (*budget)--;
        }
    }
    return 1;
}

static int anyMarked(const uint32_t *dirty, uint32_t bytes)
{
    uint32_t words = ((bytes + 511) / 512 + 31) / 32;

    for (uint32_t n = 0; n < words; n++) {
        if (__atomic_load_n(&dirty[n], __ATOMIC_ACQUIRE) != 0) {
            return 1;
        }
    }
    return 0;
}

/* Core 3: the ProFile's and the floppies' written sectors to the card, a few at a time; a DiskCopy 4.2 floppy
 * image's checksums once its sectors are there; parameter memory when it has settled */
static void cardService(void)
{
    static uint32_t word;
    int budget = 16;
    int card_free = psmac_card_writable();

    if (card_free && profile_handle >= 0) {
        card_free = writeBack(profile_handle, profile_file, profile_bytes, profile_dirty, &word, &budget,
                              &profile_written_back, &profile_failed);
    }
    for (uint32_t i = 0; i < floppy_count && card_free && budget > 0; i++) {
        struct Floppy *f = &floppies[i];
        uint32_t before = floppy_written_back;

        if (f->handle < 0) {
            continue;
        }
        card_free = writeBack(f->handle, f->file, f->bytes, f->dirty, &f->word, &budget, &floppy_written_back,
                              &floppy_failed);
        if (floppy_written_back != before) {
            f->sums_due = 1;
        }
        if (card_free && f->sums_due && !anyMarked(f->dirty, f->bytes)) {
            /* The header's two checksums are the kernel's to keep (Lisa OS knows nothing of them). They are
             * made here, from memory the Lisa may be writing to: a block that changes meanwhile is marked
             * after it is copied, its sector goes to the card, and the checksums are made again. */
            f->sums_due = 0;
            if (f->data != f->file) {
                uint8_t was[8];

                memcpy(was, f->file + 72, 8);
                lisaSonyDc42Checksums(f->file);
                if (memcmp(was, f->file + 72, 8) != 0) {
                    markSectors(f->dirty, 72, 8);
                }
            }
        }
    }
    uint64_t now = psmac_counter();
    if (now >= pm_next) {
        uint8_t pm[LISA_PM_SIZE];

        pm_next = now + counterFrequency() * PM_SAVE_SECONDS;
        memcpy(pm, &machine->fdc.ram[LISA_PM_OFFSET], LISA_PM_SIZE);
        if (memcmp(pm, pm_seen, LISA_PM_SIZE) != 0) {
            memcpy(pm_seen, pm, LISA_PM_SIZE);      /* changing: saved once it has stayed the same */
        } else if (memcmp(pm, pm_saved, LISA_PM_SIZE) != 0 && psmac_card_writable() &&
                   psmac_card_put_file("lisa-pm.bin", (const char *)pm, LISA_PM_SIZE) == 0) {
            memcpy(pm_saved, pm, LISA_PM_SIZE);
            pm_saves++;
            kprintf("[LISA] parameter memory changed: saved in lisa-pm.bin (the boot device %u)\n", pm[4] >> 4);
        }
    }
}

/* ---------------- the clock ----------------
 * The Pi has no clock of its own, so the real time comes from, in order: lisa.date= (and lisa.time=) in
 * cmdline.txt; otherwise the later of lisa-clock.txt, which this kernel rewrites every few minutes while the
 * Lisa runs, and the newest file on the card (a PC sets its date when it copies one there); otherwise
 * nothing, and the Lisa says its clock is not set. The COPS is given today as lisa_date.h's stand-in year,
 * or, with lisa.years=real (for a Lisa OS built with tools/lisa/edits/years.edits) or lisa.years=YYYY (one built
 * with years-from.edits for the sixteen years from YYYY), as the real year.
 * The kernel keeps the real time (clock_base at counter clock_counter) and puts the COPS right when it has
 * drifted; when the Lisa sets its own clock, the real time moves by what the Lisa changed. */

#define CLOCK_CHECK_SECONDS 10
#define CLOCK_SAVE_SECONDS 300

static volatile int64_t clock_base;         /* the real time, seconds from 1970, at clock_counter */
static volatile uint64_t clock_counter;
static volatile int clock_known;
static uint32_t clock_sets_seen;
static uint64_t clock_next_check;
static uint64_t clock_next_save;
static volatile uint32_t clock_saves;
static volatile int clock_save_now;         /* core 0 asks core 3 to save at once (the Lisa set its clock) */

static int64_t clockNow(void)
{
    return clock_base + (int64_t)((psmac_counter() - clock_counter) / counterFrequency());
}

static void clockGive(struct LisaCops *cops, int64_t now)
{
    unsigned nibble, day, hour, minute, second;

    if (lisaDateToClock(now, &nibble, &day, &hour, &minute, &second)) {
        lisaCopsSetClock(cops, nibble, day, hour, minute, second);
    }
}

static int64_t copsSeconds(const struct LisaCops *cops)
{
    return lisaDateFromClock(cops->year, cops->day, cops->hour, cops->minute, cops->second);
}

static void cardClock(struct LisaMachine *m)
{
    const char *date = psmac_option("lisa.date");
    int64_t t = -1;
    const char *from = 0;
    char text[32];

    /* lisa.years=real: the sixteen years from LISA_YEARS_FIRST; lisa.years=YYYY: the sixteen from that year, for
     * a Lisa OS built with --years YYYY. Anything else is said, and the stand-ins are kept */
    {
        const char *years = psmac_option("lisa.years");
        int first = years != 0 ? lisaDateYearsWord(years) : 0;

        if (first < 0) {
            kprintf("[LISA] clock: lisa.years=%s is not real, stand-in or a year from %u to %u: stand-in years\n",
                    years, LISA_YEARS_FIRST, LISA_YEARS_FIRST_MAX);
            first = 0;
        }
        lisaDateRealYears(first);
    }

    if (date != 0) {
        t = lisaDateParse(date, psmac_option("lisa.time"));
        from = "lisa.date=";
        if (t < 0) {
            kprintf("[LISA] clock: lisa.date=%s is not a date (YYYY-MM-DD, with lisa.time=HH:MM)\n", date);
        }
    }
    if (t < 0 && card_file_count != 0) {
        int32_t n = psmac_card_read_file("lisa-clock.txt", (uint8_t *)text, sizeof(text) - 1);
        uint32_t stamp = psmac_card_root_newest();

        if (n >= 10) {
            text[n] = 0;
            for (int32_t i = 0; i < n; i++) {
                if (text[i] == '\n' || text[i] == '\r') {
                    text[i] = 0;
                }
            }
            t = lisaDateParse(text, 0);
            from = "lisa-clock.txt";
        }
        if (stamp != 0) {
            unsigned fdate = stamp >> 16, ftime = stamp & 0xffff;
            int64_t f = lisaDateSeconds(1980 + (int32_t)(fdate >> 9), (fdate >> 5) & 15, fdate & 31, ftime >> 11,
                                        (ftime >> 5) & 63, (ftime & 31) * 2);
            if (f > t) {
                t = f;
                from = "the newest file on the card";
            }
        }
    }
    unsigned nibble, day, hour, minute, second;
    if (t > 0 && lisaDateRealYearsOn() && !lisaDateToClock(t, &nibble, &day, &hour, &minute, &second)) {
        kprintf("[LISA] clock: this lisa.years takes %u-%u only\n", (unsigned)lisaDateRealYearsOn(),
                (unsigned)lisaDateRealYearsOn() + 15);
    }
    if (t <= 0 || !lisaDateToClock(t, &nibble, &day, &hour, &minute, &second)) {
        kprintf("[LISA] clock: no date (lisa.date=YYYY-MM-DD in cmdline.txt, or set it in the Lisa): the Lisa will say its clock is not set\n");
        return;
    }
    clock_counter = psmac_counter();
    clock_base = t;
    clock_known = 1;
    clockGive(&m->cops, t);
    lisaDateFormat(t, text);
    text[19] = 0;
    if (lisaDateRealYearsOn()) {
        kprintf("[LISA] clock: %s from %s, the real year (lisa.years: %u-%u)\n", text, from,
                (unsigned)lisaDateRealYearsOn(), (unsigned)lisaDateRealYearsOn() + 15);
    } else {
        kprintf("[LISA] clock: %s from %s; the Lisa is told %u, day %u, which has the same calendar\n", text,
                from, 1980 + nibble, day);
    }
}

static void ntpTake(void);                  /* the network time, below */

/* Core 0, between slices */
static void clockService(void)
{
    struct LisaCops *cops = &machine->cops;
    uint64_t now = psmac_counter();

    if (cops->setting != 0) {
        return;
    }
    ntpTake();
    if (cops->clock_sets != clock_sets_seen) {
        char text[24];

        clock_sets_seen = cops->clock_sets;
        if (clock_known) {
            unsigned nibble, day, hour, minute, second;
            int64_t real = clockNow();

            if (lisaDateToClock(real, &nibble, &day, &hour, &minute, &second)) {
                clock_base = real + (copsSeconds(cops) - lisaDateFromClock(nibble, day, hour, minute, second));
                clock_counter = now;
            }
        } else {
            clock_base = copsSeconds(cops);     /* only the stand-in year is known: taken as it is */
            clock_counter = now;
            clock_known = 1;
        }
        lisaDateFormat(clock_base, text);
        text[19] = 0;
        kprintf("[LISA] clock: the Lisa set its clock; the real time is now taken as %s\n", text);
        clock_save_now = 1;
        clock_next_check = now + counterFrequency() * CLOCK_CHECK_SECONDS;
        return;
    }
    if (!clock_known || now < clock_next_check) {
        return;
    }
    clock_next_check = now + counterFrequency() * CLOCK_CHECK_SECONDS;
    unsigned nibble, day, hour, minute, second;
    if (lisaDateToClock(clockNow(), &nibble, &day, &hour, &minute, &second)) {
        int64_t drift = copsSeconds(cops) - lisaDateFromClock(nibble, day, hour, minute, second);

        if (drift > 2 || drift < -2) {
            lisaCopsSetClock(cops, nibble, day, hour, minute, second);   /* behind after a stall, or a new year */
        }
    }
}

/* Core 3: lisa-clock.txt every few minutes, so the next start goes on from about here */
static void clockSave(void)
{
    uint64_t now = psmac_counter();
    char text[24];

    if (!clock_known || !psmac_card_writable() || (!clock_save_now && now < clock_next_save)) {
        return;
    }
    unsigned n = lisaDateFormat(clockNow(), text);
    if (psmac_card_put_file("lisa-clock.txt", text, n) == 0) {
        clock_save_now = 0;
        clock_saves++;
        clock_next_save = now + counterFrequency() * CLOCK_SAVE_SECONDS;
    }
}

/* ---------------- the speed across starts ----------------
 * The speed chosen in the panel is kept in lisa-speed.txt: the choice on its first line, and on its second
 * the lisa.speed= that cmdline.txt had when it was chosen. At the next start the file wins while cmdline.txt
 * still says the same, so editing lisa.speed= in cmdline.txt is never overruled by an older choice. */

static uint32_t speedFromWord(const char *word, int *known)
{
    *known = 1;
    if (word[0] == 'm') {
        return 0;
    }
    if (word[0] >= '1' && word[0] <= '9') {
        uint32_t factor = (uint32_t)(word[0] - '0');
        return factor >= 8 ? 128 : factor >= 4 ? 64 : factor >= 2 ? 32 : 16;
    }
    *known = 0;
    return 16;
}

/* cmdline.txt's word for one of the paces into text (kept for lisa-speed.txt) and, if it is one, into *wanted */
static int paceOption(const char *name, char *text, volatile uint32_t *wanted)
{
    const char *option = psmac_option(name);
    unsigned n = 0;
    int known = 0;

    if (option != 0) {
        while (n < sizeof(speed_option_text) - 1 && option[n] > ' ') {
            text[n] = option[n];
            n++;
        }
        text[n] = 0;
        uint32_t speed = speedFromWord(text, &known);
        if (known) {
            *wanted = speed;
        }
    }
    return known;
}

/* lisa-speed.txt, its words parted by NULs: the word that begins with key, past the key; 0 if there is none */
static const char *fileWord(const char *text, int32_t length, const char *key)
{
    int32_t n = (int32_t)strlen(key);

    for (int32_t i = 0; i + n <= length; i++) {
        if ((i == 0 || text[i - 1] == 0) && memcmp(&text[i], key, (size_t)n) == 0) {
            return &text[i + n];
        }
    }
    return 0;
}

/* Core 0, at the start: cmdline.txt's lisa.speed=, or the card's lisa-speed.txt while that still agrees; and
 * the same for the memory's and the ProFile's pace, each by itself (the file's ram= and disk= words, written
 * with the lisa.ramspeed= and lisa.diskspeed= of their day) */
static const char *cardSpeed(void)
{
    const char *from = "the Lisa's own, with no lisa.speed=";
    char text[160];
    int known;

    if (paceOption("lisa.speed", speed_option_text, &speed_wanted)) {
        from = "lisa.speed=";
    }
    paceOption("lisa.ramspeed", ram_option_text, &ram_wanted);
    paceOption("lisa.diskspeed", disk_option_text, &disk_wanted);
    if (card_file_count == 0) {
        return from;
    }
    int32_t got = psmac_card_read_file("lisa-speed.txt", (uint8_t *)text, sizeof(text) - 1);
    if (got <= 0) {
        return from;
    }
    text[got] = 0;
    for (int32_t i = 0; i < got; i++) {
        if (text[i] == '\n' || text[i] == '\r' || text[i] == ' ') {
            text[i] = 0;
        }
    }
    const char *said = fileWord(text, got, "lisa.ramspeed=");
    const char *word = fileWord(text, got, "ram=");
    if (said != 0 && word != 0 && strcmp(said, ram_option_text) == 0) {
        uint32_t speed = speedFromWord(word, &known);
        if (known) {
            ram_wanted = speed;
        }
    }
    said = fileWord(text, got, "lisa.diskspeed=");
    word = fileWord(text, got, "disk=");
    if (said != 0 && word != 0 && strcmp(said, disk_option_text) == 0) {
        uint32_t speed = speedFromWord(word, &known);
        if (known) {
            disk_wanted = speed;
        }
    }
    said = fileWord(text, got, "lisa.speed=");
    if (said == 0 || strcmp(said, speed_option_text) != 0) {
        kprintf("[LISA] lisa-speed.txt is for another lisa.speed= than cmdline.txt's: cmdline.txt wins\n");
        return from;
    }
    uint32_t speed = speedFromWord(text, &known);
    if (!known) {
        return from;
    }
    speed_wanted = speed;
    return "lisa-speed.txt (the panel's last choice)";
}

static int speedIndex(uint32_t speed16);

/* Core 3: once the Lisa has turned itself off, a line when everything it wrote is on the card */
static void offService(void)
{
    static int told;
    int psmac_card_idle(void);

    if (machine->cops.power) {
        told = 0;
        return;
    }
    if (told) {
        return;
    }
    for (uint32_t w = 0; w < PROFILE_SECTORS / 32; w++) {
        if (__atomic_load_n(&profile_dirty[w], __ATOMIC_ACQUIRE) != 0) {
            return;
        }
    }
    if (memcmp(&machine->fdc.ram[LISA_PM_OFFSET], pm_saved, LISA_PM_SIZE) != 0) {
        return;                                 /* parameter memory still to be saved */
    }
    if (psmac_card_idle()) {
        told = 1;
        kprintf("[LISA] the Lisa is off and everything is on the card: the Pi can be switched off\n");
    }
}

/* Core 3: lisa-speed.txt when the panel has changed the speed */
static void speedSave(void)
{
    char text[160];
    unsigned n = 0;

    if (!speed_save_now || !psmac_card_writable()) {
        return;
    }
    const char *const parts[] = {
        speed_words[speedIndex(speed_wanted)], "\nlisa.speed=", speed_option_text,
        "\nram=", speed_words[speedIndex(ram_wanted)], "\nlisa.ramspeed=", ram_option_text,
        "\ndisk=", speed_words[speedIndex(disk_wanted)], "\nlisa.diskspeed=", disk_option_text, "\n",
    };
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        for (const char *o = parts[i]; *o != 0 && n < sizeof(text); o++) {
            text[n++] = *o;
        }
    }
    speed_save_now = 0;
    if (psmac_card_put_file("lisa-speed.txt", text, n) == 0) {
        kprintf("[LISA] the speed saved in lisa-speed.txt\n");
    }
}

/* ---------------- input ---------------- */

/* USB HID usages to the Lisa keyboard's key codes (the Lisa Hardware Reference Manual's table: row times 16
 * plus column). 0 is no key. The PC's arrows go to the numeric pad's arrow keys, Escape to ` ~. */
static const uint8_t HID_TO_LISA[0x64] = {
    [0x04] = 0x70, [0x05] = 0x6e, [0x06] = 0x6d, [0x07] = 0x7b, [0x08] = 0x60, [0x09] = 0x69, /* A B C D E F */
    [0x0a] = 0x6a, [0x0b] = 0x6b, [0x0c] = 0x53, [0x0d] = 0x54, [0x0e] = 0x55, [0x0f] = 0x59, /* G H I J K L */
    [0x10] = 0x58, [0x11] = 0x6f, [0x12] = 0x5f, [0x13] = 0x44, [0x14] = 0x75, [0x15] = 0x65, /* M N O P Q R */
    [0x16] = 0x76, [0x17] = 0x66, [0x18] = 0x52, [0x19] = 0x6c, [0x1a] = 0x77, [0x1b] = 0x7a, /* S T U V W X */
    [0x1c] = 0x67, [0x1d] = 0x79,                                                             /* Y Z */
    [0x1e] = 0x74, [0x1f] = 0x71, [0x20] = 0x72, [0x21] = 0x73, [0x22] = 0x64,               /* 1 2 3 4 5 */
    [0x23] = 0x61, [0x24] = 0x62, [0x25] = 0x63, [0x26] = 0x50, [0x27] = 0x51,               /* 6 7 8 9 0 */
    [0x28] = 0x48, [0x29] = 0x68, [0x2a] = 0x45, [0x2b] = 0x78, [0x2c] = 0x5c,               /* Return Esc BS Tab Space */
    [0x2d] = 0x40, [0x2e] = 0x41, [0x2f] = 0x56, [0x30] = 0x57, [0x31] = 0x42,               /* - = [ ] \ */
    [0x33] = 0x5a, [0x34] = 0x5b, [0x35] = 0x68, [0x36] = 0x5d, [0x37] = 0x5e, [0x38] = 0x4c, /* ; ' ` , . / */
    [0x4c] = 0x45,                                                                            /* Delete: Backspace */
    [0x4f] = 0x23, [0x50] = 0x22, [0x51] = 0x2b, [0x52] = 0x27,                               /* right left down up */
    [0x53] = 0x20, [0x54] = 0x27, [0x55] = 0x23, [0x56] = 0x21, [0x57] = 0x22, [0x58] = 0x2f, /* Clear / * - + Enter */
    [0x59] = 0x4d, [0x5a] = 0x2d, [0x5b] = 0x2e, [0x5c] = 0x28, [0x5d] = 0x29, [0x5e] = 0x2a, /* pad 1-6 */
    [0x5f] = 0x24, [0x60] = 0x25, [0x61] = 0x26, [0x62] = 0x49, [0x63] = 0x2c,               /* pad 7-9 0 . */
};

#define LISA_SHIFT 0x7e
#define LISA_COMMAND 0x7f
#define LISA_OPTION 0x7c
#define LISA_RIGHT_OPTION 0x4e
#define LISA_ALPHA_LOCK 0x7d
#define LISA_ENTER 0x46
#define HID_CAPS_LOCK 0x39
#define HID_F10 0x43
#define HID_F11 0x44
#define HID_F12 0x45

void psmac_lisa_input(uint32_t type, int32_t a, int32_t b, int32_t c)
{
    while (__atomic_test_and_set(&producer_busy, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
    uint32_t head = ring_head;
    if (head - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE) >= RING_SLOTS) {
        dropped++;
    } else {
        struct InputEvent *event = &ring[head % RING_SLOTS];
        event->type = type;
        event->a = a;
        event->b = b;
        event->c = c;
        __atomic_store_n(&ring_head, head + 1, __ATOMIC_RELEASE);
    }
    __atomic_clear(&producer_busy, __ATOMIC_RELEASE);
}

/* The modifier byte: Shift to Shift, Alt to Option (left and right), the GUI keys to the Apple key */
static void syncModifiers(uint8_t now)
{
    static const struct {
        uint8_t mask;
        uint8_t code;
    } map[] = {
        {0x02 | 0x20, LISA_SHIFT}, {0x04, LISA_OPTION}, {0x40, LISA_RIGHT_OPTION}, {0x08 | 0x80, LISA_COMMAND},
    };

    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        int was = (hid_modifiers & map[i].mask) != 0;
        int is = (now & map[i].mask) != 0;
        if (was != is) {
            lisaCopsKey(&machine->cops, map[i].code, is);
            keys_given++;
        }
    }
    hid_modifiers = now;
}

static int speedIndex(uint32_t speed16)
{
    for (int i = 0; i < 5; i++) {
        if (speed_choices[i] == speed16) {
            return i;
        }
    }
    return 0;
}

/* Core 0: a Lisa program (Aurora68's tool on the Office System's disk, tools/lisa/a68info) asked for a speed
 * through the information call. One of the panel's five is taken as the panel's own choice is, and kept in
 * lisa-speed.txt like it; anything else is refused, so a program cannot set what the panel could not undo. */
static void programSpeed(uint32_t asked)
{
    for (int i = 0; i < 5; i++) {
        if (speed_choices[i] == asked) {
            if (asked != speed_wanted) {
                speed_wanted = asked;
                kprintf("[LISA] a Lisa program: the processor at %s\n", i == 4 ? "the Pi's best" :
                        i == 0 ? "the Lisa's own 5 MHz" : i == 1 ? "2x" : i == 2 ? "4x" : "8x");
                speed_save_now = 1;
                panel_sequence++;
            }
            return;
        }
    }
    kprintf("[LISA] a Lisa program asked for the processor at %u/16 of the Lisa's own: not one of the panel's, left\n",
            asked);
}

static const char *speedWord(uint32_t speed16);

/* Core 0: the same for the memory's pace or the ProFile's (information call, level 4) */
static void programPace(const char *what, volatile uint32_t *wanted, uint32_t asked)
{
    for (int i = 0; i < 5; i++) {
        if (speed_choices[i] == asked) {
            if (asked != *wanted) {
                *wanted = asked;
                kprintf("[LISA] a Lisa program: %s at %s\n", what, speedWord(asked));
                speed_save_now = 1;
                panel_sequence++;
            }
            return;
        }
    }
    kprintf("[LISA] a Lisa program asked for %s at %u/16 of its own: not one of the five, left\n", what, asked);
}

/* 16 December 2026: the zone, in one place for LISA_CALL_ZONE, LISA_CALL_ZONE_RULE and the network time. The owner
 * asked for the Clock to set the zone "using same breakdown as Linux uses": Aurora68 Clock chooses a zone of the tz
 * database and tells it here (lisa_board.h, level 13), and it is kept in lisa-tz.txt on the card ("Region/City RULE"),
 * which comes before lisa.tz= at the next start. Core 0 reads it at the start (zoneLoad) and answers the calls;
 * zone_seq tells core 3 of a new one, which it saves and makes the network's time local with (docs/28, section 72). */
static struct TimeZone lisa_zone;
static int lisa_zone_known;
static char lisa_zone_name[32];
static char lisa_zone_rule[48];
static volatile uint32_t zone_seq;          /* core 0 to core 3: a zone chosen on the Lisa */
static volatile uint32_t ntp_seq;           /* core 3 to core 0: a new time (the network time, below) */

static void zoneCopy(char *to, const char *from, unsigned room)
{
    unsigned n = 0;

    while (from[n] != 0 && n + 1 < room) {
        to[n] = from[n];
        n++;
    }
    to[n] = 0;
}

/* Core 0, at the start: lisa-tz.txt, or lisa.tz= */
static void zoneLoad(void)
{
    char text[96];
    int32_t n = card_file_count != 0 ? psmac_card_read_file("lisa-tz.txt", (uint8_t *)text, sizeof(text) - 1) : -1;
    const char *option = psmac_option("lisa.tz");

    if (n > 0) {
        char *rule = text;

        text[n] = 0;
        while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == ' ')) {
            text[--n] = 0;
        }
        for (int32_t i = 0; i < n; i++) {
            if (text[i] == ' ') {
                text[i] = 0;
                rule = text + i + 1;
                break;
            }
        }
        if (rule != text && psmac_tz_parse(rule, &lisa_zone)) {
            zoneCopy(lisa_zone_name, text, sizeof(lisa_zone_name));
            zoneCopy(lisa_zone_rule, rule, sizeof(lisa_zone_rule));
            lisa_zone_known = 1;
            kprintf("[LISA] clock: the zone %s (%s), chosen on the Lisa (lisa-tz.txt)%s\n", lisa_zone_name,
                    lisa_zone_rule, option != 0 ? "; lisa.tz= is not used" : "");
            return;
        }
        kprintf("[LISA] clock: lisa-tz.txt is not a zone the kernel understands: left aside\n");
    }
    if (option != 0 && psmac_tz_parse(option, &lisa_zone)) {
        lisa_zone_name[0] = 0;
        zoneCopy(lisa_zone_rule, option, sizeof(lisa_zone_rule));
        lisa_zone_known = 1;
    }
}

/* 15 December 2026: LISA_CALL_ZONE (lisa_board.h, level 7), so that Aurora68's Clock can make the UTC an NTP server
 * gives local, as the kernel's own network time does (ntpSetup). The summer time is the one in force at the Lisa's
 * clock less the standard offset, near enough to UTC for it. */
static int hostZone(struct LisaMachine *m)
{
    int summer = 0;

    (void)m;
    if (!lisa_zone_known) {
        return LISA_ZONE_UNKNOWN;
    }
    return psmac_tz_offset(&lisa_zone, (clock_known ? clockNow() : 0) - lisa_zone.std_east, &summer) / 60;
}

/* Core 0, LISA_CALL_ZONE_RULE (level 13): 1 taken, 2 taken and the clock will be set to it here (the network's time
 * is known); 0 a rule not understood. Asked, the zone in use. */
static int hostZoneRule(struct LisaMachine *m, int set, char *name, char *rule)
{
    struct TimeZone zone;

    (void)m;
    if (!set) {
        if (!lisa_zone_known) {
            return 0;
        }
        zoneCopy(name, lisa_zone_name, 32);
        zoneCopy(rule, lisa_zone_rule, 48);
        return 1;
    }
    if (!psmac_tz_parse(rule, &zone)) {
        kprintf("[LISA] clock: the Lisa chose the zone %s, whose rule %s the kernel does not understand\n", name, rule);
        return 0;
    }
    lisa_zone = zone;
    zoneCopy(lisa_zone_name, name, sizeof(lisa_zone_name));
    zoneCopy(lisa_zone_rule, rule, sizeof(lisa_zone_rule));
    lisa_zone_known = 1;
    __atomic_store_n(&zone_seq, zone_seq + 1, __ATOMIC_RELEASE);
    kprintf("[LISA] clock: the Lisa chose the zone %s (%s)\n", lisa_zone_name, lisa_zone_rule);
    return __atomic_load_n(&ntp_seq, __ATOMIC_ACQUIRE) != 0 ? 2 : 1;
}

/* Core 3: lisa-tz.txt when the Lisa has chosen a zone (hostZoneRule) */
static void zoneSave(void)
{
    static uint32_t saved;
    uint32_t chosen = __atomic_load_n(&zone_seq, __ATOMIC_ACQUIRE);
    char text[96];
    unsigned n = 0;

    if (chosen == saved || !psmac_card_writable()) {
        return;
    }
    for (const char *o = lisa_zone_name; *o != 0 && n < 40; o++) {
        text[n++] = *o;
    }
    text[n++] = ' ';
    for (const char *o = lisa_zone_rule; *o != 0 && n < sizeof(text) - 1; o++) {
        text[n++] = *o;
    }
    text[n++] = '\n';
    if (__atomic_load_n(&zone_seq, __ATOMIC_ACQUIRE) != chosen) {
        return;                             /* chosen again meanwhile: the next turn */
    }
    saved = chosen;
    if (psmac_card_put_file("lisa-tz.txt", text, n) == 0) {
        kprintf("[LISA] clock: the zone %s saved in lisa-tz.txt\n", lisa_zone_name);
    }
}

/* What the information call says of the computer the Lisa runs on: the Pi's model by its board type, and this
 * kernel's commit */
static void describeHost(struct LisaMachine *m)
{
    extern int psmac_board_type(void);
    static char version[16] = "git:";
    static const struct {
        int type;
        uint16_t model;
        const char *name;
    } boards[] = {
        {0x08, 3, "Raspberry Pi 3 Model B"}, {0x0d, 3, "Raspberry Pi 3 Model B+"},
        {0x0e, 3, "Raspberry Pi 3 Model A+"}, {0x12, 3, "Raspberry Pi Zero 2 W"},
        {0x11, 4, "Raspberry Pi 4 Model B"}, {0x13, 4, "Raspberry Pi 400"},
        {0x14, 4, "Raspberry Pi Compute Module 4"},
    };
    const char *sha = GIT_SHA;
    int type = psmac_board_type();

    for (int i = 0; i < 7 && sha[i] != 0; i++) {
        version[4 + i] = sha[i];
        version[5 + i] = 0;
    }
    m->host_kind = LISA_HOST_PI;
    m->zone = hostZone;
    m->zone_rule = hostZoneRule;
    m->host_model = 0;
    m->host_name = "Raspberry Pi";
    m->host_version = version;
    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        if (boards[i].type == type) {
            m->host_model = boards[i].model;
            m->host_name = boards[i].name;
        }
    }
}

/* ---------------- native ARM calls from Lisa programs ---------------- */

/* 14 December 2026. The owner asked that the Lisa reach the Pi's ARM as the Macintosh does (psmac_native.c,
 * sdk/native). A Lisa program's parameter block comes through the information call (lisa_board.h,
 * LISA_CALL_NATIVE); the Macintosh's machinery loads and runs the image at EL0 on this core while the Lisa stands
 * still. The Lisa's RAM is mapped once where EL0 reads and writes it, and a program's address is found in it
 * through the Lisa's MMU as the CPU has it at the call. lisa.native=off leaves all of it out;
 * lisa.native.limit=MS is how long one call may run (2000 unless given, 0 for no limit). Since 15 December 2026 a
 * call runs in turns of lisa.native.slice=MS (10 unless given, 0 for the whole call at once), between which the
 * Lisa takes its interrupts (lisa_board.c, nativeCall). */
static uint64_t native_ram_at;      /* the Lisa's RAM as EL0 sees it, or 0 */

/* ---------------- the network card ---------------- */

/* 14 December 2026. The owner asked for "a basic TCP stack based on Riptide working in this system, telnet, ping
 * etc." Riptide runs as a card's program on the ARM and a Lisa program is its terminal (../lisa/lisacard.h tells
 * why and how; the board, lisa_board.c, moves the frames between the terminal's block and the host). The
 * kernel is the host. The program is the file lisa-net.a68 in the SD card's root, built in Riptide's tree and
 * not part of this kernel; it is kept in memory and a Lisa program loads it by the address LISACARD_ROM, which
 * no Lisa has, so the half megabyte never passes through the Lisa. The network is Aurora68's network board
 * (alice_net.h), which core 3 runs: this takes the place of the Macintosh's driver on it, the wired port if its
 * link is up, else the WiFi (lisa.net=wifi or =ether to choose, =off for no network), with two small rings
 * between core 3 and the Lisa's core. The remote control (psmac_ip.c) shares the Lisa's address on the WiFi, as
 * it does a Macintosh's, and asks DHCP for it when the Lisa has not used the card yet (psmac_ip_init_lisa: until
 * 15 December 2026 it took an address of its own, which an access point may not deliver). */
#define NET_FILE "lisa-net.a68"
#define NET_FILE_MAX (4u << 20)
#define NET_RING 16u
struct NetFrame {
    uint32_t len;
    uint8_t data[LISACARD_FRAME_MAX + 2];
};
static struct NetFrame net_in[NET_RING], net_out[NET_RING];
static uint32_t net_in_head, net_in_tail, net_out_head, net_out_tail;   /* counting up; one writer each */
static uint8_t *net_program;
static uint32_t net_program_bytes;
static int net_enabled;             /* the program is here and lisa.net is not off: core 3 runs the network */

/* for the remote control (psmac_remote.c): with the card the Lisa has an address of its own to share */
int psmac_lisa_net_card(void)
{
    return net_enabled;
}
static uint32_t net_flags;          /* LISACARD_H_* as core 3 last saw them */
static uint8_t net_address[6];
static int net_unit = -1;           /* the board's unit in use, or -1 */
static uint32_t net_dropped;

volatile uint8_t *alice_net_board(void);
void psmac_mbox_net_open(void);

/* the test bed's network files (mac.net=, mac.wifinet=: QEMU has no network chip), once, for the card or the time */
static void testbedNet(void)
{
    static int opened;

    if (!opened && (psmac_option("mac.net") != 0 || psmac_option("mac.wifinet") != 0)) {
        opened = 1;
        psmac_mbox_net_open();
    }
}

static uint32_t netState(struct LisaMachine *m, uint8_t *hwaddr)
{
    (void)m;
    memcpy(hwaddr, net_address, 6);
    return __atomic_load_n(&net_flags, __ATOMIC_ACQUIRE);
}

static uint32_t netRecv(struct LisaMachine *m, uint8_t *frame, uint32_t max)
{
    uint32_t tail = net_in_tail;
    uint32_t len;

    (void)m;
    if (tail == __atomic_load_n(&net_in_head, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    len = net_in[tail % NET_RING].len;
    if (len > max) {
        len = 0;
    } else {
        memcpy(frame, net_in[tail % NET_RING].data, len);
    }
    __atomic_store_n(&net_in_tail, tail + 1, __ATOMIC_RELEASE);
    return len;
}

static int netSend(struct LisaMachine *m, const uint8_t *frame, uint32_t len)
{
    uint32_t head = net_out_head;

    (void)m;
    if (len > LISACARD_FRAME_MAX || head - __atomic_load_n(&net_out_tail, __ATOMIC_ACQUIRE) >= NET_RING) {
        return 0;
    }
    net_out[head % NET_RING].len = len;
    memcpy(net_out[head % NET_RING].data, frame, len);
    __atomic_store_n(&net_out_head, head + 1, __ATOMIC_RELEASE);
    return 1;
}

/* core 3's turn: the unit chosen and told to hand frames over while a card runs, frames moved both ways */
static void netService(void)
{
    volatile uint8_t *board = alice_net_board();
    const char *choice = psmac_option("lisa.net");
    volatile struct an_unit *unit;
    int wanted = machine != 0 && machine->card_handle != 0;
    int want_unit;
    uint32_t flags = 0;

    if (board == 0 || !net_enabled) {
        return;
    }
    volatile struct an_unit *wifi = (volatile struct an_unit *)(board + AN_OFF_UNIT(0));
    volatile struct an_unit *wired = (volatile struct an_unit *)(board + AN_OFF_UNIT(1));
    if (choice != 0 && choice[0] == 'w') {
        want_unit = 0;
    } else if (choice != 0 && choice[0] == 'e') {
        want_unit = 1;
    } else if (wired->kind != AN_KIND_NONE && (wired->link || wifi->kind == AN_KIND_NONE)) {
        want_unit = 1;
    } else if (net_unit == 1 && wired->kind != AN_KIND_NONE && !wifi->link) {
        want_unit = 1;
    } else {
        want_unit = 0;
    }
    if (net_unit >= 0 && net_unit != want_unit) {
        unit = (volatile struct an_unit *)(board + AN_OFF_UNIT(net_unit));
        if (unit->rx_on && unit->cmd_done == unit->cmd_seq) {
            unit->cmd = AN_CMD_RXOFF;
            unit->cmd_seq = unit->cmd_seq + 1;
        }
        if (!unit->rx_on) {
            net_unit = -1;
        }
        return;
    }
    net_unit = want_unit;
    unit = (volatile struct an_unit *)(board + AN_OFF_UNIT(net_unit));
    if (unit->kind == AN_KIND_NONE) {
        __atomic_store_n(&net_flags, 0, __ATOMIC_RELEASE);
        return;
    }
    if (unit->cmd_done == unit->cmd_seq && (unit->rx_on != 0) != wanted) {
        unit->cmd = wanted ? AN_CMD_RXON : AN_CMD_RXOFF;
        unit->cmd_seq = unit->cmd_seq + 1;
        kprintf("[LISA] network card: %s takes frames from the %s\n",
                !wanted ? "nobody now" : machine->card_service ? "the kernel's card (LisaTCP)" : "a tool's card",
                net_unit == 0 ? "WiFi" : "wired port");
    }
    for (int i = 0; i < 6; i++) {
        net_address[i] = unit->mac[i];
    }
    flags = LISACARD_H_NET | (unit->link ? LISACARD_H_LINK : 0);
    __atomic_store_n(&net_flags, flags, __ATOMIC_RELEASE);
    /* in: the board's slots to our ring (a full ring loses the frame, as a full card would) */
    for (int budget = 0; budget < 8 && unit->rx_tail != unit->rx_head; budget++) {
        volatile struct an_slot *slot = (volatile struct an_slot *)(board + AN_OFF_RX(net_unit) +
                                                                     (unit->rx_tail % AN_RX_SLOTS) * AN_SLOT_BYTES);
        uint32_t len = slot->len;
        uint32_t head = net_in_head;

        if (wanted && len >= 14 && len <= LISACARD_FRAME_MAX &&
                head - __atomic_load_n(&net_in_tail, __ATOMIC_ACQUIRE) < NET_RING) {
            net_in[head % NET_RING].len = len;
            memcpy(net_in[head % NET_RING].data, (const void *)slot->data, len);
            __atomic_store_n(&net_in_head, head + 1, __ATOMIC_RELEASE);
        } else if (wanted) {
            net_dropped++;
        }
        __asm__ volatile("dmb ish" ::: "memory");
        unit->rx_tail = unit->rx_tail + 1;
    }
    /* out: our ring to the board's slots; with no link the frames are let go */
    for (int budget = 0; budget < 8 && net_out_tail != __atomic_load_n(&net_out_head, __ATOMIC_ACQUIRE); budget++) {
        const struct NetFrame *f = &net_out[net_out_tail % NET_RING];

        if (unit->link) {
            volatile struct an_slot *slot;

            if (unit->tx_head - unit->tx_tail >= AN_TX_SLOTS) {
                break;
            }
            slot = (volatile struct an_slot *)(board + AN_OFF_TX(net_unit) +
                                               (unit->tx_head % AN_TX_SLOTS) * AN_SLOT_BYTES);
            memcpy((void *)slot->data, f->data, f->len);
            slot->len = f->len;
            slot->flags = (f->data[0] & 1) == 0 ? 0 : (f->data[0] & f->data[1] & f->data[2] & f->data[3] &
                                                       f->data[4] & f->data[5]) == 0xff ? AN_SF_BCAST : AN_SF_MCAST;
            __asm__ volatile("dmb ish" ::: "memory");
            unit->tx_head = unit->tx_head + 1;
        }
        __atomic_store_n(&net_out_tail, net_out_tail + 1, __ATOMIC_RELEASE);
    }
}

/* the card's program from the SD card, at the start */
static void cardNet(struct LisaMachine *m)
{
    uint32_t size = 0;

    for (uint32_t i = 0; i < card_file_count; i++) {
        if (sameName(card_files[i].name, NET_FILE)) {
            size = card_files[i].size;
        }
    }
    if (optionIs("lisa.net", "off")) {
        kprintf("[LISA] network card: off (lisa.net=off)\n");
        return;
    }
    /* 15 December 2026: without the card's program the network still runs, for the frames a stack on the Lisa's
       own 68000 asks for (lisa_board.h, LISA_CALL_FRAME: LisaTCP's native provider) */
    if (size == 0) {
        kprintf("[LISA] network card: no " NET_FILE " on the card (Riptide's program for it): frames only, for "
                "LisaTCP's provider on the 68000\n");
    } else if (size < sizeof(struct a68n_image) || size > NET_FILE_MAX) {
        kprintf("[LISA] network card: " NET_FILE " is %u bytes, which no card's program is: frames only\n", size);
    } else {
        uintptr_t base = carve((size + 4095) & ~4095u);

        if (base == 0) {
            kprintf("[LISA] network card: no memory for " NET_FILE ": frames only\n");
        } else {
            net_program = (uint8_t *)(KERNEL_ALIAS + base);
            if (psmac_card_read_file(NET_FILE, net_program, size) != (int32_t)size ||
                    ((const struct a68n_image *)net_program)->magic != A68N_IMAGE_MAGIC) {
                kprintf("[LISA] network card: " NET_FILE " cannot be read or is not an ARM image: frames only\n");
                net_program = 0;
            } else {
                net_program_bytes = size;
            }
        }
    }
    net_enabled = 1;
    testbedNet();
    m->host_card = net_program != 0 ? LISA_CARD_PROGRAM | LISA_CARD_NET : 0;
    m->net_state = netState;
    m->net_recv = netRecv;
    m->net_send = netSend;
    if (net_program != 0) {
        kprintf("[LISA] network card: " NET_FILE " (%u KiB) is the card's program; a Lisa program loads and runs it, "
                "and core 3 runs its network\n", (size + 1023) >> 10);
    }
}

static int nativeCopy(uint32_t logical, void *buf, uint32_t len, int to_guest)
{
    if (logical >= LISACARD_ROM) {      /* the network card's program, at an address no Lisa has */
        uint32_t at = logical - LISACARD_ROM;

        if (to_guest || net_program == 0 || at > net_program_bytes || len > net_program_bytes - at) {
            return 1;
        }
        memcpy(buf, net_program + at, len);
        return 0;
    }
    return lisaGuestCopy(machine, logical, buf, len, to_guest) ? 0 : 1;
}

static uint64_t nativePointer(uint32_t address, uint32_t len)
{
    uint32_t offset;

    if (native_ram_at == 0 || !lisaGuestSpan(machine, address, len, 0, &offset)) {
        return 0;
    }
    return native_ram_at + offset;
}

static int nativeBlock(struct LisaMachine *m, uint8_t *block)
{
    struct a68n_block b;
    int status;

    (void)m;
    memcpy(&b, block, sizeof(b));       /* the 68000's byte order is the kernel's */
    if (b.magic == A68N_MAGIC && b.op == A68N_OP_LOAD && b.arg[0] == LISACARD_ROM) {
        if (net_program == 0) {         /* no card's program here */
            b.status = A68N_E_ADDRESS;
            memcpy(block, &b, sizeof(b));
            return A68N_E_ADDRESS;
        }
        b.arg[1] = net_program_bytes;
    }
    status = psmac_native_block_sliced(&b, m->native_slice);
    m->native_us = psmac_native_run_us();
    if (status != A68N_SLICED) {
        b.status = (int16_t)status;
    }
    memcpy(block, &b, sizeof(b));
    return status;
}

/* the next slice of the call set aside (lisa_board.c, nativeCall); block 0: forget it */
static int nativeMore(struct LisaMachine *m, uint8_t *block)
{
    struct a68n_block b;
    int status;

    if (block == 0) {
        psmac_native_drop();
        return 0;
    }
    memcpy(&b, block, sizeof(b));
    status = psmac_native_more(&b);
    m->native_us = psmac_native_run_us();
    if (status == A68N_SLICED) {
        b.status = 0;
    }
    memcpy(block, &b, sizeof(b));
    return status;
}

/* ---------------- network time ----------------
 * 15 December 2026: the owner asked that the Lisa take its time from the network. The kernel's own small IP stack
 * (psmac_ip.c, the remote control's) asks an NTP server as soon as the link has an address (lisa.ntp=SERVER, or the
 * server the DHCP lease names, or pool.ntp.org) and the answer, made local by lisa.tz=, becomes the real time the
 * Lisa's clock follows; it is asked again a day later. lisa.ntp=off leaves it out; with no network set up for
 * anything else (no lisa-net.a68, no remote control, no wifi.ssid=) it is off unless lisa.ntp= is given. Without the
 * remote control the stack runs for this alone: no name, no HTTP, the same DHCP lease the network card's program
 * would get, and set aside whenever a terminal runs the card, which then has the link to itself. Core 3 asks;
 * core 0 sets the clock (clockService), so the Lisa's clock is only ever changed between slices. */

#define NTP_AGAIN_SECONDS (24u * 3600u)

void sprintf(char *buf, const char *format, ...);    /* support.c */
static int remoteWanted(void);

static int ntp_wanted;
static int ntp_own_stack;                   /* the stack runs only for the time (no remote control) */
static struct TimeZone ntp_zone;
static char ntp_zone_text[40];
static uint32_t ntp_seen;                   /* core 3: answers taken */
static uint64_t ntp_next;                   /* core 3: when to ask again */
static uint32_t ntp_taken;                  /* core 0 */
static volatile int64_t ntp_local;          /* local seconds from 1970 at the counter's ntp_at */
static volatile int64_t ntp_utc;            /* and UTC's, for Serial B's FujiNet (serialbTime) */
static volatile uint64_t ntp_at;
static volatile int ntp_summer;
static uint32_t ntp_zone_seen;              /* core 3: the zone chosen on the Lisa last taken (zone_seq) */
static volatile uint32_t ntp_lock;          /* odd while core 3 writes the four above (ntpRead) */
static char ntp_from[72];

static void zoneText(char *out, int32_t east)
{
    int32_t a = east < 0 ? -east : east;

    sprintf(out, "UTC%c%d:%02d", east < 0 ? '-' : '+', (int)(a / 3600), (int)(a / 60 % 60));
}

/* Core 3, before its loop (after psmac_remote_init, whose stack it shares when the remote control is on) */
static void ntpSetup(void)
{
    const char *server = psmac_option("lisa.ntp");
    const char *zone = psmac_option("lisa.tz");

    if (server != 0 && textEqual(server, "off")) {
        kprintf("[LISA] clock: no network time (lisa.ntp=off)\n");
        return;
    }
    if (server == 0 && !net_enabled && !remoteWanted() && psmac_option("wifi.ssid") == 0) {
        kprintf("[LISA] clock: no network time: no network is set up (wifi.ssid=, lisa-net.a68 or remote=on); "
                "lisa.ntp=on asks over the wired port\n");
        return;
    }
    ntp_zone_seen = __atomic_load_n(&zone_seq, __ATOMIC_ACQUIRE);
    if (lisa_zone_known) {
        ntp_zone = lisa_zone;
        if (lisa_zone_name[0] != 0) {
            zoneCopy(ntp_zone_text, lisa_zone_name, sizeof(ntp_zone_text));
        } else if (ntp_zone.has_dst) {
            sprintf(ntp_zone_text, "%s/%s", ntp_zone.std_name, ntp_zone.dst_name);
        } else {
            zoneText(ntp_zone_text, ntp_zone.std_east);
        }
    } else {
        if (zone != 0) {
            kprintf("[LISA] clock: lisa.tz=%s is not understood (+10, -5:30, or a rule such as "
                    "AEST-10AEDT,M10.1.0,M4.1.0/3): the time is taken as UTC\n", zone);
        }
        ntp_zone.std_east = ntp_zone.dst_east = 0;
        ntp_zone.has_dst = 0;
        sprintf(ntp_zone_text, "UTC%s", zone == 0 ? " (lisa.tz= not given)" : "");
    }
    if (server != 0 && textEqual(server, "on")) {
        server = 0;
    }
    testbedNet();
    if (!psmac_ip_active) {
        psmac_ip_init_recovery("aurora68-lisa");
        psmac_ip_quiet();
        ntp_own_stack = 1;
    }
    psmac_ip_time_start(server);
    ntp_wanted = 1;
    kprintf("[LISA] clock: network time from %s once the network is up, as %s\n",
            server != 0 ? server : "the DHCP lease's server or pool.ntp.org", ntp_zone_text);
}

/* Core 3, every turn */
static void ntpService(void)
{
    int64_t utc;
    uint32_t us;
    uint64_t at;
    const char *from;

    if (!ntp_wanted) {
        return;
    }
    uint32_t chosen = __atomic_load_n(&zone_seq, __ATOMIC_ACQUIRE);

    if (chosen != ntp_zone_seen) {
        /* a zone chosen on the Lisa: the network's time made local again with it, and the clock set to that */
        struct TimeZone zone = lisa_zone;
        char name[32];

        zoneCopy(name, lisa_zone_name, sizeof(name));
        if (__atomic_load_n(&zone_seq, __ATOMIC_ACQUIRE) == chosen) {
            ntp_zone_seen = chosen;
            ntp_zone = zone;
            zoneCopy(ntp_zone_text, name, sizeof(ntp_zone_text));
            if (ntp_seen != 0) {
                int summer = 0;

                ntp_local = ntp_utc + psmac_tz_offset(&ntp_zone, ntp_utc, &summer);
                ntp_summer = summer;
                __atomic_store_n(&ntp_seq, ntp_seq + 1, __ATOMIC_RELEASE);
            }
        }
    }
    if (ntp_own_stack) {
        int card = machine != 0 && machine->card_handle != 0;

        if (psmac_ip_time_done() && psmac_counter() >= ntp_next) {
            psmac_ip_time_again();
        }
        psmac_ip_suspend(card || psmac_ip_time_done());
        psmac_ip_poll();
    }
    uint32_t seq = psmac_ip_time(&utc, &us, &at, &from);
    if (seq == ntp_seen) {
        return;
    }
    ntp_seen = seq;
    ntp_next = psmac_counter() + counterFrequency() * NTP_AGAIN_SECONDS;
    int summer = 0;
    int32_t east = psmac_tz_offset(&ntp_zone, utc, &summer);
    unsigned k = 0;

    for (; from[k] != 0 && k < sizeof(ntp_from) - 1; k++) {
        ntp_from[k] = from[k];
    }
    ntp_from[k] = 0;
    __atomic_store_n(&ntp_lock, ntp_lock + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    ntp_local = utc + east;
    ntp_utc = utc;
    ntp_at = at;
    ntp_summer = summer;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&ntp_lock, ntp_lock + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&ntp_seq, seq, __ATOMIC_RELEASE);
}

/* Core 0: the network time's values as core 3 last wrote them, never half of one answer and half of the next (a
   seqlock: read again while ntp_lock is odd or changed during the read) */
static void ntpRead(int64_t *local, int64_t *utc, uint64_t *at, int *summer)
{
    uint32_t before, after;

    do {
        before = __atomic_load_n(&ntp_lock, __ATOMIC_ACQUIRE);
        *local = ntp_local;
        *utc = ntp_utc;
        *at = ntp_at;
        *summer = ntp_summer;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        after = __atomic_load_n(&ntp_lock, __ATOMIC_RELAXED);
    } while ((before & 1) != 0 || before != after);
}

/* Core 0, from clockService: a new network time becomes the real time */
static void ntpTake(void)
{
    uint32_t seq = __atomic_load_n(&ntp_seq, __ATOMIC_ACQUIRE);
    unsigned nibble, day, hour, minute, second;
    char text[24];

    if (seq == ntp_taken) {
        return;
    }
    ntp_taken = seq;
    int64_t local, utc;
    uint64_t at;
    int summer;

    ntpRead(&local, &utc, &at, &summer);
    uint64_t now = psmac_counter();
    local += (int64_t)((now - at) / counterFrequency());

    lisaDateFormat(local, text);
    text[19] = 0;
    if (!lisaDateToClock(local, &nibble, &day, &hour, &minute, &second)) {
        kprintf("[LISA] clock: the network says %s, which this lisa.years cannot show: the clock is left as it is\n", text);
        return;
    }
    int64_t before = clock_known ? clockNow() : 0;

    clock_base = local;
    clock_counter = now;
    clock_known = 1;
    lisaCopsSetClock(&machine->cops, nibble, day, hour, minute, second);
    clock_save_now = 1;
    if (before != 0) {
        int64_t moved = local - before;

        kprintf("[LISA] clock: %s from the network (%s), %s%s; the clock moved %s%lld s\n", text, ntp_from,
                ntp_zone_text, summer ? ", summer time" : "", moved >= 0 ? "+" : "", (long long)moved);
    } else {
        kprintf("[LISA] clock: %s from the network (%s), %s%s\n", text, ntp_from, ntp_zone_text,
                summer ? ", summer time" : "");
    }
}

/* ---------------- Serial B ----------------
 * 15 December 2026. The owner asked that Lisa Store and LisaFuji, which talk FujiBus on Serial B to a FujiNet,
 * work with nothing on Serial B but the Pi. The card's program (lisa-net.a68, Riptide's) answers as a FujiNet; the
 * board moves Serial B's bytes to and from it through the host's own card (lisa_board.h, lisaSerialTick) and puts
 * a diskette it mounts (M:) into the drive from media_mem, in memory only. lisa.serialb=fujinet (the default when
 * lisa-net.a68 is on the card and lisa.native is not off) or off (for SLIP on Serial B, docs/28-lisa.md section
 * 56). The card starts with the Lisa's first byte on Serial B; while no program talks there it costs nothing.
 * 16 December 2026, the owner: "I think it will make the experience on my emulation machines better". lisa.serialb=fast
 * is the FujiNet with its bytes to the Lisa as fast as the Lisa takes them, not at the baud rate it set (lisa_board.h,
 * LISA_SERIALB_FAST_CPU; emulation only: a FujiNet on a wire would not keep up); lisa.serialb=wire is fujinet. */
static uint8_t *media_buffer;               /* the M: diskette's memory, LISA_MEDIA_MIN bytes */

/* Core 0: Unix seconds UTC from the network time, 0 until there is one (the card then keeps its own) */
static uint32_t serialbTime(struct LisaMachine *m)
{
    (void)m;
    if (__atomic_load_n(&ntp_seq, __ATOMIC_ACQUIRE) == 0) {
        return 0;
    }
    int64_t local, utc;
    uint64_t at;
    int summer;

    ntpRead(&local, &utc, &at, &summer);
    int64_t t = utc + (int64_t)((psmac_counter() - at) / counterFrequency());

    return t > 0 && t <= 0xffffffffll ? (uint32_t)t : 0;
}

/* Core 0: the counter in microseconds, lisaSerialTick's clock (in two parts: the product would overflow) */
static uint64_t serialbMicros(uint64_t frequency)
{
    uint64_t now = psmac_counter();

    return now / frequency * 1000000u + now % frequency * 1000000u / frequency;
}

static void serialbStart(struct LisaMachine *m)
{
    const char *option = psmac_option("lisa.serialb");
    int fast = 0;

    if (option != 0 && !textEqual(option, "fujinet") && !textEqual(option, "wire") && !textEqual(option, "fast") &&
            !textEqual(option, "off")) {
        kprintf("[LISA] lisa.serialb=%s is not fujinet, wire, fast or off: as if not given\n", option);
        option = 0;
    }
    fast = option != 0 && textEqual(option, "fast");
    if (option != 0 && textEqual(option, "off")) {
        kprintf("[LISA] Serial B: off\n");
        return;
    }
    if (net_program == 0 || !m->host_native || !(m->host_card & LISA_CARD_PROGRAM)) {
        if (option != 0) {
            kprintf("[LISA] lisa.serialb=%s needs lisa-net.a68 on the card and native calls (lisa.native not "
                    "off)\n", option);
        }
        kprintf("[LISA] Serial B: off\n");
        return;
    }
    uintptr_t base = carve(LISA_MEDIA_MIN);

    if (base == 0) {
        kprintf("[LISA] Serial B: no memory for the FujiNet's diskettes\n");
        kprintf("[LISA] Serial B: off\n");
        return;
    }
    media_buffer = (uint8_t *)(KERNEL_ALIAS + base);
    m->media_mem = media_buffer;
    m->media_max = LISA_MEDIA_MIN;
    m->unix_time = serialbTime;
    m->serialb_fujinet = 1;
    m->serialb_fast = (uint8_t)fast;
    m->dns_server = 0;
    const char *dns = psmac_option("lisa.dns");
    if (dns != 0) {
        uint32_t a = 0, part = 0, dots = 0, digits = 0;
        const char *c = dns;
        int ok = 1;
        for (;; c++) {
            if (*c >= '0' && *c <= '9') { part = part * 10 + (uint32_t)(*c - '0'); digits++; if (part > 255 || digits > 3) ok = 0; }
            else if (*c == '.' || *c == 0) {
                if (digits == 0) ok = 0;
                a = (a << 8) | part; part = 0; digits = 0;
                if (*c == 0) break;
                dots++;
            } else { ok = 0; break; }
        }
        if (ok && dots == 3 && a != 0) {
            m->dns_server = a;
            kprintf("[LISA] lisa.dns=%s: the FujiNet's card asks this name server first\n", dns);
        } else {
            kprintf("[LISA] lisa.dns=%s is not an IPv4 address: as if not given\n", dns);
        }
    }
    kprintf("[LISA] Serial B: FujiNet (lisa-net.a68)%s\n",
            fast ? ", fast (lisa.serialb=fast: as fast as the Lisa takes its bytes)" : "");
}

static void nativeStart(struct LisaMachine *m, uintptr_t ram_physical, uint32_t ram_bytes)
{
    static struct psmac_native_guest guest;
    uint32_t limit = 2000, slice = 10;
    const char *limit_option = psmac_option("lisa.native.limit");
    const char *slice_option = psmac_option("lisa.native.slice");

    if (optionIs("lisa.native", "off")) {
        kprintf("[LISA] native ARM calls from Lisa programs: off (lisa.native=off)\n");
        return;
    }
    if (limit_option != 0 && limit_option[0] >= '0' && limit_option[0] <= '9') {
        limit = 0;
        for (const char *c = limit_option; *c >= '0' && *c <= '9' && limit < 100000000u; c++) {
            limit = limit * 10 + (uint32_t)(*c - '0');
        }
    }
    if (slice_option != 0 && slice_option[0] >= '0' && slice_option[0] <= '9') {
        slice = 0;
        for (const char *c = slice_option; *c >= '0' && *c <= '9' && slice < 100000u; c++) {
            slice = slice * 10 + (uint32_t)(*c - '0');
        }
    }
    psmac_native_slice_set(slice);
    guest.copy = nativeCopy;
    guest.ptr = nativePointer;
    guest.ram = ram_bytes;
    psmac_native_guest_set(&guest, 1, limit);
    native_ram_at = psmac_native_guest_map(ram_physical, ram_bytes + LISACARD_SERVICE_BYTES);
    if (native_ram_at == 0) {
        psmac_native_guest_set(&guest, 0, limit);
        kprintf("[LISA] native ARM calls from Lisa programs: off (no room for the arena)\n");
        return;
    }
    m->native = nativeBlock;
    m->native_more = nativeMore;
    m->host_native = 1;
    m->service_room = 1;        /* LisaTCP's exchange call runs the card on the block after the RAM */
    kprintf("[LISA] native ARM calls from Lisa programs: on (core 0 at EL0; the Lisa takes its interrupts every %u ms "
            "of a call, lisa.native.slice, 0 never; a call is stopped after %u ms of ARM time, lisa.native.limit, "
            "0 never)\n", slice, limit);
}

/* The panel's keys: left and right (or 1 to 5) choose, F12, Escape and Return close; M and D step the memory's
 * and the ProFile's pace through the same five, and O makes all three the Lisa's own */
static void panelKey(uint32_t usage)
{
    int i = speedIndex(speed_wanted);

    if (usage == 0x10 || usage == 0x07 || usage == 0x12) {
        if (usage == 0x10) {
            ram_wanted = speed_choices[(speedIndex(ram_wanted) + 1) % 5];
        } else if (usage == 0x07) {
            disk_wanted = speed_choices[(speedIndex(disk_wanted) + 1) % 5];
        } else {
            speed_wanted = ram_wanted = disk_wanted = 16;
        }
        kprintf("[LISA] the panel: the processor at %s, the memory at %s, the ProFile at %s\n",
                speed_words[speedIndex(speed_wanted)], speed_words[speedIndex(ram_wanted)],
                speed_words[speedIndex(disk_wanted)]);
        speed_save_now = 1;
        panel_sequence++;
        return;
    }
    if (usage == 0x50 && i > 0) {
        i--;
    } else if (usage == 0x4f && i < 4) {
        i++;
    } else if (usage >= 0x1e && usage <= 0x22) {
        i = (int)(usage - 0x1e);
    } else if (usage == HID_F12 || usage == 0x29 || usage == 0x28) {
        panel_open = 0;
        panel_sequence++;
        return;
    }
    if (speed_choices[i] != speed_wanted) {
        speed_wanted = speed_choices[i];
        kprintf("[LISA] the panel: the processor at %s\n", i == 4 ? "the Pi's best" : i == 0 ? "the Lisa's own 5 MHz" :
                i == 1 ? "2x" : i == 2 ? "4x" : "8x");
        speed_save_now = 1;
    }
    panel_sequence++;
}

/* a key by its USB usage, from a keyboard or from the remote control */
static void keyUsage(uint32_t usage, int down)
{
    if (usage == HID_F12 && down && !panel_open) {
        panel_open = 1;
        panel_sequence++;
    } else if (panel_open) {
        if (down) {
            panelKey(usage);
        }
    } else if (usage == HID_CAPS_LOCK) {
        if (down) {
            alpha_lock = !alpha_lock;      /* a locking key on the Lisa: down while locked */
            lisaCopsKey(&machine->cops, LISA_ALPHA_LOCK, alpha_lock);
            keys_given++;
        }
    } else if (usage == HID_F10) {
        if (down) {
            power_pressed = 1;              /* the power switch on the Lisa's front */
        }
    } else if (usage == HID_F11) {
        lisaCopsKey(&machine->cops, LISA_ENTER, down);  /* the Lisa's Enter beside its Return */
        keys_given++;
    } else if (usage < sizeof(HID_TO_LISA) && HID_TO_LISA[usage] != 0) {
        lisaCopsKey(&machine->cops, HID_TO_LISA[usage], down);
        keys_given++;
    }
}

/* The remote control names keys by the Macintosh's virtual key codes (psmac_remote.c's char_key and key_names):
 * their USB usages, 0 for none (the inverse of psmac_adb.c's hid_to_adb, the arrows by their virtual codes) */
static const uint8_t MACKEY_TO_HID[128] = {
    0x04, 0x16, 0x07, 0x09, 0x0b, 0x0a, 0x1d, 0x1b, 0x06, 0x19, 0x00, 0x05, 0x14, 0x1a, 0x08, 0x15,
    0x1c, 0x17, 0x1e, 0x1f, 0x20, 0x21, 0x23, 0x22, 0x2e, 0x26, 0x24, 0x2d, 0x25, 0x27, 0x30, 0x12,
    0x18, 0x2f, 0x0c, 0x13, 0x28, 0x0f, 0x0d, 0x34, 0x0e, 0x33, 0x31, 0x36, 0x38, 0x11, 0x10, 0x37,
    0x2b, 0x2c, 0x35, 0x2a, 0x00, 0x29, 0x00, 0x00, 0x00, 0x39, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x63, 0x00, 0x55, 0x00, 0x57, 0x00, 0x53, 0x00, 0x00, 0x00, 0x54, 0x58, 0x00, 0x56, 0x00,
    0x00, 0x67, 0x62, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x00, 0x60, 0x61, 0x00, 0x00, 0x00,
    0x3e, 0x3f, 0x40, 0x3c, 0x41, 0x42, 0x00, 0x44, 0x00, 0x46, 0x00, 0x47, 0x00, 0x43, 0x65, 0x45,
    0x00, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x3d, 0x4d, 0x3b, 0x4e, 0x3a, 0x50, 0x4f, 0x51, 0x52, 0x00,
};

/* The remote control's pointer. A Lisa's mouse says how far it moved, never where it is, so a point is reached
 * the way tools/lisa/lisascript.c reaches one on the PC: first into the top left corner (more counts than the
 * screen is wide and high), then to the point in lots of counts, at most one every hundredth of a Lisa second.
 *
 * Lisa OS turns each lot the keyboard controller reports into pixels by itself: across, a count is a pixel;
 * down, a lot of n counts is (5n + 5) / 8 pixels, rounded down, as long as the lot's counts across and down
 * together are no more than eight; above eight the movement is taken for a sweep of the arm and stretched.
 * Until 14 December 2026 this sent two counts every hundredth of a second whether or not the controller had
 * passed the last ones on, and reckoned three counts for two pixels down. That was right on a Lisa with
 * nothing to do. On one reading its ProFile at the drive's own pace (lisa.diskspeed=1x, new that day) the
 * counts piled up into bigger lots and a click landed nine pixels low, on the Disk window's scroll bar
 * instead of an icon: seen in QEMU that evening. Now, as in lisascript.c, a lot is sent only when the
 * controller has passed the one before on, and is made of counts whose pixels are certain: up to four
 * across, and one (a pixel) or three (two pixels) down. A lot not taken after 400 looks is added to, so a
 * Lisa that takes no counts does not hold the remote for ever. Whatever a real mouse does in between makes
 * the place unknown again. */
#define POINTER_STEP_CYCLES (LISA_CPU_HZ / 100)
#define POINTER_HOME_X 800
#define POINTER_HOME_Y 600
#define POINTER_HELD_LOOKS 400

static int pointer_known;
static int pointer_x;               /* in pixels of the Lisa's screen */
static int pointer_y;
static int pointer_home_x;          /* in counts */
static int pointer_home_y;
static int pointer_held;
static uint64_t pointer_due;        /* machine cycles */
static volatile uint32_t pointer_walking;

/* a step nearer the point (x, y) of the Lisa's screen: 1 once the pointer is there */
static int pointerStep(int x, int y)
{
    int target_x = x < 0 ? 0 : x >= (int)view_w ? (int)view_w - 1 : x;
    int target_y = y < 0 ? 0 : y >= (int)view_h ? (int)view_h - 1 : y;
    int dx;
    int dy;

    if (machine->cycles < pointer_due) {
        return 0;
    }
    if (machine->cops.mouse_enabled && (machine->cops.mouse_dx || machine->cops.mouse_dy) &&
        ++pointer_held < POINTER_HELD_LOOKS) {
        return 0;
    }
    pointer_held = 0;
    pointer_due = machine->cycles + POINTER_STEP_CYCLES;
    if (!pointer_known) {
        if (pointer_home_x == 0 && pointer_home_y == 0) {
            pointer_home_x = POINTER_HOME_X + (int)(view_w - LISA_W);
            pointer_home_y = POINTER_HOME_Y + (int)(view_h - LISA_H);
        }
        dx = pointer_home_x > 4 ? 4 : pointer_home_x;
        dy = pointer_home_y > 4 ? 4 : pointer_home_y;
        lisaCopsMouseMove(&machine->cops, -dx, -dy);
        pointer_home_x -= dx;
        pointer_home_y -= dy;
        if (pointer_home_x == 0 && pointer_home_y == 0) {
            pointer_known = 1;
            pointer_x = 0;
            pointer_y = 0;
        }
        return 0;
    }
    dx = target_x - pointer_x;
    dy = target_y - pointer_y;
    dx = dx > 4 ? 4 : dx < -4 ? -4 : dx;
    dy = dy > 2 ? 2 : dy < -2 ? -2 : dy;
    if (dx == 0 && dy == 0) {
        return 1;
    }
    lisaCopsMouseMove(&machine->cops, dx, view_tall ? (dy == 2 ? 3 : dy == -2 ? -3 : dy) : dy);
    pointer_x += dx;
    pointer_y += dy;
    return 0;
}

static void mouseButton(int32_t buttons)
{
    static int button;

    if (buttons != -1 && ((buttons & 7) != 0) != button) {
        button = (buttons & 7) != 0;
        lisaCopsMouseButton(&machine->cops, button);
    }
}

static void inputDrain(void)
{
    uint32_t tail = ring_tail;

    while (tail != __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE)) {
        struct InputEvent *event = &ring[tail % RING_SLOTS];

        if (event->type == EVENT_KEY && event->b != 2) {
            if (event->a == 0) {
                syncModifiers((uint8_t)event->c);
            } else {
                keyUsage((uint32_t)event->a, event->b != 0);
            }
        } else if (event->type == EVENT_MACKEY) {
            syncModifiers((uint8_t)event->c);
            if ((uint32_t)event->a < sizeof(MACKEY_TO_HID) && MACKEY_TO_HID[event->a] != 0) {
                keyUsage(MACKEY_TO_HID[event->a], event->b != 0);
            }
        } else if (event->type == EVENT_MOUSE) {
            if (event->a != 0 || event->b != 0) {
                lisaCopsMouseMove(&machine->cops, event->a, event->b);
                mouse_given++;
                pointer_known = 0;          /* a hand moved the mouse: the remote's pointer starts from the corner again */
                pointer_home_x = 0;
                pointer_home_y = 0;
            }
            mouseButton(event->c);
        } else if (event->type == EVENT_POINT && machine->cops.power) {
            /* the event stays at the ring's tail until the pointer is at its point: a click must not come early */
            if (!pointerStep(event->a, event->b)) {
                pointer_walking = 1;
                return;
            }
            pointer_walking = 0;
            mouseButton(event->c);
            mouse_given++;
        }
        tail++;
        __atomic_store_n(&ring_tail, tail, __ATOMIC_RELEASE);
    }
}

/* ---------------- the run loop, core 0 ---------------- */

static void startEventStream(void)
{
    uint64_t frequency = counterFrequency();
    uint64_t bit = 0;
    uint64_t control;

    while (bit < 15 && ((uint64_t)2 << (bit + 1)) * 1000000 / frequency <= 200) {
        bit++;
    }
    __asm__ volatile("mrs %0, CNTKCTL_EL1" : "=r"(control));
    control = (control & ~0xf0ull) | (bit << 4) | (1u << 2);
    __asm__ volatile("msr CNTKCTL_EL1, %0; isb" : : "r"(control));
}

static void run(void) __attribute__((noreturn));
static void run(void)
{
    uint64_t frequency = counterFrequency();
    uint64_t epoch_counter = psmac_counter();
    uint64_t epoch_cycles = machine->cycles;
    uint64_t check_counter = epoch_counter;
    uint64_t idle_ticks = 0;
    uint64_t lost_us_check = 0;
    uint64_t lost_us = 0;
    uint32_t adaptive = 16;
    int off_told = 0;
    /* lisa.off=restart (16 December 2026): when Lisa OS turns itself off the Pi restarts, so that on a Raspberry
       Pi OS card (which starts this kernel for one boot, docs/31) it comes back to Linux. Without the option the
       Lisa just waits for F10, as it always did. */
    int off_restarts = optionIs("lisa.off", "restart");
    uint64_t off_at = 0;

    uint32_t asks_seen = machine->speed_asks;

    startEventStream();
    if (machine->host_native && psmac_option("lisa.native.selftest") != 0) {
        /* 15 December 2026: the native calls' slices checked with real ARM code before the Lisa starts
         * (psmac_native.c); lisa.native.selftest=ROUNDS, 20000000 unless given */
        const char *t = psmac_option("lisa.native.selftest");
        uint32_t rounds = 0;

        while (*t >= '0' && *t <= '9' && rounds < 400000000u) {
            rounds = rounds * 10 + (uint32_t)(*t++ - '0');
        }
        psmac_native_selftest(rounds != 0 ? rounds : 20000000u);
    }
    for (;;) {
        /* a Lisa program asked for a speed through the information call (lisa_board.h) */
        if (machine->speed_asks != asks_seen) {
            asks_seen = machine->speed_asks;
            programSpeed(machine->speed_asked);
        }
        if (machine->pace_waiting != 0) {
            uint32_t waiting = machine->pace_waiting;

            machine->pace_waiting = 0;
            if (waiting & LISA_PACE_RAM) {
                programPace("the memory", &ram_wanted, machine->ram_asked);
            }
            if (waiting & LISA_PACE_DISK) {
                programPace("the ProFile", &disk_wanted, machine->disk_asked);
            }
        }
        uint32_t wanted = speed_wanted;
        uint32_t speed = wanted != 0 ? wanted : adaptive;

        machine->speed_wanted = wanted;

        inputDrain();
        /* the power switch: on, the COPS tells Lisa OS, which puts everything away and turns the power off;
           off, the Lisa starts again. While it is off nothing runs, and the ProFile goes on to the card. */
        if (power_pressed) {
            power_pressed = 0;
            if (machine->cops.power) {
                lisaCopsPowerButton(&machine->cops);
                kprintf("[LISA] the power switch (F10): Lisa OS puts everything away and turns itself off\n");
            } else {
                lisaReset(machine);
                pointer_known = 0;
                pointer_home_x = 0;
                pointer_home_y = 0;
                off_told = 0;
                off_at = 0;
                epoch_counter = psmac_counter();
                epoch_cycles = machine->cycles;
                kprintf("[LISA] the power switch (F10): the Lisa starts\n");
            }
        }
        if (!machine->cops.power) {
            if (!off_told) {
                off_told = 1;
                kprintf("[LISA] the Lisa has turned itself off: the Pi can be switched off once the card is written "
                        "(a few seconds), or F10 starts the Lisa again\n");
                if (off_restarts) {
                    psmac_card_flush_soon("the Lisa turned itself off");
                    off_at = psmac_counter();
                }
            }
            if (off_restarts && off_at != 0) {
                /* the ProFile's last writes reach the card first, for ten seconds at most */
                if (psmac_card_idle()) {
                    kprintf("[LISA] the Lisa turned itself off: back to Linux\n");
                    psmac_pi_restart("the Lisa turned itself off (lisa.off=restart), the card has nothing left to write");
                }
                if (psmac_counter() - off_at > counterFrequency() * 10) {
                    kprintf("[LISA] the Lisa turned itself off: back to Linux\n");
                    psmac_pi_restart("the Lisa turned itself off (lisa.off=restart), the card still busy after 10 s");
                }
            }
            loop_state = 3;
            __asm__ volatile("wfe");
            continue;
        }
        loop_state = 1;
        if (speed != machine->speed16) {
            lisaSetSpeed(machine, speed);
            speed_running = speed;
        }
        if (ram_wanted != machine->ram16) {
            lisaSetRamSpeed(machine, ram_wanted);
        }
        if (disk_wanted != machine->profile.speed16) {
            lisaProfileSetSpeed(&machine->profile, disk_wanted);
        }
        lisaRun(machine, SLICE_CYCLES);
        lisaCardIdle(machine, (uint32_t)(psmac_counter() * 1000 / frequency));     /* LisaTCP's card, between calls */
        lisaSerialTick(machine, serialbMicros(frequency));      /* Serial B's FujiNet: the bytes due at the rate the Lisa set
                                                                   (lisa.serialb=fast: lisaRun put them in) */
        floppyService();
        clockService();

        /* machine time against real time: ahead, this core sleeps; far behind, the difference is given up */
        uint64_t target = epoch_counter + (machine->cycles - epoch_cycles) * frequency / LISA_CPU_HZ;
        uint64_t now = psmac_counter();
        if (now < target) {
            uint64_t before = now;
            loop_state = 2;
            pace_ahead_us = (target - now) * 1000000 / frequency;
            while (now < target && now >= before) {
                __asm__ volatile("wfe");
                pace_wakes++;
                now = psmac_counter();
            }
            idle_ticks += now - before;
        } else if (now - target > (uint64_t)MAX_LAG_MS * frequency / 1000) {
            lost_us += (now - target) * 1000000 / frequency;
            epoch_counter = now;
            epoch_cycles = machine->cycles;
        }
        if (now - check_counter >= frequency) {
            /* once a second: how busy, and with lisa.speed=max the 68000 faster while there is time to spare,
             * slower while machine time is lost */
            uint64_t elapsed = now - check_counter;
            uint32_t idle = (uint32_t)(idle_ticks * 100 / elapsed);
            uint64_t lost = lost_us - lost_us_check;

            busy_percent = idle > 100 ? 0 : 100 - idle;
            machine->host_busy = (uint16_t)busy_percent;
            lost_ms = lost_us / 1000;
            if (wanted == 0) {
                if (lost * 100 > elapsed * 1000000 / frequency * 2) {
                    adaptive -= adaptive / 8 > 2 ? adaptive / 8 : 2;
                } else if (idle > 15) {
                    adaptive += adaptive / 8 > 2 ? adaptive / 8 : 2;
                }
                adaptive = adaptive < 16 ? 16 : adaptive > SPEED_MAX_16 ? SPEED_MAX_16 : adaptive;
            }
            check_counter = now;
            idle_ticks = 0;
            lost_us_check = lost_us;
            epoch_counter = target > now ? target : now;
            epoch_cycles = machine->cycles;
            if (panel_open) {
                panel_sequence++;
            }
        }
    }
}

/* ---------------- the picture, core 3 ---------------- */

static int makeFrame(void)
{
    uint32_t desk_out_h = desk_tall ? (desk_h * 3 + 1) / 2 : desk_h;
    uint32_t width = desk_w > LISA_W ? desk_w : LISA_W;
    uint32_t height = desk_out_h > OUT_H ? desk_out_h : OUT_H;
    void *base = 0;
    uint32_t pitch = 0;
    uint32_t depth;

    if (fb_width != 0 && fb_height != 0) {
        if ((uint64_t)fb_width * height > (uint64_t)width * fb_height) {
            width = (uint32_t)(((uint64_t)height * fb_width / fb_height + 1) & ~1ull);
        } else {
            height = (uint32_t)(((uint64_t)width * fb_height / fb_width + 1) & ~1ull);
        }
    }
    depth = psmac_vc_setup(width, height, 32, &base, &pitch);
    if (depth != 32 || pitch < width * 4) {
        psmac_vc_setup(width, height, 16, &base, &pitch);
        depth = 16;
    }
    if (base == 0 || pitch < width * (depth / 8)) {
        kprintf("[LISA] display: the VideoCore gave no frame buffer of %ux%u\n", width, height);
        return 0;
    }
    frame = (uint8_t *)(KERNEL_ALIAS + ((uintptr_t)base & 0x3fffffffull));
    frame_pitch = pitch;
    frame_depth = depth;
    frame_w = width;
    frame_h = height;
    frame_x = (width - LISA_W) / 2;
    frame_y = (height - OUT_H) / 2;
    frame_swap = psmac_vc_pixel_order == 1;
    memset(frame, 0, (size_t)pitch * height);
    arm_flush_cache((uintptr_t)frame, pitch * height);
    psmac_display_recovery();
    kprintf("[LISA] display: the Lisa's 720x364 on HDMI as 720x546 in a buffer of %ux%u, %u bits\n", width, height,
            depth);
    if (desk_w != 0) {
        kprintf("[LISA] display: and %ux%u in its middle when Lisa OS takes the larger screen (lisa.screen=)\n",
                desk_w, desk_h);
    }
    return 1;
}

/* The Lisa shows another screen than a moment ago (the larger one switched on or off): the buffer is cleared
 * and every row drawn again where the new picture sits */
static void viewChange(uint32_t width, uint32_t height, int tall)
{
    uint32_t out_h = tall ? (height * 3 + 1) / 2 : height;

    if (width > frame_w || out_h > frame_h || height > VIEW_ROWS_MAX ||
        (uint64_t)(width / 8) * height > VIEW_BYTES_MAX) {
        return;                     /* not a size the buffer was made for: the last picture stays */
    }
    view_w = width;
    view_h = height;
    view_bytes = width / 8;
    view_tall = tall;
    frame_x = (frame_w - width) / 2;
    frame_y = (frame_h - out_h) / 2;
    memset(frame, 0, (size_t)frame_pitch * frame_h);
    arm_flush_cache((uintptr_t)frame, frame_pitch * frame_h);
    memset(row_valid, 0, sizeof(row_valid));
    pointer_known = 0;              /* the remote's pointer starts from the corner of the new screen */
}

static void panelText(uint8_t *pixels, int x, int y, const char *text, int inverse)
{
    for (; *text; text++, x += 8) {
        uint8_t c = (uint8_t)*text;
        const uint8_t *data = &topaz8_chardata[(topaz8_charloc[(c >= 32 && c < 128) ? c - 32 : 0] >> 16) >> 3];

        for (int row = 0; row < 8; row++) {
            uint8_t bits = c >= 32 ? data[0] : 0;
            for (int col = 0; col < 8; col++) {
                int on = (bits & (0x80 >> col)) != 0;
                if (x + col < PANEL_W && y + row < PANEL_H) {
                    pixels[(y + row) * PANEL_W + x + col] = (uint8_t)(on != inverse);
                }
            }
            data += modulo;
        }
    }
}

static uint8_t panel_pixels[PANEL_H * PANEL_W];     /* 1 black */

static void appendText(char *out, int *n, const char *text)
{
    while (*text && *n < 63) {
        out[(*n)++] = *text++;
    }
    out[*n] = 0;
}

static void appendNumber(char *out, int *n, uint32_t value, int decimals)
{
    char digits[12];
    int count = 0;

    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0 || count <= decimals);
    while (count > 0 && *n < 63) {
        if (count == decimals) {
            out[(*n)++] = '.';
        }
        out[(*n)++] = digits[--count];
    }
    out[*n] = 0;
}

/* The panel's look, in the Lisa's own manner: white, a black frame, a title bar of stripes, the choices as
 * buttons with the chosen one black */
static void drawPanel(void)
{
    static const char *const labels[5] = {"1x", "2x", "4x", "8x", "MAX"};
    int chosen = speedIndex(speed_wanted);
    char line[64];
    int n = 0;

    memset(panel_pixels, 0, sizeof(panel_pixels));
    for (int x = 0; x < PANEL_W; x++) {
        panel_pixels[x] = panel_pixels[PANEL_W + x] = 1;
        panel_pixels[(PANEL_H - 1) * PANEL_W + x] = panel_pixels[(PANEL_H - 2) * PANEL_W + x] = 1;
    }
    for (int y = 0; y < PANEL_H; y++) {
        panel_pixels[y * PANEL_W] = panel_pixels[y * PANEL_W + 1] = 1;
        panel_pixels[y * PANEL_W + PANEL_W - 1] = panel_pixels[y * PANEL_W + PANEL_W - 2] = 1;
    }
    for (int y = 4; y < 18; y += 2) {
        for (int x = 4; x < PANEL_W - 4; x++) {
            panel_pixels[y * PANEL_W + x] = 1;
        }
    }
    panelText(panel_pixels, (PANEL_W - 23 * 8) / 2, 7, " AURORA68  LISA SPEEDS ", 0);
    for (int y = 6; y < 17; y++) {
        for (int x = (PANEL_W - 23 * 8) / 2; x < (PANEL_W + 23 * 8) / 2; x++) {
            if (y < 7 || y > 14) {
                panel_pixels[y * PANEL_W + x] = 0;
            }
        }
    }
    for (int i = 0; i < 5; i++) {
        int bx = 24 + i * 80;
        int by = 30;
        for (int y = by; y < by + 22; y++) {
            for (int x = bx; x < bx + 64; x++) {
                int edge = y == by || y == by + 21 || x == bx || x == bx + 63;
                panel_pixels[y * PANEL_W + x] = (uint8_t)(i == chosen || edge);
            }
        }
        panelText(panel_pixels, bx + 32 - (int)(i == 4 ? 12 : 8), by + 7, labels[i], i == chosen);
    }
    appendNumber(line, &n, machine->cpu_model ? machine->cpu_model : 68000u, 0);
    appendText(line, &n, " at ");
    appendNumber(line, &n, speed_running * 509u / 16u / 10u, 1);   /* in tenths of a MHz */
    appendText(line, &n, " MHz, the Pi busy ");
    appendNumber(line, &n, busy_percent, 0);
    appendText(line, &n, " %");
    panelText(panel_pixels, 24, 60, line, 0);
    n = 0;
    appendText(line, &n, "Memory ");
    appendText(line, &n, labels[speedIndex(ram_wanted)]);
    appendText(line, &n, " (M)  ProFile ");
    appendText(line, &n, labels[speedIndex(disk_wanted)]);
    appendText(line, &n, " (D)  O: a Lisa's own");
    panelText(panel_pixels, 24, 72, line, 0);
    panelText(panel_pixels, 24, 86, "<- -> or 1-5 choose, F12 closes", 0);
    panelText(panel_pixels, 24, 98, "The Lisa's clocks keep their time.", 0);
}

/* A pixel of one of the Lisa's rows as a colour: the panel over it where it is open; pairs, the row's colours
 * (lisaColourPlane), or 0 for black and white */
static uint32_t rowRgb(const uint8_t *bits, const uint16_t *pairs, const uint32_t *palette, uint32_t y, uint32_t x)
{
    int on = (bits[x >> 3] >> (7 - (x & 7))) & 1;

    if (panel_open && y >= PANEL_Y && y < PANEL_Y + PANEL_H && x >= PANEL_X && x < PANEL_X + PANEL_W) {
        return panel_pixels[(y - PANEL_Y) * PANEL_W + x - PANEL_X] ? 0 : 0xffffffu;
    }
    if (pairs != 0) {
        return lisaColourOf(palette, pairs[x], on);
    }
    return on ? 0 : 0xffffffu;
}

/* lisa.vfilter, on by default and off with lisa.vfilter=off (18 December 2026, on the owner's photo of a 1024x768 monitor: with three rows shown for two, every
 * second Lisa row was shown twice, so a horizontal stroke of text was one row tall in one place and two in the next).
 * The Lisa's rows 2m and 2m+1 are shown as three: 2m as it is, 2m+1 as it is, and between them their average: a
 * stroke is one and a half rows tall wherever it falls, at the price of a grey row where two rows differ. */
/* One of the buffer's rows from Lisa row ya, or the average of ya and yb where they differ */
static void renderRow(uint32_t out_y, const uint8_t *screen, const uint16_t *plane, uint32_t ya, uint32_t yb)
{
    uint8_t *row = frame + (size_t)(out_y + frame_y) * frame_pitch + (size_t)frame_x * (frame_depth / 8);
    const uint32_t *palette = lisaColourPalette(machine);
    const uint8_t *bits_a = screen + (size_t)ya * view_bytes;
    const uint8_t *bits_b = screen + (size_t)yb * view_bytes;
    const uint16_t *pairs_a = plane != 0 ? plane + (size_t)ya * view_w : 0;
    const uint16_t *pairs_b = plane != 0 ? plane + (size_t)yb * view_w : 0;

    for (uint32_t x = 0; x < view_w; x++) {
        uint32_t rgb = rowRgb(bits_a, pairs_a, palette, ya, x);

        if (yb != ya) {
            uint32_t other = rowRgb(bits_b, pairs_b, palette, yb, x);

            rgb = ((rgb & 0xfefefeu) >> 1) + ((other & 0xfefefeu) >> 1) + (rgb & other & 0x010101u);
        }
        if (frame_depth == 32) {
            /* the firmware's byte order, as psmac_display.c's put() */
            ((uint32_t *)row)[x] = LE32(frame_swap ? (rgb & 0xff00) | (rgb >> 16 & 0xff) | (rgb & 0xff) << 16 : rgb);
        } else {
            ((uint16_t *)row)[x] = LE16((uint16_t)((rgb >> 8 & 0xf800) | (rgb >> 5 & 0x07e0) | (rgb >> 3 & 0x001f)));
        }
    }
    arm_flush_cache((uintptr_t)row, view_w * (frame_depth / 8));
}

/* One of the Lisa's rows into the buffer's one or two rows (three for two with view_tall); the neighbouring row's
 * average too, with lisa.vfilter=on */
static void convertRow(const uint8_t *screen, const uint16_t *plane, uint32_t y)
{
    if (view_tall && view_filter) {
        if ((y & 1) == 0) {
            renderRow(y * 3 / 2, screen, plane, y, y);                              /* 3m: the row itself */
            if (y + 1 < view_h) {
                renderRow(y * 3 / 2 + 1, screen, plane, y, y + 1);                  /* 3m+1: with the next */
            } else {
                renderRow(y * 3 / 2 + 1, screen, plane, y, y);
            }
        } else {
            renderRow(y * 3 / 2, screen, plane, y - 1, y);                          /* 3m+1: with the one before */
            renderRow(y * 3 / 2 + 1, screen, plane, y, y);                          /* 3m+2: the row itself */
        }
        return;
    }
    {
        uint32_t first = view_tall ? y * 3 / 2 : y;
        uint32_t end = view_tall ? (y + 1) * 3 / 2 : y + 1;

        for (uint32_t out_y = first; out_y < end; out_y++) {
            renderRow(out_y, screen, plane, y, y);
        }
    }
}

static void displayService(void)
{
    uint64_t now = psmac_counter();
    uint64_t frequency = counterFrequency();
    const uint8_t *screen;
    uint32_t sequence = panel_sequence;
    int width = 0;
    int height = 0;

    if (frame == 0 || now < next_frame) {
        return;
    }
    next_frame = now + frequency / 30;
    screen = lisaScreen(machine, &width, &height);
    if ((uint32_t)width != view_w || (uint32_t)height != view_h) {
        viewChange((uint32_t)width, (uint32_t)height, lisaScreenTall(machine));
        if ((uint32_t)width != view_w || (uint32_t)height != view_h) {
            return;
        }
    }
    if (sequence != panel_drawn) {
        drawPanel();
        for (uint32_t y = PANEL_Y; y < PANEL_Y + PANEL_H; y++) {
            row_valid[y] = 0;
        }
        panel_drawn = sequence;
    }
    for (uint32_t y = 0; y < view_h; y++) {
        const uint8_t *bits = screen + (size_t)y * view_bytes;
        uint8_t *kept = shown + (size_t)y * view_bytes;
        uint32_t colour = lisaColourRow(machine, y);      /* before the pairs (lisa_board.h) */
        const uint16_t *plane = lisaColourPlane(machine, (int)view_w, (int)view_h);

        if (row_valid[y] && row_colour[y] == colour && memcmp(bits, kept, view_bytes) == 0) {
            continue;
        }
        memcpy(kept, bits, view_bytes);
        row_valid[y] = 1;
        row_colour[y] = colour;
        convertRow(screen, plane, y);
        if (psmac_counter() - now > frequency / 3000) {     /* a third of a millisecond, then USB's turn */
            next_frame = now;
            break;
        }
    }
    frames++;
}

/* ---------------- the remote control ----------------
 * psmac_remote.c serves HTTP (and the QEMU testbed's file channel) and asks here for what is the Lisa's: the
 * picture, the state, where its input goes, and the disk images, which it hands on as /lisa/... requests:
 *
 *   GET  /lisa/disks                      the ProFile, the floppies, what is in the drive, the power
 *   GET  /lisa/profile                    the ProFile's image as it is in memory (and so on the card soon after)
 *   PUT  /lisa/profile[?force=1]          another image of the same size in its place, while the Lisa is off
 *   GET  /lisa/floppy?n=N | name=NAME     a floppy's image
 *   PUT  /lisa/floppy?name=NAME[&insert=1]   a floppy image into the list (memory; to the card where its file is there)
 *   POST /lisa/insert?n=N | name=NAME     that disk into the drive once the drive is empty
 *   POST /lisa/power[?to=on|off]          the power switch (F10)
 *   GET  /lisa/speed                      the 68000's speed, the memory's and the ProFile's pace
 *   POST /lisa/speed?cpu=W&ram=W&disk=W   set any of them: 1x, 2x, 4x, 8x or max (kept in lisa-speed.txt)
 *   GET, PUT /lisa/pm                     the 64 bytes of parameter memory (PUT while the Lisa is off)
 *
 * A Lisa ejects its disks itself, so there is no eject here; and from the first request about a floppy the
 * remote decides what goes into the drive, not the installation's turn-taking (floppy_manual).
 * All of this runs on core 3, as the card's writing does; core 0 runs the Lisa meanwhile. */

void psmac_remote_init(uint8_t *window);
void psmac_remote_poll(void);
void alice_net_poll(void);
void psmac_power_poll(void);

static int remote_choice = -1;
static uint8_t *profile_staging;        /* an uploaded ProFile image until it is whole and judged */
static uint8_t *floppy_staging;
static uint8_t shot_rows[VIEW_BYTES_MAX];
static uint32_t shot_w = LISA_W;
static uint32_t shot_h = LISA_H;
static int shot_as_shown;

struct TextOut {
    char *text;
    uint32_t length;
    uint32_t capacity;
};

static void textPut(void *data, char character)
{
    struct TextOut *out = data;

    if (out->length + 1 < out->capacity) {
        out->text[out->length++] = character;
        out->text[out->length] = 0;
    }
}

/* a file name inside a JSON string */
static void textName(struct TextOut *out, const char *name)
{
    for (; *name != 0; name++) {
        if (*name == '"' || *name == '\\') {
            textPut(out, '\\');
        }
        textPut(out, (uint8_t)*name < 0x20 ? '?' : *name);
    }
}

static int remoteWanted(void)
{
    if (remote_choice < 0) {
        const char *choice = psmac_option("remote");

        remote_choice = choice != 0 && ((choice[0] == 'o' && choice[1] == 'n') || choice[0] == '1');
    }
    return remote_choice > 0;
}

/* The picture: the Lisa's 720 by 364 pixels as they are, or (want_shown) as HDMI shows them, 546 rows; the
 * larger screen's pixels are the same either way. With keep the rows are copied for psmac_lisa_shot_row, which
 * is called over many turns. */
int psmac_lisa_shot(uint32_t *width, uint32_t *height, uint32_t *depth, int want_shown, int keep)
{
    if (machine == 0 || !__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    int screen_w = 0;
    int screen_h = 0;
    const uint8_t *screen = lisaScreen(machine, &screen_w, &screen_h);
    int tall = lisaScreenTall(machine);

    if (screen_w <= 0 || screen_h <= 0 || (uint64_t)(screen_w / 8) * (uint32_t)screen_h > sizeof(shot_rows)) {
        return 0;
    }
    *width = (uint32_t)screen_w;
    *height = want_shown && tall ? ((uint32_t)screen_h * 3 + 1) / 2 : (uint32_t)screen_h;
    *depth = 1;
    if (keep) {
        memcpy(shot_rows, screen, (size_t)(screen_w / 8) * (uint32_t)screen_h);
        shot_w = (uint32_t)screen_w;
        shot_h = (uint32_t)screen_h;
        shot_as_shown = want_shown && tall;
    }
    return 1;
}

void psmac_lisa_shot_row(uint32_t y, uint8_t *rgb, uint32_t max_width)
{
    uint32_t row = shot_as_shown ? (2 * y + 1) / 3 : y;     /* convertRow's rows, the other way */
    const uint8_t *bits;
    const uint16_t *pairs = lisaColourPlane(machine, (int)shot_w, (int)shot_h);
    const uint32_t *palette = lisaColourPalette(machine);

    row = row < shot_h ? row : shot_h - 1;
    bits = shot_rows + (size_t)row * (shot_w / 8);
    /* 15 December 2026: in colour when the plane is in use (lisa_board.h, LISA_CALL_COLOUR). The pairs are the
     * plane's as it is now, not kept with the bits; a pixel drawn while the picture is sent may be a scan late. */
    if (pairs != 0) {
        pairs += (size_t)row * shot_w;
    }
    for (uint32_t x = 0; x < shot_w && x < max_width; x++) {
        int on = (bits[x >> 3] >> (7 - (x & 7))) & 1;
        uint32_t colour = pairs != 0 ? lisaColourOf(palette, pairs[x], on) : on ? 0 : 0xffffffu;

        rgb[3 * x] = (uint8_t)(colour >> 16);
        rgb[3 * x + 1] = (uint8_t)(colour >> 8);
        rgb[3 * x + 2] = (uint8_t)colour;
    }
}

static uint32_t markedSectors(const uint32_t *dirty, uint32_t bytes)
{
    uint32_t words = ((bytes + 511) / 512 + 31) / 32;
    uint32_t count = 0;

    for (uint32_t n = 0; n < words; n++) {
        count += (uint32_t)__builtin_popcount(__atomic_load_n(&dirty[n], __ATOMIC_ACQUIRE));
    }
    return count;
}

static const char *speedWord(uint32_t speed16)
{
    return speed16 == 0 ? "max" : speed16 == 16 ? "1x" : speed16 == 32 ? "2x" : speed16 == 64 ? "4x" :
           speed16 == 128 ? "8x" : "between";
}

/* /state's "mac" object: what the heartbeat says */
uint32_t psmac_lisa_state_json(char *text, uint32_t capacity)
{
    struct TextOut out = {text, 0, capacity};
    int32_t in = floppy_in;

    text[0] = 0;
    if (machine == 0 || !__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        const char *why = park_reason;

        kprintf_pc(textPut, &out, "{\"machine\": \"Apple Lisa 2/5\", \"state\": \"%s\", \"why\": \"%s\"}",
                   why != 0 ? "cannot start" : "starting", why != 0 ? why : "");
        return out.length;
    }
    kprintf_pc(textPut, &out,
               "{\"machine\": \"Apple Lisa 2/5\", \"state\": \"%s\", \"cpu\": %u, \"ram_mb\": %u, \"speed\": \"%s\", "
               "\"ram_speed\": \"%s\", \"disk_speed\": \"%s\", \"speed_running_16\": %u, \"busy_percent\": %u, "
               "\"lisa_seconds\": %u, \"pc\": \"0x%06x\", "
               "\"speed_panel\": %s,\n    \"input\": {\"keys\": %u, \"mouse\": %u, \"dropped\": %u, \"waiting\": %u, "
               "\"pointer\": %s},\n    \"profile\": ",
               machine->cops.power ? "running" : "off", machine->cpu_model != 0 ? machine->cpu_model : 68000u,
               machine->ram_size >> 20, speedWord(speed_wanted), speedWord(ram_wanted), speedWord(disk_wanted),
               speed_running, busy_percent,
               (uint32_t)(machine->cycles / LISA_CPU_HZ), lisaCpuPc(), panel_open ? "true" : "false", keys_given,
               mouse_given, dropped, ring_head - ring_tail, pointer_known ? "\"placed\"" : "\"not placed\"");
    if (profile_handle >= 0) {
        kprintf_pc(textPut, &out, "{\"name\": \"");
        textName(&out, profile_name);
        kprintf_pc(textPut, &out, "\", \"blocks\": %u, \"reads\": %u, \"writes\": %u, \"sectors_to_card\": %u, "
                   "\"sectors_waiting\": %u}", machine->profile.blocks, machine->profile.reads,
                   machine->profile.writes, profile_written_back, markedSectors(profile_dirty, profile_bytes));
    } else {
        kprintf_pc(textPut, &out, "null");
    }
    kprintf_pc(textPut, &out, ", \"floppy\": ");
    if (in >= 0) {
        kprintf_pc(textPut, &out, "\"");
        textName(&out, floppies[in].name);
        kprintf_pc(textPut, &out, "\"");
    } else {
        kprintf_pc(textPut, &out, "null");
    }
    kprintf_pc(textPut, &out, "}");
    return out.length;
}

/* whether the remote's keys and clicks have somewhere to go, and how many still wait */
int psmac_lisa_input_ready(void)
{
    return machine != 0 && __atomic_load_n(&services_ready, __ATOMIC_ACQUIRE) && machine->cops.power;
}

uint32_t psmac_lisa_input_backlog(void)
{
    return __atomic_load_n(&ring_head, __ATOMIC_ACQUIRE) - __atomic_load_n(&ring_tail, __ATOMIC_ACQUIRE);
}

/* one transfer at a time: an image going out, or one coming in */
enum JobKind {
    JOB_NONE,
    JOB_SEND,           /* the head, then length bytes at data */
    JOB_PROFILE_IN,
    JOB_FLOPPY_IN,
    JOB_PM_IN,
    JOB_PROFILE_PATCH,  /* only the ProFile's changed stretches, with what they hold now (lisa_patch.h) */
};

static struct {
    enum JobKind kind;
    int connection;
    char head[1024];
    uint32_t head_length;
    uint32_t head_position;
    const uint8_t *data;
    uint32_t length;
    uint32_t position;
    uint8_t *into;
    uint32_t expected;
    uint32_t got;
    char name[64];
    int insert;
    int force;
    uint8_t pm[LISA_PM_SIZE];
} job;

/* key=value in a request's query: the value (with %XX undone) into out; 0 when the key is not there */
static int queryValue(const char *query, const char *key, char *out, uint32_t max)
{
    uint32_t key_length = 0;

    while (key[key_length] != 0) {
        key_length++;
    }
    for (const char *p = query; p != 0 && *p != 0;) {
        const char *end = p;

        while (*end != 0 && *end != '&') {
            end++;
        }
        if ((uint32_t)(end - p) > key_length && memcmp(p, key, key_length) == 0 && p[key_length] == '=') {
            uint32_t n = 0;

            for (const char *c = p + key_length + 1; c < end && n + 1 < max; c++) {
                int high = -1;
                int low = -1;

                if (*c == '%' && c + 2 < end) {
                    char a = c[1] | 0x20;
                    char b = c[2] | 0x20;

                    high = c[1] >= '0' && c[1] <= '9' ? c[1] - '0' : a >= 'a' && a <= 'f' ? a - 'a' + 10 : -1;
                    low = c[2] >= '0' && c[2] <= '9' ? c[2] - '0' : b >= 'a' && b <= 'f' ? b - 'a' + 10 : -1;
                }
                if (high >= 0 && low >= 0 && c + 2 < end) {
                    out[n++] = (char)(high << 4 | low);
                    c += 2;
                } else {
                    out[n++] = *c == '+' ? ' ' : *c;
                }
            }
            out[n] = 0;
            return 1;
        }
        p = *end != 0 ? end + 1 : end;
    }
    return 0;
}

/* the floppy a request names by n=N (from 1) or name=NAME: its index, or -1 */
static int32_t floppyNamed(const char *query)
{
    char value[64];

    if (queryValue(query, "n", value, sizeof(value))) {
        uint32_t n = 0;

        for (const char *c = value; *c >= '0' && *c <= '9' && n < 1000; c++) {
            n = n * 10 + (uint32_t)(*c - '0');
        }
        return n >= 1 && n <= floppy_count ? (int32_t)n - 1 : -1;
    }
    if (queryValue(query, "name", value, sizeof(value))) {
        for (uint32_t i = 0; i < floppy_count; i++) {
            if (sameName(floppies[i].name, value)) {
                return (int32_t)i;
            }
        }
    }
    return -1;
}

static void disksJson(struct TextOut *out)
{
    int32_t in = floppy_in;

    kprintf_pc(textPut, out, "{\"power\": \"%s\", \"card\": \"%s\",\n \"profile\": ", machine->cops.power ? "on" : "off",
               card_file_count == 0 ? "none" : psmac_card_writable() ? "writable" : "read only");
    if (profile_handle >= 0) {
        kprintf_pc(textPut, out, "{\"name\": \"");
        textName(out, profile_name);
        kprintf_pc(textPut, out, "\", \"bytes\": %u, \"blocks\": %u, \"reads\": %u, \"writes\": %u, "
                   "\"sectors_to_card\": %u, \"sectors_waiting\": %u, \"whole_in\": %s, \"patch_bytes\": %u}",
                   profile_bytes, machine->profile.blocks, machine->profile.reads, machine->profile.writes,
                   profile_written_back, markedSectors(profile_dirty, profile_bytes),
                   profile_staging != 0 ? "true" : "false", floppy_staging != 0 ? FLOPPY_BYTES : 0);
    } else {
        kprintf_pc(textPut, out, "null");
    }
    kprintf_pc(textPut, out, ",\n \"floppies\": [");
    for (uint32_t i = 0; i < floppy_count; i++) {
        const struct Floppy *f = &floppies[i];

        kprintf_pc(textPut, out, "%s\n  {\"n\": %u, \"name\": \"", i != 0 ? "," : "", i + 1);
        textName(out, f->name);
        kprintf_pc(textPut, out, "\", \"bytes\": %u, \"kb\": %u, \"in_drive\": %s, \"changes\": \"%s\", "
                   "\"sectors_waiting\": %u}", f->bytes, f->sides == 2 ? 800 : 400, in == (int32_t)i ? "true" : "false",
                   f->handle >= 0 ? "to the card" : "in memory", f->handle >= 0 ? markedSectors(f->dirty, f->bytes) : 0);
    }
    kprintf_pc(textPut, out, "%s],\n \"drive\": ", floppy_count != 0 ? "\n " : "");
    if (in >= 0) {
        kprintf_pc(textPut, out, "%u", (uint32_t)in + 1);
    } else {
        kprintf_pc(textPut, out, "null");
    }
    kprintf_pc(textPut, out, ", \"asked_for\": ");
    if (floppy_asked >= 0) {
        kprintf_pc(textPut, out, "%u", (uint32_t)floppy_asked + 1);
    } else {
        kprintf_pc(textPut, out, "null");
    }
    kprintf_pc(textPut, out, ", \"drive_filled_by\": \"%s\", \"parameter_memory_saves\": %u}\n",
               floppy_manual ? "the remote control" : "the list, in turn", pm_saves);
}

/* the job's answer is the text in its head from now on */
static void jobAnswer(int code, const char *status, const char *json)
{
    struct TextOut out = {job.head, 0, sizeof(job.head)};
    uint32_t length = 0;

    while (json[length] != 0) {
        length++;
    }
    kprintf_pc(textPut, &out, "HTTP/1.0 %d %s\r\nServer: Aurora68\r\nConnection: close\r\nCache-Control: no-store\r\n"
               "Content-Type: application/json\r\nContent-Length: %u\r\n\r\n%s", code, status, length, json);
    job.kind = JOB_SEND;
    job.head_length = out.length;
    job.head_position = 0;
    job.length = 0;
    job.position = 0;
}

static void jobSend(const uint8_t *data, uint32_t length, const char *name)
{
    struct TextOut out = {job.head, 0, sizeof(job.head)};

    kprintf_pc(textPut, &out, "HTTP/1.0 200 OK\r\nServer: Aurora68\r\nConnection: close\r\nCache-Control: no-store\r\n"
               "Content-Type: application/octet-stream\r\nContent-Length: %u\r\nX-Lisa-Power: %s\r\nX-Lisa-Name: ",
               length, machine->cops.power ? "on" : "off");
    for (; *name != 0; name++) {
        textPut(&out, *name >= 0x20 && *name < 0x7f ? *name : '?');
    }
    kprintf_pc(textPut, &out, "\r\n\r\n");
    job.kind = JOB_SEND;
    job.head_length = out.length;
    job.head_position = 0;
    job.data = data;
    job.length = length;
    job.position = 0;
}

/* an uploaded ProFile image is whole: judged, and put in the old one's place */
static void profileArrived(void)
{
    uint8_t *data;
    uint8_t *tags;
    uint32_t blocks;
    char text[200];
    struct TextOut out = {text, 0, sizeof(text)};

    if (!lisaProfileImage(profile_staging, job.expected, &data, &tags, &blocks) ||
        blocks != machine->profile.blocks || (uint32_t)(data - profile_staging) != (uint32_t)(machine->profile.data - profile_file) ||
        (uint32_t)(tags - profile_staging) != (uint32_t)(machine->profile.tags - profile_file)) {
        jobAnswer(400, "Bad Request", "{\"error\": \"not a ProFile image laid out like the one in use (DiskCopy 4.2, the same "
                  "number of 532-byte blocks): nothing changed\"}\n");
        return;
    }
    if (machine->cops.power && !job.force) {
        jobAnswer(409, "Conflict", "{\"error\": \"the Lisa was switched on while the image came: nothing changed\"}\n");
        return;
    }
    memcpy(profile_file, profile_staging, profile_bytes);
    markSectors(profile_dirty, 0, profile_bytes);
    kprintf("[LISA] remote: another ProFile image in %s's place (%u blocks); it goes to the card now\n", profile_name,
            blocks);
    kprintf_pc(textPut, &out, "{\"profile\": \"replaced\", \"blocks\": %u, \"sectors_waiting\": %u}\n", blocks,
               markedSectors(profile_dirty, profile_bytes));
    jobAnswer(200, "OK", text);
}

static void patchTouched(void *context, uint32_t offset, uint32_t length)
{
    (void)context;
    markSectors(profile_dirty, offset, length);
}

/* the ProFile's changed stretches have come: checked against the image, then put in place whole or not at all
   (docs/28-lisa.md section 82; a Pi with no room for a second copy of a big ProFile takes these) */
static void patchArrived(void)
{
    uint32_t stretches = 0;
    uint32_t changed = 0;
    uint32_t where = 0;
    char text[300];
    struct TextOut out = {text, 0, sizeof(text)};
    enum LisaPatchResult result;

    if (machine->cops.power && !job.force) {
        jobAnswer(409, "Conflict", "{\"error\": \"the Lisa was switched on while the patch came: nothing changed\"}\n");
        return;
    }
    result = lisaPatchCheck(floppy_staging, job.expected, profile_file, profile_bytes, &stretches, &changed, &where);
    if (result != LISA_PATCH_OK) {
        kprintf("[LISA] remote: a patch to the ProFile refused at byte %u: %s\n", where, lisaPatchSays(result));
        kprintf_pc(textPut, &out, "{\"error\": \"the patch is %s (at byte %u): nothing changed\"}\n",
                   lisaPatchSays(result), where);
        jobAnswer(result == LISA_PATCH_MOVED_ON ? 409 : 400, result == LISA_PATCH_MOVED_ON ? "Conflict" : "Bad Request",
                  text);
        return;
    }
    lisaPatchApply(floppy_staging, profile_file, patchTouched, 0);
    kprintf("[LISA] remote: %u bytes of %s changed in %u stretches; they go to the card now\n", changed, profile_name,
            stretches);
    kprintf_pc(textPut, &out, "{\"profile\": \"patched\", \"stretches\": %u, \"bytes\": %u, \"sectors_waiting\": %u}\n",
               stretches, changed, markedSectors(profile_dirty, profile_bytes));
    jobAnswer(200, "OK", text);
}

/* an uploaded floppy image is whole: into the list under its name, a new disk or in an old one's place */
static void floppyArrived(void)
{
    uint8_t *data;
    uint8_t *tags;
    int32_t slot = -1;
    char text[240];
    struct TextOut out = {text, 0, sizeof(text)};
    struct Floppy *f;
    int sides = lisaSonyImage(floppy_staging, job.expected, &data, &tags);

    if (sides == 0) {
        jobAnswer(400, "Bad Request", "{\"error\": \"not a 400 KB or 800 KB disk image (DiskCopy 4.2 or raw): nothing changed\"}\n");
        return;
    }
    for (uint32_t i = 0; i < floppy_count; i++) {
        if (sameName(floppies[i].name, job.name)) {
            slot = (int32_t)i;
        }
    }
    if (slot < 0 && floppy_count >= MAX_FLOPPIES) {
        jobAnswer(409, "Conflict", "{\"error\": \"the list of floppies is full: send it under a name already there\"}\n");
        return;
    }
    if (slot >= 0) {
        floppy_held = slot;                 /* core 0 does not put it in the drive from here on */
        if (floppy_in == slot || floppy_asked == slot) {
            floppy_held = -1;
            jobAnswer(409, "Conflict", "{\"error\": \"that disk is in the drive (or on its way in): Lisa OS must eject it first\"}\n");
            return;
        }
        f = &floppies[slot];
    } else {
        uintptr_t base = carve(FLOPPY_BYTES);

        if (base == 0) {
            jobAnswer(507, "Insufficient Storage", "{\"error\": \"no memory for another disk\"}\n");
            return;
        }
        f = &floppies[floppy_count];
        memset(f, 0, sizeof(*f));
        f->file = (uint8_t *)(KERNEL_ALIAS + base);
        f->handle = -1;
        copyName(f->name, job.name, sizeof(f->name));
    }
    memcpy(f->file, floppy_staging, job.expected);
    f->sides = lisaSonyImage(f->file, job.expected, &f->data, &f->tags);
    if (f->handle >= 0 && f->bytes == job.expected) {
        markSectors(f->dirty, 0, f->bytes);         /* its file on the card is as long: the new image goes there */
    } else {
        f->handle = -1;
    }
    f->bytes = job.expected;
    if (slot < 0) {
        slot = (int32_t)floppy_count;
        __atomic_store_n(&floppy_count, floppy_count + 1, __ATOMIC_RELEASE);
    }
    floppy_manual = 1;
    if (job.insert) {
        floppy_asked = slot;
    }
    floppy_held = -1;
    kprintf("[LISA] remote: floppy %u is %s (%s), %s%s\n", (uint32_t)slot + 1, f->name, f->sides == 2 ? "800 KB" : "400 KB",
            f->handle >= 0 ? "and goes to its file on the card" : "in memory only",
            job.insert ? "; it goes into the drive when the drive is empty" : "");
    kprintf_pc(textPut, &out, "{\"floppy\": %u, \"kb\": %u, \"changes\": \"%s\", \"insert\": %s}\n", (uint32_t)slot + 1,
               f->sides == 2 ? 800 : 400, f->handle >= 0 ? "to the card" : "in memory", job.insert ? "true" : "false");
    jobAnswer(200, "OK", text);
}

static void pmArrived(void)
{
    if (machine->cops.power && !job.force) {
        jobAnswer(409, "Conflict", "{\"error\": \"the Lisa is on: parameter memory is its own (switch it off first)\"}\n");
        return;
    }
    memcpy(&machine->fdc.ram[LISA_PM_OFFSET], job.pm, LISA_PM_SIZE);
    kprintf("[LISA] remote: parameter memory replaced (the boot device %u); it is saved in lisa-pm.bin\n", job.pm[4] >> 4);
    jobAnswer(200, "OK", "{\"parameter_memory\": \"replaced\"}\n");
}

void psmac_lisa_body(int connection, const uint8_t *data, uint32_t length)
{
    if (job.connection != connection || job.into == 0 || job.kind == JOB_NONE || job.kind == JOB_SEND) {
        return;
    }
    if (length > job.expected - job.got) {
        length = job.expected - job.got;
    }
    memcpy(job.into + job.got, data, length);
    job.got += length;
    if (job.got == job.expected) {
        enum JobKind kind = job.kind;

        job.into = 0;
        if (kind == JOB_PROFILE_IN) {
            profileArrived();
        } else if (kind == JOB_PROFILE_PATCH) {
            patchArrived();
        } else if (kind == JOB_FLOPPY_IN) {
            floppyArrived();
        } else {
            pmArrived();
        }
    }
}

uint32_t psmac_lisa_room(int connection)
{
    uint32_t room;

    if (job.connection != connection || job.into == 0) {
        return 0;
    }
    room = job.expected - job.got;
    return room > 65535 ? 65535 : room;
}

uint32_t psmac_lisa_produce(int connection, uint8_t *buffer, uint32_t room, int *finished)
{
    uint32_t n = 0;

    *finished = 0;
    if (job.connection != connection || job.kind != JOB_SEND) {
        return 0;                           /* an upload still coming */
    }
    if (job.head_position < job.head_length) {
        n = job.head_length - job.head_position;
        n = n > room ? room : n;
        memcpy(buffer, job.head + job.head_position, n);
        job.head_position += n;
    }
    if (n < room && job.position < job.length) {
        uint32_t k = job.length - job.position;

        k = k > room - n ? room - n : k;
        memcpy(buffer + n, job.data + job.position, k);
        job.position += k;
        n += k;
    }
    if (job.head_position == job.head_length && job.position == job.length) {
        *finished = 1;
        job.kind = JOB_NONE;
        job.connection = -1;
    }
    return n;
}

void psmac_lisa_gone(int connection)
{
    if (job.kind != JOB_NONE && job.connection == connection) {
        if (job.into != 0) {
            kprintf("[LISA] remote: an upload stopped at %u of %u bytes: nothing changed\n", job.got, job.expected);
        }
        job.kind = JOB_NONE;
        job.into = 0;
        job.connection = -1;
    }
}

/* A /lisa/... request. 0: refused, *code and why say how. 1: a transfer has begun, its answer comes from
 * psmac_lisa_produce (and an upload's body goes to psmac_lisa_body). 2: answered, the JSON is in answer. */
int psmac_lisa_request(int connection, const char *method, const char *path, const char *query, const uint8_t *body,
                       uint32_t have, int32_t length, int *code, char *why, uint32_t why_max, char *answer,
                       uint32_t answer_max)
{
    struct TextOut reason = {why, 0, why_max};
    struct TextOut out = {answer, 0, answer_max};
    int get = method[0] == 'G';
    int put = method[0] == 'P' && method[1] == 'U';
    int post = method[0] == 'P' && method[1] == 'O';
    char value[64];

    why[0] = 0;
    answer[0] = 0;
    *code = 400;
    if (machine == 0 || !__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        *code = 503;
        kprintf_pc(textPut, &reason, "the Lisa has not started (GET /state says why)");
        return 0;
    }
    if (get && textEqual(path, "/lisa/disks")) {
        disksJson(&out);
        return 2;
    }
    if (post && textEqual(path, "/lisa/power")) {
        int on = machine->cops.power != 0;
        int want = !on;

        if (queryValue(query, "to", value, sizeof(value))) {
            want = value[0] == 'o' && value[1] == 'n';
        }
        if (want != on) {
            power_pressed = 1;
        }
        kprintf_pc(textPut, &out, "{\"power_was\": \"%s\", \"switch\": \"%s\"}\n", on ? "on" : "off",
                   want == on ? "left alone" : on ? "pressed: Lisa OS puts everything away and turns itself off" :
                   "pressed: the Lisa starts");
        return 2;
    }
    if ((get || post) && textEqual(path, "/lisa/speed")) {
        static const char *const names[3] = {"cpu", "ram", "disk"};
        volatile uint32_t *const wanted[3] = {&speed_wanted, &ram_wanted, &disk_wanted};
        uint32_t set[3];
        int given[3] = {0, 0, 0};
        int changed = 0;

        for (int i = 0; post && i < 3; i++) {
            if (queryValue(query, names[i], value, sizeof(value))) {
                int known;

                set[i] = speedFromWord(value, &known);
                if (!known) {
                    kprintf_pc(textPut, &reason, "%s=%s: 1x, 2x, 4x, 8x or max", names[i], value);
                    return 0;
                }
                given[i] = 1;
            }
        }
        for (int i = 0; i < 3; i++) {
            if (given[i] && *wanted[i] != set[i]) {
                *wanted[i] = set[i];
                changed = 1;
            }
        }
        if (changed) {
            kprintf("[LISA] the remote control: the processor at %s, the memory at %s, the ProFile at %s\n",
                    speedWord(speed_wanted), speedWord(ram_wanted), speedWord(disk_wanted));
            speed_save_now = 1;
            panel_sequence++;
        }
        kprintf_pc(textPut, &out, "{\"cpu\": \"%s\", \"ram\": \"%s\", \"disk\": \"%s\", \"cpu_running_16\": %u, "
                   "\"changed\": %s}\n", speedWord(speed_wanted), speedWord(ram_wanted), speedWord(disk_wanted),
                   speed_running, changed ? "true" : "false");
        return 2;
    }
    if (post && textEqual(path, "/lisa/insert")) {
        int32_t slot = floppyNamed(query);

        if (slot < 0) {
            *code = 404;
            kprintf_pc(textPut, &reason, "no such floppy: n=N or name=NAME as GET /lisa/disks lists them");
            return 0;
        }
        if (!machine->fdc.have_prom) {
            *code = 409;
            kprintf_pc(textPut, &reason, "this Lisa has no floppy drive (no state machine PROM 342-0172)");
            return 0;
        }
        floppy_manual = 1;
        floppy_asked = slot;
        kprintf_pc(textPut, &out, "{\"asked_for\": %u, \"drive\": \"%s\"}\n", (uint32_t)slot + 1,
                   floppy_in >= 0 ? "holds a disk: this one goes in after Lisa OS ejects that" : "empty: it goes in now");
        return 2;
    }
    if (job.kind != JOB_NONE) {
        *code = 503;
        kprintf_pc(textPut, &reason, "another disk image is being moved: try again");
        return 0;
    }
    if (get && textEqual(path, "/lisa/profile")) {
        if (profile_handle < 0) {
            *code = 404;
            kprintf_pc(textPut, &reason, "this Lisa has no ProFile");
            return 0;
        }
        job.connection = connection;
        jobSend(profile_file, profile_bytes, profile_name);
        return 1;
    }
    if (get && textEqual(path, "/lisa/floppy")) {
        int32_t slot = floppyNamed(query);

        if (slot < 0) {
            *code = 404;
            kprintf_pc(textPut, &reason, "no such floppy: n=N or name=NAME as GET /lisa/disks lists them");
            return 0;
        }
        job.connection = connection;
        jobSend(floppies[slot].file, floppies[slot].bytes, floppies[slot].name);
        return 1;
    }
    if (get && textEqual(path, "/lisa/pm")) {
        memcpy(job.pm, &machine->fdc.ram[LISA_PM_OFFSET], LISA_PM_SIZE);
        job.connection = connection;
        jobSend(job.pm, LISA_PM_SIZE, "lisa-pm.bin");
        return 1;
    }
    if (put && (textEqual(path, "/lisa/profile") || textEqual(path, "/lisa/floppy") || textEqual(path, "/lisa/pm"))) {
        int force = queryValue(query, "force", value, sizeof(value)) && value[0] == '1';
        enum JobKind kind = path[6] == 'p' && path[7] == 'r' ? JOB_PROFILE_IN : path[6] == 'f' ? JOB_FLOPPY_IN : JOB_PM_IN;

        if (length < 0) {
            *code = 411;
            kprintf_pc(textPut, &reason, "an upload needs Content-Length");
            return 0;
        }
        if (kind == JOB_PROFILE_IN && queryValue(query, "patch", value, sizeof(value)) && value[0] == '1') {
            kind = JOB_PROFILE_PATCH;
        }
        if (kind == JOB_PROFILE_PATCH) {
            if (profile_handle < 0 || floppy_staging == 0) {
                *code = 404;
                kprintf_pc(textPut, &reason, "this Lisa has no ProFile to patch (or no memory for one coming in)");
                return 0;
            }
            if ((uint32_t)length < LISA_PATCH_HEAD || (uint32_t)length > FLOPPY_BYTES) {
                kprintf_pc(textPut, &reason, "a patch is between %u and %u bytes: send fewer changes at once, or the "
                           "whole image", LISA_PATCH_HEAD, FLOPPY_BYTES);
                return 0;
            }
            if (machine->cops.power && !force) {
                *code = 409;
                kprintf_pc(textPut, &reason, "the Lisa is on and using its ProFile: POST /lisa/power?to=off first");
                return 0;
            }
            job.into = floppy_staging;
        } else if (kind == JOB_PROFILE_IN) {
            if (profile_handle < 0 || profile_staging == 0) {
                *code = 404;
                kprintf_pc(textPut, &reason, "this Lisa has no ProFile to replace (or no memory was kept for one "
                           "coming in: PUT /lisa/profile?patch=1 sends only what changed)");
                return 0;
            }
            if ((uint32_t)length != profile_bytes) {
                kprintf_pc(textPut, &reason, "the ProFile in use is %u bytes and this image %u: only an image of the same "
                           "size can take its place (copy another size to the card by hand)", profile_bytes, (uint32_t)length);
                return 0;
            }
            if (machine->cops.power && !force) {
                *code = 409;
                kprintf_pc(textPut, &reason, "the Lisa is on and using its ProFile: POST /lisa/power?to=off first");
                return 0;
            }
            job.into = profile_staging;
        } else if (kind == JOB_FLOPPY_IN) {
            if (floppy_staging == 0 || !queryValue(query, "name", job.name, sizeof(job.name)) || job.name[0] == 0) {
                kprintf_pc(textPut, &reason, "name=NAME, the disk's name in the list");
                return 0;
            }
            if ((uint32_t)length < 409600 || (uint32_t)length > FLOPPY_BYTES) {
                kprintf_pc(textPut, &reason, "a 400 KB or 800 KB disk image is between 409600 and %u bytes", FLOPPY_BYTES);
                return 0;
            }
            job.into = floppy_staging;
            job.insert = queryValue(query, "insert", value, sizeof(value)) && value[0] == '1';
        } else {
            if (length != LISA_PM_SIZE) {
                kprintf_pc(textPut, &reason, "parameter memory is %u bytes", LISA_PM_SIZE);
                return 0;
            }
            job.into = job.pm;
        }
        job.kind = kind;
        job.connection = connection;
        job.expected = (uint32_t)length;
        job.got = 0;
        job.force = force;
        job.head_length = 0;
        job.head_position = 0;
        job.length = 0;
        job.position = 0;
        if (have != 0) {
            psmac_lisa_body(connection, body, have);
        }
        return 1;
    }
    *code = 404;
    kprintf_pc(textPut, &reason, "GET /lisa/disks, /lisa/profile, /lisa/floppy, /lisa/pm, /lisa/speed; PUT "
               "/lisa/profile[?patch=1], /lisa/floppy, /lisa/pm; POST /lisa/insert, /lisa/power, /lisa/speed");
    return 0;
}

/* ---------------- the kernel's entry points ---------------- */

int psmac_lisa_active(void)
{
    if (active < 0) {
        const char *choice = psmac_option("mac.cpu");
        active = choice != 0 && choice[0] == 'l';
    }
    return active;
}

/* Core 1: the USB controller's start, then every later enumeration */
void psmac_lisa_core1(void)
{
    while (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
    psmac_usb_start();
    psmac_boot_mark("core 1: USB started");
    psmac_usb_core1();
}

#ifdef PSMAC_PI4_LED
/* A debugging aid for a Pi 4 that stops with no serial cable (18 December 2026): core 2, which survives many hangs, pulses the ACT
 * LED once a second per count: 1 everything moves, +1 the Lisa's own clock is standing still, +2 core 1 (USB) is, +4 core 3 (the
 * picture, the input, the card) is. An LED that stops changing means core 2 has stopped as well. */
extern volatile uint32_t frf_xhci_loops;
extern void psmac_led_level(int on);
static void ledWatch(uint64_t now, uint64_t frequency)
{
    static uint64_t sampled, c0_before;
    static uint32_t c1_before, c3_before;
    static unsigned pulses = 1;
    static int lit = -1;

    if (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE) || machine == 0) {
        return;
    }
    if (sampled == 0 || now - sampled >= frequency) {
        uint64_t c0 = machine->cycles;
        uint32_t c1 = frf_xhci_loops, c3 = frames;
        int s0 = sampled != 0 && c0 == c0_before && machine->cops.power;
        int s1 = c1_before != 0 && c1 == c1_before;
        int s3 = sampled != 0 && c3 == c3_before;

        pulses = 1 + (s0 ? 1 : 0) + (s1 ? 2 : 0) + (s3 ? 4 : 0);
        c0_before = c0;
        c1_before = c1;
        c3_before = c3;
        sampled = now;
    }
    uint32_t phase = (uint32_t)(now * 1000 / frequency % 3000);
    int want = phase < pulses * 300 && phase % 300 < 120;

    if (want != lit) {
        lit = want;
        psmac_led_level(want);
    }
}
#endif

/* Core 2, one turn of its loop (psmac_bus.c sends the serial log between turns): the heartbeat */
void psmac_lisa_core2(void)
{
    static uint64_t next;
    static uint64_t last_cycles;
    uint64_t now = psmac_counter();
    uint64_t frequency = counterFrequency();

#ifdef PSMAC_PI4_LED
    ledWatch(now, frequency);
#endif
    psmac_native_watch();       /* stops a native ARM call that runs past lisa.native.limit (psmac_native.c) */
    if (now < next) {
        __asm__ volatile("yield");
        return;
    }
    next = now + frequency * HEARTBEAT_SECONDS;
    if (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        if (park_reason != 0) {
            kprintf("[LISA] heartbeat: the Lisa has not started (%s)\n", park_reason);
        }
        return;
    }
    uint64_t cycles = machine->cycles;
    kprintf("[LISA] heartbeat: %u s of Lisa time (+%u ms a second), PC %06x, the processor at %u/16, busy %u %%, "
            "%u ms lost | %u keys, %u mouse moves, %u dropped | %u frames | loop %s | pace: ahead %u ms at the last sleep, %u wakes\n",
            (uint32_t)(cycles / LISA_CPU_HZ), (uint32_t)((cycles - last_cycles) * 1000 / LISA_CPU_HZ / HEARTBEAT_SECONDS),
            lisaCpuPc(), speed_running, busy_percent, (uint32_t)lost_ms, keys_given, mouse_given, dropped, frames,
            loop_state == 1 ? "running" : loop_state == 2 ? "sleeping until real time" : loop_state == 3 ? "OFF (the Lisa's power is off)" : "not started",
            (uint32_t)(pace_ahead_us / 1000), pace_wakes);
    if (profile_handle >= 0 || floppy_count != 0) {
        int32_t in = floppy_in;
        kprintf("[LISA] disks: %s in the drive | ProFile %u blocks read, %u written, %u sectors to the card%s | "
                "parameter memory saved %u times\n", in >= 0 ? floppies[in].name :
                floppy_fujinet ? "the FujiNet's diskette" : "nothing",
                machine->profile.reads, machine->profile.writes, profile_written_back,
                profile_failed ? " (the card refused some)" : "", pm_saves);
        if (floppy_save) {
            kprintf("[LISA] floppies: %u sectors of their images to the card%s\n", floppy_written_back,
                    floppy_failed ? " (the card refused some)" : "");
        }
    }
    if (machine->serialb_fujinet) {
        static uint32_t told_in, told_out;
        uint32_t from_lisa = machine->serialb_in, to_lisa = machine->serialb_out;

        if (from_lisa != told_in || to_lisa != told_out) {
            kprintf("[LISA] Serial B's FujiNet: %u bytes from the Lisa, %u to it, %u lost; %u diskettes mounted\n",
                    from_lisa, to_lisa, machine->serialb_dropped, machine->media_mounts);
            told_in = from_lisa;
            told_out = to_lisa;
        }
    }
    last_cycles = cycles;
    psmac_usb_report();
    bt_pi_report();
}

/* Core 3: USB and Bluetooth input, the SD card, the picture, for ever */
void psmac_lisa_core3(void)
{
    while (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
    int remote_wanted = remoteWanted();

    kprintf("[LISA] core 3: Bluetooth, USB input and the HDMI picture%s\n",
            remote_wanted ? ", the network and the remote control (remote=on)" :
            net_enabled ? ", the network for the Lisa's network card" : "");
    if (!optionIs("mac.display", "off")) {
        makeFrame();
    }
    if (card_window != 0) {
        psmac_remote_init(card_window);     /* Aurora68's: it stays off without remote=on and a token */
    }
    ntpSetup();
    psmac_button_init();                         /* lisa.button=BUTTON[,LED]: the front panel's power button and its LED */
    for (;;) {
        psmac_button_poll(machine->cops.power);
        psmac_card_poll();
        if (card_file_count != 0) {
            cardService();
            clockSave();
            speedSave();
            zoneSave();
            offService();
        }
        bt_pi_uart_pump();
        if (remote_wanted || net_enabled || ntp_wanted) {
            /* Aurora68's network turn: the status page, Bluetooth (bt_pi_poll), the wired port, the WiFi's
             * coroutine; then the Lisa's network card, and for the remote control the Pi's power state */
            alice_net_poll();
            bt_pi_uart_pump();
            netService();
            ntpService();
            if (remote_wanted) {
                psmac_power_poll();
            }
        } else {
            bt_pi_poll();
        }
        bt_pi_uart_pump();
        psmac_usb_poll();
        bt_pi_uart_pump();
        displayService();
        psmac_remote_poll();                /* its IP stack, HTTP and input queue; one test when it is off */
        __asm__ volatile("yield");
    }
}

/* Called before the 68k Macintosh is set up; returns 0 without mac.cpu=lisa, and does not return with it */
int psmac_lisa_boot(void *image, uint32_t size)
{
    struct LisaRoms roms = {0};
    static uint8_t rom[16384];
    const char *speed_from;

    if (!psmac_lisa_active()) {
        return 0;
    }
    kprintf("[LISA] mac.cpu=lisa: an Apple Lisa 2/5 instead of the 68k Macintosh (docs/28-lisa.md)\n");
    psmac_counter_use_timer();
    psmac_splash_status("Starting the Lisa...");

    uintptr_t window = carve(CARD_WINDOW_BYTES);
    if (window != 0) {
        card_window = (uint8_t *)(KERNEL_ALIAS + window);
        memset(card_window, 0, CARD_WINDOW_BYTES);
        psmac_log_attach(card_window);
        alice_net_attach(card_window + NET_BOARD_OFFSET);
        alice_status_attach(card_window + STATUS_PAGE_OFFSET);
    }
    findRoms((const uint8_t *)image, size, &roms);
    if (psmac_card_root_files(noteCardFile) == 0) {
        kprintf("[LISA] card: %u files in the root\n", card_file_count);
        cardRoms(&roms);
    } else {
        kprintf("[LISA] no SD card to read: ROMs from the container only, no disks\n");
    }
    if (roms.hi == 0 || roms.lo == 0) {
        park("No Lisa boot ROM (341-0175 and 341-0176) in the container or the card: the Lisa cannot start");
    }
    if (!optionIs("mac.display", "off")) {
        psmac_hdmi_early(image, size);
        psmac_hdmi_init(fb_width, fb_height);
    }
    /* lisa.ram=N (14 December 2026): 3 to 128 MiB in place of the Lisa's 2, for a Lisa OS built with the memory
     * rules (tools/lisa/edits/mem.edits, docs/29-lisa-source.md section 5), which will not start with 2; Apple's
     * own Lisa OS and the boot ROM see the first 2 MiB whatever is given here */
    view_filter = !optionIs("lisa.vfilter", "off");     /* on unless lisa.vfilter=off (it only acts where the pixels are tall) */
    uint32_t ram_megabytes = LISA_RAM_MAX >> 20;
    const char *ram_option = psmac_option("lisa.ram");
    if (ram_option != 0) {
        unsigned n = 0;

        for (const char *c = ram_option; *c >= '0' && *c <= '9' && n < 100; c++) {
            n = n * 10 + (unsigned)(*c - '0');
        }
        if (n >= LISA_RAM_MAX >> 20 && n <= LISA_RAM_LIMIT >> 20) {
            ram_megabytes = n;
        } else {
            kprintf("[LISA] lisa.ram=%s: 2 to %u (MiB); 2 it is\n", ram_option, LISA_RAM_LIMIT >> 20);
        }
    }
    uint32_t ram_bytes = ram_megabytes << 20;
    uintptr_t state_size = (sizeof(struct LisaMachine) + 0xfff) & ~(uintptr_t)0xfff;
    /* 15 December 2026: the network card's own block after the Lisa's RAM (lisacard.h, LISACARD_SERVICE), where
     * no Lisa program reaches it and the card's turns do, mapped for EL0 with the RAM (nativeStart) */
    uintptr_t base = carve(ram_bytes + LISACARD_SERVICE_BYTES + state_size);
    if (base == 0) {
        park("Not enough memory on this Pi for a Lisa");
    }
    uint8_t *ram = (uint8_t *)(KERNEL_ALIAS + base);
    machine = (struct LisaMachine *)(ram + ram_bytes + LISACARD_SERVICE_BYTES);
    memset(ram, 0, ram_bytes);
    for (int i = 0; i < 8192; i++) {
        rom[2 * i] = roms.hi[i];
        rom[2 * i + 1] = roms.lo[i];
    }
    if (roms.vsrom != 0 && !optionIs("lisa.vsrom", "on")) {
        /* our reading of the video state ROM's serial number is not yet right: with it the boot ROM waits for ever
         * at $FE2DC6 (docs/28-lisa.md, section 14); without it the board makes the timing up and Lisa OS starts */
        kprintf("[LISA] the video state ROM is left out (lisa.vsrom=on uses it)\n");
        roms.vsrom = 0;
    }
    lisaInit(machine, ram, rom, roms.io, roms.vsrom);
    if (ram_bytes > LISA_RAM_MAX) {
        lisaSetRamSize(machine, ram_megabytes);
    }
    if (roms.io == 0) {
        kprintf("[LISA] no floppy controller ROM (341-0290): the Lisa starts without its floppy drive\n");
    }
    if (roms.prom != 0) {
        lisaFdcSetProm(&machine->fdc, roms.prom);
    } else {
        kprintf("[LISA] no floppy state machine PROM (342-0172): disks read as absent\n");
    }
    /* 15 December 2026: the colour plane (lisa_board.h, LISA_CALL_COLOUR) for programs that ask for colour; a
     * Lisa program that never asks costs nothing. lisa.colour=off withdraws it. */
    if (!optionIs("lisa.colour", "off")) {
        lisaSetColour(machine, colour_buffer, sizeof(colour_buffer));
    } else {
        kprintf("[LISA] lisa.colour=off: no colour plane\n");
    }
    if (card_file_count != 0) {
        cardProfile(machine);
        cardFloppies();
        cardParameterMemory(machine);
        cardNet(machine);
    }
    zoneLoad();
    if (remoteWanted() || psmac_option("mac.remotefile") != 0) {
        /* room for a disk image that comes in through the remote control, until it is whole and judged */
        uintptr_t staging = carve(((profile_bytes + 511) & ~511u) + FLOPPY_BYTES);

        if (staging != 0) {
            floppy_staging = (uint8_t *)(KERNEL_ALIAS + staging);
            profile_staging = profile_bytes != 0 ? floppy_staging + FLOPPY_BYTES : 0;
        } else if ((staging = carve(FLOPPY_BYTES)) != 0) {
            /* no room for a second copy of a big ProFile: floppies can still come in, a ProFile image cannot */
            floppy_staging = (uint8_t *)(KERNEL_ALIAS + staging);
            kprintf("[LISA] remote: no memory to take in a ProFile image of %u MB; floppy images only\n",
                    profile_bytes >> 20);
        }
    }
    cardClock(machine);
    const char *cpu_option = psmac_option("lisa.cpu");
    if (cpu_option != 0) {
        unsigned model = 0;
        const char *c = cpu_option;

        for (; *c >= '0' && *c <= '9'; c++) {
            model = model * 10 + (unsigned)(*c - '0');
        }
        if (model < 1000) {
            model += 68000;     /* lisa.cpu=020 as well as 68020 */
        }
        /* lisa.cpu=68020 gives the chip the 68000's exception frames and MOVE from SR in user mode, without which
         * Lisa OS stops (docs/28-lisa.md, section 15); lisa.cpu=68020-strict is the chip as it is;
         * lisa.cpu=68020-loader keeps the 68000's frames only for Apple's boot loader, for a Lisa OS built for the
         * 68020 (section 21) */
        int strict = (*c == '-' || *c == ',') && c[1] == 's';
        int loader = (*c == '-' || *c == ',') && c[1] == 'l';
        int compat = strict ? 0 : loader ? LISA_COMPAT_LOADER : LISA_COMPAT_ALL;

        if (model != 68000 && lisaSetCpu(machine, model)) {
            lisaSetCpuCompat(machine, compat);
            kprintf("[LISA] a %u in the 68000's place (lisa.cpu=), %s: a test, Lisa OS was written for the 68000\n",
                    model, strict ? "as it is" : loader ? "with the 68000's exception frames for the boot loader" :
                    "with the 68000's exception frames and MOVE from SR");
        } else if (model != 68000) {
            kprintf("[LISA] lisa.cpu=%s: 68000, 68010, 68020 or 68030; the 68000 it is\n", cpu_option);
        }
    }
    speed_from = cardSpeed();
    if (ram_bytes > LISA_RAM_MAX) {
        kprintf("[LISA] lisa.ram=%u: for a Lisa OS built with the memory rules; Apple's sees 2 MiB of it\n",
                ram_megabytes);
    }
    kprintf("[LISA] RAM %u MiB at Pi %p; the processor at %s, from %s; F12 opens the speed panel, F10 is the power switch\n",
            ram_megabytes, (void *)base,
            speed_wanted == 0 ? "the Pi's best" : speed_wanted == 16 ? "the Lisa's own 5 MHz" :
            speed_wanted == 32 ? "2x" : speed_wanted == 64 ? "4x" : "8x", speed_from);
    if (ram_wanted != 0 || disk_wanted != 0) {
        kprintf("[LISA] the memory's pace %s, the ProFile's %s (1x: a Lisa's own, max: no limit; lisa.ramspeed=, "
                "lisa.diskspeed= or lisa-speed.txt)\n", speedWord(ram_wanted), speedWord(disk_wanted));
    }
    describeHost(machine);
    /* lisa.screen=WxH (14 December 2026): a larger screen on offer, for a Lisa OS built to take one
     * (tools/lisa/edits/desktop.edits and desktop-lib.edits; docs/28-lisa.md section 41). Apple's own Lisa OS
     * never asks and keeps its 720 by 364. */
    const char *screen_option = psmac_option("lisa.screen");
    if (screen_option != 0) {
        unsigned wide = 0;
        unsigned high = 0;
        const char *c = screen_option;

        for (; *c >= '0' && *c <= '9' && wide < 10000; c++) {
            wide = wide * 10 + (unsigned)(*c - '0');
        }
        if (*c == 'x' || *c == 'X') {
            for (c++; *c >= '0' && *c <= '9' && high < 10000; c++) {
                high = high * 10 + (unsigned)(*c - '0');
            }
        }
        int tall = c[0] == ',' && c[1] == 't' && c[2] == 'a' && c[3] == 'l' && c[4] == 'l';

        if (lisaSetDesktop(machine, wide, high, tall) && wide != 0) {
            desk_w = wide;
            desk_h = high;
            desk_tall = tall;
            kprintf("[LISA] lisa.screen=%ux%u, %s pixels: on offer to a Lisa OS built for a larger screen; any "
                    "other keeps 720x364\n", wide, high, tall ? "the Lisa's tall" : "square");
        } else {
            kprintf("[LISA] lisa.screen=%s is not a size on offer (WxH or WxH,tall: W a multiple of 16 from 736 to "
                    "2048, H from 365 to 1536, W/8 x H at most %u, as 1024x768 or 1024x512,tall): 720x364\n",
                    screen_option, LISA_DESKTOP_MAX_BYTES);
        }
    }
    nativeStart(machine, base, ram_bytes);
    serialbStart(machine);
    machine->speed_wanted = speed_wanted;
    lisaReset(machine);
    psmac_boot_mark("the Lisa's first instruction");
    __atomic_store_n(&services_ready, 1, __ATOMIC_RELEASE);
    run();
}
