/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_restart.h - the one way the kernel restarts the whole Pi (psmac_restart.c).
 */
#pragma once

/* Restart the whole Pi through its watchdog, booting from partition 0 (the ordinary one), and log why.
   It does not return. The caller waits for the card first (psmac_card_flush_soon, psmac_card_idle). */
void psmac_pi_restart(const char *why) __attribute__((noreturn));
