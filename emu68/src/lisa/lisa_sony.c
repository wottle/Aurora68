/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_sony.c — the Lisa 2/5's Sony drive and its disk (lisa_sony.h says what and why).
 */
#include "lisa_sony.h"

#include <string.h>

#define CLOCK_HZ    4000000u
#define READY_AFTER (CLOCK_HZ / 10)     /* the motor is up to speed 100 ms after it starts */

/* the 6-and-2 code: 64 disk bytes, each with its top bit set and no two zero bits in a row */
static const uint8_t gcr_encode[64] = {
    0x96, 0x97, 0x9a, 0x9b, 0x9d, 0x9e, 0x9f, 0xa6, 0xa7, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xcb, 0xcd, 0xce, 0xcf, 0xd3,
    0xd6, 0xd7, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xeb, 0xec,
    0xed, 0xee, 0xef, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
};

static int gcrDecode(uint8_t b)
{
    int i;

    for (i = 0; i < 64; i++) {
        if (gcr_encode[i] == b) {
            return i;
        }
    }
    return -1;
}

int lisaSonySectorsOnTrack(int track)
{
    return 12 - track / 16;
}

int lisaSonyFirstSector(int track)
{
    int zone = track / 16;
    int first = 0;
    int z;

    for (z = 0; z < zone; z++) {
        first += 16 * (12 - z);
    }
    return first + (track % 16) * (12 - zone);
}

/* The disk ROM times six tachometer periods (sixty a revolution) in 36-cycle loops and wants, per zone, a count
 * between the limits in its table at $1100/$110A: 803-835, 738-766, 668-695, 599-624, 533-555. The middles are
 * 407, 443, 489, 545 and 613 rpm, a little faster than a Macintosh turns its Sony, because the Lisa's bit cell is
 * 2 us where the IWM's is 2.04: the bits on a track come out the same. The ROM steers the speed with a byte it
 * shifts to the drive (CA0 the data, MT1 the clock); this drive is simply at the right speed. */
static uint32_t trackBits(int track)
{
    static const uint32_t rpm[5] = { 407, 443, 489, 545, 613 };

    return 30000000u / rpm[track / 16];     /* 2 us cells in one revolution */
}

/* 12 tag bytes and 512 data bytes -> 699 6-bit values and 4 of checksum, as disk bytes */
void lisaSonyEncodeSector(const uint8_t tag[12], const uint8_t data[512], uint8_t out[703])
{
    uint8_t in[524];
    uint8_t b1[175], b2[175], b3[175];
    uint32_t c1 = 0, c2 = 0, c3 = 0, c4;
    int i = 0, j = 0, k = 0;

    memcpy(in, tag, 12);
    memcpy(in + 12, data, 512);
    for (;;) {
        uint32_t val;

        c1 = (c1 & 0xff) << 1;
        if (c1 & 0x100) {
            c1++;
        }
        val = in[i++];
        c3 += val;
        if (c1 & 0x100) {
            c3++;
            c1 &= 0xff;
        }
        b1[j] = (uint8_t)(val ^ c1);

        val = in[i++];
        c2 += val;
        if (c3 > 0xff) {
            c2++;
            c3 &= 0xff;
        }
        b2[j] = (uint8_t)(val ^ c3);
        if (i == 524) {
            break;
        }

        val = in[i++];
        c1 += val;
        if (c2 > 0xff) {
            c1++;
            c2 &= 0xff;
        }
        b3[j] = (uint8_t)(val ^ c2);
        j++;
    }
    b3[174] = 0;
    c4 = ((c1 & 0xc0) >> 6) | ((c2 & 0xc0) >> 4) | ((c3 & 0xc0) >> 2);
    for (j = 0; j < 175; j++) {
        out[k++] = gcr_encode[((b1[j] & 0xc0) >> 2) | ((b2[j] & 0xc0) >> 4) | ((b3[j] & 0xc0) >> 6)];
        out[k++] = gcr_encode[b1[j] & 0x3f];
        out[k++] = gcr_encode[b2[j] & 0x3f];
        if (j != 174) {
            out[k++] = gcr_encode[b3[j] & 0x3f];
        }
    }
    out[k++] = gcr_encode[c4 & 0x3f];
    out[k++] = gcr_encode[c3 & 0x3f];
    out[k++] = gcr_encode[c2 & 0x3f];
    out[k++] = gcr_encode[c1 & 0x3f];
}

/* the reverse; returns 0 if a byte is not of the code or the checksums differ */
int lisaSonyDecodeSector(const uint8_t in[703], uint8_t tag[12], uint8_t data[512])
{
    uint8_t out[524];
    uint8_t b1[175], b2[175], b3[175];
    int v[703];
    uint32_t c1 = 0, c2 = 0, c3 = 0, c4;
    int i, j, k = 0;

    for (i = 0; i < 703; i++) {
        v[i] = gcrDecode(in[i]);
        if (v[i] < 0) {
            return 0;
        }
    }
    for (j = 0; j < 175; j++) {
        int w4 = v[k++];

        b1[j] = (uint8_t)(v[k++] | ((w4 << 2) & 0xc0));
        b2[j] = (uint8_t)(v[k++] | ((w4 << 4) & 0xc0));
        b3[j] = 0;
        if (j != 174) {
            b3[j] = (uint8_t)(v[k++] | ((w4 << 6) & 0xc0));
        }
    }
    i = 0;
    for (j = 0;; j++) {
        uint32_t val;
        uint32_t carry;

        c1 = (c1 & 0xff) << 1;
        if (c1 & 0x100) {
            c1++;
        }
        carry = (c1 & 0x100) != 0;
        c1 &= 0xff;
        val = (b1[j] ^ c1) & 0xff;
        c3 += val + carry;
        out[i++] = (uint8_t)val;

        carry = c3 > 0xff;
        c3 &= 0xff;
        val = (b2[j] ^ c3) & 0xff;
        c2 += val + carry;
        out[i++] = (uint8_t)val;
        if (i == 524) {
            break;
        }

        carry = c2 > 0xff;
        c2 &= 0xff;
        val = (b3[j] ^ c2) & 0xff;
        c1 += val + carry;
        out[i++] = (uint8_t)val;
    }
    c4 = ((c1 & 0xc0) >> 6) | ((c2 & 0xc0) >> 4) | ((c3 & 0xc0) >> 2);
    if ((uint32_t)v[k] != (c4 & 0x3f) || (uint32_t)v[k + 1] != (c3 & 0x3f) ||
        (uint32_t)v[k + 2] != (c2 & 0x3f) || (uint32_t)v[k + 3] != (c1 & 0x3f)) {
        return 0;
    }
    memcpy(tag, out, 12);
    memcpy(data, out + 12, 512);
    return 1;
}

/* ---- the track's bits ---- */

struct Writer {
    uint32_t *bits;
    uint32_t pos;
};

static void putBit(struct Writer *w, int bit)
{
    uint32_t m = 0x80000000u >> (w->pos & 31);

    if (bit) {
        w->bits[w->pos >> 5] |= m;
    } else {
        w->bits[w->pos >> 5] &= ~m;
    }
    w->pos++;
}

static void putByte(struct Writer *w, uint8_t b)
{
    int i;

    for (i = 7; i >= 0; i--) {
        putBit(w, (b >> i) & 1);
    }
}

static void putSync(struct Writer *w, int n)
{
    while (n-- > 0) {
        putByte(w, 0xff);
        putBit(w, 0);
        putBit(w, 0);
    }
}

#define SECTOR_BITS (5 * 10 + 11 * 8 + 5 * 10 + 710 * 8)

static const uint8_t no_tags[12];

/* the image block at track, side and sector, or -1 where the disk has none (side 1 of a 400 KB disk) */
static int32_t blockAt(const struct LisaSony *s, int track, int head, int sec)
{
    int first = lisaSonyFirstSector(track);

    if (s->sides == 2) {
        return 2 * first + head * lisaSonySectorsOnTrack(track) + sec;
    }
    return head ? -1 : first + sec;
}

static void buildTrack(struct LisaSony *s, int track, int head)
{
    struct Writer w;
    int n = lisaSonySectorsOnTrack(track);
    uint32_t total = trackBits(track);
    int order[12];
    int used[12];
    int gap;
    int i, pos;

    memset(used, 0, sizeof(used));
    for (i = 0, pos = 0; i < n; i++) {
        while (used[pos]) {
            pos = (pos + 1) % n;
        }
        used[pos] = 1;
        order[pos] = i;
        pos = (pos + 2) % n;
    }
    gap = (int)((total - (uint32_t)n * SECTOR_BITS) / (uint32_t)n / 10);
    w.bits = s->bits;
    w.pos = 0;
    s->nbits = total;
    s->cached = (int16_t)track;
    s->cached_head = (uint8_t)head;
    s->track_dirty = 0;
    if (blockAt(s, track, head, 0) < 0) {
        memset(s->bits, 0, sizeof(s->bits));   /* an unformatted side: no flux changes */
        return;
    }
    for (i = 0; i < n; i++) {
        int sec = order[i];
        uint32_t block = (uint32_t)blockAt(s, track, head, sec);
        uint8_t side = (uint8_t)((head ? 0x20 : 0) | ((track >> 6) & 1));
        uint8_t format = s->sides == 2 ? 0x22 : 0x02;
        uint8_t nib[703];
        int k;

        putSync(&w, gap + 5);
        putByte(&w, 0xd5);
        putByte(&w, 0xaa);
        putByte(&w, 0x96);
        putByte(&w, gcr_encode[track & 0x3f]);
        putByte(&w, gcr_encode[sec]);
        putByte(&w, gcr_encode[side]);
        putByte(&w, gcr_encode[format]);
        putByte(&w, gcr_encode[((track & 0x3f) ^ sec ^ side ^ format) & 0x3f]);
        putByte(&w, 0xde);
        putByte(&w, 0xaa);
        putByte(&w, 0xff);
        putSync(&w, 5);
        putByte(&w, 0xd5);
        putByte(&w, 0xaa);
        putByte(&w, 0xad);
        putByte(&w, gcr_encode[sec]);
        lisaSonyEncodeSector(s->tags ? s->tags + block * 12 : no_tags, s->data + block * 512, nib);
        for (k = 0; k < 703; k++) {
            putByte(&w, nib[k]);
        }
        putByte(&w, 0xde);
        putByte(&w, 0xaa);
        putByte(&w, 0xff);
    }
    while (w.pos < total) {
        putBit(&w, 1);
    }
}

static int getBit(const struct LisaSony *s, uint32_t pos)
{
    return (s->bits[pos >> 5] >> (31 - (pos & 31))) & 1;
}

void lisaSonyFlush(struct LisaSony *s)
{
    int track = s->cached;
    int head = s->cached_head;
    int n;
    uint32_t pos, end;
    uint8_t reg = 0;
    int state = 0;              /* 0 hunting, 1-2 D5 AA seen, 3 address, 4 data */
    uint8_t field[704];
    int got = 0, want = 0;
    int sector = -1;
    int mark = 0;

    if (track < 0 || !s->track_dirty || !s->data) {
        s->track_dirty = 0;
        return;
    }
    s->track_dirty = 0;
    n = lisaSonySectorsOnTrack(track);
    end = 2 * s->nbits;
    for (pos = 0; pos < end; pos++) {
        uint8_t b;

        reg = (uint8_t)((reg << 1) | getBit(s, pos % s->nbits));
        if (!(reg & 0x80)) {
            continue;
        }
        b = reg;
        reg = 0;
        if (state == 3 || state == 4) {
            field[got++] = b;
            if (got < want) {
                continue;
            }
            if (state == 3) {
                int t = gcrDecode(field[0]), sc = gcrDecode(field[1]), sd = gcrDecode(field[2]);
                int f = gcrDecode(field[3]), ck = gcrDecode(field[4]);

                sector = -1;
                if (t >= 0 && sc >= 0 && sd >= 0 && f >= 0 && ck == (t ^ sc ^ sd ^ f) && t == (track & 0x3f) &&
                    sc < n && ((sd & 0x20) != 0) == head && blockAt(s, track, head, sc) >= 0) {
                    sector = sc;
                }
            } else if (sector >= 0 && gcrDecode(field[0]) == sector) {
                uint8_t tag[12], data[512];
                uint32_t block = (uint32_t)blockAt(s, track, head, sector);

                if (lisaSonyDecodeSector(field + 1, tag, data)) {
                    int tags_differ = s->tags && memcmp(s->tags + block * 12, tag, 12);

                    if (tags_differ || memcmp(s->data + block * 512, data, 512)) {
                        if (s->tags) {
                            memcpy(s->tags + block * 12, tag, 12);
                        }
                        memcpy(s->data + block * 512, data, 512);
                        s->changed = 1;
                        if (s->written != 0) {
                            s->written(s->written_context, block);
                        }
                    }
                }
                sector = -1;
            }
            state = 0;
            continue;
        }
        if (b == 0xd5) {
            state = 1;
        } else if (state == 1 && b == 0xaa) {
            state = 2;
        } else if (state == 2 && (b == 0x96 || b == 0xad)) {
            mark = b;
            state = mark == 0x96 ? 3 : 4;
            got = 0;
            want = mark == 0x96 ? 5 : 704;
        } else {
            state = 0;
        }
    }
}

static void ensureTrack(struct LisaSony *s)
{
    if (s->cached != s->track || s->cached_head != s->sel) {
        lisaSonyFlush(s);
        buildTrack(s, s->track, s->sel);
    }
}

/* ---- the drive ---- */

void lisaSonyInit(struct LisaSony *s)
{
    memset(s, 0, sizeof(*s));
    s->cached = -1;
}

void lisaSonyInsert(struct LisaSony *s, uint8_t *data, uint8_t *tags, int sides, int writable)
{
    lisaSonyFlush(s);
    s->data = data;
    s->tags = tags;
    s->sides = (uint8_t)(sides == 2 ? 2 : 1);
    s->inserted = data != 0;
    s->wprot = !writable;
    s->dskchg = 1;
    s->cached = -1;
}

void lisaSonyEject(struct LisaSony *s)
{
    lisaSonyFlush(s);
    s->inserted = 0;
    s->motor = 0;
    s->cached = -1;
}

int lisaSonyImage(uint8_t *file, uint32_t size, uint8_t **data, uint8_t **tags)
{
    if (size == 409600 || size == 819200) {
        *data = file;
        *tags = 0;
        return (int)(size / 409600);
    }
    if (size >= 84 + 409600 && file[0] < 64) {
        uint32_t dsize = ((uint32_t)file[64] << 24) | ((uint32_t)file[65] << 16) | ((uint32_t)file[66] << 8) | file[67];
        uint32_t tsize = ((uint32_t)file[68] << 24) | ((uint32_t)file[69] << 16) | ((uint32_t)file[70] << 8) | file[71];

        if ((dsize == 409600 || dsize == 819200) && file[82] == 0x01 && file[83] == 0x00 &&
            84u + (uint64_t)dsize + tsize <= size) {     /* in 64 bits: a header's sizes must not wrap */
            *data = file + 84;
            *tags = tsize >= dsize / 512 * 12 ? file + 84 + dsize : 0;
            return (int)(dsize / 409600);
        }
    }
    return 0;
}

static uint32_t checksum(const uint8_t *p, uint32_t n)
{
    uint32_t sum = 0;
    uint32_t i;

    for (i = 0; i + 1 < n; i += 2) {
        sum += ((uint32_t)p[i] << 8) | p[i + 1];
        sum = (sum >> 1) | (sum << 31);
    }
    return sum;
}

void lisaSonyDc42Checksums(uint8_t *file)
{
    uint32_t dsize = ((uint32_t)file[64] << 24) | ((uint32_t)file[65] << 16) | ((uint32_t)file[66] << 8) | file[67];
    uint32_t tsize = ((uint32_t)file[68] << 24) | ((uint32_t)file[69] << 16) | ((uint32_t)file[70] << 8) | file[71];
    uint32_t dsum = checksum(file + 84, dsize);
    uint32_t tsum = tsize > 12 ? checksum(file + 84 + dsize + 12, tsize - 12) : 0;
    int i;

    for (i = 0; i < 4; i++) {
        file[72 + i] = (uint8_t)(dsum >> (24 - 8 * i));
        file[76 + i] = (uint8_t)(tsum >> (24 - 8 * i));
    }
}

static void step(struct LisaSony *s)
{
    if (s->dir == 0) {
        if (s->track < LISA_SONY_TRACKS - 1) {
            s->track++;
        }
    } else if (s->track > 0) {
        s->track--;
    }
}

void lisaSonyLines(struct LisaSony *s, uint8_t lines, int sel, uint64_t now)
{
    int was = s->lines & 8;

    s->lines = lines & 15;
    s->sel = (uint8_t)(sel != 0);
    if (!was && (lines & 8)) {
        int reg = (lines & 7) | (s->sel << 3);

        switch (reg) {
        case 0x0:
            s->dir = 0;
            break;
        case 0x4:
            s->dir = 1;
            break;
        case 0x1:
            step(s);
            break;
        case 0x2:
            if (!s->motor) {
                s->motor = 1;
                s->motor_since = now;
            }
            break;
        case 0x6:
            if (s->motor) {
                lisaSonyFlush(s);
            }
            s->motor = 0;
            break;
        case 0x7:
            if (s->inserted) {
                lisaSonyEject(s);
                s->ejected_at = now ? now : 1;
            }
            break;
        case 0xc:
            s->dskchg = 0;
            break;
        default:
            break;
        }
    }
}

int lisaSonySense(struct LisaSony *s, uint64_t now)
{
    int reg = (s->lines & 7) | (s->sel << 3);

    switch (reg) {
    case 0x0:
        return s->dir;
    case 0x1:
        return 1;                       /* the step is done at once */
    case 0x2:
        return !s->motor;
    case 0x3:
        return !s->dskchg;
    case 0x8:
        return !s->inserted;
    case 0x9:
        return !s->wprot;
    case 0xa:
        return s->track != 0;
    case 0xb:
        if (s->inserted && s->motor) {
            uint64_t rev = (uint64_t)trackBits(s->track) * LISA_SONY_CELL;

            return (int)((((now % rev) * 120) / rev) & 1);
        }
        return 0;
    case 0xe:
        return !(s->inserted && s->motor && now - s->motor_since >= READY_AFTER);
    case 0x6:
        /* 1: a double-sided drive. 15 December 2026: a single-sided one on request (one_side), because the
         * Office System formats a blank disk for the drive it finds, and a disk for a Lisa 2/5 or 2/10 must
         * be the 400 KB kind its own drive reads */
        return !s->one_side;
    default:
        return 0;                       /* 4, c: read data; 5 no SuperDrive; 7 drive there; d GCR; f */
    }
}

int lisaSonyBit(struct LisaSony *s, uint64_t cell)
{
    if (!s->inserted || !s->motor) {
        return 0;
    }
    ensureTrack(s);
    return getBit(s, (uint32_t)(cell % s->nbits));
}

void lisaSonyWriteBit(struct LisaSony *s, uint64_t cell, int bit)
{
    uint32_t pos;
    uint32_t m;

    if (!s->inserted || !s->motor || s->wprot) {
        return;
    }
    ensureTrack(s);
    pos = (uint32_t)(cell % s->nbits);
    m = 0x80000000u >> (pos & 31);
    if (bit) {
        s->bits[pos >> 5] |= m;
    } else {
        s->bits[pos >> 5] &= ~m;
    }
    s->track_dirty = 1;
}
