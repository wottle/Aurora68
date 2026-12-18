/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_button_core.c - the logic behind lisa.button= (psmac_button_core.h). No kernel headers: host-tested by
 * tools/button_test.sh.
 */
#include "psmac_button_core.h"

static int is_digit(char c) { return c >= '0' && c <= '9'; }

/* one field "17", "17l" or "" (none) from *p up to a comma or the end; -1 for none, else the pin; -2 on a fault */
static int field(const char **p, int *low)
{
    const char *s = *p;
    int n = 0, digits = 0;

    *low = 0;
    while (is_digit(*s) && digits < 4) {
        n = n * 10 + (*s - '0');
        s++;
        digits++;
    }
    if (digits == 0) {
        if (*s != ',' && *s != 0) {
            return -2;
        }
        *p = s;
        return -1;
    }
    if (*s == 'l' || *s == 'L') {
        *low = 1;
        s++;
    }
    if (*s != ',' && *s != 0) {
        return -2;
    }
    *p = s;
    return n;
}

static int pin_ok(int n)
{
    return n >= 2 && n <= 27 && n != 14 && n != 15;
}

const char *btn_parse(const char *text, struct btn_cfg *c)
{
    const char *p = text;
    int low;
    int a, b;

    c->button = c->led = -1;
    c->button_low = c->led_low = 0;
    if (text == 0 || text[0] == 0 || (text[0] == 'o' && text[1] == 'f' && text[2] == 'f' && text[3] == 0)) {
        return 0;
    }
    a = field(&p, &low);
    if (a == -2) {
        return "not BUTTON[,LED] (GPIO numbers, an \"l\" after one for low-active)";
    }
    c->button_low = low;
    b = -1;
    if (*p == ',') {
        p++;
        b = field(&p, &low);
        if (b == -2 || *p != 0) {
            return "not BUTTON[,LED] (GPIO numbers, an \"l\" after one for low-active)";
        }
        c->led_low = low;
    }
    if ((a >= 0 && !pin_ok(a)) || (b >= 0 && !pin_ok(b))) {
        c->button = c->led = -1;
        c->button_low = c->led_low = 0;
        return "a pin must be a header GPIO from 2 to 27 (not 14 and 15, which carry the serial log)";
    }
    if (a >= 0 && a == b) {
        c->button = c->led = -1;
        c->button_low = c->led_low = 0;
        return "the button and the LED cannot be the same pin";
    }
    c->button = a;
    c->led = b;
    if (a < 0) {
        c->button_low = 0;
    }
    if (b < 0) {
        c->led_low = 0;
    }
    return 0;
}

void btn_begin(struct btn_state *s, int pressed_now, uint64_t now_us)
{
    s->raw = s->stable = pressed_now != 0;
    s->since = now_us;
}

int btn_update(struct btn_state *s, int pressed_now, uint64_t now_us, uint64_t debounce_us)
{
    pressed_now = pressed_now != 0;
    if (pressed_now != s->raw) {
        s->raw = pressed_now;
        s->since = now_us;
        return 0;
    }
    if (s->raw != s->stable && now_us - s->since >= debounce_us) {
        s->stable = s->raw;
        return s->stable;           /* 1: a press; a release comes back 0 */
    }
    return 0;
}
