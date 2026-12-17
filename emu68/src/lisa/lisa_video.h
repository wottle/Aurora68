/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_video.h — the Lisa's video timing (docs/28-lisa.md, section 7).
 *
 * Backstory (13 December 2026). The Lisa's video is driven by a 256-byte state ROM (the "video state ROM",
 * VSROM): a 6-bit counter steps through it once every 16 dot clocks, which is 4 CPU cycles, and each byte
 * says whether the video address advances, where lines and the frame end, the syncs, the vertical retrace
 * interrupt, and in bit 7 one bit of the machine's serial number. Its layout is the board's: bit 0 zero
 * counter (end of line), 1 vertical sync, 2 the address advances, 3 zero address (end of frame) while video
 * address bit 7 is high, 4 composite sync, 5 the retrace interrupt when the address counts into bit 14, 6
 * horizontal sync, 7 serial number; the ROM's address is the counter with video address bits 8 and 14 on its
 * top two lines, and words are shown while bit 14 is low. That reading is MAME's (lisavideo.cpp,
 * BSD-3-Clause), checked against the bits LisaFPGA's re-creation decodes; this code is our own.
 * 16 December 2026: checked against a real VSROM (the LisaFPGA's, revision H) and LisaFPGA's counters:
 * the frame end and the interrupt had been read without their address bits, and the serial number's two
 * blocks were taken from the wrong pages (docs/28-lisa.md, section 62; tools/lisa/videotest.c).
 *
 * The model unrolls the ROM into one frame of states, as the hardware runs it, so that the CPU's cycle
 * count gives the state: the interrupt's edges, the serial-number bit the MMU registers return, and the
 * status register's video bits. Without a VSROM it builds the Lisa's 720 x 364 frame (56 states a line, 371
 * lines) and a made-up serial number.
 */
#ifndef LISA_VIDEO_H
#define LISA_VIDEO_H

#include <stdint.h>

#define LISA_VIDEO_MAX_STATES 32768

/* one state: the video word address in bits 0-14, then the flags */
#define LISA_VS_ADDRESS     0x00007fff
#define LISA_VS_VSYNC       0x00010000
#define LISA_VS_HSYNC       0x00020000
#define LISA_VS_CSYNC       0x00040000
#define LISA_VS_DISPLAY     0x00080000
#define LISA_VS_VINT        0x00100000      /* the interrupt request is asserted */
#define LISA_VS_SERIAL      0x00200000
#define LISA_VS_PAGE_SHIFT  22              /* the VSROM page (video address bits 8 and 14) */
#define LISA_VS_PAGE        0x00c00000

/* The serial number. The boot ROM (and Lisa OS after it) waits for the retrace interrupt, then reads the
 * MMU registers 2 x 56 times, one read per video state, timed so the reads walk one line of two VSROM
 * pages; bit 15 of each read is bit 7 of the VSROM. MAME's older Lisa code notes the CPU timing is not a bare
 * 68000's here (video collisions), and Musashi does not time the reads inside one MOVEM, so the model
 * does not sample by cycle: it serves the bits as a stream, counted from the interrupt's edge, block 0
 * for reads 0-55 and block 1 for 56-111 (then again). With a VSROM, block 0 is the page the address is on
 * at the interrupt's edge and block 1 the page some 875 states later, at the next frame's top (the read's
 * own timing; lisa_video.c). Without a VSROM the blocks hold a made-up serial number with a valid checksum
 * (lisaVideoSetSerial). */
#define LISA_SERIAL_BITS    56
#define LISA_SERIAL_SECOND  875     /* with a VSROM: states from the interrupt's edge to the second block's reads */

struct LisaVideo {
    uint32_t state[LISA_VIDEO_MAX_STATES];
    uint32_t count;             /* states in a frame; a frame is 4 * count CPU cycles */
    uint32_t vint_start;        /* first state of the interrupt */
    uint16_t width, height;     /* visible pixels */
    uint8_t base;               /* the video base latch ($E800): 32 KiB pages */
    uint8_t vtmsk;              /* 1: the retrace interrupt is disabled */
    uint8_t pending;            /* the retrace interrupt is latched (status bit 2 low) */
    uint64_t frame_start;       /* CPU cycle at which the state counter was at 0 */
    uint64_t next_vint;         /* CPU cycle of the next interrupt edge */
    uint8_t serial[2][LISA_SERIAL_BITS];    /* the serial number's two blocks, one bit a byte */
    uint8_t serial_from_rom;    /* 1: the blocks are the VSROM's */
    uint32_t serial_reads;      /* MMU register reads since the last interrupt edge */
    /* the larger screen (lisa_board.h, lisaSetDesktop), which is not the Lisa's: the size on offer, where in RAM
       the kernel put it (32 KiB pages), whether the kernel has switched it on, the high byte of a word that
       is being written, and whether its pixels are the Lisa's shape (half as tall again as wide) or square */
    uint16_t big_width, big_height;
    uint16_t big_page;
    uint8_t big_on;
    uint8_t big_high;
    uint8_t big_tall;
};

/* vsrom: 256 bytes, or 0 for the built-in timing */
int lisaVideoInit(struct LisaVideo *video, const uint8_t *vsrom);
static inline uint32_t lisaVideoStateAt(const struct LisaVideo *video, uint64_t cycle)
{
    return video->state[((cycle - video->frame_start) / 4) % video->count];
}
/* move to `cycle`: latches the interrupt if its edge passed; returns 1 if it did */
int lisaVideoAdvance(struct LisaVideo *video, uint64_t cycle);
void lisaVideoMask(struct LisaVideo *video, int masked);     /* $E018 (1) and $E01A (0) */
/* the serial number the two blocks hold, as Lisa OS's SERNUM decodes them: the three digits and the five
 * as one decimal number (SERNUM itself returns the three in the high word, the five in the low one); -1 if
 * the sync or the checksum fails */
long lisaVideoSerialNumber(const struct LisaVideo *video);
/* the serial-number bit an MMU register read returns (counts the read) */
int lisaVideoSerialRead(struct LisaVideo *video);
/* a made-up serial number: 20 decimal digits, as the boot ROM decodes them (12 in block 0, 8 in block 1);
 * the checksum digits are worked out. Replaces the VSROM's. */
void lisaVideoSetSerial(struct LisaVideo *video, const uint8_t digits[20]);
/* the frame's first byte in a RAM image */
static inline uint32_t lisaVideoBase(const struct LisaVideo *video)
{
    return (uint32_t)(video->base & 0x3f) << 15;
}

#endif
