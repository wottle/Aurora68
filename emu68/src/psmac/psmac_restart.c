/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_restart.c - the Pi's own restart, shared by everything that needs one.
 *
 * Backstory (16 December 2026). The restart was written twice. psmac_hdmi.c's pi_restart() fires the Pi's
 * watchdog after clearing the partition bits in PM_RSTS, as upstream Emu68's housekeeper does
 * (ps_classic_protocol.c); psmac_remote.c's pi_reset_poll() fired the watchdog and left PM_RSTS alone.
 * That did not matter while the Pi only ever booted from its first partition. It matters once the Pi can
 * be sent to another partition for one boot (a Raspberry Pi OS card that starts this kernel with
 * "reboot 3", or with tryboot, docs/31): a leftover partition number would start this kernel again,
 * every time. So there is one routine, and every restart clears the partition bits.
 *
 * Core 0 and core 3 both reach it, so it keeps no state of its own.
 */
#include <stdint.h>
#include "support.h"
#include "psmac.h"
#include "psmac_restart.h"

/* the watchdog's registers (the Pi's power manager): PM_RSTC resets, PM_RSTS says what to boot next, PM_WDOG times out */
#define PM_RSTC (PSMAC_PERIPH_HI + 0x10001cu)
#define PM_RSTS (PSMAC_PERIPH_HI + 0x100020u)
#define PM_WDOG (PSMAC_PERIPH_HI + 0x100024u)

void psmac_pi_restart(const char *why)
{
    kprintf("[PSMAC:RESTART] the whole Pi restarts now (its watchdog): %s\n", why);
    uint32_t r = rd32le(PM_RSTS) & ~0xfffffaaau;       /* the partition to boot from: 0 */
    wr32le(PM_RSTS, 0x5a000000u | r);
    wr32le(PM_WDOG, 0x5a000000u | 10u);                /* ten of the watchdog's 16 us ticks */
    wr32le(PM_RSTC, 0x5a000020u);                      /* a full reset when it runs out */
    for (;;) __asm__ volatile("wfe");
}
