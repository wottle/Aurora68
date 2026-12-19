/* psmac_button.c - a power button and its LED on the Pi's header, for the Lisa mode. MPL-2.0.
 *
 * lisa.button=BUTTON[,LED] (psmac_button_core.h: "17,18" is the Lisa Mini Pi's wiring) gives the Lisa the power switch
 * on its front: a press does what F10 does (psmac_lisa.c: Lisa OS puts everything away and turns itself off; pressed
 * while it is off, the Lisa starts), and the LED is lit while the Lisa is on. Without the option nothing is touched.
 *
 * The pins are set up here and read from core 3's loop. The input's pull is set the way the SoC does it: the
 * BCM2835 family (Pi 3) has GPPUD and GPPUDCLK, the BCM2711 (Pi 4) a pull register per 16 pins. The function
 * select registers are shared with other code, so they are changed under psmac_gpfsel_lock.
 *
 * Added 18 December 2026 (docs/08 item 198). Written from the wiring in the Lisa Mini Pi's docs (the button to 3.3 V
 * through a resistor with the pull-down on, the LED on GPIO18); not run on a Pi when it was written.
 */
#include <stdint.h>
#include "support.h"
#include "spinlock.h"
#include "psmac.h"
#include "psmac_button_core.h"

extern spinlock_t psmac_gpfsel_lock;
extern const char *psmac_option(const char *key);
extern void psmac_lisa_power_switch(void);          /* psmac_lisa.c: what F10 does */

#define GPIO        (PSMAC_PERIPH_HI + 0x200000u)
#define GPFSEL(n)   (GPIO + 4u * (n))
#define GPSET0      (GPIO + 0x1cu)
#define GPCLR0      (GPIO + 0x28u)
#define GPLEV0      (GPIO + 0x34u)
#define GPPUD       (GPIO + 0x94u)
#define GPPUDCLK0   (GPIO + 0x98u)
#define GPPUPPDN(n) (GPIO + 0xe4u + 4u * (n))

#define DEBOUNCE_US 30000u

static struct btn_cfg cfg = { -1, 0, -1, 0 };
static struct btn_state state;
static int begun;                                    /* the pins are set up */
static int led_now = -1;                             /* what the LED was last told */

static uint64_t counter(void) { uint64_t v; __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v)); return v; }
static uint64_t frequency(void) { uint64_t v; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v)); return v; }
static uint64_t now_us(void) { return counter() * 1000000u / frequency(); }
static void wait_us(uint32_t us) { uint64_t end = counter() + frequency() * us / 1000000u; while (counter() < end) { } }

static int is_pi4(void)
{
    uint64_t midr;
    __asm__ volatile("mrs %0, MIDR_EL1" : "=r"(midr));
    return ((midr >> 4) & 0xfffu) == 0xd08u;         /* a Cortex-A72: the BCM2711 */
}

static void select_function(int pin, unsigned function)  /* 0 input, 1 output */
{
    uintptr_t reg = GPFSEL((unsigned)pin / 10u);
    unsigned shift = ((unsigned)pin % 10u) * 3u;

    spinlock_acquire(&psmac_gpfsel_lock);
    wr32le(reg, (rd32le(reg) & ~(7u << shift)) | (function << shift));
    spinlock_release(&psmac_gpfsel_lock);
}

static void set_pull(int pin, int up)                /* the input's resistor: up, or down */
{
    if (is_pi4()) {
        uintptr_t reg = GPPUPPDN((unsigned)pin / 16u);
        unsigned shift = ((unsigned)pin % 16u) * 2u;

        spinlock_acquire(&psmac_gpfsel_lock);
        wr32le(reg, (rd32le(reg) & ~(3u << shift)) | ((up ? 1u : 2u) << shift));   /* 1 pull up, 2 pull down */
        spinlock_release(&psmac_gpfsel_lock);
    } else {
        spinlock_acquire(&psmac_gpfsel_lock);
        wr32le(GPPUD, up ? 2u : 1u);                 /* 1 pull down, 2 pull up */
        wait_us(5);
        wr32le(GPPUDCLK0, 1u << pin);
        wait_us(5);
        wr32le(GPPUD, 0);
        wr32le(GPPUDCLK0, 0);
        spinlock_release(&psmac_gpfsel_lock);
    }
}

static int pressed(void)
{
    int level = (rd32le(GPLEV0) >> cfg.button) & 1;

    return cfg.button_low ? !level : level;
}

static void led(int on)
{
    if (cfg.led < 0 || on == led_now) {
        return;
    }
    led_now = on;
    wr32le((on != 0) != (cfg.led_low != 0) ? GPSET0 : GPCLR0, 1u << cfg.led);
}

/* core 3, once, before its loop */
void psmac_button_init(void)
{
    const char *text = psmac_option("lisa.button");
    const char *error = btn_parse(text, &cfg);

    if (error != 0) {
        kprintf("[BUTTON] lisa.button=%s: %s; no button and no LED\n", text, error);
        return;
    }
    if (cfg.button < 0 && cfg.led < 0) {
        return;
    }
    if (cfg.led >= 0) {
        led_now = -1;
        led(0);                                      /* the level first, then the pin an output: no flash */
        select_function(cfg.led, 1);
    }
    if (cfg.button >= 0) {
        select_function(cfg.button, 0);
        set_pull(cfg.button, cfg.button_low);        /* a button to ground wants the pull-up, one to 3.3 V the pull-down */
        wait_us(100);
        btn_begin(&state, pressed(), now_us());
    }
    begun = 1;
    kprintf("[BUTTON] lisa.button: %s on GPIO%d (%s), %s on GPIO%d (%s)\n",
            cfg.button >= 0 ? "the power button" : "no button", cfg.button,
            cfg.button_low ? "pressed reads low, pull-up" : "pressed reads high, pull-down",
            cfg.led >= 0 ? "the LED" : "no LED", cfg.led, cfg.led_low ? "lit when low" : "lit when high");
}

/* core 3, every turn of its loop: the LED follows the Lisa's power, a stable press is the power switch */
void psmac_button_poll(int lisa_on)
{
    if (!begun) {
        return;
    }
    led(lisa_on);
    if (cfg.button >= 0 && btn_update(&state, pressed(), now_us(), DEBOUNCE_US)) {
        kprintf("[BUTTON] the power button was pressed\n");
        psmac_lisa_power_switch();
    }
}
