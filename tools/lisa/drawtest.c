/* SPDX-License-Identifier: MPL-2.0
 *
 * drawtest.c — the test of level 12, LisaGraf reporting what it draws (emu68/src/lisa/lisa_board.h,
 * LISA_CALL_COLOUR_DRAW), on the host.
 *
 * Backstory (16 December 2026). The owner, of the colours guessed from what changed on the screen: "Copies are
 * still messed up. I think you need to go deep into the display manager and implement colour fully". With
 * tools/lisa/edits/colour-lib.edits, RgnBlt, StretchBits, DrawArc and DrawLine call the board before and after
 * they draw. No Lisa OS runs here: the parameters are laid out in RAM as LisaGraf's callers push them, the test
 * makes the two calls as the wrappers do and writes the screen's bits between them where the routine would.
 * What is checked: the register and the level; a pattern copy giving the program's pair; thePort's colours; a
 * window moved over itself taking its pairs along; a copy clipped to a region that is not a rectangle; a menu's
 * saved bits keeping the colours under the menu and giving them back; saved bits changed behind LisaGraf's back
 * giving none; OR, BIC and XOR; an oval drawn twice where colour matters (17 December 2026); a line; StretchBits's
 * own RgnBlt not followed twice; no scans while exact; the switch; a reset.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lisa_board.h"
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

static uint8_t *ram;

static void wrWord(uint32_t at, uint32_t v)
{
    ram[at] = (uint8_t)(v >> 8);
    ram[at + 1] = (uint8_t)v;
}

static void wrLong(uint32_t at, uint32_t v)
{
    wrWord(at, v >> 16);
    wrWord(at + 2, v);
}

#define CODE 0x1000u
#define PARAMS 0x4000u      /* the routine's parameters, lowest address first */
#define DSTBITS 0x4100u
#define SRCBITS 0x4120u
#define SRCRECT 0x4140u
#define DSTRECT 0x4150u
#define PORT 0x4200u
#define HANDLES 0x4800u     /* master pointers */
#define REGIONS 0x5000u
#define OFFSCREEN 0x8000u   /* a bitmap off the screen, 64 by 32 */
#define FONT 0x9000u        /* another, never coloured */
#define SCREEN 0x20000u     /* segment 1: the screen */
#define LINE 90

static long run(struct LisaMachine *m, const uint16_t *code, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        wrWord(CODE + 2 * i, code[i]);
    }
    wrWord(CODE + 2 * n, 0x60fe);
    m68k_set_reg(M68K_REG_SR, 0x2700);
    m68k_set_reg(M68K_REG_PC, CODE);
    lisaRun(m, 2000);
    check("the code ran to its end", (long)m68k_get_reg(NULL, M68K_REG_PC), CODE + 2 * n);
    return (long)(int16_t)(m68k_get_reg(NULL, M68K_REG_D0) & 0xffffu);
}

static long readRegister(struct LisaMachine *m, unsigned r)
{
    const uint16_t code[] = { 0x303c, (uint16_t)r, 0x71a6 };

    return run(m, code, 3);
}

static long writeRegister(struct LisaMachine *m, unsigned r, unsigned value)
{
    const uint16_t code[] = { 0x303c, (uint16_t)(0x8000 | r), 0x323c, (uint16_t)value, 0x71a6 };

    return run(m, code, 5);
}

/* the wrapper's call: D1 kind | phase << 8, A0 the parameters, A1 thePort */
static long drawCall(struct LisaMachine *m, unsigned kind, unsigned phase)
{
    const uint16_t code[] = { 0x303c, 0x8000 | LISA_CALL_COLOUR_DRAW, 0x323c, (uint16_t)(kind | phase << 8),
                              0x41f9, 0, PARAMS, 0x43f9, 0, PORT, 0x71a6 };

    return run(m, code, 11);
}

static void bitmap(uint32_t at, uint32_t base, int row_bytes, int top, int left, int bottom, int right)
{
    wrLong(at, base);
    wrWord(at + 4, (uint32_t)row_bytes);
    wrWord(at + 6, (uint32_t)top);
    wrWord(at + 8, (uint32_t)left);
    wrWord(at + 10, (uint32_t)bottom);
    wrWord(at + 12, (uint32_t)right);
}

static void rect(uint32_t at, int top, int left, int bottom, int right)
{
    wrWord(at, (uint32_t)top);
    wrWord(at + 2, (uint32_t)left);
    wrWord(at + 4, (uint32_t)bottom);
    wrWord(at + 6, (uint32_t)right);
}

/* RgnBlt's parameters as its caller pushes them: srcBits, dstBits, srcRect, dstRect, mode, pat, rgnA..C */
static void rgnBlt(int mode, uint32_t rgn_a, uint32_t rgn_b, uint32_t rgn_c)
{
    wrLong(PARAMS + 30, SRCBITS);
    wrLong(PARAMS + 26, DSTBITS);
    wrLong(PARAMS + 22, SRCRECT);
    wrLong(PARAMS + 18, DSTRECT);
    wrWord(PARAMS + 16, (uint32_t)mode);
    wrLong(PARAMS + 12, 0);
    wrLong(PARAMS + 8, rgn_a);
    wrLong(PARAMS + 4, rgn_b);
    wrLong(PARAMS, rgn_c);
}

/* StretchBits's: no pattern */
static void stretchBits(int mode, uint32_t rgn_a)
{
    wrLong(PARAMS + 26, SRCBITS);
    wrLong(PARAMS + 22, DSTBITS);
    wrLong(PARAMS + 18, SRCRECT);
    wrLong(PARAMS + 14, DSTRECT);
    wrWord(PARAMS + 12, (uint32_t)mode);
    wrLong(PARAMS + 8, rgn_a);
    wrLong(PARAMS + 4, 0);
    wrLong(PARAMS, 0);
}

/* a region (handle n) from its words after the box; size 10 for a rectangle */
static uint32_t region(int n, int top, int left, int bottom, int right, const int16_t *words, int count)
{
    uint32_t h = HANDLES + 4u * (uint32_t)n;
    uint32_t at = REGIONS + 0x100u * (uint32_t)n;

    wrLong(h, at);
    wrWord(at, (uint32_t)(10 + 2 * count));
    wrWord(at + 2, (uint32_t)top);
    wrWord(at + 4, (uint32_t)left);
    wrWord(at + 6, (uint32_t)bottom);
    wrWord(at + 8, (uint32_t)right);
    for (int i = 0; i < count; i++) {
        wrWord(at + 10 + 2u * (uint32_t)i, (uint16_t)words[i]);
    }
    return h;
}

static uint8_t *screen(struct LisaMachine *m)
{
    int width = 0;
    int height = 0;

    return (uint8_t *)(uintptr_t)lisaScreen(m, &width, &height);
}

static void setBit(uint8_t *bits, int line, int x, int y, int v)
{
    uint8_t b = (uint8_t)(0x80u >> (x & 7));

    bits[y * line + x / 8] = (uint8_t)(v ? bits[y * line + x / 8] | b : bits[y * line + x / 8] & ~b);
}

static int bitAt(const uint8_t *bits, int line, int x, int y)
{
    return bits[y * line + x / 8] >> (7 - (x & 7)) & 1;
}

static void fill(struct LisaMachine *m, int top, int left, int bottom, int right, int v)
{
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            setBit(screen(m), LINE, x, y, v);
        }
    }
}

static long pairAt(struct LisaMachine *m, int x, int y)
{
    const uint16_t *plane = lisaColourPlane(m, 720, 364);

    return plane != 0 ? plane[y * 720 + x] : -1;
}

/* the pixels in the box whose pair is not `pair` */
static long notPair(struct LisaMachine *m, int top, int left, int bottom, int right, long pair)
{
    long wrong = 0;

    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            wrong += pairAt(m, x, y) != pair;
        }
    }
    return wrong;
}

/* DrawArc's: dstRect, hollow, ovalWidth, ovalHeight, mode, pat, startAngle, arcAngle */
static void arc(int mode)
{
    wrLong(PARAMS + 16, DSTRECT);
    wrWord(PARAMS + 14, 0);
    wrWord(PARAMS + 12, 60);
    wrWord(PARAMS + 10, 30);
    wrWord(PARAMS + 8, (uint32_t)mode);
    wrLong(PARAMS + 4, 0);
    wrWord(PARAMS + 2, 0);
    wrWord(PARAMS, 360);
}

/* the "oval" of the arc test: a diamond in 300..330 x 100..160 */
static int inDiamond(int x, int y)
{
    int dx = x - 130 < 0 ? 130 - x : x - 130;
    int dy = y - 315 < 0 ? 315 - y : y - 315;

    return dx + 2 * dy < 30;
}

static void diamond(struct LisaMachine *m, int v)
{
    for (int y = 300; y < 330; y++) {
        for (int x = 100; x < 160; x++) {
            if (inDiamond(x, y)) {
                setBit(screen(m), LINE, x, y, v);
            }
        }
    }
}

#define RED_ON_WHITE LISA_COLOUR_WIDE(LISA_COLOUR_RED, LISA_COLOUR_WHITE)
#define BLUE_ON_YELLOW LISA_COLOUR_WIDE(LISA_COLOUR_BLUE, LISA_COLOUR_YELLOW)

/* thePort: the screen's bits, the inks, visRgn and clipRgn, the pen */
static void port(uint32_t fg, uint32_t bk, uint32_t vis, uint32_t clip)
{
    memset(ram + PORT, 0, 92);
    bitmap(PORT + 2, SCREEN, LINE, 0, 0, 364, 720);
    wrLong(PORT + 24, vis);
    wrLong(PORT + 28, clip);
    wrWord(PORT + 52, 1);
    wrWord(PORT + 54, 1);
    wrWord(PORT + 56, 8);
    wrLong(PORT + 80, fg);
    wrLong(PORT + 84, bk);
}

int main(void)
{
    static uint8_t rom[16384];
    struct LisaMachine *m = calloc(1, sizeof(*m));
    uint8_t *buffer = malloc(LISA_COLOUR_BYTES);
    struct LisaSegment *s;
    uint32_t phys;
    uint32_t count;

    ram = calloc(1, LISA_RAM_MAX);
    if (m == 0 || ram == 0 || buffer == 0) {
        return 1;
    }
    lisaInit(m, ram, rom, 0, 0);
    lisaReset(m);
    m->mmu.setup = 0;
    s = &m->mmu.segment[0][0];
    s->base = 0;
    s->wrap = 0x1fffff;
    s->first_page = 0;
    s->last_page = 255;
    s->kind = LISA_SEG_RAM_RW;
    s->writable = 1;
    phys = (uint32_t)(screen(m) - ram);
    m->mmu.segment[0][1] = *s;
    m->mmu.segment[0][1].base = phys;

    check("level 13", readRegister(m, LISA_CALL_VERSION_LEVEL), 13);
    check("not offered without a plane", readRegister(m, LISA_CALL_COLOUR_DRAW), 0);
    check("offered", lisaSetColour(m, buffer, LISA_COLOUR_BYTES), 1);
    check("the register: 1", readRegister(m, LISA_CALL_COLOUR_DRAW), 1);
    port(33, 30, 0, 0);
    bitmap(DSTBITS, SCREEN, LINE, 0, 0, 364, 720);
    bitmap(SRCBITS, SCREEN, LINE, 0, 0, 364, 720);

    /* a pattern copy with the program's pair: all it covers takes it */
    check("the pair set", writeRegister(m, LISA_CALL_COLOURS, RED_ON_WHITE), 1);
    rect(DSTRECT, 10, 20, 40, 100);
    rect(SRCRECT, 10, 20, 40, 100);
    rgnBlt(8, 0, 0, 0);
    check("begun: the end wanted", drawCall(m, LISA_DRAW_RGNBLT, 1), 1);
    check("exact", m->colour_exact, 1);
    fill(m, 10, 20, 40, 100, 1);
    count = lisaColourRow(m, 20);
    check("ended", drawCall(m, LISA_DRAW_RGNBLT, 2), 1);
    check("all of it red on white", notPair(m, 10, 20, 40, 100, RED_ON_WHITE), 0);
    check("none outside", notPair(m, 0, 0, 10, 720, LISA_COLOUR_PLAIN) + notPair(m, 40, 0, 60, 720,
          LISA_COLOUR_PLAIN) + notPair(m, 10, 0, 40, 20, LISA_COLOUR_PLAIN), 0);
    check("its lines counted", lisaColourRow(m, 20) != count, 1);
    check("the default pair", writeRegister(m, LISA_CALL_COLOURS, LISA_COLOUR_PLAIN), 1);

    /* thePort's inks, with no pair set: blueColor on yellowColor */
    port(409, 69, 0, 0);
    rect(DSTRECT, 50, 200, 70, 260);
    rgnBlt(8, 0, 0, 0);
    check("begun", drawCall(m, LISA_DRAW_RGNBLT, 1), 1);
    check("ended", drawCall(m, LISA_DRAW_RGNBLT, 2), 1);
    check("thePort's colours", notPair(m, 50, 200, 70, 260, BLUE_ON_YELLOW), 0);
    port(33, 30, 0, 0);

    /* a window moved down and right over itself: the pairs go with it, what it left is the desktop's */
    rect(SRCRECT, 10, 20, 40, 100);
    rect(DSTRECT, 25, 50, 55, 130);
    rgnBlt(0, 0, 0, 0);
    check("a move begun", drawCall(m, LISA_DRAW_RGNBLT, 1), 1);
    check("a move ended", drawCall(m, LISA_DRAW_RGNBLT, 2), 1);
    check("moved: red where it went", notPair(m, 25, 50, 55, 130, RED_ON_WHITE), 0);
    rect(DSTRECT, 10, 20, 25, 100);
    rgnBlt(8, 0, 0, 0);
    drawCall(m, LISA_DRAW_RGNBLT, 1);
    drawCall(m, LISA_DRAW_RGNBLT, 2);
    check("the desktop painted where it was", notPair(m, 10, 20, 25, 100, LISA_COLOUR_PLAIN), 0);
    check("the window still red", notPair(m, 25, 50, 55, 130, RED_ON_WHITE), 0);

    /* a copy clipped to an L: rows 100..109 x 300..319, rows 110..119 x 300..309 */
    {
        static const int16_t l[] = { 100, 300, 320, 0x7fff, 110, 310, 320, 0x7fff, 120, 300, 310, 0x7fff,
                                     0x7fff };
        uint32_t h = region(0, 100, 300, 120, 320, l, 13);

        check("the pair set", writeRegister(m, LISA_CALL_COLOURS, BLUE_ON_YELLOW), 1);
        rect(DSTRECT, 90, 290, 130, 330);
        rgnBlt(8, h, 0, 0);
        drawCall(m, LISA_DRAW_RGNBLT, 1);
        drawCall(m, LISA_DRAW_RGNBLT, 2);
        writeRegister(m, LISA_CALL_COLOURS, LISA_COLOUR_PLAIN);
        check("the L's top", notPair(m, 100, 300, 110, 320, BLUE_ON_YELLOW), 0);
        check("the L's foot", notPair(m, 110, 300, 120, 310, BLUE_ON_YELLOW), 0);
        check("not beside the foot", notPair(m, 110, 310, 120, 320, LISA_COLOUR_PLAIN), 0);
        check("not around it", notPair(m, 90, 290, 100, 330, LISA_COLOUR_PLAIN) +
              notPair(m, 120, 290, 130, 330, LISA_COLOUR_PLAIN), 0);
    }

    /* a menu over the window: its bits saved (StretchBits, screen to a bitmap), the menu drawn, the bits put back */
    bitmap(DSTBITS, OFFSCREEN, 8, 0, 0, 32, 64);
    rect(SRCRECT, 30, 60, 62, 124);
    rect(DSTRECT, 0, 0, 32, 64);
    stretchBits(0, 0);
    check("saved: begun", drawCall(m, LISA_DRAW_STRETCH, 1), 1);
    check("its own RgnBlt not followed", drawCall(m, LISA_DRAW_RGNBLT, 1), 0);
    check("saved: ended", drawCall(m, LISA_DRAW_STRETCH, 2), 1);
    check("a stash made", m->colour_stash[0].used, 1);
    bitmap(DSTBITS, SCREEN, LINE, 0, 0, 364, 720);
    rect(DSTRECT, 30, 60, 62, 124);
    rgnBlt(8, 0, 0, 0);
    drawCall(m, LISA_DRAW_RGNBLT, 1);
    drawCall(m, LISA_DRAW_RGNBLT, 2);
    check("the menu black on white", notPair(m, 30, 60, 62, 124, LISA_COLOUR_PLAIN), 0);
    bitmap(SRCBITS, OFFSCREEN, 8, 0, 0, 32, 64);
    rect(SRCRECT, 0, 0, 32, 64);
    stretchBits(0, 0);
    drawCall(m, LISA_DRAW_STRETCH, 1);
    drawCall(m, LISA_DRAW_STRETCH, 2);
    check("put back: red again", notPair(m, 30, 60, 55, 124, RED_ON_WHITE), 0);
    check("and plain below the window", notPair(m, 55, 60, 62, 124, LISA_COLOUR_PLAIN), 0);

    /* the saved bits changed behind LisaGraf's back: their pairs are not trusted */
    ram[OFFSCREEN + 3] ^= 0xff;
    stretchBits(0, 0);
    drawCall(m, LISA_DRAW_STRETCH, 1);
    drawCall(m, LISA_DRAW_STRETCH, 2);
    check("changed: plain", notPair(m, 30, 60, 62, 124, LISA_COLOUR_PLAIN), 0);

    /* OR (text from a font's bits): what it sets takes the ink, the paper stays */
    check("the pair set", writeRegister(m, LISA_CALL_COLOURS, BLUE_ON_YELLOW), 1);
    rect(DSTRECT, 200, 400, 210, 420);
    rgnBlt(8, 0, 0, 0);
    drawCall(m, LISA_DRAW_RGNBLT, 1);
    drawCall(m, LISA_DRAW_RGNBLT, 2);
    writeRegister(m, LISA_CALL_COLOURS, LISA_COLOUR_PLAIN);
    port(205, 30, 0, 0);
    bitmap(SRCBITS, FONT, 8, 0, 0, 10, 64);
    rect(SRCRECT, 0, 0, 10, 20);
    stretchBits(1, 0);
    check("OR begun", drawCall(m, LISA_DRAW_STRETCH, 1), 1);
    setBit(screen(m), LINE, 405, 203, 1);
    check("OR ended", drawCall(m, LISA_DRAW_STRETCH, 2), 1);
    check("the pixel set: red on yellow", pairAt(m, 405, 203), LISA_COLOUR_WIDE(LISA_COLOUR_RED, LISA_COLOUR_YELLOW));
    check("the rest as it was", pairAt(m, 406, 203), BLUE_ON_YELLOW);

    /* BIC: what it clears takes the paper */
    port(33, 341, 0, 0);
    stretchBits(3, 0);
    drawCall(m, LISA_DRAW_STRETCH, 1);
    setBit(screen(m), LINE, 405, 203, 0);
    drawCall(m, LISA_DRAW_STRETCH, 2);
    check("BIC: green paper", pairAt(m, 405, 203), LISA_COLOUR_WIDE(LISA_COLOUR_RED, LISA_COLOUR_GREEN));
    port(33, 30, 0, 0);

    /* XOR: the pairs stay (a selection inverted), unless a pair is set (the desktop's icon layers) */
    stretchBits(2, 0);
    drawCall(m, LISA_DRAW_STRETCH, 1);
    setBit(screen(m), LINE, 406, 203, !bitAt(screen(m), LINE, 406, 203));
    drawCall(m, LISA_DRAW_STRETCH, 2);
    check("XOR: kept", pairAt(m, 406, 203), BLUE_ON_YELLOW);
    writeRegister(m, LISA_CALL_COLOURS, LISA_COLOUR_WIDE(9, LISA_COLOUR_WHITE));
    for (int twice = 0; twice < 2; twice++) {
        drawCall(m, LISA_DRAW_STRETCH, 1);
        setBit(screen(m), LINE, 407, 204, !bitAt(screen(m), LINE, 407, 204));
        drawCall(m, LISA_DRAW_STRETCH, 2);
    }
    writeRegister(m, LISA_CALL_COLOURS, LISA_COLOUR_PLAIN);
    check("XOR twice with a pair: the pair", pairAt(m, 407, 204), LISA_COLOUR_WIDE(9, LISA_COLOUR_WHITE));
    check("XOR: what it did not change", pairAt(m, 408, 204), BLUE_ON_YELLOW);

    /* the same layer played back from the Window Manager's Picture: no pair set, palette colour 18 in fgColor */
    port(LISA_COLOUR_INK(18), 30, 0, 0);
    for (int twice = 0; twice < 2; twice++) {
        drawCall(m, LISA_DRAW_STRETCH, 1);
        setBit(screen(m), LINE, 409, 205, !bitAt(screen(m), LINE, 409, 205));
        drawCall(m, LISA_DRAW_STRETCH, 2);
    }
    check("XOR played back: the palette's ink", pairAt(m, 409, 205), LISA_COLOUR_WIDE(18, LISA_COLOUR_WHITE));
    port(LISA_COLOUR_INK(5) ^ 0x10000u, 30, 0, 0);
    stretchBits(1, 0);
    drawCall(m, LISA_DRAW_STRETCH, 1);
    setBit(screen(m), LINE, 410, 205, 1);
    drawCall(m, LISA_DRAW_STRETCH, 2);
    check("not quite the ink's code: black", pairAt(m, 410, 205) & 0xff, LISA_COLOUR_BLACK);
    port(33, 30, 0, 0);

    /* 17 December 2026: an oval filled in a pattern copy mode changes only the pixels whose bits differ, so where
     * colour matters the board asks for it twice, first with the pattern turned over (docs/28 section 89). The
     * oval here is a diamond in the box 300..330 x 100..160; its pattern white, its paper yellow */
    {
        int shape = 0;
        long outside = 0;

        port(33, 30, 0, 0);
        rect(DSTRECT, 300, 100, 330, 160);
        arc(8);
        check("black on white over black on white: once", drawCall(m, LISA_DRAW_ARC, 1), 1);
        drawCall(m, LISA_DRAW_ARC, 2);
        port(33, 69, 0, 0);
        check("paper in colour: twice", drawCall(m, LISA_DRAW_ARC, 1), 2);
        diamond(m, 1);                      /* the pattern turned over: all set */
        check("again", drawCall(m, LISA_DRAW_ARC, 3), 1);
        diamond(m, 0);                      /* the white pattern */
        check("the oval ended", drawCall(m, LISA_DRAW_ARC, 2), 1);
        for (int y = 300; y < 330; y++) {
            for (int x = 100; x < 160; x++) {
                if (inDiamond(x, y)) {
                    shape += pairAt(m, x, y) != LISA_COLOUR_WIDE(LISA_COLOUR_BLACK, LISA_COLOUR_YELLOW);
                } else {
                    outside += pairAt(m, x, y) != LISA_COLOUR_PLAIN;
                }
            }
        }
        check("all the oval black on yellow", shape, 0);
        check("its box around it plain", outside, 0);
        check("again with nothing begun: no", drawCall(m, LISA_DRAW_LINE, 3), 0);
        port(33, 30, 0, 0);
        rect(DSTRECT, 30, 50, 40, 60);      /* the window's left, still red (below); nothing drawn */
        arc(8);
        check("black on white over the red window: twice", drawCall(m, LISA_DRAW_ARC, 1), 2);
        drawCall(m, LISA_DRAW_ARC, 3);
        drawCall(m, LISA_DRAW_ARC, 2);
        arc(10);
        check("XOR: once", drawCall(m, LISA_DRAW_ARC, 1), 1);
        drawCall(m, LISA_DRAW_ARC, 2);
    }

    /* a line in thePort, clipped to its visRgn: what it changed takes the ink */
    {
        uint32_t vis = region(1, 0, 0, 300, 600, 0, 0);

        port(205, 30, vis, 0);
        wrWord(PARAMS + 4, 250);    /* P1: v, h */
        wrWord(PARAMS + 6, 500);
        wrWord(PARAMS, 250);        /* P2 */
        wrWord(PARAMS + 2, 700);
        check("a line begun", drawCall(m, LISA_DRAW_LINE, 1), 1);
        fill(m, 250, 500, 251, 701, 1);
        check("a line ended", drawCall(m, LISA_DRAW_LINE, 2), 1);
        check("the line red", notPair(m, 250, 500, 251, 600, RED_ON_WHITE), 0);
        check("past visRgn: not", notPair(m, 250, 600, 251, 701, LISA_COLOUR_PLAIN), 0);
        port(33, 30, 0, 0);
    }

    /* while exact, changes the board is not told of leave the pairs alone (the pointer) */
    check("the window's left still red", notPair(m, 25, 50, 55, 60, RED_ON_WHITE), 0);
    fill(m, 25, 50, 55, 60, 1);   /* larger than two pointers: a scan would give it the default pair */
    lisaRun(m, 3 * LISA_CPU_HZ / 60);
    check("no scan", notPair(m, 25, 50, 55, 60, RED_ON_WHITE), 0);

    /* switched off: nothing is followed */
    check("off", writeRegister(m, LISA_CALL_COLOUR_ON, 0), 1);
    check("the register: 0", readRegister(m, LISA_CALL_COLOUR_DRAW), 0);
    bitmap(DSTBITS, SCREEN, LINE, 0, 0, 364, 720);
    rgnBlt(8, 0, 0, 0);
    check("not followed", drawCall(m, LISA_DRAW_RGNBLT, 1), 0);
    check("not exact", m->colour_exact, 0);
    check("on", writeRegister(m, LISA_CALL_COLOUR_ON, 1), 1);
    check("followed again", drawCall(m, LISA_DRAW_RGNBLT, 1), 1);
    drawCall(m, LISA_DRAW_RGNBLT, 2);

    lisaReset(m);
    check("a reset: not exact", m->colour_exact, 0);
    check("no stash", m->colour_stash[0].used, 0);

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
