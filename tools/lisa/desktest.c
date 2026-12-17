/* SPDX-License-Identifier: MPL-2.0
 *
 * desktest.c — the test of the larger screen's four words in I/O space (emu68/src/lisa/lisa_board.h,
 * lisaSetDesktop), on the host.
 *
 * Backstory (14 December 2026). The owner: "Let's try the larger desktop". The Lisa's video shows 720 by 364,
 * so the larger screen is Aurora68's own: the machine offers a size, and a Lisa OS built to ask
 * (tools/lisa/edits/desktop.edits) says where in memory it has put such a screen and switches it on. The first
 * Lisa OS that drew on one restarted the Lisa before its desktop was up, because its screen ended where the
 * memory mapped for it ended, and LisaGraf reads a few bytes on; so the largest screen offered is a page short
 * of what an MMU segment holds, and that limit is one of the things checked here, with what is refused, what
 * the words read, and when the machine goes back to the Lisa's own screen by itself. No Lisa OS runs here: the
 * words are read and written as its kernel does it, through the 68000's bus, with segment 126 made I/O space
 * by hand as the boot ROM leaves it.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lisa_board.h"

unsigned int m68k_read_memory_8(unsigned int address);
unsigned int m68k_read_memory_16(unsigned int address);
void m68k_write_memory_16(unsigned int address, unsigned int value);

#define WORD_WIDTH 0xfce0e8u
#define WORD_HEIGHT 0xfce0eau
#define WORD_PLACE 0xfce0ecu
#define WORD_ON 0xfce0eeu
#define WORD_SIGN1 0xfcf8e8u    /* the LisaFPGA's signature, 'LF' */
#define WORD_SIGN2 0xfcf8eau    /* and 'DS' */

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

/* out of setup mode, with segment 126 of the supervisor's context the I/O space: where Lisa OS finds it */
static void ioSpace(struct LisaMachine *m)
{
    struct LisaSegment *s = &m->mmu.segment[0][126];

    m->mmu.setup = 0;
    s->base = 0;
    s->wrap = 0x1fffff;
    s->first_page = 0;
    s->last_page = 255;
    s->kind = LISA_SEG_IO;
    s->writable = 1;
}

static void checkScreen(const char *what, const struct LisaMachine *m, long wide, long high, long offset, long tall)
{
    char text[96];
    int w = 0;
    int h = 0;
    const uint8_t *p = lisaScreen(m, &w, &h);

    snprintf(text, sizeof(text), "%s: the screen's width", what);
    check(text, w, wide);
    snprintf(text, sizeof(text), "%s: the screen's height", what);
    check(text, h, high);
    if (offset >= 0) {
        snprintf(text, sizeof(text), "%s: the screen's place in RAM", what);
        check(text, (long)(p - m->ram), offset);
    }
    snprintf(text, sizeof(text), "%s: the pixels' shape", what);
    check(text, lisaScreenTall(m), tall);
}

int main(void)
{
    static struct LisaMachine m;
    static uint8_t rom[16384];
    uint8_t *ram = calloc(1, LISA_RAM_MAX);
    static const struct {
        unsigned wide, high;
        int taken;
    } sizes[] = {
        {720, 364, 0},          /* the Lisa's own is no larger screen */
        {736, 365, 1},          /* the smallest */
        {1000, 768, 0},         /* not whole words across */
        {1024, 364, 0},
        {1024, 768, 1},         /* 98,304 bytes */
        {1024, 512, 1},
        {1280, 800, 1},         /* 128,000 */
        {1280, 812, 1},         /* 129,920 */
        {1280, 813, 0},         /* 130,080: no page left after it in the segment */
        {1440, 720, 1},         /* 129,600 */
        {2048, 508, 1},         /* 130,048: the most */
        {2048, 512, 0},
        {2064, 400, 0},
        {1024, 1537, 0},
        {704, 1536, 0},
    };

    if (ram == 0) {
        return 1;
    }
    rom[0] = 0x00;              /* a stack and a start for the reset, nothing more */
    rom[2] = 0x04;
    rom[7] = 0x08;
    lisaInit(&m, ram, rom, 0, 0);
    lisaReset(&m);
    ioSpace(&m);

    /* nothing on offer: the words read nothing, and switching on does nothing */
    check("no offer: the width", m68k_read_memory_16(WORD_WIDTH), 0);
    check("no offer: the height", m68k_read_memory_16(WORD_HEIGHT), 0);
    m68k_write_memory_16(WORD_PLACE, 40);
    m68k_write_memory_16(WORD_ON, 1);
    check("no offer: on", m68k_read_memory_16(WORD_ON), 0);
    checkScreen("no offer", &m, 720, 364, -1, 1);

    /* what is offered and what is not */
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        char text[64];

        snprintf(text, sizeof(text), "%u by %u offered", sizes[i].wide, sizes[i].high);
        check(text, lisaSetDesktop(&m, sizes[i].wide, sizes[i].high, 0), sizes[i].taken);
    }
    check("the most is the constant", LISA_DESKTOP_MAX_BYTES, 2048 / 8 * 508);
    check("the offer withdrawn", lisaSetDesktop(&m, 0, 0, 0), 1);
    check("withdrawn: the width", m68k_read_memory_16(WORD_WIDTH), 0);

    /* an offer of square pixels, taken as the kernel takes it */
    check("1024 by 768", lisaSetDesktop(&m, 1024, 768, 0), 1);
    check("the width", m68k_read_memory_16(WORD_WIDTH), 1024);
    check("the height", m68k_read_memory_16(WORD_HEIGHT), 768);
    check("square pixels", m68k_read_memory_16(WORD_PLACE), 0);
    check("a byte of the width", m68k_read_memory_8(WORD_WIDTH), 0x04);
    check("off until switched on", m68k_read_memory_16(WORD_ON), 0);
    checkScreen("offered, not on", &m, 720, 364, -1, 1);
    m68k_write_memory_16(WORD_PLACE, LISA_RAM_MAX >> 15);       /* past the end of memory */
    m68k_write_memory_16(WORD_ON, 1);
    check("a screen outside RAM is not switched on", m68k_read_memory_16(WORD_ON), 0);
    m68k_write_memory_16(WORD_PLACE, (LISA_RAM_MAX >> 15) - 2); /* its last third outside */
    m68k_write_memory_16(WORD_ON, 1);
    check("nor one that ends outside it", m68k_read_memory_16(WORD_ON), 0);
    m68k_write_memory_16(WORD_PLACE, 40);
    m68k_write_memory_16(WORD_ON, 2);
    check("only 1 switches on", m68k_read_memory_16(WORD_ON), 0);
    m68k_write_memory_16(WORD_ON, 1);
    check("on", m68k_read_memory_16(WORD_ON), 1);
    checkScreen("on", &m, 1024, 768, 40 * 32768, 0);
    m68k_write_memory_16(WORD_PLACE, 41);
    checkScreen("its place is not moved while it is on", &m, 1024, 768, 40 * 32768, 0);
    m68k_write_memory_16(WORD_ON, 0);
    check("off", m68k_read_memory_16(WORD_ON), 0);
    checkScreen("off", &m, 720, 364, -1, 1);
    m68k_write_memory_16(WORD_PLACE, 41);
    m68k_write_memory_16(WORD_ON, 1);
    checkScreen("on again, a page further", &m, 1024, 768, 41 * 32768, 0);

    /* the boot ROM over low memory: its screen is the Lisa's */
    m.mmu.setup = 1;
    (void)m68k_read_memory_8(0x000008);
    check("the ROM over low memory switches it off", m.video.big_on, 0);
    checkScreen("the ROM's screen", &m, 720, 364, -1, 1);

    /* a reset: off, the offer stays */
    ioSpace(&m);
    m68k_write_memory_16(WORD_ON, 1);
    check("on before the reset", m68k_read_memory_16(WORD_ON), 1);
    lisaReset(&m);
    check("a reset switches it off", m.video.big_on, 0);
    ioSpace(&m);
    check("the offer outlasts a reset", m68k_read_memory_16(WORD_WIDTH), 1024);

    /* pixels of the Lisa's shape */
    check("1024 by 512, tall", lisaSetDesktop(&m, 1024, 512, 1), 1);
    check("tall pixels", m68k_read_memory_16(WORD_PLACE), 1);
    m68k_write_memory_16(WORD_PLACE, 12);
    m68k_write_memory_16(WORD_ON, 1);
    checkScreen("tall, on", &m, 1024, 512, 12 * 32768, 1);
    m68k_write_memory_16(WORD_ON, 0);

    /* a Lisa as Apple made it has none of this */
    m.stock = 1;
    check("stock: no width to read", m68k_read_memory_16(WORD_WIDTH) == 1024, 0);
    m68k_write_memory_16(WORD_ON, 1);
    check("stock: nothing to switch on", m.video.big_on, 0);
    check("stock: no offer taken", lisaSetDesktop(&m, 1280, 800, 0), 0);
    check("stock: no signature", m68k_read_memory_16(WORD_SIGN1) == 0x4c46, 0);

    /* 17 December 2026: the LisaFPGA's larger screen (lisa_board.h, fpga_desktop): a stock Lisa with the four
       words, and a signature at $F8E8 in place of the probe, there only while a screen is offered */
    check("stock: the offer withdrawn", lisaSetDesktop(&m, 0, 0, 0), 1);
    m.fpga_desktop = 1;
    check("fpga, no offer: no signature", m68k_read_memory_16(WORD_SIGN1) == 0x4c46, 0);
    check("fpga, no offer: no second half", m68k_read_memory_16(WORD_SIGN2) == 0x4453, 0);
    check("fpga, no offer: the width", m68k_read_memory_16(WORD_WIDTH), 0);
    m68k_write_memory_16(WORD_PLACE, 40);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga, no offer: switching on does nothing", m68k_read_memory_16(WORD_ON), 0);
    check("fpga, no offer: still off", m.video.big_on, 0);
    check("fpga: 1440 by 720, tall", lisaSetDesktop(&m, 1440, 720, 1), 1);
    check("fpga: the signature", m68k_read_memory_16(WORD_SIGN1), 0x4c46);
    check("fpga: its second half", m68k_read_memory_16(WORD_SIGN2), 0x4453);
    check("fpga: a byte of it", m68k_read_memory_8(WORD_SIGN1 + 1), 0x46);
    check("fpga: beside it, the status register", m68k_read_memory_16(WORD_SIGN1 - 2) == 0x4c46, 0);
    check("fpga: $F8EC is not the signature", m68k_read_memory_16(WORD_SIGN2 + 2) == 0x4453, 0);
    check("fpga: the width", m68k_read_memory_16(WORD_WIDTH), 1440);
    check("fpga: the height", m68k_read_memory_16(WORD_HEIGHT), 720);
    check("fpga: tall", m68k_read_memory_16(WORD_PLACE), 1);
    check("fpga: off until switched on", m68k_read_memory_16(WORD_ON), 0);
    /* base * 32K + 129,600 must lie in the 2 MB: page 60 ends at 2,095,680, page 61 at 2,128,448 */
    m68k_write_memory_16(WORD_PLACE, 61);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga: a screen past the RAM is not switched on", m68k_read_memory_16(WORD_ON), 0);
    m68k_write_memory_16(WORD_PLACE, 60);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga: on", m68k_read_memory_16(WORD_ON), 1);
    checkScreen("fpga: on", &m, 1440, 720, 60 * 32768, 1);
    m68k_write_memory_16(WORD_PLACE, 12);
    checkScreen("fpga: not moved while on", &m, 1440, 720, 60 * 32768, 1);
    check("fpga: the signature while on", m68k_read_memory_16(WORD_SIGN1), 0x4c46);
    m.mmu.setup = 1;
    (void)m68k_read_memory_8(0x000008);
    check("fpga: the ROM over low memory switches it off", m.video.big_on, 0);
    ioSpace(&m);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga: on again", m68k_read_memory_16(WORD_ON), 1);
    lisaReset(&m);
    check("fpga: a reset switches it off", m.video.big_on, 0);
    ioSpace(&m);
    check("fpga: the signature outlasts a reset", m68k_read_memory_16(WORD_SIGN1), 0x4c46);
    /* the four words are not the system control latch's SEG1/SEG2 (on a Lisa $E0E8-$E0EE alias those bits) */
    for (unsigned bits = 0; bits < 4; bits++) {
        char text[64];

        m.mmu.seg_bits = (uint8_t)bits;
        for (uint32_t a = WORD_WIDTH; a <= WORD_ON; a += 2) {
            (void)m68k_read_memory_16(a);
        }
        m68k_write_memory_16(WORD_PLACE, 12);
        m68k_write_memory_16(WORD_ON, 0);
        snprintf(text, sizeof(text), "fpga: SEG1/SEG2 = %u kept", bits);
        check(text, m.mmu.seg_bits, bits);
    }
    m.mmu.seg_bits = 0;

    /* a board with less RAM (RAM_SEL): the place must fit what there is. 1 MB: page 28 ends at 1,047,104,
       page 29 at 1,079,872 */
    m.ram_size = 1024 * 1024;
    m68k_write_memory_16(WORD_ON, 0);
    m68k_write_memory_16(WORD_PLACE, 29);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga, 1 MB: a place past the RAM is refused", m68k_read_memory_16(WORD_ON), 0);
    m68k_write_memory_16(WORD_PLACE, 28);
    m68k_write_memory_16(WORD_ON, 1);
    check("fpga, 1 MB: the last place that fits", m68k_read_memory_16(WORD_ON), 1);
    m68k_write_memory_16(WORD_ON, 0);
    m.ram_size = LISA_RAM_MAX;

    check("fpga: the offer withdrawn", lisaSetDesktop(&m, 0, 0, 0), 1);
    check("fpga, withdrawn: no signature", m68k_read_memory_16(WORD_SIGN1) == 0x4c46, 0);
    check("fpga, withdrawn: no second half", m68k_read_memory_16(WORD_SIGN2) == 0x4453, 0);

    /* Aurora68 itself answers the probe and has no signature, offer or not */
    m.fpga_desktop = 0;
    m.stock = 0;
    check("aurora68: 1024 by 768", lisaSetDesktop(&m, 1024, 768, 0), 1);
    check("aurora68: no signature", m68k_read_memory_16(WORD_SIGN1) == 0x4c46, 0);
    check("aurora68: no second half", m68k_read_memory_16(WORD_SIGN2) == 0x4453, 0);
    m.fpga_desktop = 1;
    check("aurora68 with fpga_desktop set: still no signature", m68k_read_memory_16(WORD_SIGN1) == 0x4c46, 0);
    m.fpga_desktop = 0;

    if (failures) {
        printf("desktest: %d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("desktest: %d checks, ALL OK\n", checks);
    free(ram);
    return 0;
}
