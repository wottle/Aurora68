/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_scc.c — the Z8530 SCC at register level (lisa_scc.h says what it covers).
 */
#include "lisa_scc.h"

#include <string.h>

static void channelReset(struct LisaSccChannel *c)
{
    uint8_t wr9 = c->wr[9];

    memset(c->wr, 0, sizeof(c->wr));
    c->wr[9] = wr9;
    c->wr[4] = 0x04;
    c->wr[11] = 0x08;
    c->wr[14] = 0x30;
    c->wr[15] = 0xf8;
    c->pointer = 0;
    c->rx_count = 0;
    c->tx_ip = 0;
    c->ext_ip = 0;
}

void lisaSccReset(struct LisaScc *scc)
{
    channelReset(&scc->ch[0]);
    channelReset(&scc->ch[1]);
    scc->ch[0].wr[9] = scc->ch[1].wr[9] = 0xc0;
    scc->ch[0].wr[2] = scc->ch[1].wr[2] = 0;
}

static int rxIp(const struct LisaSccChannel *c)
{
    return c->rx_count && (c->wr[1] & 0x18);
}

static int txIp(const struct LisaSccChannel *c)
{
    return c->tx_ip && (c->wr[1] & 0x02);
}

static int extIp(const struct LisaSccChannel *c)
{
    return c->ext_ip && (c->wr[1] & 0x01);
}

static uint8_t rr3(const struct LisaScc *scc)
{
    const struct LisaSccChannel *a = &scc->ch[LISA_SCC_A], *b = &scc->ch[LISA_SCC_B];

    return (uint8_t)((extIp(b) ? 0x01 : 0) | (txIp(b) ? 0x02 : 0) | (rxIp(b) ? 0x04 : 0) |
                     (extIp(a) ? 0x08 : 0) | (txIp(a) ? 0x10 : 0) | (rxIp(a) ? 0x20 : 0));
}

/* channel B's RR2: the vector with the highest pending interrupt in it */
static uint8_t modifiedVector(const struct LisaScc *scc)
{
    uint8_t ip = rr3(scc), v = scc->ch[0].wr[2], code;

    if (ip & 0x20) {
        code = 6;
    } else if (ip & 0x10) {
        code = 4;
    } else if (ip & 0x08) {
        code = 5;
    } else if (ip & 0x04) {
        code = 2;
    } else if (ip & 0x02) {
        code = 0;
    } else if (ip & 0x01) {
        code = 1;
    } else {
        code = 3;
    }
    if (scc->ch[0].wr[9] & 0x10) {     /* status high: bits 4-6, reversed */
        uint8_t r = (uint8_t)(((code & 1) << 2) | (code & 2) | ((code >> 2) & 1));

        return (uint8_t)((v & 0x8f) | (r << 4));
    }
    return (uint8_t)((v & 0xf1) | (code << 1));
}

static uint8_t readRegister(struct LisaScc *scc, int channel, int reg)
{
    struct LisaSccChannel *c = &scc->ch[channel];

    switch (reg) {
    case 0:
    case 4:
        /* Tx buffer empty, DCD and CTS high, Tx underrun/EOM */
        return (uint8_t)((c->rx_count ? 0x01 : 0) | 0x04 | 0x08 | 0x20 | 0x40);
    case 1:
    case 5:
        return 0x07;                    /* all sent, residue code of a reset */
    case 2:
    case 6:
        return channel == LISA_SCC_A ? c->wr[2] : modifiedVector(scc);
    case 3:
    case 7:
        return channel == LISA_SCC_A ? rr3(scc) : 0;
    case 8:
        return lisaSccRead(scc, channel, 1);
    case 12:
        return c->wr[12];
    case 13:
    case 9:
        return c->wr[13];
    case 15:
    case 11:
        return (uint8_t)(c->wr[15] & 0xfa);
    default:
        return 0;                       /* RR10, RR14: no loop or clock activity */
    }
}

uint8_t lisaSccRead(struct LisaScc *scc, int channel, int data)
{
    struct LisaSccChannel *c = &scc->ch[channel & 1];
    uint8_t v;

    if (!data) {
        int reg = c->pointer;

        c->pointer = 0;
        return readRegister(scc, channel & 1, reg);
    }
    if (!c->rx_count) {
        return c->rx[0];
    }
    v = c->rx[0];
    c->rx[0] = c->rx[1];
    c->rx[1] = c->rx[2];
    c->rx_count--;
    return v;
}

int lisaSccReceive(struct LisaScc *scc, int channel, uint8_t byte)
{
    struct LisaSccChannel *c = &scc->ch[channel & 1];

    if (!(c->wr[3] & 0x01) || c->rx_count >= 3) {
        return 0;
    }
    c->rx[c->rx_count++] = byte;
    return 1;
}

int lisaSccReceiving(const struct LisaScc *scc, int channel)
{
    return (scc->ch[channel & 1].wr[3] & 0x01) != 0;
}

int lisaSccDtr(const struct LisaScc *scc, int channel)
{
    return (scc->ch[channel & 1].wr[5] & 0x80) != 0;
}

uint32_t lisaSccCharUs(const struct LisaScc *scc, int channel, uint32_t *baud)
{
    const struct LisaSccChannel *c = &scc->ch[channel & 1];
    static const uint8_t data_bits[4] = { 5, 7, 6, 8 };     /* WR3 bits 7-6 */
    uint32_t tc = (uint32_t)c->wr[13] << 8 | c->wr[12], mode, clock, half_bits, bits, rate;
    uint64_t divisor;

    *baud = 0;
    if (!(c->wr[14] & 0x01) || (c->wr[11] & 0x60) != 0x40 || (c->wr[11] & 0x18) != 0x10) {
        return 0;                       /* the generator off, or not what clocks the receiver and the transmitter */
    }
    if (!(c->wr[4] & 0x0c)) {
        return 0;                       /* synchronous mode */
    }
    mode = (uint32_t[4]){ 1, 16, 32, 64 }[(c->wr[4] >> 6) & 3];
    clock = (c->wr[14] & 0x02) ? LISA_SCC_PCLK_HZ : LISA_SCC_RTXC_HZ;
    divisor = 2ull * (tc + 2) * mode;
    rate = (uint32_t)((clock + divisor / 2) / divisor);
    if (rate < LISA_SCC_BAUD_MIN || rate > LISA_SCC_BAUD_MAX) {
        return 0;
    }
    /* a start bit, the data bits, parity, and 1, 1.5 or 2 stop bits: in half bits */
    bits = 1 + data_bits[(c->wr[3] >> 6) & 3] + ((c->wr[4] & 0x01) ? 1 : 0);
    half_bits = bits * 2 + (c->wr[4] >> 2 & 3) + 1;   /* stop: 01 is 1 bit (2 halves) ... 11 is 2 bits (4) */
    *baud = rate;
    return (uint32_t)(((uint64_t)half_bits * (tc + 2) * mode * 1000000u + clock - 1) / clock);
}

static void transmit(struct LisaScc *scc, int channel, uint8_t byte)
{
    struct LisaSccChannel *c = &scc->ch[channel];

    if (!(c->wr[5] & 0x08)) {
        return;                         /* transmitter off */
    }
    if (c->wr[14] & 0x10) {
        lisaSccReceive(scc, channel, byte);   /* local loopback */
    } else if (scc->transmit) {
        scc->transmit(scc, channel, byte);
    }
    c->tx_ip = 1;                       /* out at once, so the buffer is empty again */
}

static void writeRegister(struct LisaScc *scc, int channel, int reg, uint8_t v)
{
    struct LisaSccChannel *c = &scc->ch[channel];

    switch (reg) {
    case 0:
        c->pointer = v & 7;
        switch ((v >> 3) & 7) {
        case 1:
            c->pointer |= 8;            /* point high */
            break;
        case 2:
            c->ext_ip = 0;              /* reset external/status interrupts */
            break;
        case 5:
            c->tx_ip = 0;               /* reset Tx interrupt pending */
            break;
        default:
            break;
        }
        return;
    case 2:
        scc->ch[0].wr[2] = scc->ch[1].wr[2] = v;
        return;
    case 8:
        lisaSccWrite(scc, channel, 1, v);
        return;
    case 9:
        scc->ch[0].wr[9] = scc->ch[1].wr[9] = v;
        switch (v >> 6) {
        case 1:
            channelReset(&scc->ch[LISA_SCC_B]);
            break;
        case 2:
            channelReset(&scc->ch[LISA_SCC_A]);
            break;
        case 3:
            lisaSccReset(scc);
            break;
        default:
            break;
        }
        return;
    default:
        c->wr[reg & 15] = v;
        return;
    }
}

void lisaSccWrite(struct LisaScc *scc, int channel, int data, uint8_t value)
{
    struct LisaSccChannel *c = &scc->ch[channel & 1];

    if (data) {
        c->tx_ip = 0;
        transmit(scc, channel & 1, value);
        return;
    }
    if (c->pointer == 0) {
        writeRegister(scc, channel & 1, 0, value);
        return;
    }
    {
        int reg = c->pointer;

        c->pointer = 0;
        writeRegister(scc, channel & 1, reg, value);
    }
}

int lisaSccIrq(const struct LisaScc *scc)
{
    return (scc->ch[0].wr[9] & 0x08) && rr3(scc) != 0;
}
