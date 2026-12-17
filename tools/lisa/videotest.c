/* SPDX-License-Identifier: MPL-2.0
 *
 * videotest.c — checks lisa_video.c: the built-in frame is the one it always was, and, given a real video state
 * ROM, the frame, the retrace interrupt and the serial number come out as the board that ROM sits on makes them.
 *   videotest [VSROM [SERIAL]]  (or the file LISA_VSROM names; the ROM is Apple's and is never in the
 *                                repository, so without one the ROM's half is skipped; SERIAL, if given, is the
 *                                number the ROM must give, as Lisa OS's SERNUM returns it: 106834 for 001-06834)
 *
 * Backstory (16 December 2026): written when the first real VSROM (the LisaFPGA's 341-0229, revision H) failed
 * the boot ROM's serial-number check; the expected numbers are worked out in docs/28-lisa.md, section 62.
 */
#include "lisa_video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

static uint32_t fnv(const struct LisaVideo *video)
{
    uint32_t h = 2166136261u, i;
    int b, k;

    for (i = 0; i < video->count; i++) {
        for (k = 0; k < 4; k++) {
            h = (h ^ ((video->state[i] >> (8 * k)) & 0xff)) * 16777619u;
        }
    }
    for (b = 0; b < 2; b++) {
        for (k = 0; k < LISA_SERIAL_BITS; k++) {
            h = (h ^ video->serial[b][k]) * 16777619u;
        }
    }
    return h;
}

/* what Lisa OS's SERNUM (and the boot ROM's own copy) does with 2 x 56 reads after the retrace interrupt:
 * in each half, a 0 bit, then the sync (8 ones, circularly), then 12 nibbles; nibbles 20-22 are the checksum
 * of 0-19 and 23; the serial number is nibbles 12-14 and 15-19. Returns -1 if the sync or the checksum fails. */
static long serialAsLisaOsReadsIt(struct LisaVideo *video)
{
    uint8_t bits[112], nib[24];
    int half, i, n = 0;
    unsigned sum = 0, check_digits;
    long first = 0, rest = 0;

    video->serial_reads = 0;
    for (i = 0; i < 112; i++) {
        bits[i] = (uint8_t)lisaVideoSerialRead(video);
    }
    for (half = 0; half < 2; half++) {
        const uint8_t *b = bits + 56 * half;
        int at = -1, k;

        for (i = 0; i < 56 && at < 0; i++) {
            if (!b[i]) {
                for (k = 1; k <= 8 && b[(i + k) % 56]; k++) {
                }
                if (k > 8) {
                    at = (i + 9) % 56;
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
                v = v << 1 | b[(at + 4 * k + j) % 56];
            }
            nib[n++] = (uint8_t)v;
        }
    }
    for (i = 0; i < 20; i++) {
        sum += nib[i];
    }
    sum += nib[23];
    check_digits = nib[20] * 100u + nib[21] * 10u + nib[22];
    if (sum != check_digits) {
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

static struct LisaVideo video;

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : getenv("LISA_VSROM");
    uint8_t rom[256];
    FILE *f;
    double hz;
    uint32_t i, shown = 0, full = 0;
    long serial;

    /* no ROM: the built-in frame and the made-up number, exactly as before the real ROM was looked at */
    lisaVideoInit(&video, 0);
    check(video.count == 56 * 371 && video.width == 720 && video.height == 364, "built-in: 720 x 364, 371 lines of 56");
    check(video.vint_start == 364 * 56, "built-in: the interrupt from line 364");
    check(fnv(&video) == 0xb22c1fd3u, "built-in: the state table and the serial blocks are unchanged");
    check(!video.serial_from_rom && serialAsLisaOsReadsIt(&video) == 4200, "built-in: the made-up number reads");

    if (!path || !path[0] || !(f = fopen(path, "rb"))) {
        printf("skip the video state ROM: none given (videotest FILE, or LISA_VSROM)\n");
        printf("%d failures\n", failures);
        return failures != 0;
    }
    if (fread(rom, 1, sizeof(rom), f) != sizeof(rom)) {
        fclose(f);
        printf("FAIL %s is not 256 bytes\n", path);
        return 1;
    }
    fclose(f);
    lisaVideoInit(&video, rom);
    for (i = 0; i < video.count; i += 56) {
        uint32_t k, words = 0;

        for (k = i; k < i + 56 && k < video.count; k++) {
            words += (video.state[k] & LISA_VS_DISPLAY) != 0;
        }
        full += words == 45;
        shown += words;
    }
    printf("     ROM: %u states (%u lines of 56), %u x %u, interrupt at state %u, %u words shown\n", video.count,
           video.count / 56, video.width, video.height, video.vint_start, shown);
    check(video.width == 720 && video.height == 364, "ROM: 720 x 364");
    check(video.count == 56 * 379, "ROM: 379 lines of 56 states, as the board's counters run it");
    check(full == 364 && shown - 45 * 364 < 45, "ROM: 45 words shown on each of 364 lines, and a few after them");
    hz = 5000000.0 / (video.count * 4.0);
    printf("     ROM: the retrace interrupt at %.2f Hz\n", hz);
    check(hz > 55.0 && hz < 65.0, "ROM: the retrace interrupt about 60 times a second");
    check(video.vint_start > 363 * 56 && video.vint_start < 365 * 56, "ROM: the interrupt where the picture ends");
    serial = serialAsLisaOsReadsIt(&video);
    printf("     ROM: serial number %ld (%03ld-%05ld)\n", serial, serial / 100000, serial % 100000);
    check(video.serial_from_rom && serial >= 0, "ROM: the serial number passes Lisa OS's sync and checksum");
    if (argc > 2) {
        check(serial == atol(argv[2]), "ROM: the serial number is the one given");
    }
    printf("%d failures\n", failures);
    return failures != 0;
}
