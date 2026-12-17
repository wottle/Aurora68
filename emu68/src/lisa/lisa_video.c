/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_video.c — the video state ROM unrolled into a frame (lisa_video.h says what and why).
 */
#include "lisa_video.h"

#include <string.h>

/* The frame as the CPU board's counters run it (checked against LisaFPGA's CPU_board.sv and a real VSROM,
 * docs/28-lisa.md, section 62): a 6-bit state counter and a 15-bit video word address counter, both from 0.
 * Each state the ROM's byte at {address bit 14, address bit 8, counter} is latched and acts in that state:
 * bit 2 high lets the address count once, bit 0 clears the counter (the line ends), bit 3 clears the address
 * (the frame ends) but only while address bit 7 is high, bits 1, 4 and 6 are the syncs (low active). Words
 * are shown while address bit 14 is low; when the address counts into bit 14 with bit 5 high the retrace
 * interrupt is latched, from the next state on. Bit 7 is the serial number, read unlatched. */
static int fromRom(struct LisaVideo *video, const uint8_t *vsrom)
{
    uint32_t counter = 0, address = 0, n = 0, vint = 0, words = 0, lines = 0;
    uint32_t max_x = 0, max_y = 0;

    for (;;) {
        uint32_t page = ((address >> 8) & 1) | ((address >> 13) & 2);
        uint8_t v = vsrom[counter | page << 6];
        uint32_t s = (address & LISA_VS_ADDRESS) | page << LISA_VS_PAGE_SHIFT;
        uint32_t next = address + ((v & 0x04) ? 1 : 0);

        if (n >= LISA_VIDEO_MAX_STATES) {
            return -1;
        }
        if (v & 0x02) {
            s |= LISA_VS_VSYNC;
        }
        if (v & 0x40) {
            s |= LISA_VS_HSYNC;
        }
        if (v & 0x10) {
            s |= LISA_VS_CSYNC;
        }
        if ((v & 0x04) && !(address & 0x4000)) {
            s |= LISA_VS_DISPLAY;
            words++;
        }
        if (vint) {
            s |= LISA_VS_VINT;
        }
        /* An approximation of the board: it re-latches bit 5 every state and asserts _VSIR while that bit and
         * address bit 14 are both high, and the CPU board holds _VTIR from the first such moment until the mask
         * is set. Only that first edge matters to the CPU, so the model marks the state after it and
         * lisaVideoInit holds the request from there to the frame's end; a ROM that dropped and raised it
         * again within a frame would not be followed. */
        vint = (v & 0x20) && (next & 0x4000) && !(address & 0x4000);
        if (v & 0x80) {
            s |= LISA_VS_SERIAL;
        }
        video->state[n++] = s;
        if ((v & 0x08) && (address & 0x80)) {
            break;
        }
        address = next;
        if (v & 0x01) {
            /* the picture: the widest lines; the last line's few words past the 32 KiB page are not in it */
            if (words * 16 > max_x) {
                max_x = words * 16;
                lines = 0;
            }
            if (words * 16 == max_x) {
                lines++;
                max_y = lines;
            }
            counter = 0;
            words = 0;
        } else {
            counter = (counter + 1) & 0x3f;
        }
    }
    video->count = n;
    video->width = (uint16_t)max_x;
    video->height = (uint16_t)max_y;
    return 0;
}

static void builtIn(struct LisaVideo *video)
{
    uint32_t n = 0, address = 0, line, col;

    for (line = 0; line < 371; line++) {
        for (col = 0; col < 56; col++) {
            uint32_t s = address & LISA_VS_ADDRESS;

            if (line < 364 && col < 45) {
                s |= LISA_VS_DISPLAY | LISA_VS_VSYNC;   /* VSYNC: the board's "not in vertical sync" */
                address++;
            }
            if (line >= 364) {
                s |= LISA_VS_VINT;
            }
            video->state[n++] = s;
        }
    }
    video->count = n;
    video->width = 720;
    video->height = 364;
}

/* one block: a circular stream whose only run of ones is the 8-bit sync */
static int validBlock(const uint8_t *bits)
{
    int i, start = -1, runs = 0;

    for (i = 0; i < LISA_SERIAL_BITS; i++) {
        if (!bits[i]) {
            start = i;
            break;
        }
    }
    if (start < 0) {
        return 0;
    }
    for (i = 1; i <= LISA_SERIAL_BITS; i++) {
        int j = (start + i) % LISA_SERIAL_BITS, len = 0;

        while (bits[j] && len < LISA_SERIAL_BITS) {
            len++;
            i++;
            j = (start + i) % LISA_SERIAL_BITS;
        }
        if (len >= 8) {
            if (len != 8) {
                return 0;
            }
            runs++;
        }
    }
    return runs == 1;
}

/* The VSROM's serial number, as Lisa OS's SERNUM and the boot ROM read it: they wait for the retrace
 * interrupt, read one block of 56 states at once (7 x 8 reads, a line's worth of states, while the screen is
 * blank), wait about 1720 cycles and read the second block, which then falls on the first lines of the next
 * frame: some 860 to 890 states after the interrupt's edge. Each block is the bit 7s of the VSROM page the
 * address is on then (page 2 or 3, then page 0 or 1; the board shows the same bits on the two pages of each
 * pair). A VSROM whose two blocks are not each a valid loop keeps the made-up number. */
static int serialFromRom(struct LisaVideo *video, const uint8_t *vsrom)
{
    uint32_t at[2], i;
    int b;

    at[0] = video->vint_start % video->count;
    at[1] = (video->vint_start + LISA_SERIAL_SECOND) % video->count;
    for (b = 0; b < 2; b++) {
        uint8_t bits[LISA_SERIAL_BITS];
        int page = (int)((video->state[at[b]] & LISA_VS_PAGE) >> LISA_VS_PAGE_SHIFT);

        for (i = 0; i < LISA_SERIAL_BITS; i++) {
            bits[i] = (vsrom[page * 64 + i] >> 7) & 1;
        }
        if (!validBlock(bits)) {
            return -1;
        }
        memcpy(video->serial[b], bits, sizeof(bits));
    }
    return 0;
}

static void putNibble(uint8_t *bits, int *at, unsigned n)
{
    int i;

    for (i = 3; i >= 0; i--) {
        bits[(*at)++] = (uint8_t)((n >> i) & 1);
    }
}

void lisaVideoSetSerial(struct LisaVideo *video, const uint8_t digits[20])
{
    /* decoded, each block is $0F $0F (the sync) and 12 nibbles; bytes 24-26 are three decimal digits equal
     * to the sum of bytes 0-23 and 27 less 60 (the two syncs). Byte 27 is 0 here. */
    unsigned sum = 0;
    int i, at, b;
    uint8_t nib[2][12];

    for (i = 0; i < 12; i++) {
        nib[0][i] = (uint8_t)(digits[i] % 10);
    }
    for (i = 0; i < 8; i++) {
        nib[1][i] = (uint8_t)(digits[12 + i] % 10);
    }
    for (i = 0; i < 12; i++) {
        sum += nib[0][i];
    }
    for (i = 0; i < 8; i++) {
        sum += nib[1][i];
    }
    nib[1][8] = (uint8_t)(sum / 100 % 10);
    nib[1][9] = (uint8_t)(sum / 10 % 10);
    nib[1][10] = (uint8_t)(sum % 10);
    nib[1][11] = 0;
    for (b = 0; b < 2; b++) {
        at = 0;
        for (i = 0; i < 8; i++) {
            video->serial[b][at++] = 1;
        }
        for (i = 0; i < 12; i++) {
            putNibble(video->serial[b], &at, nib[b][i]);
        }
    }
    video->serial_from_rom = 0;
}

long lisaVideoSerialNumber(const struct LisaVideo *video)
{
    /* as Lisa OS's SERNUM decodes the blocks: in each, after a 0 bit and the 8 ones of the sync, 12 nibbles;
     * nibbles 20-22 (of the 24) are the decimal sum of 0-19 and 23 */
    uint8_t nib[24];
    unsigned sum = 0;
    int b, i, k, n = 0;
    long first = 0, rest = 0;

    for (b = 0; b < 2; b++) {
        const uint8_t *bits = video->serial[b];
        int at = -1;

        for (i = 0; i < LISA_SERIAL_BITS && at < 0; i++) {
            if (!bits[i]) {
                for (k = 1; k <= 8 && bits[(i + k) % LISA_SERIAL_BITS]; k++) {
                }
                if (k > 8) {
                    at = (i + 9) % LISA_SERIAL_BITS;
                }
            }
        }
        if (at < 0) {
            return -1;
        }
        for (k = 0; k < 12; k++) {
            unsigned v = 0;
            int j;

            for (j = 0; j < 4; j++) {
                v = v << 1 | bits[(at + 4 * k + j) % LISA_SERIAL_BITS];
            }
            nib[n++] = (uint8_t)v;
        }
    }
    for (i = 0; i < 20; i++) {
        sum += nib[i];
    }
    sum += nib[23];
    if (sum != nib[20] * 100u + nib[21] * 10u + nib[22]) {
        return -1;
    }
    for (i = 12; i < 15; i++) {
        first = first * 10 + nib[i];
    }
    for (i = 15; i < 20; i++) {
        rest = rest * 10 + nib[i];
    }
    return first * 100000 + rest;
}

int lisaVideoSerialRead(struct LisaVideo *video)
{
    uint32_t k = video->serial_reads++ % (2 * LISA_SERIAL_BITS);

    return video->serial[k / LISA_SERIAL_BITS][k % LISA_SERIAL_BITS];
}

int lisaVideoInit(struct LisaVideo *video, const uint8_t *vsrom)
{
    /* made up; the first digit of each block is below 8 and every digit is decimal, so no run of ones
     * but the sync reaches 8 bits */
    static const uint8_t made_up[20] = { 0, 2, 0, 1, 2, 2, 6, 0, 0, 0, 6, 8, 0, 0, 0, 0, 4, 2, 0, 0 };
    uint32_t i;

    memset(video, 0, sizeof(*video));
    if (!vsrom || fromRom(video, vsrom) != 0 || video->count < 1000) {
        builtIn(video);
    }
    /* the interrupt runs from its first state to the end of the frame */
    video->vint_start = video->count;
    for (i = 0; i < video->count; i++) {
        if (video->state[i] & LISA_VS_VINT) {
            video->vint_start = i;
            break;
        }
    }
    for (i = video->vint_start; i < video->count; i++) {
        video->state[i] |= LISA_VS_VINT;
    }
    lisaVideoSetSerial(video, made_up);
    if (vsrom && video->count >= 1000 && serialFromRom(video, vsrom) == 0) {
        video->serial_from_rom = 1;
    }
    video->base = 0x3f;
    video->next_vint = (uint64_t)video->vint_start * 4;
    return 0;
}

int lisaVideoAdvance(struct LisaVideo *video, uint64_t cycle)
{
    int fired = 0;
    uint64_t frame = (uint64_t)video->count * 4;

    while (cycle >= video->next_vint) {
        video->serial_reads = 0;
        if (!video->vtmsk) {
            video->pending = 1;
            fired = 1;
        }
        video->next_vint += frame;
    }
    return fired;
}

void lisaVideoMask(struct LisaVideo *video, int masked)
{
    video->vtmsk = (uint8_t)(masked ? 1 : 0);
    if (masked) {
        video->pending = 0;
    }
}
