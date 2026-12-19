/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_button_core.h - lisa.button=: a power button and its LED on the Pi's 40-pin header, as plain logic
 * (the option's words, and a button's debounce) with no kernel headers, so tools/button_test.c can run it on
 * the host. psmac_button.c is the part that touches the pins.
 */
#ifndef PSMAC_BUTTON_CORE_H
#define PSMAC_BUTTON_CORE_H
#include <stdint.h>

struct btn_cfg {
    int button;         /* BCM GPIO number of the button, -1 none */
    int button_low;     /* 1: pressed reads low (pull-up, switch to ground); 0 (the default): pressed reads high */
    int led;            /* BCM GPIO number of the LED, -1 none */
    int led_low;        /* 1: the LED lights when the pin is driven low; 0 (the default): high */
};

/* lisa.button=BUTTON[,LED]: each a GPIO number 2 to 27 (not 14 and 15, the serial log), with an optional "l" after
 * it for the low-active form: "17,18" is the Lisa Mini Pi's wiring (button to 3.3 V through a resistor, with the
 * pull-down on; LED from the pin through a resistor, high = lit); "27l,22l" a button to ground and an LED to 3.3 V.
 * "17" a button alone, ",18" an LED alone, "off" or nothing: neither. Returns 0, or a sentence saying what is wrong
 * (and *c is then "neither"). */
const char *btn_parse(const char *text, struct btn_cfg *c);

/* A button's debounce: the reading must stay the same for debounce_us before it counts. */
struct btn_state {
    int raw;                /* the last reading (1 pressed) */
    int stable;             /* the reading that has lasted */
    uint64_t since;         /* when raw last changed, in microseconds */
};

/* the state starting from what the pin reads now, so a button already held at the start is not a press */
void btn_begin(struct btn_state *s, int pressed_now, uint64_t now_us);

/* one reading: 1 when a press has just become stable (once per press), else 0 */
int btn_update(struct btn_state *s, int pressed_now, uint64_t now_us, uint64_t debounce_us);

#endif
