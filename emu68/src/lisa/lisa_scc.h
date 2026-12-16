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
/* the interrupt line (WR9 MIE and any enabled pending interrupt) */
int lisaSccIrq(const struct LisaScc *scc);

#endif
