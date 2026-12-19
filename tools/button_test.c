/* SPDX-License-Identifier: MPL-2.0
 *
 * button_test.c - host tests of psmac_button_core.c: lisa.button='s words and a button's debounce. Build and run:
 * tools/button_test.sh
 */
#include <stdio.h>
#include <string.h>
#include "../emu68/src/psmac/psmac_button_core.h"

static int fails, runs;

static void parse_ok(const char *text, int button, int button_low, int led, int led_low)
{
    struct btn_cfg c;
    const char *err = btn_parse(text, &c);

    runs++;
    if (err || c.button != button || c.button_low != button_low || c.led != led || c.led_low != led_low) {
        printf("FAIL parse [%s]: %s button %d/%d led %d/%d, want button %d/%d led %d/%d\n", text ? text : "(null)",
               err ? err : "ok", c.button, c.button_low, c.led, c.led_low, button, button_low, led, led_low);
        fails++;
    }
}

static void parse_bad(const char *text)
{
    struct btn_cfg c;
    const char *err = btn_parse(text, &c);

    runs++;
    if (!err || c.button != -1 || c.led != -1) {
        printf("FAIL parse [%s] should be refused, and leave neither (got %s, button %d led %d)\n", text,
               err ? "an error" : "ok", c.button, c.led);
        fails++;
    }
}

static void check(int got, int want, const char *what)
{
    runs++;
    if (got != want) {
        printf("FAIL %s: got %d, want %d\n", what, got, want);
        fails++;
    }
}

int main(void)
{
    /* the words */
    parse_ok(0, -1, 0, -1, 0);
    parse_ok("", -1, 0, -1, 0);
    parse_ok("off", -1, 0, -1, 0);
    parse_ok("17,18", 17, 0, 18, 0);                 /* the Lisa Mini Pi's wiring */
    parse_ok("17", 17, 0, -1, 0);
    parse_ok(",18", -1, 0, 18, 0);
    parse_ok("27l,22l", 27, 1, 22, 1);
    parse_ok("17,18l", 17, 0, 18, 1);
    parse_ok("17L", 17, 1, -1, 0);
    parse_ok("2,27", 2, 0, 27, 0);
    parse_bad("17,17");
    parse_bad("14,18");                              /* the serial log */
    parse_bad("17,15");
    parse_bad("1,18");
    parse_bad("28");
    parse_bad("0");
    parse_bad("abc");
    parse_bad("17,18,19");
    parse_bad("17x,18");
    parse_bad("17,18x");
    parse_bad("-1");
    parse_bad("17 18");

    /* the debounce: 30 ms */
    struct btn_state s;
    const uint64_t ms = 1000;

    btn_begin(&s, 0, 0);
    check(btn_update(&s, 0, 10 * ms, 30 * ms), 0, "idle: nothing");
    check(btn_update(&s, 1, 20 * ms, 30 * ms), 0, "the press begins: not yet");
    check(btn_update(&s, 1, 40 * ms, 30 * ms), 0, "10 ms in: not yet");
    check(btn_update(&s, 1, 50 * ms, 30 * ms), 1, "30 ms in: one press");
    check(btn_update(&s, 1, 60 * ms, 30 * ms), 0, "held: no second press");
    check(btn_update(&s, 1, 5000 * ms, 30 * ms), 0, "held for seconds: still one");
    check(btn_update(&s, 0, 5010 * ms, 30 * ms), 0, "the release begins");
    check(btn_update(&s, 0, 5050 * ms, 30 * ms), 0, "released: not a press");
    check(btn_update(&s, 1, 6000 * ms, 30 * ms), 0, "pressed again");
    check(btn_update(&s, 1, 6040 * ms, 30 * ms), 1, "the second press");

    /* a bounce on the way down and up is one press */
    btn_begin(&s, 0, 0);
    int presses = 0;
    uint64_t t = 100 * ms;
    const int bounce[] = {1, 0, 1, 0, 1, 1, 1, 1, 1, 1};     /* chatter, then steady */
    for (unsigned i = 0; i < sizeof bounce / sizeof bounce[0]; i++, t += 8 * ms) {
        presses += btn_update(&s, bounce[i], t, 30 * ms);
    }
    for (int i = 0; i < 20; i++, t += 8 * ms) {
        presses += btn_update(&s, 1, t, 30 * ms);
    }
    check(presses, 1, "contact bounce then a steady press: exactly one press");

    /* a spike shorter than the debounce is not a press */
    btn_begin(&s, 0, 0);
    presses = 0;
    presses += btn_update(&s, 1, 100 * ms, 30 * ms);
    presses += btn_update(&s, 0, 110 * ms, 30 * ms);
    presses += btn_update(&s, 0, 200 * ms, 30 * ms);
    check(presses, 0, "a 10 ms spike");

    /* held at the start (the button was down when the kernel began): not a press */
    btn_begin(&s, 1, 0);
    presses = btn_update(&s, 1, 1000 * ms, 30 * ms) + btn_update(&s, 1, 2000 * ms, 30 * ms);
    check(presses, 0, "held at the start");
    check(btn_update(&s, 0, 3000 * ms, 30 * ms) + btn_update(&s, 0, 3100 * ms, 30 * ms), 0, "its release");
    check(btn_update(&s, 1, 4000 * ms, 30 * ms) + btn_update(&s, 1, 4100 * ms, 30 * ms), 1, "then a press counts");

    printf("%d checks, %d failed\n", runs, fails);
    return fails != 0;
}
