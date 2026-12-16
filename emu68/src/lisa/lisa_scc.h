/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_scc.h — the I/O board's Z8530 SCC (docs/28-lisa.md): the two serial ports, at register level.
 *
 * Backstory (13 December 2026). Boot ROM H tests the SCC before it lets the Lisa start: it writes
 * register 2 on channel A and reads it back through RR2, then sets channel B to local loopback and sends
 * every byte from 0 to 255 to itself (errors 55 and 56 when either fails). This model is written from
 * Zilog's Z8530 description: the register pointer, the write registers, RR0/1/2/3/8/10/12/13/15, a
 * three-byte receive FIFO, local loopback, the interrupt pending bits and the interrupt line (level 6 on
 * the Lisa). Characters leave through a hook, for a host serial port later; nothing is timed yet, and a
 * character sent is in the transmit buffer and out again at once.
 */
#ifndef LISA_SCC_H
#define LISA_SCC_H

#include <stdint.h>

#define LISA_SCC_A 0
#define LISA_SCC_B 1

struct LisaScc;

struct LisaSccChannel {
    uint8_t wr[16];
    uint8_t pointer;                /* register for the next control access */
    uint8_t rx[3];                  /* receive FIFO */
    uint8_t rx_count;
    uint8_t tx_ip;                  /* transmit buffer empty, interrupt pending */
    uint8_t ext_ip;                 /* external/status interrupt pending */
};

struct LisaScc {
    struct LisaSccChannel ch[2];
    void *ctx;
    void (*transmit)(struct LisaScc *scc, int channel, uint8_t byte);
};

void lisaSccReset(struct LisaScc *scc);
/* channel: LISA_SCC_A or LISA_SCC_B; data: 0 the control port, 1 the data port */
uint8_t lisaSccRead(struct LisaScc *scc, int channel, int data);
void lisaSccWrite(struct LisaScc *scc, int channel, int data, uint8_t value);
/* a character from outside into a channel's receiver; 0 if the FIFO was full */
int lisaSccReceive(struct LisaScc *scc, int channel, uint8_t byte);
/* 1 if a channel's receiver is on (WR3 bit 0) */
int lisaSccReceiving(const struct LisaScc *scc, int channel);
/* 16 December 2026: 1 if a channel's DTR is on (WR5 bit 7) */
int lisaSccDtr(const struct LisaScc *scc, int channel);
/* 17 December 2026: the time one character takes to arrive on a channel's receiver, in microseconds (rounded up),
   from how the program has set it: the baud rate generator (WR14 bit 0) running from RTxC's oscillator
   (LISA_SCC_RTXC_HZ) or PCLK (WR14 bit 1; LISA_SCC_PCLK_HZ) and clocking the receiver and the transmitter (WR11),
   its time constant (WR12, WR13), the clock mode (WR4 x1, x16, x32, x64), the bits of a character (WR3 bits,
   WR4 parity and stop bits). The rate is clock / (2 * (TC + 2) * mode). *baud is that rate, rounded; 0 and
   *baud 0 if the channel is not set up that way (no generator, a clock from elsewhere, synchronous mode) or the
   rate is outside LISA_SCC_BAUD_MIN..LISA_SCC_BAUD_MAX. The oscillator constant is channel B's: Lisa OS clocks
   channel A from a 4 MHz one, so this is for LISA_SCC_B. */
#define LISA_SCC_RTXC_HZ 3686400u       /* channel B's oscillator (Lisa OS: time constant = 115200 / baud - 2, x16) */
#define LISA_SCC_PCLK_HZ 5093760u       /* the CPU clock */
#define LISA_SCC_BAUD_MIN 300u
#define LISA_SCC_BAUD_MAX 57600u
uint32_t lisaSccCharUs(const struct LisaScc *scc, int channel, uint32_t *baud);
/* the interrupt line (WR9 MIE and any enabled pending interrupt) */
int lisaSccIrq(const struct LisaScc *scc);

#endif
