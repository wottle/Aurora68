/* SPDX-License-Identifier: MPL-2.0
 *
 * lisa_board.c — the Lisa 2/5 (lisa_board.h says what and why).
 *
 * Backstory (13 December 2026). The decode and the latches follow the Lisa Hardware Reference Manual of July
 * 1981 where the shipped machine kept them, and the shipped addresses where it moved them (the keyboard VIA
 * from $D180 to $DD80): those are in MAME's lisa.cpp (BSD-3-Clause) and LisaFPGA's re-creation, which agree.
 * The parity test circuit is modelled the way the boot ROM exercises it: with DIAG2 set, a write stores bad
 * parity at that address; a later read of it latches a hard error (an NMI) unless the HERR latch masks it,
 * and the parity error address register gives the address.
 */
#include "lisa_board.h"
#include "lisacard.h"

#include <stddef.h>
#include <string.h>

#include "musashi/m68k.h"

static struct LisaMachine *cur;

#define VIA_DIVIDER 10              /* the E clock: CPU / 10 */
#define NO_ADDRESS 0xffffffffu

static void logf_(struct LisaMachine *m, const char *fmt, unsigned a, unsigned b)
{
    if (m->log) {
        m->log(m, fmt, a, b);
    }
}

static uint64_t machineAt(const struct LisaMachine *m, uint64_t cpu)
{
    return m->speed_base_cycles + (cpu - m->speed_base_cpu) * 16 / m->speed16;
}

static uint64_t now(const struct LisaMachine *m)
{
    return machineAt(m, m->cpu_cycles + (uint64_t)m68k_cycles_run());
}

/* ---------------- devices in step with the CPU ---------------- */

static void updateIrq(struct LisaMachine *m)
{
    int level = 0;

    if (lisaFdcInterrupt(&m->fdc) || m->video.pending || lisaViaIrq(&m->via_par)) {
        level = 1;
    }
    if (lisaViaIrq(&m->via_kbd)) {
        level = 2;
    }
    if (lisaSccIrq(&m->scc)) {
        level = 6;
    }
    if (m->hard_error) {
        level = 7;
    }
    if (level != m->irq_level) {
        m->irq_level = (uint8_t)level;
        m68k_set_irq((unsigned)level);
        if (m->executing) {
            m68k_end_timeslice();       /* Musashi looks at interrupts only when a slice starts */
        }
    }
}

static void syncTo(struct LisaMachine *m, uint64_t t)
{
    uint64_t via_now;

    if (t <= m->synced) {
        return;
    }
    lisaFdcRun(&m->fdc, t - m->synced);
    via_now = t / VIA_DIVIDER;
    if (via_now > m->via_kbd.now) {
        lisaViaAdvance(&m->via_kbd, via_now - m->via_kbd.now);
    }
    if (via_now > m->via_par.now) {
        lisaViaAdvance(&m->via_par, via_now - m->via_par.now);
    }
    lisaVideoAdvance(&m->video, t);
    lisaCopsAdvance(&m->cops, t);
    /* the floppy controller's lines into the VIAs */
    lisaViaSetPortB(&m->via_kbd, (uint8_t)((m->via_kbd.pb_in & ~0x10) | (lisaFdcInterrupt(&m->fdc) ? 0x10 : 0)));
    lisaProfileAdvance(&m->profile, t);
    lisaViaSetPortB(&m->via_par, (uint8_t)((lisaProfilePortB(&m->profile) & ~0x40) | (lisaFdcDiag(&m->fdc) ? 0x40 : 0)));
    lisaViaSetCa1(&m->via_par, (lisaProfilePortB(&m->profile) >> 1) & 1);
    m->synced = t;
}

static void syncNow(struct LisaMachine *m)
{
    syncTo(m, now(m));
    updateIrq(m);
}

static void serialFast(struct LisaMachine *m);                  /* Serial B's FujiNet, lisa.serialb=fast */
static uint64_t serialFastNext(const struct LisaMachine *m);

static uint64_t nextEvent(struct LisaMachine *m)
{
    uint64_t t = m->cycles, next = 4096, e;

    e = lisaViaNextEvent(&m->via_kbd);
    if (e != UINT64_MAX) {
        e = e * VIA_DIVIDER;
        if (e < next) {
            next = e;
        }
    }
    e = lisaViaNextEvent(&m->via_par);
    if (e != UINT64_MAX) {
        e = e * VIA_DIVIDER;
        if (e < next) {
            next = e;
        }
    }
    e = lisaProfileNextEvent(&m->profile, t);
    if (e < next) {
        next = e;
    }
    e = lisaCopsNextEvent(&m->cops, t);
    if (e < next) {
        next = e;
    }
    if (m->video.next_vint > t && m->video.next_vint - t < next) {
        next = m->video.next_vint - t;
    }
    e = serialFastNext(m);
    if (e < next) {
        next = e;
    }
    if (m->fdc.have_rom && next > 256) {
        next = 256;                     /* keep the 6504 close to the 68000 for the shared RAM */
    }
    return next ? next : 1;
}

/* ---------------- the ProFile on the parallel port VIA ---------------- */

static void parPortB(void *ctx, uint8_t value, uint8_t ddr)
{
    struct LisaMachine *m = ctx;

    (void)ddr;
    lisaProfileLines(&m->profile, value, lisaViaPortAPins(&m->via_par), now(m));
}

static void parPortARead(void *ctx)
{
    struct LisaMachine *m = ctx;

    lisaProfileAdvance(&m->profile, now(m));
    m->via_par.pa_in = lisaProfileBus(&m->profile);
}

static void parHandshake(void *ctx, int write)
{
    struct LisaMachine *m = ctx;

    lisaProfileStrobe(&m->profile, write, m->via_par.ora);
}

static void kbdPortB(void *ctx, uint8_t value, uint8_t ddr)
{
    struct LisaMachine *m = ctx;

    /* PB7 resets the ProFile while it is an output and low */
    lisaProfileResetLine(&m->profile, !(ddr & 0x80) || (value & 0x80), now(m));
}

/* ---------------- I/O space ---------------- */

static uint16_t statusRegister(struct LisaMachine *m)
{
    uint64_t t = now(m);
    uint32_t s = lisaVideoStateAt(&m->video, t);
    uint32_t word = lisaVideoBase(&m->video) + (s & LISA_VS_ADDRESS) * 2;
    uint16_t pixels = 0;

    if (word + 1 < m->ram_size) {
        pixels = (uint16_t)(m->ram[word] << 8 | m->ram[word + 1]);
    }
    return (uint16_t)((m->video.pending ? 0x00 : 0x04) | ((pixels & 0x0100) ? 0x10 : 0) |
                      ((s & LISA_VS_CSYNC) ? 0x20 : 0) | 0x80 | 0x01 | (m->hard_error ? 0x00 : 0x02));
}

/* the larger screen's four words at $E0E8 (lisa_board.h, lisaSetDesktop) */
static uint8_t desktopRead(const struct LisaMachine *m, uint32_t a)
{
    uint16_t w = 0;

    switch (a & 6) {
    case 0:
        w = m->video.big_width;
        break;
    case 2:
        w = m->video.big_height;
        break;
    case 4:
        w = m->video.big_tall;
        break;
    default:
        w = m->video.big_on;
        break;
    }
    return (a & 1) ? (uint8_t)w : (uint8_t)(w >> 8);
}

/* the larger screen's first part for the MMU when one segment cannot map its block (lisaMmuSetBelow): to be
   called whenever big_on changes */
static void desktopBelow(struct LisaMachine *m)
{
    struct LisaVideo *video = &m->video;
    uint32_t block = ((uint32_t)video->big_width / 8u * video->big_height + 1024u + 511u) & ~511u;

    if (video->big_on && video->big_page != 0 && block > 0x20000u) {
        lisaMmuSetBelow(&m->mmu, block - 0x20000u, ((uint32_t)video->big_page << 15) - 512u);
    } else {
        lisaMmuSetBelow(&m->mmu, 0, 0);
    }
}

static void desktopWrite(struct LisaMachine *m, uint32_t a, uint8_t v)
{
    struct LisaVideo *video = &m->video;
    uint16_t w;

    if (!(a & 1)) {
        video->big_high = v;
        return;
    }
    w = (uint16_t)(video->big_high << 8 | v);
    video->big_high = 0;
    if ((a & 6) == 4) {
        if (!video->big_on) {           /* where it is, is said before it is switched on */
            video->big_page = w;
        }
    } else if ((a & 6) == 6) {
        uint64_t bytes = (uint64_t)video->big_width / 8 * video->big_height;

        video->big_on = w == 1 && video->big_width != 0 && ((uint64_t)video->big_page << 15) + bytes <= m->ram_size;
        desktopBelow(m);
    }
}

static void cpuLatch(struct LisaMachine *m, uint32_t a)
{
    switch (a & 0x1e) {
    case 0x00:
        m->diag1 = 0;
        break;
    case 0x02:
        m->diag1 = 1;
        break;
    case 0x04:
        m->parity_force = 0;
        break;
    case 0x06:
        m->parity_force = 1;
        m->bad_parity_address = NO_ADDRESS;
        break;
    case 0x14:
        m->soft_error = 1;
        break;
    case 0x16:
        m->soft_error = 0;
        break;
    case 0x18:
        lisaVideoMask(&m->video, 1);
        break;
    case 0x1a:
        lisaVideoMask(&m->video, 0);
        break;
    case 0x1c:
        m->hard_error = 0;
        m->parity_mask = 1;
        break;
    case 0x1e:
        m->hard_error = 0;
        m->parity_mask = 0;
        break;
    default:
        lisaMmuControlAccess(&m->mmu, 0xe000 | (a & 0x1e));
        break;
    }
}

/* $D241/$D245 channel B control/data, $D243/$D247 channel A control/data. The SCC decodes only A1 and A2 within
 * $D200-$D2FF: the boot ROM uses $D241-$D247, Lisa OS's serial driver the copy at $D201-$D207. Until 15 Dec 2026
 * only the ROM's eight bytes were decoded and every write of the OS's driver was lost (found when SLIP sent
 * nothing). */
static uint8_t sccRead(struct LisaMachine *m, uint32_t a)
{
    return lisaSccRead(&m->scc, (a & 2) ? LISA_SCC_A : LISA_SCC_B, (a & 4) != 0);
}

static void sccWrite(struct LisaMachine *m, uint32_t a, uint8_t v)
{
    lisaSccWrite(&m->scc, (a & 2) ? LISA_SCC_A : LISA_SCC_B, (a & 4) != 0, v);
}

/* Above 1×, an access to I/O space still takes the Lisa's bus time, as on an accelerator card: the boot ROM
 * times things by counting passes of loops that read a device (the vertical retrace check gives up after
 * about 3,600 reads of the status register, a frame at 1×). An access costs at least a pass of such a loop
 * at the Lisa's own speed, IO_BUS_CYCLES machine cycles, whatever the 68000's speed. */
#define IO_BUS_CYCLES 30

/* At 1× the VIAs' own wait: the 6522s sit on the 68000's synchronous bus (VPA), so an access waits for the
 * E clock (CPU / 10) and takes 10 to 18 cycles in all, not 4. Without it the boot ROM's loops that wait for
 * the ProFile ran out at 1× before the drive answered (docs/28-lisa.md, section 15). */
#define VPA_EXTRA_CYCLES 6

static void ioBusTime(struct LisaMachine *m, uint32_t address)
{
    if (!m->executing) {
        return;
    }
    if (m->speed16 > 16) {
        m68k_use_cycles((int)(IO_BUS_CYCLES * (m->speed16 - 16) / 16));
    } else if ((address & 0xf800) == 0xd800) {
        uint64_t t = now(m);

        m68k_use_cycles((int)(VPA_EXTRA_CYCLES + (VIA_DIVIDER - t % VIA_DIVIDER) % VIA_DIVIDER));
    }
}

static uint8_t ioRead8(struct LisaMachine *m, uint32_t a)
{
    a &= 0xffff;
    if (a < 0xc000) {
        return 0xff;
    }
    if (a < 0xc800) {
        return (a & 1) ? lisaFdcRamRead(&m->fdc, a - 0xc000) : 0xff;
    }
    syncNow(m);
    if ((a & 0xff00) == 0xd200) {
        return (a & 1) ? sccRead(m, a) : 0xff;
    }
    if ((a & 0xfc00) == 0xd800) {
        uint8_t v = (a & 1) ? lisaViaRead(&m->via_par, (int)((a >> 3) & 15)) : 0xff;

        updateIrq(m);
        return v;
    }
    if ((a & 0xfc00) == 0xdc00) {
        uint8_t v = (a & 1) ? lisaViaRead(&m->via_kbd, (int)((a >> 1) & 15)) : 0xff;

        lisaCopsAdvance(&m->cops, now(m));
        updateIrq(m);
        return v;
    }
    if (a >= 0xe000 && a < 0xe020) {
        cpuLatch(m, a);
        updateIrq(m);
        return 0;
    }
    if (a >= 0xe0e0 && a < 0xe0e8 && m->ram_size > LISA_RAM_MAX) {
        /* the wide mode's latch, split and size (lisa_mmu.h), there with more than 2 MiB only; a read of the latch
           gives the segments of RAM as a byte, which stops at 15 MiB's */
        if (a >= 0xe0e6) {
            return lisaMmuSizeRead(&m->mmu, a & 1);
        }
        if (a >= 0xe0e4) {
            return lisaMmuSplitRead(&m->mmu, a & 1);
        }
        lisaMmuControlAccess(&m->mmu, a);
        return lisaMmuSizeByte(&m->mmu);
    }
    if (a >= 0xe0e8 && a < 0xe0f0 && !m->stock) {
        return desktopRead(m, a);
    }
    if ((a & 0xfc00) == 0xe400 && m->ram_size > LISA_RAM_MAX) {
        return lisaMmuHighRead(&m->mmu, a - 0xe400);    /* the wide origins' high bits */
    }
    if ((a & 0xf800) == 0xe800) {
        return m->video.base;
    }
    if ((a & 0xf800) == 0xf000) {
        uint16_t w = (uint16_t)(m->parity_error_address >> 5);

        return (a & 1) ? (uint8_t)w : (uint8_t)(w >> 8);
    }
    if ((a & 0xf800) == 0xf800) {
        uint16_t w = statusRegister(m);

        return (a & 1) ? (uint8_t)w : (uint8_t)(w >> 8);
    }
    return 0xff;
}

static void ioWrite8(struct LisaMachine *m, uint32_t a, uint8_t v)
{
    a &= 0xffff;
    if (a < 0xc000) {
        return;
    }
    if (a < 0xc800) {
        if (a & 1) {
            lisaFdcRamWrite(&m->fdc, a - 0xc000, v);
        }
        return;
    }
    syncNow(m);
    if ((a & 0xff00) == 0xd200) {
        if (a & 1) {
            sccWrite(m, a, v);
        }
    } else if ((a & 0xfc00) == 0xd800) {
        if (a & 1) {
            lisaViaWrite(&m->via_par, (int)((a >> 3) & 15), v);
        }
        updateIrq(m);
    } else if ((a & 0xfc00) == 0xdc00) {
        if (a & 1) {
            lisaViaWrite(&m->via_kbd, (int)((a >> 1) & 15), v);
        }
        lisaCopsAdvance(&m->cops, now(m));
    } else if (a >= 0xe000 && a < 0xe020) {
        cpuLatch(m, a);
    } else if (a >= 0xe0e0 && a < 0xe0e4 && m->ram_size > LISA_RAM_MAX) {
        lisaMmuControlAccess(&m->mmu, a);
    } else if (a >= 0xe0e4 && a < 0xe0e6 && m->ram_size > LISA_RAM_MAX) {
        lisaMmuSplitWrite(&m->mmu, a & 1, v);
    } else if (a >= 0xe0e6 && a < 0xe0e8 && m->ram_size > LISA_RAM_MAX) {
        lisaMmuSizeWrite(&m->mmu, a & 1, v);
    } else if (a >= 0xe0e8 && a < 0xe0f0 && !m->stock) {
        desktopWrite(m, a, v);
    } else if ((a & 0xfc00) == 0xe400 && m->ram_size > LISA_RAM_MAX) {
        lisaMmuHighWrite(&m->mmu, a - 0xe400, v);
    } else if ((a & 0xf800) == 0xe800) {
        m->video.base = v;
    }
    updateIrq(m);
    m68k_end_timeslice();               /* a device may now do something sooner */
}

/* ---------------- RAM with the parity test ---------------- */

static void parityWrite(struct LisaMachine *m, uint32_t pa)
{
    if (m->parity_force) {
        m->bad_parity_address = pa & ~1u;
    } else if ((pa & ~1u) == m->bad_parity_address) {
        m->bad_parity_address = NO_ADDRESS;
    }
}

static void parityRead(struct LisaMachine *m, uint32_t pa)
{
    if ((pa & ~1u) == m->bad_parity_address && !m->parity_mask) {
        m->hard_error = 1;
        m->parity_error_address = pa;
        updateIrq(m);
    }
}

/* ---------------- the 68000's bus ---------------- */

static void busError(struct LisaMachine *m, uint32_t logical, int read)
{
    m->bus_errors++;
    m->last_bus_error_address = logical;
    m68k_bus_error_68000(logical, read, m->fc);
}

/* one byte or word access; size 1 or 2 */
static uint32_t access(uint32_t logical, int size, int write, uint32_t value)
{
    struct LisaMachine *m = cur;
    uint32_t out = 0;
    int supervisor = (m->fc & 4) != 0;
    enum LisaTarget t;

    logical = lisaMmuAddressFor(&m->mmu, logical, supervisor);
    t = lisaMmuTranslate(&m->mmu, logical, write, supervisor, &out);
    switch (t) {
    case LISA_TO_RAM:
        if (out >= m->ram_size) {
            busError(m, logical, !write);
            return 0;
        }
        if (m->ram_extra != 0 && m->executing) {
            m68k_use_cycles((int)m->ram_extra);     /* the memory is slower than the CPU: lisaSetRamSpeed */
        }
        if (write) {
            if (m->bad_parity_address != NO_ADDRESS || m->parity_force) {
                parityWrite(m, out);
            }
            if (size == 1) {
                m->ram[out] = (uint8_t)value;
            } else {
                m->ram[out & ~1u] = (uint8_t)(value >> 8);
                m->ram[(out & ~1u) + 1] = (uint8_t)value;
            }
            return 0;
        }
        if (m->bad_parity_address != NO_ADDRESS) {
            parityRead(m, out);
        }
        if (size == 1) {
            return m->ram[out];
        }
        return (uint32_t)(m->ram[out & ~1u] << 8 | m->ram[(out & ~1u) + 1]);
    case LISA_TO_ROM:
        if (m->mmu.wide && m->mmu.setup && !(logical & 0x4000)) {
            /* the ROM over low memory is the boot ROM starting again: it writes 12-bit origins */
            lisaMmuSetWide(&m->mmu, 0);
        }
        if (m->video.big_on && m->mmu.setup && !(logical & 0x4000)) {
            m->video.big_on = 0;        /* and it draws on the Lisa's own screen */
            desktopBelow(m);
        }
        if (write) {
            return 0;
        }
        if (size == 1) {
            return m->rom[out & 0x3fff];
        }
        return (uint32_t)(m->rom[out & 0x3ffe] << 8 | m->rom[(out & 0x3ffe) + 1]);
    case LISA_TO_MMU_REGISTER:
        if (write) {
            uint16_t mask = 0xffff;
            uint16_t v = (uint16_t)value;

            if (size == 1) {
                mask = (logical & 1) ? 0x00ff : 0xff00;
                v = (uint16_t)((logical & 1) ? value : value << 8);
            }
            lisaMmuRegisterWrite(&m->mmu, logical, v, mask);
            return 0;
        } else {
            uint16_t v;

            syncNow(m);                 /* the interrupt's edge restarts the serial number */
            v = lisaMmuRegisterRead(&m->mmu, logical, lisaVideoSerialRead(&m->video));

            if (size == 1) {
                return (logical & 1) ? (uint8_t)v : (uint8_t)(v >> 8);
            }
            return v;
        }
    case LISA_TO_IO:
        ioBusTime(m, out);
        if (write) {
            if (size == 1) {
                ioWrite8(m, out, (uint8_t)value);
            } else {
                ioWrite8(m, out & ~1u, (uint8_t)(value >> 8));
                ioWrite8(m, (out & ~1u) + 1, (uint8_t)value);
            }
            return 0;
        }
        if (size == 1) {
            return ioRead8(m, out);
        }
        return (uint32_t)(ioRead8(m, out & ~1u) << 8 | ioRead8(m, (out & ~1u) + 1));
    case LISA_TO_NOTHING:
        return write ? 0 : (size == 1 ? 0xff : 0xffff);
    case LISA_BUS_ERROR:
    default:
        busError(m, logical, !write);
        return 0;
    }
}

unsigned int m68k_read_memory_8(unsigned int address)
{
    return access(address, 1, 0, 0);
}

unsigned int m68k_read_memory_16(unsigned int address)
{
    return access(address, 2, 0, 0);
}

unsigned int m68k_read_memory_32(unsigned int address)
{
    uint32_t hi = access(address, 2, 0, 0);

    return (hi << 16) | access(address + 2, 2, 0, 0);
}

unsigned int m68k_read_disassembler_8(unsigned int address)
{
    uint32_t out;

    if (lisaMmuTranslate(&cur->mmu, address, 0, 1, &out) == LISA_TO_RAM && out < cur->ram_size) {
        return cur->ram[out];
    }
    if (lisaMmuTranslate(&cur->mmu, address, 0, 1, &out) == LISA_TO_ROM) {
        return cur->rom[out & 0x3fff];
    }
    return 0;
}

unsigned int m68k_read_disassembler_16(unsigned int address)
{
    return m68k_read_disassembler_8(address) << 8 | m68k_read_disassembler_8(address + 1);
}

unsigned int m68k_read_disassembler_32(unsigned int address)
{
    return m68k_read_disassembler_16(address) << 16 | m68k_read_disassembler_16(address + 2);
}

static void cpuCompatNow(struct LisaMachine *m, int flags);

void m68k_write_memory_8(unsigned int address, unsigned int value)
{
    access(address, 1, 1, value);
}

void m68k_write_memory_16(unsigned int address, unsigned int value)
{
    access(address, 2, 1, value);
}

void m68k_write_memory_32(unsigned int address, unsigned int value)
{
    /* LISA_COMPAT_LOADER: the kernel's INITRAP (or a probe of its own) puts a handler in RAM at the bus error
     * vector; Apple's boot loader and the ROM never do. From then on the 68020's own frames. */
    if ((cur->cpu_frames_now & LISA_COMPAT_FRAMES) && (cur->cpu_compat & LISA_COMPAT_LOADER) &&
        (address & 0xffffff) == 8 && (cur->fc & 4) && (value & 0xffffff) < 0xfe0000) {
        cpuCompatNow(cur, cur->cpu_frames_now & ~LISA_COMPAT_FRAMES);
    }
    access(address, 2, 1, value >> 16);
    access(address + 2, 2, 1, value & 0xffff);
}

/* the hooks m68kconf.h names */
void lisaCpuSetFc(unsigned int fc)
{
    cur->fc = (uint8_t)fc;
}

void lisaCpuInstructionHook(unsigned int pc)
{
    uint64_t t = now(cur);

    if (cur->speed16 == 16 && (t & 3)) {
        m68k_use_cycles((int)(4 - (t & 3)));
    }
    if (cur->on_instruction) {
        cur->on_instruction(cur, pc);
    }
}

void lisaCpuResetInstruction(void)
{
    /* RESET resets the peripherals, not the MMU or the CPU board's latches */
    syncNow(cur);
    lisaViaReset(&cur->via_kbd);
    lisaViaReset(&cur->via_par);
    lisaViaSetPortB(&cur->via_kbd, (uint8_t)(cur->cops.crdy ? 0xff : 0xbf));
    logf_(cur, "lisa: RESET instruction at cycle %u", (unsigned)cur->cycles, 0);
    updateIrq(cur);
}

static void colourInterrupt(struct LisaMachine *m);

int lisaCpuInterruptAck(int level)
{
    (void)level;
    if (cur != 0 && cur->colour_on) {
        colourInterrupt(cur);
    }
    return M68K_INT_ACK_AUTOVECTOR;
}

uint32_t lisaCpuPc(void)
{
    return m68k_get_reg(NULL, M68K_REG_PC);
}

/* ---------------- the information call (lisa_board.h) ---------------- */

static uint16_t callText(const char *text, unsigned word)
{
    unsigned n = 0;

    if (text == 0) {
        return 0;
    }
    while (n < LISA_CALL_TEXT && text[n] != 0) {
        n++;
    }
    return (uint16_t)((word * 2 < n ? (uint8_t)text[word * 2] << 8 : 0) |
                      (word * 2 + 1 < n ? (uint8_t)text[word * 2 + 1] : 0));
}

static int ltcpOffered(const struct LisaMachine *m);
static int frameOffered(const struct LisaMachine *m);

static uint16_t callRegister(struct LisaMachine *m, unsigned r)
{
    uint32_t seconds = (uint32_t)(now(m) / LISA_CPU_HZ);

    switch (r) {
    case LISA_CALL_VERSION_LEVEL:
        return LISA_CALL_LEVEL;
    case LISA_CALL_CPU:
        return (uint16_t)(m->cpu_model > 68000 ? m->cpu_model - 68000 : 0);
    case LISA_CALL_SPEED:
        return (uint16_t)m->speed16;
    case LISA_CALL_SPEED_WANTED:
        return (uint16_t)m->speed_wanted;
    case LISA_CALL_RAM:
        return (uint16_t)(m->ram_size >> 17);
    case LISA_CALL_WIDE:
        return m->mmu.wide ? 1 : 0;
    case LISA_CALL_HOST:
        return m->host_kind;
    case LISA_CALL_HOST_MODEL:
        return m->host_model;
    case LISA_CALL_BUSY:
        return m->host_busy;
    case LISA_CALL_SECONDS:
        return (uint16_t)seconds;
    case LISA_CALL_SECONDS + 1:
        return (uint16_t)(seconds >> 16);
    case LISA_CALL_READS:
        return (uint16_t)m->profile.reads;
    case LISA_CALL_READS + 1:
        return (uint16_t)(m->profile.reads >> 16);
    case LISA_CALL_WRITES:
        return (uint16_t)m->profile.writes;
    case LISA_CALL_WRITES + 1:
        return (uint16_t)(m->profile.writes >> 16);
    case LISA_CALL_NATIVE:
        return m->native != 0 && m->host_native ? 1 : 0;
    case LISA_CALL_CARD:
        return m->native != 0 && m->host_native ? m->host_card : 0;
    case LISA_CALL_LTCP:
        return ltcpOffered(m) ? 1 : 0;
    case LISA_CALL_FRAME:
        return frameOffered(m) ? 1 : 0;
    case LISA_CALL_ZONE:
        return (uint16_t)(m->zone != 0 ? m->zone(m) : LISA_ZONE_UNKNOWN);
    case LISA_CALL_ZONE_RULE:
        return m->zone_rule != 0 ? 1 : 0;
    case LISA_CALL_COLOUR:
        return m->colour_offered;
    case LISA_CALL_COLOURS:
        return m->colour_offered ? 256 : 0;
    case LISA_CALL_COLOUR_HIDDEN:
        return m->colour_offered;
    case LISA_CALL_COLOUR_ON:
        return !m->colour_offered ? 0 : m->colour_off ? 2 : 1;
    case LISA_CALL_COLOUR_DRAW:
        return m->colour_offered && !m->colour_off;
    case LISA_CALL_RAM_SPEED:
        return (uint16_t)m->ram16;
    case LISA_CALL_DISK_SPEED:
        return (uint16_t)m->profile.speed16;
    case LISA_CALL_MILLIS:
        return (uint16_t)(now(m) * 1000 / LISA_CPU_HZ);
    case LISA_CALL_MILLIS + 1:
        return (uint16_t)((now(m) * 1000 / LISA_CPU_HZ) >> 16);
    default:
        break;
    }
    if (r >= LISA_CALL_NAME && r < LISA_CALL_NAME + 32) {
        return callText(m->host_name, r - LISA_CALL_NAME);
    }
    if (r >= LISA_CALL_VERSION && r < LISA_CALL_VERSION + 32) {
        return callText(m->host_version, r - LISA_CALL_VERSION);
    }
    return 0;
}

/* ---------------- a program's memory, for the native call ---------------- */

int lisaGuestSpan(struct LisaMachine *m, uint32_t logical, uint32_t len, int write, uint32_t *offset)
{
    int supervisor = (m->fc & 4) != 0;
    uint32_t first = 0;

    if (len == 0) {
        len = 1;
    }
    /* the host's own card's block (lisacard.h, LISACARD_SERVICE): past the Lisa's RAM, and only for that card's
     * turns, so that no Lisa program reaches it */
    if (m->service_reach && m->service_room && logical >= LISACARD_SERVICE && len <= LISACARD_SERVICE_BYTES &&
            logical - LISACARD_SERVICE <= LISACARD_SERVICE_BYTES - len) {
        *offset = m->ram_size + (logical - LISACARD_SERVICE);
        return 1;
    }
    if (len > m->ram_size) {
        return 0;
    }
    /* a page at a time: a segment's pages follow one another, two segments' need not */
    for (uint32_t done = 0; done < len;) {
        uint32_t at = lisaMmuAddressFor(&m->mmu, logical + done, supervisor);
        uint32_t out;

        if (lisaMmuTranslate(&m->mmu, at, write, supervisor, &out) != LISA_TO_RAM || out >= m->ram_size) {
            return 0;
        }
        if (done == 0) {
            first = out;
        } else if (out != first + done) {
            return 0;
        }
        done += 512 - (at & 511);
    }
    if (first + len > m->ram_size) {
        return 0;
    }
    *offset = first;
    return 1;
}

int lisaGuestCopy(struct LisaMachine *m, uint32_t logical, void *buf, uint32_t len, int to_lisa)
{
    uint8_t *bytes = buf;
    uint32_t offset;

    /* all of it first, so that a block half in RAM is not half copied */
    for (uint32_t done = 0; done < len;) {
        uint32_t part = 512 - ((logical + done) & 511);

        part = part > len - done ? len - done : part;
        if (!lisaGuestSpan(m, logical + done, part, to_lisa, &offset)) {
            return 0;
        }
        done += part;
    }
    for (uint32_t done = 0; done < len;) {
        uint32_t part = 512 - ((logical + done) & 511);

        part = part > len - done ? len - done : part;
        lisaGuestSpan(m, logical + done, part, to_lisa, &offset);
        if (to_lisa) {
            memcpy(m->ram + offset, bytes + done, part);
        } else {
            memcpy(bytes + done, m->ram + offset, part);
        }
        done += part;
    }
    return 1;
}

/* ---------------- the network card (lisa_board.h, lisacard.h) ---------------- */

/* places in the native call's block and in the card's exchange block, both in the 68000's byte order */
#define NB_OP 4
#define NB_STATUS 6
#define NB_HANDLE 8
#define NB_SEL 12
#define NB_ARG0 16
#define NB_OP_LOAD 1
#define NB_OP_CALL 2
#define NB_OP_FREE 3
#define NB_OP_RESUME 4
#define NB_ASKS 1
#define CB_HOST_FLAGS 14
#define CB_HWADDR 16
#define CB_RX_LEN 22
#define CB_CARD_FLAGS 24
#define CB_OUT_LEN 26
#define CB_TX_LEN 28
#define CB_RX 1120
#define CB_TX 4192

static uint32_t blockLong(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void blockWord(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void blockPutLong(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t blockWordAt(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

/* the card's exchange block as the Lisa's MMU has it now, or 0 if it is not RAM in one run */
static uint8_t *cardBlock(struct LisaMachine *m)
{
    uint32_t offset;

    if (m->card_block == 0 || !lisaGuestSpan(m, m->card_block, LISACARD_BYTES, 1, &offset)) {
        return 0;
    }
    return m->ram + offset;
}

/* Before the host runs the block: 1 if it is a turn of the card, with the host's fields of the exchange block
 * written (the link, the frames received). */
static int cardBefore(struct LisaMachine *m, const uint8_t *block)
{
    unsigned op = (unsigned)block[NB_OP] << 8 | block[NB_OP + 1];
    uint32_t handle = blockLong(block + NB_HANDLE);
    uint8_t *card;
    uint32_t flags = 0, used = 0;

    if (m->card_handle == 0 || handle != m->card_handle) {
        return 0;
    }
    if (op == NB_OP_CALL && blockLong(block + NB_SEL) == LISACARD_SEL_RUN) {
        m->card_block = blockLong(block + NB_ARG0);
    } else if (op != NB_OP_RESUME) {
        return 0;
    }
    card = cardBlock(m);
    if (card == 0) {
        return 0;       /* the card's own look at the block fails the same way, and it says so */
    }
    m->card_turns++;
    memset(card + CB_HWADDR, 0, 6);
    if (m->net_state != 0) {
        flags = m->net_state(m, card + CB_HWADDR);
    }
    while (m->net_recv != 0 && (flags & LISACARD_H_LINK) != 0) {
        uint32_t len;

        if (used + 2 + LISACARD_FRAME_MAX > LISACARD_FRAMES) {
            flags |= LISACARD_H_MORE;   /* there may be more: the terminal comes back at once to see */
            break;
        }
        len = m->net_recv(m, card + CB_RX + used + 2, LISACARD_FRAME_MAX);
        if (len == 0) {
            break;
        }
        blockWord(card + CB_RX + used, len);
        used += 2 + ((len + 1) & ~1u);
        m->card_frames_in++;
    }
    blockWord(card + CB_HOST_FLAGS, flags);
    blockWord(card + CB_RX_LEN, used);
    blockWord(card + CB_CARD_FLAGS, 0);     /* the card's fields, in case it stops before it writes them */
    blockWord(card + CB_OUT_LEN, 0);
    blockWord(card + CB_TX_LEN, 0);
    return 1;
}

/* After it: the frames the card left are sent; a card that ended has no block any more. */
static void cardAfter(struct LisaMachine *m, int status)
{
    uint8_t *card = cardBlock(m);
    uint32_t total, at = 0;

    if (card != 0 && (status == NB_ASKS || status == 0)) {
        total = (uint32_t)card[CB_TX_LEN] << 8 | card[CB_TX_LEN + 1];
        while (total <= LISACARD_FRAMES && at + 2 <= total) {
            uint32_t len = (uint32_t)card[CB_TX + at] << 8 | card[CB_TX + at + 1];

            if (len < 14 || len > LISACARD_FRAME_MAX || at + 2 + len > total) {
                break;
            }
            if (m->net_send != 0 && m->net_send(m, card + CB_TX + at + 2, len)) {
                m->card_frames_out++;
            }
            at += 2 + ((len + 1) & ~1u);
        }
        blockWord(card + CB_TX_LEN, 0);
    }
    if (status != NB_ASKS) {
        m->card_block = 0;
    }
}

/* A block (the 68000's order, in the kernel's memory) to the host and back, with the card's errands around it;
 * the block's status. With may_slice the host may set a call aside (LISA_NATIVE_SLICED), never the card's. */
static int nativeRun(struct LisaMachine *m, uint8_t *block, int may_slice)
{
    int status, card, card_load;
    unsigned op;

    op = (unsigned)block[NB_OP] << 8 | block[NB_OP + 1];
    card_load = op == NB_OP_LOAD && blockLong(block + NB_ARG0) == LISACARD_ROM;
    if (op == NB_OP_FREE && m->card_handle != 0 && blockLong(block + NB_HANDLE) == m->card_handle) {
        m->card_handle = 0;
        m->card_block = 0;
    }
    card = cardBefore(m, block);
    if (!m->service_reach && (card_load || (m->card_handle != 0 && blockLong(block + NB_HANDLE) == m->card_handle))) {
        m->card_seen_ms = (uint32_t)(now(m) * 1000 / LISA_CPU_HZ);     /* a program's card in use */
    }
    if (m->native != 0) {
        m->native_slice = (uint8_t)(may_slice && !card && m->native_more != 0);
        status = m->native(m, block);
        m->native_slice = 0;
    } else {
        status = LISA_NATIVE_OFF;
        block[6] = (uint8_t)((unsigned)status >> 8);    /* the block's status word, the 68000's order */
        block[7] = (uint8_t)status;
    }
    if (card) {
        cardAfter(m, status);
    }
    if (card_load && status == 0) {
        m->card_handle = blockLong(block + NB_HANDLE);
        m->card_block = 0;
    }
    return status;
}

/* ---------------- the host's own card: LisaTCP's T1 (lisa_board.h, LISA_CALL_LTCP) ---------------- */

#define A68N_BLOCK_MAGIC 0x4136384Eu    /* 'A68N' (psmac_native.h) */
#define NB_HANDLE_E (-5)                /* A68N_E_HANDLE: no such image, as a Lisa program is told */

/* Serial B's FujiNet (below): its fields in the host's block before each turn of that card, and what the card
   left there after it */
static void serialBefore(struct LisaMachine *m);
static void serialAfter(struct LisaMachine *m);
static void serialClear(struct LisaMachine *m);

/* one operation on the host's card, its block reachable; the status */
static int serviceOp(struct LisaMachine *m, unsigned op, uint32_t sel, uint32_t a0, uint32_t a1)
{
    uint8_t block[LISA_NATIVE_BLOCK];
    int status;

    memset(block, 0, sizeof(block));
    blockPutLong(block, A68N_BLOCK_MAGIC);
    blockWord(block + NB_OP, op);
    blockPutLong(block + NB_HANDLE, op == NB_OP_LOAD ? 0 : m->card_handle);
    blockPutLong(block + NB_SEL, sel);
    blockPutLong(block + NB_ARG0, a0);
    blockPutLong(block + NB_ARG0 + 4, a1);
    m->service_reach = 1;
    status = nativeRun(m, block, 0);
    m->service_reach = 0;
    return status;
}

/* the host's card let go after it ended or failed */
static void serviceForget(struct LisaMachine *m)
{
    if (m->card_handle != 0) {
        serviceOp(m, NB_OP_FREE, 0, 0, 0);
    }
    m->card_handle = 0;
    m->card_block = 0;
    m->card_service = 0;
    m->service_more = 0;
    serialClear(m);         /* what waited for it, or from it, goes with it */
}

/* one turn of the host's card; 0, or -1 if it has stopped */
static int serviceTurn(struct LisaMachine *m)
{
    const uint8_t *svc = m->ram + m->ram_size;
    int status;

    serialBefore(m);
    status = serviceOp(m, NB_OP_RESUME, 0, LISACARD_GO, 0);
    if (status != NB_ASKS) {
        logf_(m, "lisa: LisaTCP: the card stopped (status %d); it starts again at the next exchange", status, 0);
        serviceForget(m);
        return -1;
    }
    m->service_more = (blockWordAt(svc + CB_CARD_FLAGS) & LISACARD_C_MORE) != 0 ||
                      (blockWordAt(svc + CB_HOST_FLAGS) & LISACARD_H_MORE) != 0;
    serialAfter(m);
    return 0;
}

/* the card's program loaded and started on the hidden block; 0, or -1 */
static int serviceStart(struct LisaMachine *m)
{
    uint8_t *svc = m->ram + m->ram_size;
    uint8_t *ext = svc + LISACARD_BYTES;
    int status;

    memset(svc, 0, LISACARD_SERVICE_BYTES);
    blockPutLong(svc, LISACARD_MAGIC);
    blockWord(svc + 4, LISACARD_VERSION_LTCP);
    blockWord(svc + 8, 80);         /* a terminal's size, which a version-3 card does not use */
    blockWord(svc + 10, 24);
    blockPutLong(ext, LISACARD_LTCP_MAGIC);
    status = serviceOp(m, NB_OP_LOAD, 0, LISACARD_ROM, 0);
    if (status != 0 || m->card_handle == 0) {
        logf_(m, "lisa: LisaTCP: the card's program could not be loaded (status %d)", status, 0);
        return -1;
    }
    m->card_service = 1;
    m->service_starts++;
    serialBefore(m);                /* the first turn is the CALL's */
    status = serviceOp(m, NB_OP_CALL, LISACARD_SEL_RUN, LISACARD_SERVICE, LISACARD_FILES_BYTES);
    if (status != NB_ASKS) {
        logf_(m, "lisa: LisaTCP: the card did not start (status %d)", status, 0);
        serviceForget(m);
        return -1;
    }
    serialAfter(m);
    return 0;
}

/* a card a program loaded and has not called for LISA_CARD_LEASE_MS (lisa_board.h) is let go; 1 if the card is
 * still a program's */
static int cardHeld(struct LisaMachine *m)
{
    uint32_t ms = (uint32_t)(now(m) * 1000 / LISA_CPU_HZ);

    if (m->card_handle == 0 || m->card_service) {
        return 0;
    }
    if (ms - m->card_seen_ms < LISA_CARD_LEASE_MS) {
        return 1;
    }
    logf_(m, "lisa: a program's network card was not called for %u s: it is let go (handle %x)",
          (ms - m->card_seen_ms) / 1000u, m->card_handle);
    serviceForget(m);
    return 0;
}

static int ltcpOffered(const struct LisaMachine *m)
{
    return m->service_room && m->native != 0 && m->host_native && (m->host_card & LISA_CARD_PROGRAM) != 0;
}

/* the exchange call: the exchange at A0 (D1.W bytes) to the host's card and its answer back; LISA_LTCP_* */
static int ltcpCall(struct LisaMachine *m)
{
    uint32_t at = m68k_get_reg(NULL, M68K_REG_A0);
    uint32_t len = m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu;
    uint8_t *ext = m->ram + m->ram_size + LISACARD_BYTES;
    uint8_t *exch = ext + 12;
    uint32_t seq, back;

    m->ltcp_calls++;
    if (!ltcpOffered(m)) {
        return LISA_LTCP_NONE;
    }
    if (len < 64 || len > LISACARD_LTCP_EXCH) {
        return LISA_LTCP_BAD;
    }
    if (cardHeld(m)) {
        return LISA_LTCP_TAKEN;
    }
    if (!m->card_service && serviceStart(m) != 0) {
        m->ltcp_fails++;
        return LISA_LTCP_FAILED;
    }
    if (!lisaGuestCopy(m, at, exch, len, 0)) {
        return LISA_LTCP_BAD;
    }
    memset(exch + len, 0, LISACARD_LTCP_EXCH - len);
    seq = (blockWordAt(ext + 4) + 1) & 0xffffu;
    blockWord(ext + 4, seq);
    for (int turn = 0; turn < LISA_LTCP_TURNS && blockWordAt(ext + 6) != seq; turn++) {
        if (serviceTurn(m) != 0) {
            m->ltcp_fails++;
            return LISA_LTCP_FAILED;
        }
    }
    if (blockWordAt(ext + 6) != seq) {
        m->ltcp_fails++;
        return LISA_LTCP_FAILED;
    }
    back = 64 + blockWordAt(exch + 18);
    if (back > len) {
        back = len;
    }
    if (!lisaGuestCopy(m, at, exch, back, 1)) {
        return LISA_LTCP_BAD;
    }
    return LISA_LTCP_DONE;
}

/* ---------------- frames for a stack on the 68000 (lisa_board.h, LISA_CALL_FRAME) ---------------- */

static int frameOffered(const struct LisaMachine *m)
{
    return m->net_state != 0 && m->net_recv != 0 && m->net_send != 0;
}

/* the frame call: D1.W the operation, A0 the buffer, D2.W a length, D3 the caller's token; LISA_FRAME_* or what
   the operation answers */
static int frameCall(struct LisaMachine *m)
{
    unsigned op = m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu;
    uint32_t at = m68k_get_reg(NULL, M68K_REG_A0);
    uint32_t len = m68k_get_reg(NULL, M68K_REG_D2) & 0xffffu;
    uint32_t token = m68k_get_reg(NULL, M68K_REG_D3);
    uint32_t ms = (uint32_t)(now(m) * 1000 / LISA_CPU_HZ);
    uint8_t buf[LISACARD_FRAME_MAX];
    uint8_t hw[6];
    uint32_t flags;

    m->frame_calls++;
    if (!frameOffered(m)) {
        return LISA_FRAME_NONE;
    }
    cardHeld(m);                        /* a tool's card that lapsed is let go */
    if (m->card_handle != 0) {
        return LISA_FRAME_TAKEN;        /* a tool's card, or the host's own (T1) */
    }
    if (m->frame_owner != 0 && ms - m->frame_seen_ms >= LISA_FRAME_LEASE_MS) {
        m->frame_owner = 0;             /* its owner has not been heard from: it ended without letting go */
    }
    if (m->frame_owner != 0) {
        if (token != m->frame_owner) {
            return LISA_FRAME_TAKEN;
        }
        m->frame_seen_ms = ms;
    }
    switch (op) {
    case LISA_FRAME_CLAIM:
        if (token == 0) {
            return LISA_FRAME_BAD;
        }
        m->frame_owner = token;
        m->frame_seen_ms = ms;
        return 1;
    case LISA_FRAME_RELEASE:
        m->frame_owner = 0;
        return 1;
    case LISA_FRAME_INFO:
        memset(buf, 0, 8);
        flags = m->net_state(m, buf + 2) & 0xffffu;
        buf[0] = (uint8_t)(flags >> 8);
        buf[1] = (uint8_t)flags;
        if (!lisaGuestCopy(m, at, buf, 8, 1)) {
            return LISA_FRAME_BAD;
        }
        return (int)(flags & 0x7fffu);
    case LISA_FRAME_SEND:
        if (len < 14 || len > LISACARD_FRAME_MAX || !lisaGuestCopy(m, at, buf, len, 0)) {
            return LISA_FRAME_BAD;
        }
        if (!(m->net_state(m, hw) & LISACARD_H_LINK) || !m->net_send(m, buf, len)) {
            return 0;
        }
        m->frames_out++;
        return 1;
    case LISA_FRAME_RECV:
        if (!(m->net_state(m, hw) & LISACARD_H_LINK)) {
            return 0;
        }
        flags = m->net_recv(m, buf, LISACARD_FRAME_MAX);
        if (flags == 0) {
            return 0;
        }
        m->frames_in++;
        if (flags > len) {
            return 0;                   /* a frame larger than the room is lost, as on a card with small buffers */
        }
        if (!lisaGuestCopy(m, at, buf, flags, 1)) {
            return LISA_FRAME_BAD;
        }
        return (int)flags;
    default:
        return LISA_FRAME_BAD;
    }
}

void lisaCardIdle(struct LisaMachine *m, uint32_t ms)
{
    if (!m->card_service || (!m->service_more && ms - m->service_last_ms < LISA_LTCP_EVERY_MS)) {
        return;
    }
    m->service_last_ms = ms;
    serviceTurn(m);
}

void lisaCardStop(struct LisaMachine *m)
{
    if (!m->card_service) {
        return;
    }
    if (m->card_block != 0) {
        serviceOp(m, NB_OP_RESUME, 0, LISACARD_END, 0);    /* the card closes its connections and returns */
    }
    serviceForget(m);
}

/* ---------------- Serial B's FujiNet (lisa_board.h, lisaSerialTick; lisacard.h, struct lisacard_serial) ---------------- */

#define SB(field) offsetof(struct lisacard_serial, field)
#define SB_RETRY_US 1000000u        /* a card that would not start is tried again after this long */
#define SB_RATE_LOG_US 1000000u     /* the rate in force is told at most this often */

/* the serial part of the host's block */
static uint8_t *serialBlock(struct LisaMachine *m)
{
    return m->ram + m->ram_size + LISACARD_BYTES + offsetof(struct lisacard_ltcp, serial);
}

/* the image in the drive is the M: device's (in media_mem) */
static int mediaInDrive(const struct LisaMachine *m)
{
    const struct LisaSony *d = &m->fdc.drive;

    return d->inserted && m->media_mem != 0 && d->data >= m->media_mem && d->data < m->media_mem + m->media_max;
}

/* both rings empty and any image being received dropped (the one in the drive stays: it is the drive's now) */
static void serialClear(struct LisaMachine *m)
{
    m->serialb_card_head = m->serialb_card_count = 0;
    m->serialb_lisa_head = m->serialb_lisa_count = 0;
    m->serialb_offered = 0;
    m->serialb_room = 0;
    m->media_open = 0;
}

/* a byte the Lisa sent on channel B, for the card */
static void serialFromLisa(struct LisaMachine *m, uint8_t byte)
{
    m->serialb_in++;
    if (m->card_handle != 0 && !m->card_service) {
        m->serialb_dropped++;      /* a tool holds the card (lisacard.h): nobody to give it to */
        return;
    }
    if (!m->card_service) {
        if (!ltcpOffered(m) || (m->serialb_failed && m->serialb_now - m->serialb_failed_at < SB_RETRY_US)) {
            m->serialb_dropped++;
            return;
        }
        if (serviceStart(m) != 0) {
            m->serialb_failed = 1;
            m->serialb_failed_at = m->serialb_now;
            m->serialb_dropped++;
            return;
        }
        m->serialb_failed = 0;
    }
    if (m->serialb_card_count >= LISA_SERIALB_TO_CARD) {
        m->serialb_dropped++;
        return;
    }
    m->serialb_to_card[(m->serialb_card_head + m->serialb_card_count++) % LISA_SERIALB_TO_CARD] = byte;
    m->service_more = 1;            /* a turn at once */
}

static void serialTransmit(struct LisaScc *scc, int channel, uint8_t byte)
{
    struct LisaMachine *m = (struct LisaMachine *)((uint8_t *)scc - offsetof(struct LisaMachine, scc));

    if (channel == LISA_SCC_B && m->serialb_fujinet) {
        serialFromLisa(m, byte);
    } else if (m->serialb_chain != 0) {
        m->serialb_chain(scc, channel, byte);
    }
}

/* the board's transmit hook in place while the FujiNet is offered, the host's own back when it is not */
static void serialHook(struct LisaMachine *m)
{
    if (m->serialb_fujinet && m->scc.transmit != serialTransmit) {
        m->serialb_chain = m->scc.transmit;
        m->scc.transmit = serialTransmit;
    } else if (!m->serialb_fujinet && m->scc.transmit == serialTransmit) {
        m->scc.transmit = m->serialb_chain;
        m->serialb_chain = 0;
    }
}

static void serialBefore(struct LisaMachine *m)
{
    uint8_t *s = serialBlock(m);
    uint32_t n = 0, room = 0, free_room;

    blockPutLong(s + SB(magic), LISACARD_SERIAL_MAGIC);
    blockWord(s + SB(host_flags), m->serialb_fujinet ? LISACARD_SB_H_ON : 0);
    if (m->serialb_fujinet) {
        n = m->serialb_card_count < LISACARD_SB_DATA ? m->serialb_card_count : LISACARD_SB_DATA;
        for (uint32_t i = 0; i < n; i++) {
            s[SB(to_card) + i] = m->serialb_to_card[(m->serialb_card_head + i) % LISA_SERIALB_TO_CARD];
        }
        free_room = LISA_SERIALB_TO_LISA - m->serialb_lisa_count;
        room = free_room < LISACARD_SB_DATA ? free_room : LISACARD_SB_DATA;
    }
    blockWord(s + SB(to_card_len), n);
    blockWord(s + SB(to_lisa_room), room);
    blockPutLong(s + SB(host_time), m->serialb_fujinet && m->unix_time != 0 ? m->unix_time(m) : 0);
    blockPutLong(s + SB(host_dns), m->serialb_fujinet ? m->dns_server : 0);
    /* the card's counts, so that a turn in which it does not get to them reads as nothing taken and nothing
       given; media_seq, media_op, media_len, media_total and media[] stay as the card left them */
    blockWord(s + SB(to_card_taken), 0);
    blockWord(s + SB(to_lisa_len), 0);
    m->serialb_offered = (uint16_t)n;
    m->serialb_room = (uint16_t)room;
}

/* an image the card has finished: a DiskCopy 4.2 image of a diskette the Sony takes, into an empty drive;
   LISACARD_MEDIA_* */
static int mediaInsert(struct LisaMachine *m)
{
    struct LisaSony *d = &m->fdc.drive;
    uint8_t *data, *tags;
    int sides;

    if (!m->media_open || m->media_got != m->media_total) {
        return LISACARD_MEDIA_E_FORMAT;
    }
    sides = lisaSonyImage(m->media_mem, m->media_got, &data, &tags);
    if (sides == 0 || data != m->media_mem + 84) {
        return LISACARD_MEDIA_E_FORMAT;     /* a bare image is not what the M: device sends */
    }
    /* what the drive will reach, from the header and in 64 bits, within what was received: the card is not
       trusted to have sent a header whose sizes make sense */
    if (84u + (uint64_t)sides * LISA_SONY_SECTORS * 512u +
            (tags != 0 ? (uint64_t)sides * LISA_SONY_SECTORS * 12u : 0) > m->media_got ||
            84u + (uint64_t)blockLong(m->media_mem + 64) + blockLong(m->media_mem + 68) > m->media_got) {
        return LISACARD_MEDIA_E_FORMAT;
    }
    if (d->inserted) {
        return LISACARD_MEDIA_E_INSERT;
    }
    lisaSonyInsert(d, data, tags, sides, 1);
    d->written = 0;                         /* after the insert, as the hosts do: in memory only */
    d->written_context = 0;
    m->media_mounts++;
    logf_(m, "lisa: FujiNet: an M: diskette of %u bytes (%u sides) in the drive", m->media_got, (unsigned)sides);
    return LISACARD_MEDIA_OK;
}

/* the card's M: operation; its result */
static int mediaOp(struct LisaMachine *m, unsigned op, const uint8_t *s)
{
    uint32_t total = blockLong(s + SB(media_total));
    uint32_t len = blockWordAt(s + SB(media_len));
    int result;

    len = len > LISACARD_MEDIA_DATA ? LISACARD_MEDIA_DATA : len;
    switch (op) {
    case LISACARD_MEDIA_BEGIN:
        m->media_open = 0;                  /* one open already is discarded (lisacard.h) */
        if (mediaInDrive(m)) {
            return LISACARD_MEDIA_E_BUSY;   /* its memory is the diskette in the drive */
        }
        if (m->media_mem == 0 || m->media_max < LISA_MEDIA_MIN || total > m->media_max) {
            return LISACARD_MEDIA_E_SIZE;
        }
        m->media_open = 1;
        m->media_got = 0;
        m->media_total = total;
        return LISACARD_MEDIA_OK;
    case LISACARD_MEDIA_DATA_OP:
        if (!m->media_open) {
            return LISACARD_MEDIA_E_FORMAT;
        }
        if (len > m->media_total - m->media_got) {
            m->media_open = 0;
            return LISACARD_MEDIA_E_SIZE;
        }
        memcpy(m->media_mem + m->media_got, s + SB(media), len);
        m->media_got += len;
        return LISACARD_MEDIA_OK;
    case LISACARD_MEDIA_END:
        if (total != 1) {
            m->media_open = 0;              /* discarded, open or not */
            return LISACARD_MEDIA_OK;
        }
        result = mediaInsert(m);
        m->media_open = 0;
        return result;
    case LISACARD_MEDIA_EJECT:
        if (!m->fdc.drive.inserted) {
            return LISACARD_MEDIA_E_NODISK;
        }
        lisaSonyEject(&m->fdc.drive);
        return LISACARD_MEDIA_OK;
    case LISACARD_MEDIA_STATUS:
        return m->fdc.drive.inserted ? 1 : 0;
    default:
        return LISACARD_MEDIA_E_FORMAT;
    }
}

static void serialAfter(struct LisaMachine *m)
{
    uint8_t *s = serialBlock(m);
    uint32_t taken, len, seq;

    if (!m->serialb_fujinet) {
        /* an op left from before the FujiNet went off is answered, not served, so that it never runs late */
        seq = blockWordAt(s + SB(media_seq));
        if (seq != blockWordAt(s + SB(media_ack))) {
            blockWord(s + SB(media_result), (uint32_t)LISACARD_MEDIA_E_BUSY);
            blockWord(s + SB(media_ack), seq);
        }
        return;
    }
    taken = blockWordAt(s + SB(to_card_taken));
    taken = taken > m->serialb_offered ? m->serialb_offered : taken;
    m->serialb_card_head = (m->serialb_card_head + taken) % LISA_SERIALB_TO_CARD;
    m->serialb_card_count -= taken;
    m->serialb_offered = 0;
    len = blockWordAt(s + SB(to_lisa_len));
    if (len > m->serialb_room) {
        m->serialb_dropped += len - m->serialb_room;    /* more than it was given room for */
        len = m->serialb_room;
    }
    for (uint32_t i = 0; i < len; i++) {
        m->serialb_to_lisa[(m->serialb_lisa_head + m->serialb_lisa_count++) % LISA_SERIALB_TO_LISA] =
            s[SB(to_lisa) + i];
    }
    m->serialb_room = 0;
    seq = blockWordAt(s + SB(media_seq));
    if (seq != blockWordAt(s + SB(media_ack))) {
        int result = mediaOp(m, blockWordAt(s + SB(media_op)), s);

        blockWord(s + SB(media_result), (uint32_t)result);
        blockWord(s + SB(media_ack), seq);
    }
    /* a turn at once only while the card is taking what waits for it: a card that took nothing (one without the
       FujiNet) gets the usual turns, and the ring to the Lisa, which empties at the Lisa's baud rate, never asks for one */
    if (m->serialb_card_count != 0 && taken != 0) {
        m->service_more = 1;
    }
}

/* 17 December 2026: what the Lisa programs on channel B sets Serial B's pace (lisa_scc.h, lisaSccCharUs); a channel
   not programmed, or at a rate outside 300..57600 baud, is paced as 9600 baud always was */
uint32_t lisaSerialByteUs(const struct LisaMachine *m)
{
    uint32_t baud, us = lisaSccCharUs(&m->scc, LISA_SCC_B, &baud);

    return us != 0 ? us : LISA_SERIALB_BYTE_US;
}

/* the rate in force, in baud (9600 for the fallback), told once when it changes; no more than once a second */
static void serialRate(struct LisaMachine *m)
{
    uint32_t baud, us = lisaSccCharUs(&m->scc, LISA_SCC_B, &baud);

    if (us == 0) {
        baud = 9600;
    }
    if (baud != m->serialb_baud && m->serialb_now - m->serialb_rate_at >= SB_RATE_LOG_US) {
        m->serialb_baud = baud;
        m->serialb_rate_at = m->serialb_now;
        if (us != 0) {
            logf_(m, "lisa: FujiNet: Serial B paced at %u baud, as the Lisa set it (%u us a character)", baud, us);
        } else {
            logf_(m, "lisa: FujiNet: Serial B paced at %u baud: the Lisa has set no rate for it", baud, 0);
        }
    }
}

/* fast: bytes held a second for DTR (the receiver on, DTR off) are told once a hold, at most once a second */
static void serialDtrWait(struct LisaMachine *m)
{
    if (m->serialb_lisa_count == 0 || lisaSccDtr(&m->scc, LISA_SCC_B)) {
        m->serialb_dtr_since = 0;
        m->serialb_dtr_told = 0;
        return;
    }
    if (m->serialb_dtr_since == 0) {
        m->serialb_dtr_since = m->serialb_now != 0 ? m->serialb_now : 1;
    } else if (!m->serialb_dtr_told && m->serialb_now - m->serialb_dtr_since >= SB_RATE_LOG_US) {
        m->serialb_dtr_told = 1;
        logf_(m, "lisa: FujiNet: lisa.serialb=fast holds %u bytes for the Lisa while it keeps DTR off (WR5 bit 7); "
              "a program that never raises DTR wants lisa.serialb=wire", m->serialb_lisa_count, 0);
    }
}

void lisaSerialTick(struct LisaMachine *m, uint64_t micros)
{
    uint32_t byte_us;

    m->serialb_now = micros;
    serialHook(m);
    if (!m->serialb_fujinet) {
        serialClear(m);
        m->serialb_quiet = 1;
        return;
    }
    if (m->serialb_lisa_count != 0 && !lisaSccReceiving(&m->scc, LISA_SCC_B)) {
        /* the receiver off (a program has closed the port): on a wire the bytes would be lost too, and none
           is left for the next program that opens it */
        m->serialb_dropped += m->serialb_lisa_count;
        m->serialb_lisa_head = m->serialb_lisa_count = 0;
        return;
    }
    if (m->serialb_fast) {
        m->serialb_quiet = 1;       /* lisaRun puts the bytes in (serialFast); a line paced again starts afresh */
        serialDtrWait(m);
        return;
    }
    serialRate(m);
    if (m->serialb_lisa_count == 0) {
        m->serialb_quiet = 1;
        return;
    }
    /* a line at the rate the Lisa has set (9600 baud if it has set none): each byte a character's time after the
       last, or now if the line was quiet before it; and what a stall (a full FIFO, a host that did not look) has
       made due is no more than the three characters the FIFO holds */
    byte_us = lisaSerialByteUs(m);
    if (m->serialb_quiet && m->serialb_due < micros) {
        m->serialb_due = micros;
    } else if (micros > m->serialb_due + 3ull * byte_us) {
        m->serialb_due = micros - 3ull * byte_us;
    }
    m->serialb_quiet = 0;
    /* as many as are due: a host that looks only each millisecond has two characters due at 19200 baud. Never
       into a full FIFO: that byte waits, and so does the line */
    while (m->serialb_lisa_count != 0 && micros >= m->serialb_due &&
            lisaSccReceive(&m->scc, LISA_SCC_B, m->serialb_to_lisa[m->serialb_lisa_head])) {
        m->serialb_lisa_head = (m->serialb_lisa_head + 1) % LISA_SERIALB_TO_LISA;
        m->serialb_lisa_count--;
        m->serialb_out++;
        m->serialb_due += byte_us;
    }
}

/* 16 December 2026, lisa.serialb=fast: the machine cycles between two bytes, LISA_SERIALB_FAST_CPU of the CPU's at
   its speed */
static uint64_t serialFastGap(const struct LisaMachine *m)
{
    uint64_t gap = (uint64_t)LISA_SERIALB_FAST_CPU * 16 / m->speed16;

    return gap != 0 ? gap : 1;
}

/* a byte could go in now, or once the CPU has run a while: one waits, the receiver is on and DTR is on */
static int serialFastWaiting(const struct LisaMachine *m)
{
    return m->serialb_fast && m->serialb_fujinet && m->serialb_lisa_count != 0 &&
           lisaSccReceiving(&m->scc, LISA_SCC_B) && lisaSccDtr(&m->scc, LISA_SCC_B);
}

/* lisaRun, at each step: the next byte into channel B's receiver if its time has come and the FIFO has room;
   otherwise it waits (a receiver off is lisaSerialTick's, which empties the ring) */
static void serialFast(struct LisaMachine *m)
{
    if (!serialFastWaiting(m) || m->cycles < m->serialb_fast_due ||
            !lisaSccReceive(&m->scc, LISA_SCC_B, m->serialb_to_lisa[m->serialb_lisa_head])) {
        return;
    }
    m->serialb_lisa_head = (m->serialb_lisa_head + 1) % LISA_SERIALB_TO_LISA;
    m->serialb_lisa_count--;
    m->serialb_out++;
    m->serialb_fast_due = m->cycles + serialFastGap(m);
}

/* nextEvent's: the machine cycles to the next look serialFast needs (its time, or a gap on while the FIFO is
   full), or UINT64_MAX when nothing waits */
static uint64_t serialFastNext(const struct LisaMachine *m)
{
    if (!serialFastWaiting(m)) {
        return UINT64_MAX;
    }
    return m->serialb_fast_due > m->cycles ? m->serialb_fast_due - m->cycles : serialFastGap(m);
}

/* 15 December 2026: the owner, "W[e] need to fix using the ARM CPU stopping the 68K". A call used to keep the
 * 68000 from its interrupts for as long as the ARM ran, so the pointer, the keys and the clock stood still. The
 * host now runs a program's call in slices (lisa.native.slice, psmac_native.c) and sets it aside between them;
 * the board puts the program's PC back on its instruction, so that the 68000 takes what interrupts are waiting
 * and runs the instruction again, and then goes on with the call (native_more) instead of making a new one. The
 * ARM's time is counted as the 68000's, so that the Lisa's own time (its VIA timers, the vertical retrace, the
 * clock) keeps up with the real one through a long call. Lisa OS switches processes only when one waits, so the
 * other programs still wait for the call; the Lisa's interrupts do not. */

/* the ARM's time as the 68000's: the CPU's cycles for us microseconds, at most a second's */
static void nativeCharge(struct LisaMachine *m, uint32_t us)
{
    if (us > 1000000u) {
        us = 1000000u;
    }
    m->native_charge += (uint64_t)us * LISA_CPU_HZ / 1000000u * m->speed16 / 16;
}

/* the call set aside is not to be gone on with */
static void nativeForget(struct LisaMachine *m)
{
    if (m->native_parked && m->native_more != 0) {
        m->native_more(m, 0);
    }
    m->native_parked = 0;
}

/* a call's end, or the end of a slice (status LISA_NATIVE_SLICED: the instruction at pc runs again) */
static int nativeDone(struct LisaMachine *m, uint32_t at, uint32_t pc, uint8_t *block, int status)
{
    nativeCharge(m, m->native_us);
    if (status == LISA_NATIVE_SLICED) {
        if (block != m->native_parked_block) {
            memcpy(m->native_parked_block, block, LISA_NATIVE_BLOCK);
        }
        m->native_parked = 1;
        m->native_parked_at = at;
        m->native_parked_pc = pc;
        m->native_slices++;
        m68k_set_reg(M68K_REG_PC, pc);
    } else {
        m->native_parked = 0;
        lisaGuestCopy(m, at, block, LISA_NATIVE_BLOCK, 1);
    }
    m68k_end_timeslice();       /* the host's time went by: let it look */
    return status;
}

/* the native call (lisa_board.h): the block at A0 to the host and back; the block's status, or LISA_NATIVE_SLICED
 * when the host set the call aside */
static int nativeCall(struct LisaMachine *m)
{
    uint32_t at = m68k_get_reg(NULL, M68K_REG_A0);
    uint32_t pc = m68k_get_reg(NULL, M68K_REG_PPC);
    uint8_t block[LISA_NATIVE_BLOCK];
    uint32_t offset;
    int status;
    unsigned op;

    m->native_us = 0;
    if (m->native_parked) {
        if (at == m->native_parked_at && pc == m->native_parked_pc) {
            status = m->native_more(m, m->native_parked_block);
            return nativeDone(m, at, pc, m->native_parked_block, status);
        }
        nativeForget(m);        /* the program went elsewhere (its process ended, say): that call is over */
    }
    if (!lisaGuestSpan(m, at, sizeof(block), 1, &offset) || !lisaGuestCopy(m, at, block, sizeof(block), 0)) {
        return LISA_NATIVE_BAD_BLOCK;
    }
    m->native_calls++;
    op = (unsigned)block[NB_OP] << 8 | block[NB_OP + 1];
    if (m->card_service && op == NB_OP_LOAD && blockLong(block + NB_ARG0) == LISACARD_ROM) {
        lisaCardStop(m);        /* a tool takes the card from the host's copy (lisacard.h) */
    }
    if (m->card_service && op != NB_OP_LOAD && op != 0 && blockLong(block + NB_HANDLE) == m->card_handle) {
        status = NB_HANDLE_E;   /* the host's card is not a Lisa program's to call */
        blockWord(block + NB_STATUS, (uint32_t)status);
    } else {
        status = nativeRun(m, block, 1);
    }
    return nativeDone(m, at, pc, block, status);
}

/* ---------------- the colour plane (lisa_board.h, LISA_CALL_COLOUR) ---------------- */

/* the first sixteen colours (lisa_board.h): LisaGraf's eight, shown as a colour Macintosh showed them, then the
 * other eight of its sixteen */
static const uint32_t colourFirst[16] = {
    0xffffff,   /* white */
    0x000000,   /* black */
    0xfcf305,   /* yellow */
    0xf20884,   /* magenta */
    0xdd0806,   /* red */
    0x02abea,   /* cyan */
    0x1fb714,   /* green */
    0x0000d4,   /* blue */
    0xff6403,   /* orange */
    0x4600a5,   /* purple */
    0x006411,   /* dark green */
    0x562c05,   /* brown */
    0x90713a,   /* tan */
    0xc0c0c0,   /* light grey */
    0x808080,   /* grey */
    0x404040    /* dark grey */
};

/* the palette as a reset leaves it */
static void colourPaletteDefault(struct LisaMachine *m)
{
    for (unsigned i = 0; i < 16; i++) {
        m->colour_rgb[i] = colourFirst[i];
    }
    for (unsigned i = 0; i < 216; i++) {
        m->colour_rgb[LISA_COLOUR_CUBE + i] = (i / 36) * 0x330000u + (i / 6 % 6) * 0x3300u + (i % 6) * 0x33u;
    }
    for (unsigned i = 0; i < 24; i++) {
        m->colour_rgb[LISA_COLOUR_GREYS + i] = (8u + 10u * i) * 0x010101u;
    }
}

/* every line's count raised, after the pairs were written, for another core that draws them */
static void colourAllRows(struct LisaMachine *m)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (unsigned y = 0; y < LISA_COLOUR_ROWS; y++) {
        m->colour_rows[y]++;
    }
}

/* the plane for the screen there is now: every pixel black on white, the bits as they are */
static void colourStart(struct LisaMachine *m)
{
    int width = 0;
    int height = 0;
    const uint8_t *screen = lisaScreen(m, &width, &height);
    uint32_t pixels = (uint32_t)width * (uint32_t)height;

    if (pixels > LISA_COLOUR_PIXELS || (uint32_t)height > LISA_COLOUR_ROWS) {
        m->colour_on = 0;       /* no screen can be this large (lisaSetDesktop); black and white then */
        return;
    }
    for (uint32_t i = 0; i < pixels; i++) {
        m->colour_plane[i] = LISA_COLOUR_PLAIN;
    }
    memcpy(m->colour_last, screen, pixels / 8);
    memset(m->colour_kept_on, 0, pixels / 8);
    memset(m->colour_moved, 0, pixels / 8);
    memset(m->colour_src, 0, pixels / 8);
    memset(m->colour_under_on, 0, pixels / 8);
    memset(m->colour_held, 0, pixels / 8);
    m->colour_any_kept = 0;
    m->colour_following = 0;
    m->colour_move_at = 0;
    m->colour_bx0 = 1;
    m->colour_bx1 = 0;
    m->colour_screen = screen;
    m->colour_w = width;
    m->colour_h = height;
    m->colour_vint = m->video.next_vint;
    m->colour_on = 1;
    colourAllRows(m);
}

/* Lisa OS draws the pointer into the screen itself (it has no other), and puts back what was under it when it
 * moves: a pixel the pointer passes over changes twice. Given the default pair each time, a colour would be wiped
 * off wherever the pointer went. So changes made while the pair is the default that lie inside at most two boxes
 * of a pointer's size (16 by 16 pixels, the old place and the new) leave the pairs as they are; anything larger
 * is drawing, and takes the pair. A character typed or a caret blinking is as small, and keeps the pairs under it
 * too. */
#define COLOUR_POINTER 16

struct ColourBox {
    int x0, x1, y0, y1;
};

/* the box a change of x0..x1 on line y joins, or a new one; 0 when it fits in neither of two */
static int colourBoxAdd(struct ColourBox *box, int *boxes, int x0, int x1, int y)
{
    for (int n = 0; n < *boxes; n++) {
        int a = box[n].x0 < x0 ? box[n].x0 : x0;
        int b = box[n].x1 > x1 ? box[n].x1 : x1;
        int c = box[n].y0 < y ? box[n].y0 : y;
        int d = box[n].y1 > y ? box[n].y1 : y;

        if (b - a < COLOUR_POINTER && d - c < COLOUR_POINTER) {
            box[n].x0 = a;
            box[n].x1 = b;
            box[n].y0 = c;
            box[n].y1 = d;
            return 1;
        }
    }
    if (*boxes == 2 || x1 - x0 >= COLOUR_POINTER) {
        return 0;
    }
    box[*boxes].x0 = x0;
    box[*boxes].x1 = x1;
    box[*boxes].y0 = y;
    box[*boxes].y1 = y;
    (*boxes)++;
    return 1;
}

/* 1 when every change since the last scan is within a pointer's two boxes. A line's changes are taken as runs:
 * changes less than a pointer's width apart belong to one run. */
static int colourPointerOnly(const struct LisaMachine *m, const uint8_t *screen, uint32_t line, uint32_t height)
{
    struct ColourBox box[2];
    int boxes = 0;

    for (uint32_t y = 0; y < height; y++) {
        const uint8_t *bits = screen + y * line;
        const uint8_t *was = m->colour_last + y * line;
        int x0 = -1;
        int x1 = -1;

        if (memcmp(bits, was, line) == 0) {
            continue;
        }
        for (uint32_t i = 0; i < line; i++) {
            uint8_t diff = (uint8_t)(bits[i] ^ was[i]);
            int first, last;

            if (diff == 0) {
                continue;
            }
            first = (int)(i * 8 + (unsigned)__builtin_clz((unsigned)diff << 24));
            last = (int)(i * 8 + 7 - (unsigned)__builtin_ctz(diff));
            if (x0 >= 0 && first - x1 > COLOUR_POINTER) {
                if (!colourBoxAdd(box, &boxes, x0, x1, (int)y)) {
                    return 0;
                }
                x0 = -1;
            }
            if (x0 < 0) {
                x0 = first;
            }
            x1 = last;
        }
        if (!colourBoxAdd(box, &boxes, x0, x1, (int)y)) {
            return 0;
        }
    }
    return 1;
}

/* The pointer again: LisaGraf hides it while a program draws and shows it again after, in the program's own
 * time, so a pointer that moved meanwhile is drawn at its new place with whatever pair the program has set, and
 * its old place given back with it, among the program's own drawing. So when the mouse has moved since the last
 * scan, the changes are gathered into boxes (runs on a line less than a pointer's width apart, joined to a box
 * on the line above that they touch), and a box no bigger than two pointers each way, the old place and the new
 * overlapping, keeps the pairs under it. "Since" is a tenth of a second since the last mouse report: the report
 * reaches Lisa OS and the pointer the screen a little after it is sent, often after the next scan. What a program draws as small as that while the mouse moves (a figure
 * of a clock's time) keeps the pair it had: at worst a scan's worth of a small change in its old colour. */
#define COLOUR_BOXES 128       /* (32 until 15 December 2026: a window's icons redrawn at once are more) */

/* the boxes of the changes since the last scan; how many, or -1 when there are too many to say */
static int colourBoxes(const struct LisaMachine *m, const uint8_t *screen, uint32_t line, uint32_t height,
                       struct ColourBox *box)
{
    int boxes = 0;

    for (uint32_t y = 0; y < height; y++) {
        const uint8_t *bits = screen + y * line;
        const uint8_t *was = m->colour_last + y * line;
        int x0 = -1;
        int x1 = -1;

        if (memcmp(bits, was, line) == 0) {
            continue;
        }
        for (uint32_t i = 0; i <= line; i++) {
            uint8_t diff = i < line ? (uint8_t)(bits[i] ^ was[i]) : 0;
            int first = 0, last = 0, n;

            if (i < line && diff == 0) {
                continue;
            }
            if (i < line) {
                first = (int)(i * 8 + (unsigned)__builtin_clz((unsigned)diff << 24));
                last = (int)(i * 8 + 7 - (unsigned)__builtin_ctz(diff));
            }
            if (x0 >= 0 && (i == line || first - x1 > COLOUR_POINTER)) {
                /* the run x0..x1 on line y: into a box it touches, or a new one */
                for (n = 0; n < boxes; n++) {
                    if (box[n].y1 >= (int)y - 1 && box[n].x0 <= x1 + COLOUR_POINTER && x0 <= box[n].x1 + COLOUR_POINTER) {
                        box[n].x0 = box[n].x0 < x0 ? box[n].x0 : x0;
                        box[n].x1 = box[n].x1 > x1 ? box[n].x1 : x1;
                        box[n].y1 = (int)y;
                        break;
                    }
                }
                if (n == boxes) {
                    if (boxes == COLOUR_BOXES) {
                        return -1;
                    }
                    box[n].x0 = x0;
                    box[n].x1 = x1;
                    box[n].y0 = (int)y;
                    box[n].y1 = (int)y;
                    boxes++;
                }
                x0 = -1;
            }
            if (i < line) {
                if (x0 < 0) {
                    x0 = first;
                }
                x1 = last;
            }
        }
    }
    return boxes;
}

/* 1 when pixel x, y is in one of the boxes the size of a pointer */
static int colourInPointer(const struct ColourBox *box, int boxes, int x, int y)
{
    for (int n = 0; n < boxes; n++) {
        if (x >= box[n].x0 && x <= box[n].x1 && y >= box[n].y0 && y <= box[n].y1
            && box[n].x1 - box[n].x0 < 2 * COLOUR_POINTER && box[n].y1 - box[n].y0 < 2 * COLOUR_POINTER) {
            return 1;
        }
    }
    return 0;
}

/* how many of the boxes are the size of a pointer. Later on 15 December 2026: a window dragged while the mouse
 * moves came out in pieces of that size too (its title bar's stripes, where the bits under them had been the
 * same), and the pieces kept the colours of the picture they now covered. The pointer makes two, its old place
 * and its new: more than that is drawing, and none keeps its pairs. */
static int colourPointerBoxes(const struct ColourBox *box, int boxes)
{
    int small = 0;

    for (int n = 0; n < boxes; n++) {
        if (box[n].x1 - box[n].x0 < 2 * COLOUR_POINTER && box[n].y1 - box[n].y0 < 2 * COLOUR_POINTER) {
            small++;
        }
    }
    return small;
}

/* Later on 15 December 2026, the owner: "I can use an app with colour but if I move the window it drops back to
 * its original black and white", and the desktop's icons were black and white again after a menu had been pulled
 * down over them. The pairs belong to the screen's places, not to what is drawn there: Lisa OS moves a window by
 * copying its bits, and a menu puts back the bits it covered, both under the default pair, so what came back came
 * back black on white. So the pair a pixel loses to black-and-white drawing is kept, with the pixel's bit then
 * (colourKeep), and at a scan under the default pair each large change is looked at in tiles of 8 by 8 pixels
 * (colourFollow). A tile whose kept pixels all have their kept bits again gets their pairs back: a menu gone. Only
 * pixels kept while the mouse button was down count (colour_held): Lisa OS pulls a menu down and drags a window's
 * outline with the button held, and a program that rubs out its own picture and draws it again in black and white
 * (the Colours tool's Draw in Colour turned off) does so with the button up, bit for bit what it was. A tile that is, bit for bit, the last scan's picture somewhere else gets the
 * pairs from there: a window moved. Where else is found by looking for a few tiles of the change among the places
 * where the colours are. A tile counts only when it changed and has black and white in it (or, put back, when at
 * least four held pixels came back to their kept bits, two of them black), at least four must count for a move, and tiles that merely agree
 * join only tiles that count, so that a plain white area agreeing with another is not taken for a move. */
#define COLOUR_SEEDS 4          /* tiles that must count before a move is believed */
#define COLOUR_ANCHORS 12       /* tiles of a change looked for elsewhere */
#define COLOUR_CANDIDATES 6     /* moves tried for one change */

static inline int colourBit(const uint8_t *bits, uint32_t line, int x, int y)
{
    return (bits[(uint32_t)y * line + ((uint32_t)x >> 3)] >> (7 - (x & 7))) & 1;
}

static inline void colourBitSet(uint8_t *bits, uint32_t line, int x, int y, int v)
{
    uint8_t *b = &bits[(uint32_t)y * line + ((uint32_t)x >> 3)];
    uint8_t mask = (uint8_t)(0x80u >> (x & 7));

    *b = v ? (uint8_t)(*b | mask) : (uint8_t)(*b & ~mask);
}

/* the 8 pixels from x on line y */
static inline unsigned colourByte(const uint8_t *bits, uint32_t line, int x, int y)
{
    const uint8_t *row = bits + (uint32_t)y * line;
    unsigned i = (unsigned)x >> 3;
    unsigned s = (unsigned)x & 7;
    unsigned v = (unsigned)row[i] << s;

    if (s != 0 && i + 1 < line) {
        v |= (unsigned)row[i + 1] >> (8 - s);
    }
    return v & 0xffu;
}

/* pixel x, y's kept pair has gone (put back, or it was a moved window's): the one under it, if any, is kept now */
static void colourPop(struct LisaMachine *m, uint32_t line, int width, int x, int y)
{
    uint32_t at = (uint32_t)y * (uint32_t)width + (uint32_t)x;

    if (!colourBit(m->colour_under_on, line, x, y)) {
        colourBitSet(m->colour_kept_on, line, x, y, 0);
        return;
    }
    m->colour_kept[at] = m->colour_under[at];
    colourBitSet(m->colour_kept_bits, line, x, y, colourBit(m->colour_under_bits, line, x, y));
    colourBitSet(m->colour_held, line, x, y, 0);
    colourBitSet(m->colour_kept_on, line, x, y, 1);
    colourBitSet(m->colour_under_on, line, x, y, 0);
}

/* the pair pixel x, y is losing, and its bit then. A pixel that has a kept pair already keeps that one under the
 * new one, once: an icon a colour program drew over, and black and white over the program's colours */
static void colourKeep(struct LisaMachine *m, uint32_t line, int width, int x, int y, uint16_t pair, int bit)
{
    uint32_t at = (uint32_t)y * (uint32_t)width + (uint32_t)x;

    if (colourBit(m->colour_src, line, x, y)) {
        colourBitSet(m->colour_src, line, x, y, 0);
        if (colourBit(m->colour_under_on, line, x, y)) {
            colourPop(m, line, width, x, y);
        }
        return;                 /* a window moved away from here: its old picture is not something under */
    }
    if (colourBit(m->colour_kept_on, line, x, y) && !colourBit(m->colour_under_on, line, x, y)) {
        m->colour_under[at] = m->colour_kept[at];
        colourBitSet(m->colour_under_bits, line, x, y, colourBit(m->colour_kept_bits, line, x, y));
        colourBitSet(m->colour_under_on, line, x, y, 1);
    }
    m->colour_kept[at] = pair;
    colourBitSet(m->colour_kept_on, line, x, y, 1);
    colourBitSet(m->colour_kept_bits, line, x, y, bit);
    colourBitSet(m->colour_held, line, x, y, m->cops.mouse_down);
    m->colour_any_kept = 1;
}

/* where pairs other than the default may be, made to take in x0..x1, y0..y1 */
static void colourWiden(struct LisaMachine *m, int x0, int y0, int x1, int y1)
{
    if (m->colour_bx0 > m->colour_bx1) {
        m->colour_bx0 = x0;
        m->colour_bx1 = x1;
        m->colour_by0 = y0;
        m->colour_by1 = y1;
        return;
    }
    m->colour_bx0 = x0 < m->colour_bx0 ? x0 : m->colour_bx0;
    m->colour_bx1 = x1 > m->colour_bx1 ? x1 : m->colour_bx1;
    m->colour_by0 = y0 < m->colour_by0 ? y0 : m->colour_by0;
    m->colour_by1 = y1 > m->colour_by1 ? y1 : m->colour_by1;
}

struct ColourTile {
    int rows;
    int changed;        /* pixels changed since the last scan */
    int black;          /* black pixels now */
    int kept;           /* (put back) kept pixels */
    int back;           /* (put back) kept pixels that changed since the last scan to their kept bits */
    int back_black;     /* (put back) those of them that are black */
};

/* tile tx, ty as it is: its lines, its changed pixels and its black ones */
static void colourTileLook(const struct LisaMachine *m, const uint8_t *screen, uint32_t line, int height, int tx,
                           int ty, struct ColourTile *t)
{
    memset(t, 0, sizeof(*t));
    for (int r = 0; r < 8 && ty * 8 + r < height; r++) {
        uint32_t at = (uint32_t)(ty * 8 + r) * line + (uint32_t)tx;

        t->rows++;
        t->changed += __builtin_popcount((unsigned)(screen[at] ^ m->colour_last[at]));
        t->black += __builtin_popcount(screen[at]);
    }
}

/* 1 when tile tx, ty is the last scan's picture moved by dx, dy (a pixel there that has a kept bit may agree with
 * that instead), or, for 0, 0, when its kept pixels all have their kept bits */
static int colourTileTest(const struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width, int height,
                          int tx, int ty, int dx, int dy, struct ColourTile *t)
{
    colourTileLook(m, screen, line, height, tx, ty, t);
    for (int r = 0; r < t->rows; r++) {
        int y = ty * 8 + r;
        uint32_t at = (uint32_t)y * line + (uint32_t)tx;
        unsigned now = screen[at];
        unsigned was = m->colour_last[at];

        if (dx == 0 && dy == 0) {
            unsigned on = m->colour_kept_on[at] & m->colour_held[at];
            unsigned bits = m->colour_kept_bits[at];

            if ((now ^ bits) & on) {
                return 0;
            }
            t->kept += __builtin_popcount(on);
            t->back += __builtin_popcount((now ^ was) & on);
            t->back_black += __builtin_popcount((now ^ was) & on & now);
        } else {
            int sx = tx * 8 - dx;
            int sy = y - dy;
            unsigned diff;

            if (sx < 0 || sx + 7 >= width || sy < 0 || sy >= height) {
                return 0;
            }
            diff = now ^ colourByte(m->colour_last, line, sx, sy);
            for (int b = 0; diff != 0 && b < 8; b++) {
                if ((diff & (0x80u >> b))
                    && (!colourBit(m->colour_kept_on, line, sx + b, sy)
                        || colourBit(m->colour_kept_bits, line, sx + b, sy) != (int)((now >> (7 - b)) & 1))) {
                    return 0;
                }
            }
        }
    }
    return t->rows > 0;
}

/* a tile that counts, and one that may join those that do. moved: 0 put back, 1 a move, 2 the move followed in
 * the last scans, which needs less: a line of small text that has moved with it */
static int colourTileCounts(const struct ColourTile *t, int moved)
{
    if (moved == 2) {
        return t->changed >= 4;
    }
    if (moved) {
        return t->changed >= 20 && t->black >= 4 && t->rows * 8 - t->black >= 4;
    }
    return t->back >= 4 && t->back_black >= 2;   /* white alone coming back can be any white background */
}

static int colourTileJoins(const struct ColourTile *t, int moved)
{
    return moved || (t->changed > 0 && t->kept > 0);
}

/* 16 December 2026: the owner, "screen redraws etc seem way way slower now compared to before we had colour".
 * colourFind below looked at every pixel of the box round the colours, and with coloured icons in two corners of
 * a 1440 by 720 desktop that box is the whole screen: a scan with a large change cost 32 ms on a PC (180 ms
 * while a window moved), and every retrace of a redraw is such a scan, on the core that runs the 68000. A
 * picture without colours carries none when it moves, so the places looked at now are the 8 by 8 blocks that
 * can hold a pair other than the default: the tiles that hold one, and the blocks starting up to 7 pixels
 * above or to the left of them. This makes the tiles' map, once a scan, from the pairs in the box */
static void colourColoured(struct LisaMachine *m, int width, int height)
{
    int tw = (width + 7) / 8;
    int th = (height + 7) / 8;
    uint8_t *map = m->colour_tiles;     /* colourFollowBox's, free while colourFind runs: tiles of the box */
    uint64_t plain = LISA_COLOUR_PLAIN * 0x0001000100010001ull;
    int tx0 = m->colour_bx0 < 0 ? 0 : m->colour_bx0 >> 3;
    int tx1 = m->colour_bx1 >> 3 < tw - 1 ? m->colour_bx1 >> 3 : tw - 1;
    int ty0 = m->colour_by0 < 0 ? 0 : m->colour_by0 >> 3;
    int ty1 = m->colour_by1 >> 3 < th - 1 ? m->colour_by1 >> 3 : th - 1;
    uint32_t n = 0;

    if (m->colour_coloured_scan == m->colour_scans) {
        return;
    }
    m->colour_coloured_scan = m->colour_scans;
    m->colour_coloured_n = 0;
    if (m->colour_bx0 > m->colour_bx1) {
        return;
    }
    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            int any = 0;

            for (int y = ty * 8; y < ty * 8 + 8 && y < height && !any; y++) {
                const uint16_t *pairs = m->colour_plane + (uint32_t)y * (uint32_t)width + (uint32_t)tx * 8u;
                uint64_t a, b;

                memcpy(&a, pairs, 8);   /* the width is whole words: a tile's 8 pixels are on the line */
                memcpy(&b, pairs + 4, 8);
                any = a != plain || b != plain;
            }
            map[(ty - ty0) * (tx1 - tx0 + 1) + (tx - tx0)] = (uint8_t)any;
        }
    }
    /* a block starting in a tile reaches into the tiles to its right and below: the coloured tiles and those
     * above, to the left and above to the left of them */
    for (int ty = ty0 > 0 ? ty0 - 1 : 0; ty <= ty1; ty++) {
        for (int tx = tx0 > 0 ? tx0 - 1 : 0; tx <= tx1; tx++) {
            int any = 0;

            for (int v = ty; v <= ty + 1 && !any; v++) {
                for (int u = tx; u <= tx + 1 && !any; u++) {
                    any = v >= ty0 && v <= ty1 && u >= tx0 && u <= tx1
                          && map[(v - ty0) * (tx1 - tx0 + 1) + (u - tx0)];
                }
            }
            if (any) {
                m->colour_coloured[n++] = (uint16_t)(ty * tw + tx);
            }
        }
    }
    m->colour_coloured_n = n;
}

/* the places, among where the colours are, where tile tx, ty's picture was at the last scan: how many (up to max,
 * or max + 1 for more), and the first max of them */
static int colourFind(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width, int height,
                      int tx, int ty, int *fx, int *fy, int max)
{
    int tw = (width + 7) / 8;
    unsigned a[8];
    int x0 = m->colour_bx0 - 7 < 0 ? 0 : m->colour_bx0 - 7;
    int y0 = m->colour_by0 - 7 < 0 ? 0 : m->colour_by0 - 7;
    int x1 = m->colour_bx1 > width - 8 ? width - 8 : m->colour_bx1;
    int y1 = m->colour_by1 > height - 8 ? height - 8 : m->colour_by1;
    int found = 0;

    if (ty * 8 + 8 > height) {
        return 0;
    }
    for (int r = 0; r < 8; r++) {
        a[r] = screen[(uint32_t)(ty * 8 + r) * line + (uint32_t)tx];
    }
    colourColoured(m, width, height);
    for (uint32_t k = 0; k < m->colour_coloured_n; k++) {
        int tile = m->colour_coloured[k];

        for (int y = tile / tw * 8; y < tile / tw * 8 + 8; y++) {
            for (int x = tile % tw * 8; x < tile % tw * 8 + 8; x++) {
                int r;

                if (y < y0 || y > y1 || x < x0 || x > x1 || colourByte(m->colour_last, line, x, y) != a[0]) {
                    continue;
                }
                for (r = 1; r < 8 && colourByte(m->colour_last, line, x, y + r) == a[r]; r++) {
                }
                if (r < 8) {
                    continue;
                }
                if (found == max) {
                    return max + 1;
                }
                fx[found] = x;
                fy[found] = y;
                found++;
            }
        }
    }
    return found;
}

/* 16 December 2026: the owner, with a photograph, "Moving a window caused this ... Left rem[n]ants behind": the
 * Clock dragged off the Aurora68 window left its face's cream in patches over that window's white. The pixels a
 * move leaves (src) went black and white only when they changed: the window underneath, drawn again, is white
 * where the face was white, and those pixels kept the face's pair. Nothing says what colour they should have
 * instead (taking back what was under them gave wrong colours before), so when the move is over, a moved
 * window's pixels that nothing has drawn on since are black and white, as changed ones are (colourKeep) */
static void colourVacate(struct LisaMachine *m, uint32_t line, int width, int height)
{
    for (int y = 0; y < height; y++) {
        uint8_t *src = m->colour_src + (uint32_t)y * line;
        uint16_t *pairs = m->colour_plane + (uint32_t)y * (uint32_t)width;
        int changed = 0;

        for (uint32_t i = 0; i < line; i++) {
            if (src[i] == 0) {
                continue;
            }
            for (int e = 0; e < 8; e++) {
                int x = (int)(i * 8u) + e;

                if (!(src[i] & (0x80u >> e))) {
                    continue;
                }
                if (colourBit(m->colour_under_on, line, x, y)) {
                    colourPop(m, line, width, x, y);
                }
                if (pairs[x] != LISA_COLOUR_PLAIN) {
                    pairs[x] = LISA_COLOUR_PLAIN;
                    changed = 1;
                }
            }
            src[i] = 0;
        }
        if (changed) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
            m->colour_rows[y]++;
        }
    }
}

/* the tiles taken (3 in the map) given their pairs: put back (0, 0) or from dx, dy away. The lines are gone
 * through in the order that reads each place before it is written, as memmove does */
static void colourFollowApply(struct LisaMachine *m, uint32_t line, int width, int height, int tx0, int ty0, int tw,
                              int th, int dx, int dy)
{
    uint8_t *map = m->colour_tiles;
    int backwards = dy == 0 && dx > 0;
    int moving = dx != 0 || dy != 0;

    if (moving && (m->colour_move_at == 0 || m->cycles - m->colour_move_at >= LISA_CPU_HZ / 2
                   || dx != m->colour_move_dx || dy != m->colour_move_dy)) {
        colourVacate(m, line, width, height);   /* another move */
    }

    for (int k = 0; k < th * 8; k++) {
        int r = dy > 0 ? th * 8 - 1 - k : k;
        int y = ty0 * 8 + r;
        int changed = 0;

        if (y >= height) {
            continue;
        }
        for (int j = 0; j < tw; j++) {
            int c = backwards ? tw - 1 - j : j;

            if ((map[(r >> 3) * tw + c] & 0x7f) != 3) {
                continue;
            }
            for (int e = 0; e < 8; e++) {
                int x = (tx0 + c) * 8 + (backwards ? 7 - e : e);
                uint32_t at = (uint32_t)y * (uint32_t)width + (uint32_t)x;
                uint16_t pair;

                if (x >= width) {
                    continue;
                }
                if (dx == 0 && dy == 0) {
                    if (!colourBit(m->colour_kept_on, line, x, y) || !colourBit(m->colour_held, line, x, y)) {
                        continue;
                    }
                    pair = m->colour_kept[at];
                } else {
                    int sx = x - dx;
                    int sy = y - dy;
                    uint32_t from = (uint32_t)sy * (uint32_t)width + (uint32_t)sx;

                    pair = m->colour_plane[from];
                    colourBitSet(m->colour_src, line, sx, sy, 1);
                    if (colourBit(m->colour_src, line, x, y)) {
                        colourBitSet(m->colour_src, line, x, y, 0);     /* the window over itself */
                    } else if (!colourBit(m->colour_kept_on, line, x, y) && m->colour_plane[at] != LISA_COLOUR_PLAIN) {
                        colourKeep(m, line, width, x, y, m->colour_plane[at], colourBit(m->colour_last, line, x, y));
                    }
                }
                if (!moving) {
                    colourPop(m, line, width, x, y);
                    colourBitSet(m->colour_src, line, x, y, 0);         /* what was under, not the window */
                }
                colourBitSet(m->colour_moved, line, x, y, 1);
                if (m->colour_plane[at] != pair) {
                    m->colour_plane[at] = pair;
                    changed = 1;
                }
            }
        }
        if (changed) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
            m->colour_rows[y]++;
        }
    }
    for (int i = 0; i < tw * th; i++) {
        if ((map[i] & 0x7f) == 3) {
            map[i] |= 0x80;     /* taken: no other move for it */
        }
    }
    if (dx != 0 || dy != 0) {
        colourWiden(m, tx0 * 8, ty0 * 8, (tx0 + tw) * 8 - 1, (ty0 + th) * 8 - 1);
        m->colour_move_dx = dx;
        m->colour_move_dy = dy;
        m->colour_move_at = m->cycles;
    }
    m->colour_following = 1;
    m->colour_follows++;
}

/* 1 when the change in box b can be something put back: it has held kept pixels, and all but one in fifty of them
 * have their kept bits. A program drawing something else where its colours were has many that do not, and nothing in
 * the box is put back then, not even where its new picture happens to agree with the old (a white background,
 * the same word in the same place) */
static int colourAllBack(const struct LisaMachine *m, const uint8_t *screen, uint32_t line, const struct ColourBox *b)
{
    int kept = 0;
    int wrong = 0;

    if (!m->colour_any_kept) {
        return 0;
    }
    for (int y = b->y0; y <= b->y1; y++) {
        for (int x = b->x0 & ~7; x <= b->x1; x += 8) {
            uint32_t at = (uint32_t)y * line + ((uint32_t)x >> 3);
            unsigned on = m->colour_kept_on[at] & m->colour_held[at];

            if (on != 0) {
                kept += __builtin_popcount(on);
                wrong += __builtin_popcount((screen[at] ^ m->colour_kept_bits[at]) & on);
            }
        }
    }
    return kept >= 8 && wrong * 50 <= kept;
}

/* the changed pixels of box b that a window moved away from: what it had kept over what was under it goes */
static void colourSettle(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width,
                         const struct ColourBox *b)
{
    for (int y = b->y0; y <= b->y1; y++) {
        for (int x = b->x0 & ~7; x <= b->x1; x += 8) {
            uint32_t at = (uint32_t)y * line + ((uint32_t)x >> 3);
            unsigned settle = (unsigned)(screen[at] ^ m->colour_last[at]) & m->colour_src[at];

            for (int e = 0; settle != 0 && e < 8; e++) {
                if (settle & (0x80u >> e)) {
                    colourBitSet(m->colour_src, line, x + e, y, 0);
                    if (colourBit(m->colour_under_on, line, x + e, y)) {
                        colourPop(m, line, width, x + e, y);
                    }
                }
            }
        }
    }
}

/* pixels x0..x1 of line y: given back their kept pairs where their bits are their kept bits, when every kept pixel
 * of the run has (a program drawing a pattern where its solid colours were brings back only some, and its
 * pattern is no put-back: the black-and-white Colours window, later on 15 December 2026) */
static void colourUndoRun(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width, int y, int x0, int x1)
{
    int changed = 0;

    for (int x = x0; x <= x1; x++) {
        if (colourBit(m->colour_kept_on, line, x, y) && colourBit(m->colour_held, line, x, y)
            && colourBit(m->colour_kept_bits, line, x, y) != colourBit(screen, line, x, y)) {
            return;
        }
    }
    for (int x = x0; x <= x1; x++) {
        uint32_t at = (uint32_t)y * (uint32_t)width + (uint32_t)x;

        if (!colourBit(m->colour_kept_on, line, x, y) || !colourBit(m->colour_held, line, x, y)
            || colourBit(m->colour_kept_bits, line, x, y) != colourBit(screen, line, x, y)) {
            continue;
        }
        if (m->colour_plane[at] != m->colour_kept[at]) {
            m->colour_plane[at] = m->colour_kept[at];
            changed = 1;
        }
        colourPop(m, line, width, x, y);
        colourBitSet(m->colour_src, line, x, y, 0);
        colourBitSet(m->colour_moved, line, x, y, 1);
    }
    if (changed) {
        __atomic_thread_fence(__ATOMIC_RELEASE);
        m->colour_rows[y]++;
        m->colour_following = 1;
    }
}

/* Later on 15 December 2026: what is undone exactly. Lisa OS drags a window as a dotted outline, drawn and
 * rubbed out again by inverting, and a menu puts back the bits it saved: each line's run of changes in which
 * every pixel went back to its held kept bit, and one of them to black (white alone coming back is no sign), is
 * given its kept pairs, however thin. Runs are changes less than a tile apart */
static void colourUndo(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width,
                       const struct ColourBox *b)
{
    if (!m->colour_any_kept) {
        return;
    }
    for (int y = b->y0; y <= b->y1; y++) {
        int x0 = -1, x1 = -1, undo = 0, black = 0;

        for (int x = b->x0; x <= b->x1 + 9; x++) {
            int diff = x <= b->x1 && colourBit(screen, line, x, y) != colourBit(m->colour_last, line, x, y);

            if (diff) {
                int back = colourBit(m->colour_kept_on, line, x, y) && colourBit(m->colour_held, line, x, y)
                           && colourBit(m->colour_kept_bits, line, x, y) == colourBit(screen, line, x, y)
                           && !colourBit(m->colour_moved, line, x, y);

                if (x0 < 0) {
                    x0 = x;
                    undo = 1;
                    black = 0;
                }
                x1 = x;
                undo &= back;
                black |= back && colourBit(screen, line, x, y);
            } else if (x0 >= 0 && x - x1 > 8) {
                if (undo && black) {
                    colourUndoRun(m, screen, line, width, y, x0, x1);
                }
                x0 = -1;
            }
        }
    }
}

/* one change: put back, then (not for a small one, which may be the pointer) the moves its tiles suggest, the
 * likeliest first */
static void colourFollowBox(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width, int height,
                            const struct ColourBox *b, int small)
{
    int tx0 = b->x0 >> 3, tx1 = b->x1 >> 3, ty0 = b->y0 >> 3, ty1 = b->y1 >> 3;
    int tw = tx1 - tx0 + 1, th = ty1 - ty0 + 1;
    uint8_t *map = m->colour_tiles;
    uint16_t *queue = m->colour_queue;
    int cx[COLOUR_CANDIDATES + 1], cy[COLOUR_CANDIDATES + 1], votes[COLOUR_CANDIDATES + 1];
    int candidates = 1;

    colourSettle(m, screen, line, width, b);
    colourUndo(m, screen, line, width, b);
    if (tw * th > (int)LISA_COLOUR_TILES) {
        return;
    }
    memset(map, 0, (size_t)(tw * th));
    cx[0] = 0;
    cy[0] = 0;
    votes[0] = 0;
    if (!small && m->colour_move_at != 0 && m->cycles - m->colour_move_at < LISA_CPU_HZ / 2) {
        cx[1] = m->colour_move_dx;      /* Lisa OS copies a window a band of lines at a time, over several scans */
        cy[1] = m->colour_move_dy;
        votes[1] = 1000;
        candidates = 2;
    }
    /* 16 December 2026: Lisa OS moves windows, and scrolls, for a hand on the mouse button; a program drawing
     * with the button up (an update, typing) is not looked for elsewhere, which costs most */
    if (!small && m->colour_bx0 <= m->colour_bx1
        && (m->colour_button || m->cycles - m->colour_button_at < LISA_CPU_HZ)) {
        struct ColourTile t;
        int counting = 0;

        for (int i = 0; i < tw * th; i++) {
            colourTileLook(m, screen, line, height, tx0 + i % tw, ty0 + i / tw, &t);
            counting += t.rows == 8 && colourTileCounts(&t, 1);
        }
        for (int i = 0, n = 0, step = counting / COLOUR_ANCHORS + 1; i < tw * th && counting > 0; i++) {
            int fx[3], fy[3], found;

            colourTileLook(m, screen, line, height, tx0 + i % tw, ty0 + i / tw, &t);
            if (t.rows != 8 || !colourTileCounts(&t, 1) || n++ % step != 0) {
                continue;
            }
            /* 16 December 2026: a tile that is the last scan's picture moved as the move being followed votes
             * for it without a search (a moved window's tiles mostly agree). Not for a move found in this scan:
             * a wrong one found first, a stripe of a title bar matching itself a few dots along, took the votes
             * of the tiles it also fitted, and the windows of the window-move run lost colour */
            if (candidates > 1 && votes[1] >= 1000) {
                struct ColourTile u;

                if (colourTileTest(m, screen, line, width, height, tx0 + i % tw, ty0 + i / tw, cx[1], cy[1], &u)) {
                    votes[1]++;
                    continue;
                }
            }
            if (m->colour_finds >= COLOUR_ANCHORS) {
                continue;       /* the scan's searches are spent (lisa_board.h, colour_finds) */
            }
            m->colour_finds++;
            found = colourFind(m, screen, line, width, height, tx0 + i % tw, ty0 + i / tw, fx, fy, 3);
            for (int f = 0; f < found && found <= 3; f++) {
                int dx = (tx0 + i % tw) * 8 - fx[f];
                int dy = (ty0 + i / tw) * 8 - fy[f];
                int c;

                if (dx == 0 && dy == 0) {
                    continue;
                }
                for (c = 1; c < candidates && (cx[c] != dx || cy[c] != dy); c++) {
                }
                if (c < candidates) {
                    votes[c]++;
                } else if (candidates <= COLOUR_CANDIDATES) {
                    cx[c] = dx;
                    cy[c] = dy;
                    votes[c] = 1;
                    candidates++;
                }
            }
        }
        for (int c = 1; c < candidates; c++) {      /* the most votes first */
            for (int d = c + 1; d < candidates; d++) {
                if (votes[d] > votes[c]) {
                    int v = votes[c], x = cx[c], y = cy[c];

                    votes[c] = votes[d];
                    cx[c] = cx[d];
                    cy[c] = cy[d];
                    votes[d] = v;
                    cx[d] = x;
                    cy[d] = y;
                }
            }
        }
    }
    for (int c = colourAllBack(m, screen, line, b) ? 0 : 1; c < candidates; c++) {
        int moved = c == 0 ? 0 : votes[c] >= 1000 ? 2 : 1;
        int seeds = 0;
        int queued = 0;

        if (moved == 1 && votes[c] < (votes[1] >= 1000 ? 3 : 2)) {
            continue;           /* one anchor alone can be chance; during a move, a second move needs more */
        }

        for (int i = 0; i < tw * th; i++) {
            struct ColourTile t;

            if (map[i] & 0x80) {
                continue;
            }
            if (!colourTileTest(m, screen, line, width, height, tx0 + i % tw, ty0 + i / tw, cx[c], cy[c], &t)) {
                map[i] = 1;
            } else if (colourTileCounts(&t, moved)) {
                map[i] = 3;
                queue[queued++] = (uint16_t)i;
                seeds++;
            } else {
                map[i] = colourTileJoins(&t, moved) ? 2 : 1;
            }
        }
        if (seeds < (moved == 1 ? COLOUR_SEEDS : 1)) {
            continue;
        }
        for (int q = 0; q < queued; q++) {          /* tiles that agree join the tiles that count, side by side */
            int i = queue[q];
            int near[4] = { i % tw > 0 ? i - 1 : -1, i % tw < tw - 1 ? i + 1 : -1, i - tw, i + tw };

            for (int n = 0; n < 4; n++) {
                if (near[n] >= 0 && near[n] < tw * th && map[near[n]] == 2) {
                    map[near[n]] = 3;
                    queue[queued++] = (uint16_t)near[n];
                }
            }
        }
        colourFollowApply(m, line, width, height, tx0, ty0, tw, th, cx[c], cy[c]);
    }
}

/* the changes of a scan under the default pair, followed (above) */
static void colourFollow(struct LisaMachine *m, const uint8_t *screen, uint32_t line, int width, int height,
                         const struct ColourBox *box, int found)
{
    if (!m->colour_any_kept && m->colour_bx0 > m->colour_bx1) {
        return;                 /* no colour anywhere yet */
    }
    for (int n = 0; n < found; n++) {
        colourFollowBox(m, screen, line, width, height, &box[n],
                        box[n].x1 - box[n].x0 < 2 * COLOUR_POINTER && box[n].y1 - box[n].y0 < 2 * COLOUR_POINTER);
    }
}

/* after the scan: the pixels colourFollow gave pairs are like the others again */
static void colourFollowDone(struct LisaMachine *m, uint32_t line, const struct ColourBox *box, int found)
{
    for (int n = 0; n < found; n++) {
        int a = box[n].x0 >> 3;
        int b = box[n].x1 >> 3;

        for (int y = box[n].y0 & ~7; y <= (box[n].y1 | 7) && y < m->colour_h; y++) {
            memset(m->colour_moved + (uint32_t)y * line + (uint32_t)a, 0, (size_t)(b - a + 1));
        }
    }
    m->colour_following = 0;
}

/* Later still on 15 December 2026: the Mandelbrot in colour leaves every pixel of its picture black, and its
 * window, dragged a little way over its own picture, came out with its title bar's black stripes in the
 * picture's colours: a pixel black before and black after has not changed, so it kept the pair it had. Menus
 * and windows drawn over a colour picture did the same. So under the default pair a change larger than a
 * pointer gives the default pair to every pixel of each of its lines from the first pixel that changed on the
 * line to the last, changed or not: what the window manager and other programs draw is black and white
 * throughout. At first it was the whole box; then the Colours tool's three rings, a blue oval erased over a red
 * and a green one, showed a black rectangle where the box went past the oval: a shape that is not a rectangle
 * takes only its own lines' extent. Under any other pair only the changed pixels take it, as before, so that a
 * program's coloured shape does not colour what lies around it. */
static void colourWholeBoxes(struct LisaMachine *m, const uint8_t *screen, uint32_t line,
                             const struct ColourBox *box, int found, int pointers, uint32_t width)
{
    for (int n = 0; n < found; n++) {
        if (box[n].x1 - box[n].x0 < 2 * COLOUR_POINTER && box[n].y1 - box[n].y0 < 2 * COLOUR_POINTER) {
            continue;
        }
        for (int y = box[n].y0; y <= box[n].y1; y++) {
            const uint8_t *bits = screen + (uint32_t)y * line;
            const uint8_t *was = m->colour_last + (uint32_t)y * line;
            uint16_t *pairs = m->colour_plane + (uint32_t)y * width;
            int first = -1, last = -1;
            int changed = 0;

            for (int x = box[n].x0; x <= box[n].x1; x++) {
                if ((bits[x >> 3] ^ was[x >> 3]) & (0x80u >> (x & 7))) {
                    first = first < 0 ? x : first;
                    last = x;
                }
            }
            for (int x = first; first >= 0 && x <= last; x++) {
                if (pairs[x] != LISA_COLOUR_PLAIN && (pointers == 0 || !colourInPointer(box, pointers, x, y))
                    && !(m->colour_following && colourBit(m->colour_moved, line, x, y))) {
                    colourKeep(m, line, (int)width, x, y, pairs[x], colourBit(m->colour_last, line, x, y));
                    pairs[x] = LISA_COLOUR_PLAIN;
                    changed = 1;
                }
            }
            if (changed) {
                __atomic_thread_fence(__ATOMIC_RELEASE);
                m->colour_rows[y]++;
            }
        }
    }
}

/* the pixels that changed since the last scan given the pair set now. A line whose bits are as they were costs
 * one memcmp; the Lisa's own screen is 364 lines of 90 bytes, so a scan of a still screen is 32 KiB compared. */
static void colourScan(struct LisaMachine *m)
{
    int width = 0;
    int height = 0;
    const uint8_t *screen = lisaScreen(m, &width, &height);
    uint32_t line = (uint32_t)width / 8;
    uint16_t pair = m->colour_in_int ? LISA_COLOUR_PLAIN : m->colour_pair;
    int keep;
    int cx0 = width, cx1 = -1, cy0 = height, cy1 = -1;  /* where pairs other than the default went */
    struct ColourBox box[COLOUR_BOXES];
    int boxes = 0;      /* those of the pointer, kept */
    int found = 0;
    int moved;

    if (screen != m->colour_screen || width != m->colour_w || height != m->colour_h) {
        colourStart(m);
        return;
    }
    if (m->colour_exact) {
        return;                 /* level 12: LisaGraf says what it draws (colourDraw) */
    }
    m->colour_scans++;
    m->colour_finds = 0;
    if (m->colour_move_at != 0 && m->cycles - m->colour_move_at >= LISA_CPU_HZ / 2) {
        colourVacate(m, line, width, height);   /* the move is over */
        m->colour_move_at = 0;
    }
    if (m->cops.mouse_down != m->colour_button) {
        m->colour_button = m->cops.mouse_down;
        m->colour_button_at = m->cycles;
    }
    keep = pair == LISA_COLOUR_PLAIN && colourPointerOnly(m, screen, line, (uint32_t)height);
    if (m->cops.mouse_reports != m->colour_mouse) {
        m->colour_mouse = m->cops.mouse_reports;
        m->colour_mouse_at = m->cycles;
    }
    /* (level 10: not while the program says the pointer is hidden, lisa_board.h, LISA_CALL_COLOUR_HIDDEN) */
    moved = m->colour_mouse_at != 0 && m->cycles - m->colour_mouse_at < LISA_CPU_HZ / 10
            && !(m->colour_hidden && !m->colour_in_int);
    if (!keep && (moved || pair == LISA_COLOUR_PLAIN)) {
        found = colourBoxes(m, screen, line, (uint32_t)height, box);
        found = found < 0 ? 0 : found;
        if (moved && colourPointerBoxes(box, found) <= 2) {
            boxes = found;
        }
    }
    if (pair == LISA_COLOUR_PLAIN && found > 0) {
        colourFollow(m, screen, line, width, height, box, found);
    }
    if (pair == LISA_COLOUR_PLAIN) {
        colourWholeBoxes(m, screen, line, box, found, boxes, (uint32_t)width);
    }
    for (uint32_t y = 0; y < (uint32_t)height; y++) {
        const uint8_t *bits = screen + y * line;
        uint8_t *was = m->colour_last + y * line;
        uint16_t *pairs = m->colour_plane + y * (uint32_t)width;
        int changed = 0;

        if (memcmp(bits, was, line) == 0) {
            continue;
        }
        if (keep) {
            memcpy(was, bits, line);
            continue;
        }
        for (uint32_t i = 0; i < line; i++) {
            uint8_t diff = (uint8_t)(bits[i] ^ was[i]);

            if (diff == 0) {
                continue;
            }
            if (m->colour_following) {
                diff &= (uint8_t)~m->colour_moved[y * line + i];
            }
            if (pair != LISA_COLOUR_PLAIN) {
                m->colour_src[y * line + i] &= (uint8_t)~diff;         /* drawn on again */
            }
            for (unsigned b = 0; b < 8; b++) {
                int x = (int)(i * 8 + b);

                if ((diff & (0x80u >> b)) && pairs[x] != pair
                    && (boxes == 0 || !colourInPointer(box, boxes, x, (int)y))) {
                    if (pair == LISA_COLOUR_PLAIN) {
                        colourKeep(m, line, width, x, (int)y, pairs[x], (was[i] >> (7 - b)) & 1);
                    } else {
                        cx0 = x < cx0 ? x : cx0;
                        cx1 = x > cx1 ? x : cx1;
                        cy0 = (int)y < cy0 ? (int)y : cy0;
                        cy1 = (int)y;
                    }
                    pairs[x] = pair;
                    changed = 1;
                }
            }
            was[i] = bits[i];
        }
        if (changed) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
            m->colour_rows[y]++;
        }
    }
    if (cx1 >= 0) {
        colourWiden(m, cx0, cy0, cx1, cy1);
    }
    if (m->colour_following) {
        colourFollowDone(m, line, box, found);
    }
}

/* The pointer is Lisa OS's, drawn by its hardware library from the mouse's interrupts (LIBHW's cursor tracking):
 * a program that has set a pair cannot be drawing while an interrupt is served. The first Clock in colour showed
 * why that matters: the pointer, moved across its window while it drew its second hand, left marks in the face's
 * colour, its pixels having changed while the Clock's pair was set. So when an interrupt is taken while a pair
 * other than the default is set, what changed so far is given that pair, and what changes until the RTE that
 * brings the supervisor stack back to where it was is looked at as if the pair were the default (the pointer
 * keeps the pairs under it; anything larger is black on white). An interrupt that does not come back that way
 * (Lisa OS may run another process after it) is ended at the next call or retrace, the same way. Interrupts within
 * one are part of it. */
static void colourInterruptEnd(struct LisaMachine *m)
{
    colourScan(m);              /* as the default pair (colour_in_int) */
    m->colour_in_int = 0;
}

/* Later on 15 December 2026: the owner's Pi showed the Colours tool's yellow in the outline of a window being
 * dragged and across a line of the Disk window. An interrupt after which Lisa OS ran another process was ended
 * after 2 ms or at the next retrace scan, and the pair given back while the other process drew; a retrace within
 * the 2 ms even scanned with the pair. Now the pair stays set aside until the return from the interrupt brings
 * back the process it was taken from, both its supervisor stack pointer and its user stack, as the MMU places that
 * in memory (two processes can have their stacks at the same logical address, not at the same physical one), or
 * until the next colour call or the end of the lease. */
static uint32_t colourProcess(struct LisaMachine *m)
{
    uint32_t at = 0;

    if (lisaMmuTranslate(&m->mmu, m68k_get_reg(NULL, M68K_REG_USP), 0, 0, &at) != LISA_TO_RAM) {
        return 0xffffffffu;
    }
    return at;
}

static void colourInterrupt(struct LisaMachine *m)
{
    if (m->colour_in_int || m->colour_pair == LISA_COLOUR_PLAIN) {
        return;
    }
    colourScan(m);
    m->colour_in_int = 1;
    m->colour_int_sp = m68k_get_reg(NULL, M68K_REG_ISP);
    m->colour_int_proc = colourProcess(m);
    m->colour_int_at = m->cycles;
}

/* RTE (lisaInit puts it in the opcode's place, as the probe): the interrupt's end, when it is */
static void (*return_from_exception)(void);

static void returnInstruction(void)
{
    struct LisaMachine *m = cur;

    return_from_exception();
    if (m != 0 && m->colour_in_int && m68k_get_reg(NULL, M68K_REG_ISP) == m->colour_int_sp
        && colourProcess(m) == m->colour_int_proc) {
        colourInterruptEnd(m);
    }
}

/* at a retrace, from lisaRun: a scan, and a pair other than the default given up when its time is over */
static void colourRetrace(struct LisaMachine *m)
{
    if (m->video.next_vint == m->colour_vint) {
        return;
    }
    m->colour_vint = m->video.next_vint;
    colourScan(m);
    if (m->colour_pair != LISA_COLOUR_PLAIN && m->cycles >= m->colour_until) {
        m->colour_pair = LISA_COLOUR_PLAIN;
        m->colour_hidden = 0;
        m->colour_in_int = 0;
    }
}

/* the colour calls: 1 taken, 0 not. LISA_CALL_COLOUR's pair (codes 0 to 15 in two nibbles) is made wide */
static int colourCall(struct LisaMachine *m, uint32_t value, int wide)
{
    uint16_t pair;

    m->colour_calls++;
    if (!m->colour_offered || (value & (wide ? ~0xffffu : ~0xffu)) != 0) {
        return 0;
    }
    if (m->colour_off) {
        return 1;               /* level 11: switched off; the program goes on in black and white */
    }
    pair = wide ? (uint16_t)value : LISA_COLOUR_WIDE(value & 15u, value >> 4);
    if (!m->colour_on) {
        if (pair == LISA_COLOUR_PLAIN) {
            return 1;           /* black on white, as everything is so far */
        }
        colourStart(m);
        if (!m->colour_on) {
            return 0;
        }
    } else if (m->colour_in_int) {
        colourInterruptEnd(m);  /* an interrupt that did not come back to where it was taken: it ends here */
    } else {
        colourScan(m);          /* what changed so far, in the pair it was drawn with */
    }
    m->colour_pair = pair;
    m->colour_until = m->cycles + (uint64_t)LISA_COLOUR_LEASE * LISA_CPU_HZ;
    if (pair == LISA_COLOUR_PLAIN) {
        m->colour_hidden = 0;   /* level 10: the program shows the pointer again after this */
    }
    return 1;
}

/* level 10: the pointer hidden by the program (lisa_board.h, LISA_CALL_COLOUR_HIDDEN); 1 taken, 0 not. What
 * changed before the call is scanned first, under the rules that held while it was drawn. */
static int colourHidden(struct LisaMachine *m, uint32_t value)
{
    m->colour_calls++;
    if (!m->colour_offered || value > 1) {
        return 0;
    }
    if (value == 0) {
        m->colour_hidden = 0;
        return 1;
    }
    if (m->colour_off) {
        return 1;               /* level 11: as colourCall */
    }
    if (!m->colour_on || m->colour_pair == LISA_COLOUR_PLAIN) {
        return 0;
    }
    if (m->colour_in_int) {
        colourInterruptEnd(m);
    } else {
        colourScan(m);
    }
    m->colour_hidden = 1;
    return 1;
}

/* level 9: a colour of the palette set; 1 taken, 0 not (not offered, or one of LisaGraf's eight) */
static int colourPalette(struct LisaMachine *m, uint32_t value)
{
    unsigned i = value >> 24;

    m->colour_calls++;
    if (!m->colour_offered || i < 8) {
        return 0;
    }
    if (m->colour_rgb[i] != (value & 0xffffffu)) {
        m->colour_rgb[i] = value & 0xffffffu;
        if (m->colour_on) {
            colourAllRows(m);   /* every pixel of that colour is drawn again */
        }
    }
    return 1;
}

/* level 11: colour switched off (D1 0) or on again (D1 1) for the whole machine (lisa_board.h,
 * LISA_CALL_COLOUR_ON); 1 taken, 0 not. The plane is put away as at a reset: colour_on cleared first (the screen's
 * core reads it, lisaColourPlane), then every row counted as changed, so that the whole screen is drawn again in
 * black and white. */
static int colourSwitch(struct LisaMachine *m, uint32_t value)
{
    m->colour_calls++;
    if (!m->colour_offered || value > 1) {
        return 0;
    }
    if (value == 1) {
        m->colour_off = 0;
        return 1;
    }
    m->colour_off = 1;
    m->colour_exact = 0;
    m->colour_depth = 0;
    memset(m->colour_stash, 0, sizeof(m->colour_stash));
    m->colour_pool = 0;
    m->colour_pair = LISA_COLOUR_PLAIN;
    m->colour_hidden = 0;
    m->colour_in_int = 0;
    m->colour_move_at = 0;
    if (m->colour_on) {
        __atomic_store_n(&m->colour_on, 0, __ATOMIC_RELEASE);
        colourAllRows(m);
    }
    m->colour_screen = 0;
    return 1;
}

/* ---------------- 16 December 2026, level 12: what LisaGraf draws (lisa_board.h, LISA_CALL_COLOUR_DRAW) ----------------
 *
 * The owner, after the pairs had been guessed from screen changes for two days: "Copies are still messed up. I think
 * you need to go deep into the display manager and implement colour fully". Every change LisaGraf makes to a bitmap
 * goes through RgnBlt, StretchBits, DrawArc or DrawLine (BitBlt is called only by RgnBlt; CopyBits, the text, the
 * rectangles, the regions, ScrollRect, a window's move and a menu's saved bits all come to the first two). With
 * colour-lib.edits each tells the board when it begins and ends, with its parameters, so the plane need not guess:
 * the pixels a call covers, the region it is clipped to, where a copy comes from and the pair it draws in are all
 * known. The screen's bits from before the call are kept where it can draw (colour_last, in the screen's layout)
 * for the modes that keep what was there, and a bitmap off the screen gets pairs of its own (a stash, in
 * colour_under) when colour is copied or drawn into it, so that a menu's saved bits give back the colours under
 * the menu. The scratch the scans used is free while the plane is exact: colour_kept holds a copy's source pairs,
 * colour_src the regions' words, colour_queue the inversion points, colour_tiles a line's mask, kept_bits and
 * under_bits a bitmap's bits before and after. */
#define COLOUR_RGN_WORDS 16384u         /* a region is at most 32,767 bytes */
#define COLOUR_RGN_POINTS 2048u         /* inversion points on a line, at most; past that, the region's box */
#define COLOUR_ACROSS 4096              /* pixels across a call's clip, at most */
#define COLOUR_BITMAP_BYTES LISA_DESKTOP_MAX_BYTES     /* a bitmap off the screen that can have pairs */
#define COLOUR_DRAW_STALE (LISA_CPU_HZ / 4u)          /* a call not ended in this time never will be */

static inline int16_t colourBe16(const uint8_t *p)
{
    return (int16_t)(p[0] << 8 | p[1]);
}

static inline uint32_t colourBe32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* a rectangle (top, left, bottom, right) cut down to another */
static void colourSect(int16_t *r, int top, int left, int bottom, int right)
{
    r[0] = (int16_t)(r[0] > top ? r[0] : top);
    r[1] = (int16_t)(r[1] > left ? r[1] : left);
    r[2] = (int16_t)(r[2] < bottom ? r[2] : bottom);
    r[3] = (int16_t)(r[3] < right ? r[3] : right);
}

static inline int colourEmpty(const int16_t *r)
{
    return r[0] >= r[2] || r[1] >= r[3];
}

/* LisaGraf's eight colours (fgColor, bkColor: whiteColor 30 ... blueColor 409) as the palette's codes, and the
 * palette's own (LISA_COLOUR_INK) */
static unsigned colourInk(uint32_t ink, unsigned otherwise)
{
    static const uint16_t inks[8] = { 30, 33, 69, 137, 205, 273, 341, 409 };

    if ((ink & LISA_COLOUR_INK_MASK) == LISA_COLOUR_INK(0)) {
        return (ink >> 8) & 0xffu;
    }
    for (unsigned i = 0; i < 8; i++) {
        if (ink == inks[i]) {
            return i;
        }
    }
    return otherwise;
}

/* the bits of a bitmap off the screen, hashed a page at a time as the MMU places them; 0 when not all in RAM */
static uint32_t colourHash(struct LisaMachine *m, uint32_t base, uint32_t bytes)
{
    uint32_t h = 2166136261u;
    uint32_t offset;

    for (uint32_t done = 0; done < bytes;) {
        uint32_t part = 512 - ((base + done) & 511);

        part = part > bytes - done ? bytes - done : part;
        if (!lisaGuestSpan(m, base + done, part, 0, &offset)) {
            return 0;
        }
        for (uint32_t i = 0; i < part; i++) {
            h = (h ^ m->ram[offset + i]) * 16777619u;
        }
        done += part;
    }
    return h | 1u;
}

static uint32_t colourBitsBytes(const struct LisaColourBits *b)
{
    return (uint32_t)b->row_bytes * (uint32_t)(b->bottom - b->top);
}

/* the stash kept for a bitmap, if its bits are as they were left; one whose bits changed otherwise is let go */
static int colourStashFind(struct LisaMachine *m, const struct LisaColourBits *b)
{
    for (int i = 0; i < LISA_COLOUR_STASHES; i++) {
        struct LisaColourStash *s = &m->colour_stash[i];

        if (s->used && s->phys == b->phys && s->row_bytes == b->row_bytes && s->top == b->top &&
                s->left == b->left && s->bottom == b->bottom && s->right == b->right) {
            if (colourHash(m, b->base, colourBitsBytes(b)) != s->hash) {
                s->used = 0;
                return -1;
            }
            return i;
        }
    }
    return -1;
}

/* the stashes in use moved down to the pool's start, in the order they were made */
static void colourStashCompact(struct LisaMachine *m)
{
    uint32_t to = 0;
    uint32_t from = 0;

    for (;;) {
        int next = -1;

        for (int i = 0; i < LISA_COLOUR_STASHES; i++) {
            const struct LisaColourStash *s = &m->colour_stash[i];

            if (s->used && s->pool >= from && (next < 0 || s->pool < m->colour_stash[next].pool)) {
                next = i;
            }
        }
        if (next < 0) {
            break;
        }
        struct LisaColourStash *s = &m->colour_stash[next];
        uint32_t pairs = (uint32_t)(s->right - s->left) * (uint32_t)(s->bottom - s->top);

        from = s->pool + 1;
        memmove(m->colour_under + to, m->colour_under + s->pool, pairs * sizeof(uint16_t));
        s->pool = to;
        to += pairs;
    }
    m->colour_pool = to;
}

/* a new stash, every pair black on white; when the pool is full every stash is let go first */
static int colourStashNew(struct LisaMachine *m, const struct LisaColourBits *b)
{
    uint32_t pairs = (uint32_t)(b->right - b->left) * (uint32_t)(b->bottom - b->top);
    int free = -1;
    int any = 0;

    if (colourBitsBytes(b) > COLOUR_BITMAP_BYTES || pairs > LISA_COLOUR_PIXELS) {
        return -1;
    }
    for (int i = 0; i < LISA_COLOUR_STASHES; i++) {
        any |= m->colour_stash[i].used;
        if (!m->colour_stash[i].used && free < 0) {
            free = i;
        }
    }
    if (!any) {
        m->colour_pool = 0;
    }
    if (free < 0) {             /* the oldest goes */
        free = 0;
        for (int i = 1; i < LISA_COLOUR_STASHES; i++) {
            free = m->colour_stash[i].pool < m->colour_stash[free].pool ? i : free;
        }
        m->colour_stash[free].used = 0;
    }
    if (LISA_COLOUR_PIXELS - m->colour_pool < pairs) {
        colourStashCompact(m);
    }
    if (LISA_COLOUR_PIXELS - m->colour_pool < pairs) {
        memset(m->colour_stash, 0, sizeof(m->colour_stash));
        m->colour_pool = 0;
        free = 0;
    }
    struct LisaColourStash *s = &m->colour_stash[free];

    s->phys = b->phys;
    s->row_bytes = b->row_bytes;
    s->top = b->top;
    s->left = b->left;
    s->bottom = b->bottom;
    s->right = b->right;
    s->pool = m->colour_pool;
    s->used = 1;
    m->colour_pool += pairs;
    for (uint32_t i = 0; i < pairs; i++) {
        m->colour_under[s->pool + i] = LISA_COLOUR_PLAIN;
    }
    return free;
}

/* a BitMap record (baseAddr, rowBytes, bounds) at `at`: 0 when it cannot be read */
static int colourBitsRead(struct LisaMachine *m, uint32_t at, struct LisaColourBits *b)
{
    uint8_t r[14];
    uint32_t offset;
    int width = 0;
    int height = 0;
    const uint8_t *screen = lisaScreen(m, &width, &height);
    uint32_t line = (uint32_t)width / 8;
    uint32_t sbase = (uint32_t)(screen - m->ram);

    if (!lisaGuestCopy(m, at, r, sizeof(r), 0)) {
        return 0;
    }
    b->base = colourBe32(r) & 0xffffffu;
    b->row_bytes = colourBe16(r + 4);
    b->top = colourBe16(r + 6);
    b->left = colourBe16(r + 8);
    b->bottom = colourBe16(r + 10);
    b->right = colourBe16(r + 12);
    b->screen = 0;
    b->stash = -1;
    b->phys = 0xffffffffu;
    if (b->row_bytes <= 0 || b->bottom <= b->top || b->right <= b->left) {
        return 0;
    }
    if (lisaGuestSpan(m, b->base, 1, 0, &offset)) {
        b->phys = offset;
    }
    if (b->phys >= sbase && b->phys - sbase < line * (uint32_t)height && (uint32_t)b->row_bytes == line) {
        b->screen = 1;
        b->x0 = (int16_t)((b->phys - sbase) % line * 8);
        b->y0 = (int16_t)((b->phys - sbase) / line);
    } else if (b->phys != 0xffffffffu) {
        b->stash = (int8_t)colourStashFind(m, b);
    }
    return 1;
}

/* a region's box (handle `h`): 0 when it cannot be read */
static int colourRgnBox(struct LisaMachine *m, uint32_t h, int16_t *box)
{
    uint8_t r[10];
    uint8_t p[4];

    if (!lisaGuestCopy(m, h & 0xffffffu, p, 4, 0) || !lisaGuestCopy(m, colourBe32(p) & 0xffffffu, r, 10, 0)) {
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        box[i] = colourBe16(r + 2 + 2 * i);
    }
    return 1;
}

/* where a call's destination is: the screen's coordinates of a pixel of the destination's */
static inline int colourDstX(const struct LisaColourBits *b, int h)
{
    return b->x0 + h - b->left;
}

static inline int colourDstY(const struct LisaColourBits *b, int v)
{
    return b->y0 + v - b->top;
}

/* the bits from before a call where it can draw: the screen's into colour_last at their places, a bitmap's into
 * colour_kept_bits at the bitmap's own (only for one small enough) */
static int colourSnap(struct LisaMachine *m, struct LisaColourDraw *d)
{
    const struct LisaColourBits *b = &d->dst;
    int width = 0;
    int height = 0;
    const uint8_t *screen = lisaScreen(m, &width, &height);
    uint32_t line = (uint32_t)width / 8;

    if (b->screen) {
        int x0 = colourDstX(b, d->clip[1]) / 8;
        int x1 = (colourDstX(b, d->clip[3]) + 7) / 8;

        for (int v = d->clip[0]; v < d->clip[2]; v++) {
            uint32_t at = (uint32_t)colourDstY(b, v) * line;

            memcpy(m->colour_last + at + x0, screen + at + x0, (size_t)(x1 - x0));
        }
        return 1;
    }
    if (colourBitsBytes(b) > COLOUR_BITMAP_BYTES) {
        return 0;
    }
    for (int v = d->clip[0]; v < d->clip[2]; v++) {
        uint32_t at = (uint32_t)(v - b->top) * (uint32_t)b->row_bytes;
        uint32_t x0 = (uint32_t)(d->clip[1] - b->left) / 8;
        uint32_t x1 = (uint32_t)(d->clip[3] - b->left + 7) / 8;

        if (!lisaGuestCopy(m, b->base + at + x0, m->colour_kept_bits + at + x0, x1 - x0, 0)) {
            return 0;
        }
    }
    return 2;
}

/* a region's words read into colour_src (slot i), in the host's order, with its walk started */
struct ColourRgn {
    const uint16_t *data;
    uint32_t words, next;
    int rect;
    int16_t box[4];
    uint16_t *list, *spare;
    uint32_t points;
};

static int colourRgnLoad(struct LisaMachine *m, uint32_t h, int i, struct ColourRgn *r)
{
    uint8_t p[4];
    uint8_t head[10];
    uint32_t at;
    int size;
    uint16_t *words = (uint16_t *)(void *)m->colour_src + (uint32_t)i * COLOUR_RGN_WORDS;
    uint8_t *raw = (uint8_t *)words;

    if (!lisaGuestCopy(m, h & 0xffffffu, p, 4, 0)) {
        return 0;
    }
    at = colourBe32(p) & 0xffffffu;
    if (!lisaGuestCopy(m, at, head, 10, 0)) {
        return 0;
    }
    size = (uint16_t)colourBe16(head);
    for (int k = 0; k < 4; k++) {
        r->box[k] = colourBe16(head + 2 + 2 * k);
    }
    r->list = m->colour_queue + (uint32_t)i * 2u * COLOUR_RGN_POINTS;
    r->spare = r->list + COLOUR_RGN_POINTS;
    r->points = 0;
    r->next = 0;
    r->data = words;
    r->rect = size <= 10 || size > 32767;
    r->words = 0;
    if (r->rect) {
        return 1;
    }
    r->words = (uint32_t)(size - 10) / 2;
    if (!lisaGuestCopy(m, at + 10, raw, r->words * 2, 0)) {
        return 0;
    }
    for (uint32_t k = 0; k < r->words; k++) {
        words[k] = (uint16_t)(raw[2 * k] << 8 | raw[2 * k + 1]);
    }
    return 1;
}

/* the region's inversion points in force on line v (QuickDraw's format: a line's number, the points where the
 * inside changes from that line on, $7FFF; the lines in order; $7FFF): each line's points are merged in, a point
 * met twice going out */
static void colourRgnTo(struct ColourRgn *r, int v)
{
    while (!r->rect && r->next < r->words && r->data[r->next] != 0x7fffu && (int16_t)r->data[r->next] <= v) {
        uint32_t a = 0;
        uint32_t n = 0;
        uint32_t k = r->next + 1;
        uint16_t *swap;

        while (k < r->words && r->data[k] != 0x7fffu) {
            int16_t x = (int16_t)r->data[k];

            while (a < r->points && (int16_t)r->list[a] < x && n < COLOUR_RGN_POINTS) {
                r->spare[n++] = r->list[a++];
            }
            if (a < r->points && (int16_t)r->list[a] == x) {
                a++;
            } else if (n < COLOUR_RGN_POINTS) {
                r->spare[n++] = (uint16_t)x;
            } else {
                r->rect = 1;        /* too many: its box from here on */
                return;
            }
            k++;
        }
        while (a < r->points && n < COLOUR_RGN_POINTS) {
            r->spare[n++] = r->list[a++];
        }
        if (a < r->points) {
            r->rect = 1;
            return;
        }
        r->next = k + 1;
        swap = r->list;
        r->list = r->spare;
        r->spare = swap;
        r->points = n;
    }
}

/* the inside of region r on line v, ANDed into mask (x0 its first pixel, `across` long) */
static void colourRgnMask(struct ColourRgn *r, int v, uint8_t *mask, uint8_t *tmp, int x0, int across)
{
    if (v < r->box[0] || v >= r->box[2]) {
        memset(mask, 0, (size_t)across);
        return;
    }
    colourRgnTo(r, v);
    memset(tmp, 0, (size_t)across);
    for (uint32_t k = 0; r->rect ? k == 0 : k + 1 < r->points; k += 2) {
        int a = r->rect ? r->box[1] : (int16_t)r->list[k];
        int b = r->rect ? r->box[3] : (int16_t)r->list[k + 1];

        a = a < x0 ? x0 : a;
        b = b > x0 + across ? x0 + across : b;
        if (a < b) {
            memset(tmp + (a - x0), 1, (size_t)(b - a));
        }
    }
    for (int x = 0; x < across; x++) {
        mask[x] &= tmp[x];
    }
}

/* the pairs a copy's source has over its srcRect, into colour_kept (srcRect's width a line): 0 when too large */
static int colourSourcePairs(struct LisaMachine *m, const struct LisaColourDraw *d)
{
    const struct LisaColourBits *s = &d->src;
    int sw = d->src_rect[3] - d->src_rect[1];
    int sh = d->src_rect[2] - d->src_rect[0];
    uint32_t i = 0;

    if (sw <= 0 || sh <= 0 || (uint32_t)sw * (uint32_t)sh > LISA_COLOUR_PIXELS) {
        return 0;
    }
    for (int v = d->src_rect[0]; v < d->src_rect[2]; v++) {
        for (int h = d->src_rect[1]; h < d->src_rect[3]; h++, i++) {
            uint16_t pair = LISA_COLOUR_PLAIN;

            if (v >= s->top && v < s->bottom && h >= s->left && h < s->right) {
                if (s->screen) {
                    int x = colourDstX(s, h);
                    int y = colourDstY(s, v);

                    if (x >= 0 && x < m->colour_w && y >= 0 && y < m->colour_h) {
                        pair = m->colour_plane[(uint32_t)y * (uint32_t)m->colour_w + (uint32_t)x];
                    }
                } else if (s->stash >= 0) {
                    const struct LisaColourStash *st = &m->colour_stash[s->stash];

                    pair = m->colour_under[st->pool + (uint32_t)(v - s->top) * (uint32_t)(s->right - s->left)
                                           + (uint32_t)(h - s->left)];
                }
            }
            m->colour_kept[i] = pair;
        }
    }
    return 1;
}

/* a call ended: the pairs where it drew */
static void colourDrawApply(struct LisaMachine *m, struct LisaColourDraw *d)
{
    struct LisaColourBits *b = &d->dst;
    struct ColourRgn rgn[3];
    int regions = 0;
    int width = 0;
    int height = 0;
    const uint8_t *screen = lisaScreen(m, &width, &height);
    uint32_t line = (uint32_t)width / 8;
    int across = d->clip[3] - d->clip[1];
    uint8_t *mask = m->colour_tiles;
    uint8_t *tmp = m->colour_tiles + COLOUR_ACROSS;
    unsigned type = d->mode & 3u;
    int diff = d->kind >= LISA_DRAW_ARC || type != 0;
    int src = d->src_pairs;
    int sw = d->src_rect[3] - d->src_rect[1];
    int sh = d->src_rect[2] - d->src_rect[0];
    int dw = d->dst_rect[3] - d->dst_rect[1];
    int dh = d->dst_rect[2] - d->dst_rect[0];
    uint16_t *pairs;
    uint32_t pline;
    const uint8_t *after;
    const uint8_t *before;
    uint32_t bline;
    int any = 0;
    int first = -1;
    int last = -1;

    if (diff && d->snap == 0) {
        return;                 /* what was there is not known */
    }
    for (int i = 0; i < 3; i++) {
        if (d->rgn[i] != 0) {
            if (!colourRgnLoad(m, d->rgn[i], regions, &rgn[regions])) {
                return;
            }
            regions++;
        }
    }
    if (src && !colourSourcePairs(m, d)) {
        src = 0;
    }
    if (src && b->stash < 0 && !b->screen) {
        for (uint32_t i = 0; i < (uint32_t)sw * (uint32_t)sh && !any; i++) {
            any = m->colour_kept[i] != LISA_COLOUR_PLAIN;
        }
        if (!any && d->pair == LISA_COLOUR_PLAIN) {
            return;             /* black and white into a bitmap that has no pairs: it still has none */
        }
        any = 0;
    }
    if (b->screen) {
        pairs = m->colour_plane;
        pline = (uint32_t)m->colour_w;
        after = screen;
        before = m->colour_last;
        bline = line;
    } else {
        if (b->stash < 0) {
            b->stash = (int8_t)colourStashNew(m, b);
            if (b->stash < 0) {
                return;
            }
        }
        pairs = m->colour_under + m->colour_stash[b->stash].pool;
        pline = (uint32_t)(b->right - b->left);
        bline = (uint32_t)b->row_bytes;
        before = m->colour_kept_bits;
        after = m->colour_under_bits;
        if (diff) {             /* the bits now, read where the call drew */
            for (int v = d->clip[0]; v < d->clip[2]; v++) {
                uint32_t at = (uint32_t)(v - b->top) * bline;
                uint32_t x0 = (uint32_t)(d->clip[1] - b->left) / 8;
                uint32_t x1 = (uint32_t)(d->clip[3] - b->left + 7) / 8;

                if (!lisaGuestCopy(m, b->base + at + x0, m->colour_under_bits + at + x0, x1 - x0, 0)) {
                    m->colour_stash[b->stash].used = 0;
                    return;
                }
            }
        }
    }
    for (int v = d->clip[0]; v < d->clip[2]; v++) {
        int y = b->screen ? colourDstY(b, v) : v - b->top;
        int changed = 0;

        memset(mask, 1, (size_t)across);
        for (int i = 0; i < regions; i++) {
            colourRgnMask(&rgn[i], v, mask, tmp, d->clip[1], across);
        }
        for (int i = 0; i < across; i++) {
            int h = d->clip[1] + i;
            int x = b->screen ? colourDstX(b, h) : h - b->left;
            uint16_t *p = &pairs[(uint32_t)y * pline + (uint32_t)x];
            uint16_t give = d->pair;
            uint16_t now = *p;
            int b0 = 0;
            int b1 = 0;

            if (!mask[i]) {
                continue;
            }
            if (src) {
                int sx = sw == dw ? h - d->dst_rect[1] : (int)((long)(h - d->dst_rect[1]) * sw / dw);
                int sy = sh == dh ? v - d->dst_rect[0] : (int)((long)(v - d->dst_rect[0]) * sh / dh);

                if (sx >= 0 && sx < sw && sy >= 0 && sy < sh) {
                    give = m->colour_kept[(uint32_t)sy * (uint32_t)sw + (uint32_t)sx];
                }
            }
            if (diff) {
                uint32_t at = (uint32_t)y * bline + (uint32_t)x / 8;
                unsigned bit = 7u - ((unsigned)x & 7u);

                b0 = before[at] >> bit & 1;
                b1 = after[at] >> bit & 1;
            }
            if (!diff) {
                now = give;                                     /* the copy modes: all they cover */
            } else if (d->kind >= LISA_DRAW_ARC && type == 0) {
                now = b0 != b1 ? give : now;                    /* a shape's copy: what it changed */
            } else if (type == 1) {
                now = !b0 && b1 ? (uint16_t)((now & 0xff00u) | (give & 0xffu)) : now;     /* OR: the ink */
            } else if (type == 3) {
                now = b0 && !b1 ? (uint16_t)((now & 0xffu) | (give & 0xff00u)) : now;     /* BIC: the paper */
            } else if (b0 != b1 && d->pair != LISA_COLOUR_PLAIN) {
                now = d->pair;                                  /* XOR, while a pair is set */
            }
            if (now != *p) {
                *p = now;
                changed = 1;
            }
        }
        if (changed) {
            any = 1;
            first = first < 0 ? y : first;
            last = y;
        }
    }
    if (b->screen) {
        if (any) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
            for (int y = first; y <= last; y++) {
                m->colour_rows[y]++;
            }
        }
    } else if (b->stash >= 0) {
        m->colour_stash[b->stash].hash = colourHash(m, b->base, colourBitsBytes(b));
    }
}

/* 17 December 2026: whether any pixel a shape may cover on the screen has a pair other than black on white. A
 * shape drawn in a pattern copy mode changes only some of its pixels, and gives the pair only to those (colour
 * QuickDraw gives it to all of them); where a pair is set or one is under it, the shape is drawn twice (section 89) */
static int colourAnyPair(const struct LisaMachine *m, const struct LisaColourDraw *d)
{
    const struct LisaColourBits *b = &d->dst;

    if (!b->screen) {
        return 0;
    }
    for (int v = d->clip[0]; v < d->clip[2]; v++) {
        const uint16_t *row = m->colour_plane + (uint32_t)colourDstY(b, v) * (uint32_t)m->colour_w;

        for (int h = d->clip[1]; h < d->clip[3]; h++) {
            if (row[colourDstX(b, h)] != LISA_COLOUR_PLAIN) {
                return 1;
            }
        }
    }
    return 0;
}

/* a call begun: 1 when its end is wanted */
static int colourDrawBegin(struct LisaMachine *m, unsigned kind, uint32_t params, uint32_t port)
{
    static const uint8_t sizes[5] = { 0, 34, 30, 20, 8 };
    uint8_t p[34];
    uint8_t g[92];
    int have_port;
    int port_plain = 1;
    uint16_t pair;
    struct LisaColourDraw *d;
    int width = 0;
    int height = 0;
    const uint8_t *screen;

    if (!m->colour_offered || m->colour_off || kind < LISA_DRAW_RGNBLT || kind > LISA_DRAW_LINE) {
        return 0;
    }
    if (m->colour_depth > 0) {
        const struct LisaColourDraw *o = &m->colour_draw[m->colour_depth - 1];

        if (m->cycles - o->at >= COLOUR_DRAW_STALE || m->colour_depth == 2) {
            m->colour_depth = 0;            /* never ended */
        } else if (o->kind == LISA_DRAW_STRETCH) {
            return 0;                       /* StretchBits's own RgnBlt: the outer call covers it */
        } else if (o->kind != LISA_DRAW_LINE) {
            m->colour_depth = 0;
        }
    }
    screen = lisaScreen(m, &width, &height);
    if (!m->colour_on || screen != m->colour_screen || width != m->colour_w || height != m->colour_h) {
        colourStart(m);
        if (!m->colour_on) {
            return 0;
        }
    }
    m->colour_exact = 1;
    params &= 0xffffffu;
    port &= 0xffffffu;
    if (!lisaGuestCopy(m, params, p, sizes[kind], 0)) {
        return 0;
    }
    have_port = lisaGuestCopy(m, port, g, sizeof(g), 0);
    if (!have_port && kind >= LISA_DRAW_ARC) {
        return 0;
    }
    pair = m->colour_in_int ? LISA_COLOUR_PLAIN : m->colour_pair;
    if (have_port && colourBe16(g + 88) == 0) {
        uint16_t inks = LISA_COLOUR_WIDE(colourInk(colourBe32(g + 80), LISA_COLOUR_BLACK),
                                         colourInk(colourBe32(g + 84), LISA_COLOUR_WHITE));

        port_plain = inks == LISA_COLOUR_PLAIN;
        if (pair == LISA_COLOUR_PLAIN) {
            pair = inks;
        }
    }
    d = &m->colour_draw[m->colour_depth];
    memset(d, 0, sizeof(*d));
    d->params = params;
    d->port = port;
    d->kind = (uint8_t)kind;
    d->pair = pair;
    d->src.stash = -1;
    d->dst.stash = -1;
    if (kind <= LISA_DRAW_STRETCH) {
        const uint8_t *q = kind == LISA_DRAW_RGNBLT ? p + 4 : p;       /* RgnBlt has its pattern before mode */
        uint8_t r[8];

        d->mode = (uint8_t)(colourBe16(q + 12) & 15);
        {

            if (!lisaGuestCopy(m, colourBe32(q + 14) & 0xffffffu, r, 8, 0)) {
                return 0;
            }
            for (int i = 0; i < 4; i++) {
                d->dst_rect[i] = colourBe16(r + 2 * i);
            }
            if (!lisaGuestCopy(m, colourBe32(q + 18) & 0xffffffu, r, 8, 0)) {
                return 0;
            }
            for (int i = 0; i < 4; i++) {
                d->src_rect[i] = colourBe16(r + 2 * i);
            }
        }
        if (!colourBitsRead(m, colourBe32(q + 22) & 0xffffffu, &d->dst)) {
            return 0;
        }
        if (d->mode < 8 && !colourBitsRead(m, colourBe32(q + 26) & 0xffffffu, &d->src)) {
            d->src.screen = 0;  /* a source that cannot be read gives no pairs */
            d->src.stash = -1;
        }
        d->rgn[0] = colourBe32(p + 8);
        d->rgn[1] = colourBe32(p + 4);
        d->rgn[2] = colourBe32(p);
        memcpy(d->clip, d->dst_rect, sizeof(d->clip));
        d->src_pairs = d->mode < 8 && port_plain && (d->src.screen || d->src.stash >= 0);
    } else {
        if (!colourBitsRead(m, port + 2, &d->dst)) {
            return 0;
        }
        d->rgn[0] = colourBe32(g + 24);
        d->rgn[1] = colourBe32(g + 28);
        if (kind == LISA_DRAW_ARC) {
            uint8_t r[8];

            d->mode = (uint8_t)(colourBe16(p + 8) & 15);
            if (!lisaGuestCopy(m, colourBe32(p + 16) & 0xffffffu, r, 8, 0)) {
                return 0;
            }
            for (int i = 0; i < 4; i++) {
                d->clip[i] = colourBe16(r + 2 * i);
            }
        } else {
            int v2 = colourBe16(p), h2 = colourBe16(p + 2), v1 = colourBe16(p + 4), h1 = colourBe16(p + 6);

            d->mode = (uint8_t)(colourBe16(g + 56) & 15);
            d->clip[0] = (int16_t)(v1 < v2 ? v1 : v2);
            d->clip[1] = (int16_t)(h1 < h2 ? h1 : h2);
            d->clip[2] = (int16_t)((v1 > v2 ? v1 : v2) + colourBe16(g + 52));
            d->clip[3] = (int16_t)((h1 > h2 ? h1 : h2) + colourBe16(g + 54));
        }
    }
    colourSect(d->clip, d->dst.top, d->dst.left, d->dst.bottom, d->dst.right);
    if (d->dst.screen) {
        colourSect(d->clip, d->dst.top - d->dst.y0, d->dst.left - d->dst.x0, d->dst.top - d->dst.y0 + height,
                   d->dst.left - d->dst.x0 + width);
    } else if (d->dst.stash < 0 && d->pair == LISA_COLOUR_PLAIN && !d->src_pairs) {
        return 0;               /* black and white into a bitmap off the screen that has no pairs */
    }
    for (int i = 0; i < 3; i++) {
        int16_t box[4];

        if (d->rgn[i] == 0) {
            continue;
        }
        if (!colourRgnBox(m, d->rgn[i], box)) {
            return 0;
        }
        colourSect(d->clip, box[0], box[1], box[2], box[3]);
    }
    if (colourEmpty(d->clip) || d->clip[3] - d->clip[1] > COLOUR_ACROSS) {
        return 0;
    }
    if (kind >= LISA_DRAW_ARC || (d->mode & 3) != 0) {
        d->snap = (uint8_t)colourSnap(m, d);
    }
    d->at = m->cycles;
    m->colour_depth++;
    m->colour_draws++;
    if (kind == LISA_DRAW_ARC && d->mode >= 8 && (d->mode & 3) == 0 && d->snap != 0
        && (d->pair != LISA_COLOUR_PLAIN || colourAnyPair(m, d))) {
        return 2;               /* twice: the shape first with its pattern turned over (docs/28 section 89) */
    }
    return 1;
}

/* LisaGraf drew the shape once with its pattern turned over: what is there now is what the call starts from */
static int colourDrawAgain(struct LisaMachine *m, uint32_t params)
{
    params &= 0xffffffu;
    if (m->colour_depth == 0 || m->colour_draw[m->colour_depth - 1].params != params) {
        return 0;
    }
    m->colour_draw[m->colour_depth - 1].snap = (uint8_t)colourSnap(m, &m->colour_draw[m->colour_depth - 1]);
    return 1;
}

/* a call ended (its parameters at `params`, as when it began) */
static int colourDrawEnd(struct LisaMachine *m, uint32_t params)
{
    params &= 0xffffffu;
    for (int k = m->colour_depth - 1; k >= 0; k--) {
        if (m->colour_draw[k].params == params) {
            m->colour_depth = (uint8_t)k;
            if (m->colour_on && m->colour_exact && !m->colour_off) {
                colourDrawApply(m, &m->colour_draw[k]);
            }
            return 1;
        }
    }
    return 0;
}

/* LISA_CALL_COLOUR_DRAW written: D1 kind | phase << 8, A0 the parameters, A1 thePort */
static int colourDraw(struct LisaMachine *m, uint32_t value, uint32_t params, uint32_t port)
{
    unsigned phase = (value >> 8) & 0xffu;

    m->colour_calls++;
    if (phase == 1) {
        return colourDrawBegin(m, value & 0xffu, params, port);
    }
    if (phase == 2) {
        return colourDrawEnd(m, params);
    }
    if (phase == 3) {
        return colourDrawAgain(m, params);
    }
    return 0;
}

/* at a reset: black and white again, until a program sets a pair, and the palette as it was */
static void colourReset(struct LisaMachine *m)
{
    colourPaletteDefault(m);
    m->colour_exact = 0;
    m->colour_depth = 0;
    memset(m->colour_stash, 0, sizeof(m->colour_stash));
    m->colour_pool = 0;
    m->colour_pair = LISA_COLOUR_PLAIN;
    m->colour_hidden = 0;
    m->colour_in_int = 0;
    if (m->colour_on) {
        m->colour_on = 0;
        colourAllRows(m);
    }
    m->colour_screen = 0;
}

int lisaSetColour(struct LisaMachine *m, void *buffer, uint32_t bytes)
{
    uint8_t *b = buffer;

    if (buffer == 0) {
        m->colour_offered = 0;
        m->colour_on = 0;
        m->colour_pair = LISA_COLOUR_PLAIN;
        m->colour_hidden = 0;
        m->colour_plane = 0;
        m->colour_last = 0;
        m->colour_rows = 0;
        return 1;
    }
    if (m->stock || bytes < LISA_COLOUR_BYTES || ((uintptr_t)b & 3) != 0) {
        return 0;
    }
    m->colour_plane = (uint16_t *)(void *)b;
    m->colour_last = b + LISA_COLOUR_PIXELS * 2u;
    m->colour_rows = (uint32_t *)(void *)(b + LISA_COLOUR_PIXELS * 2u + LISA_DESKTOP_MAX_BYTES);
    b += LISA_COLOUR_PIXELS * 2u + LISA_DESKTOP_MAX_BYTES + LISA_COLOUR_ROWS * 4u;
    m->colour_kept = (uint16_t *)(void *)b;
    b += LISA_COLOUR_PIXELS * 2u;
    m->colour_under = (uint16_t *)(void *)b;
    b += LISA_COLOUR_PIXELS * 2u;
    m->colour_kept_on = b;
    m->colour_kept_bits = b + LISA_DESKTOP_MAX_BYTES;
    m->colour_moved = b + LISA_DESKTOP_MAX_BYTES * 2u;
    m->colour_src = b + LISA_DESKTOP_MAX_BYTES * 3u;
    m->colour_under_on = b + LISA_DESKTOP_MAX_BYTES * 4u;
    m->colour_under_bits = b + LISA_DESKTOP_MAX_BYTES * 5u;
    m->colour_held = b + LISA_DESKTOP_MAX_BYTES * 6u;
    m->colour_tiles = b + LISA_DESKTOP_MAX_BYTES * 7u;
    m->colour_queue = (uint16_t *)(void *)(b + LISA_DESKTOP_MAX_BYTES * 7u + LISA_COLOUR_TILES);
    m->colour_coloured = (uint16_t *)(void *)(b + LISA_DESKTOP_MAX_BYTES * 7u + LISA_COLOUR_TILES * 3u);
    memset(m->colour_rows, 0, LISA_COLOUR_ROWS * 4);
    colourPaletteDefault(m);
    m->colour_exact = 0;
    m->colour_depth = 0;
    memset(m->colour_stash, 0, sizeof(m->colour_stash));
    m->colour_pool = 0;
    m->colour_on = 0;
    m->colour_pair = LISA_COLOUR_PLAIN;
    m->colour_hidden = 0;
    m->colour_screen = 0;
    m->colour_offered = 1;
    return 1;
}

const uint16_t *lisaColourPlane(const struct LisaMachine *m, int width, int height)
{
    if (!__atomic_load_n(&m->colour_on, __ATOMIC_ACQUIRE) || m->colour_w != width || m->colour_h != height) {
        return 0;
    }
    return m->colour_plane;
}

const uint32_t *lisaColourPalette(const struct LisaMachine *m)
{
    return m->colour_rgb;
}

uint32_t lisaColourRow(const struct LisaMachine *m, unsigned row)
{
    uint32_t count;

    if (m->colour_rows == 0 || row >= LISA_COLOUR_ROWS) {
        return 0;
    }
    count = __atomic_load_n(&m->colour_rows[row], __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return count;
}

/* Level 13 (lisa_board.h, LISA_CALL_ZONE_RULE): the zone chosen on the Lisa, to the host or from it. Only text a
 * person could have typed goes either way: printable ASCII, the lengths the block has room for. */
static int zoneText(const uint8_t *p, unsigned room, char *out)
{
    unsigned n = p[0];

    if (n >= room) {
        return 0;
    }
    for (unsigned i = 0; i < n; i++) {
        if (p[1 + i] < 0x20 || p[1 + i] > 0x7e) {
            return 0;
        }
        out[i] = (char)p[1 + i];
    }
    out[n] = 0;
    return 1;
}

static void zonePascal(uint8_t *p, unsigned room, const char *text)
{
    unsigned n = 0;

    while (text[n] != 0 && n + 1 < room) {
        p[1 + n] = (uint8_t)text[n];
        n++;
    }
    p[0] = (uint8_t)n;
}

static int zoneRuleCall(struct LisaMachine *m, unsigned set)
{
    uint32_t at = m68k_get_reg(NULL, M68K_REG_A0);
    uint8_t block[LISA_ZONE_BLOCK];
    char name[32], rule[48];
    int r;

    if (m->zone_rule == 0 || set > 1) {
        return 0;
    }
    if (set) {
        if (!lisaGuestCopy(m, at, block, sizeof(block), 0) || !zoneText(block, 32, name) ||
            !zoneText(block + 32, 48, rule) || rule[0] == 0) {
            return 0;
        }
        r = m->zone_rule(m, 1, name, rule);
        return r == 2 ? 2 : (r != 0 ? 1 : 0);
    }
    name[0] = rule[0] = 0;
    if (!m->zone_rule(m, 0, name, rule)) {
        return 0;
    }
    name[31] = rule[47] = 0;
    memset(block, 0, sizeof(block));
    zonePascal(block, 32, name);
    zonePascal(block + 32, 48, rule);
    return lisaGuestCopy(m, at, block, sizeof(block), 1) ? 1 : 0;
}

/* Musashi's callback for a word it has no instruction for: 1 when it was ours and is done */
static int illegalInstruction(int opcode)
{
    struct LisaMachine *m = cur;
    unsigned r;

    if (((unsigned)opcode & 0xffffu) != LISA_CALL_OPCODE || m == 0 || m->stock) {
        return 0;
    }
    r = m68k_get_reg(NULL, M68K_REG_D0) & 0xffffu;
    if (r & LISA_CALL_WRITE) {
        r &= ~LISA_CALL_WRITE;
        if (r == LISA_CALL_SPEED_WANTED) {
            m->speed_asked = m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu;
            m->speed_asks++;
            m68k_end_timeslice();       /* the host looks between calls of lisaRun */
        } else if (r == LISA_CALL_RAM_SPEED || r == LISA_CALL_DISK_SPEED) {
            if (r == LISA_CALL_RAM_SPEED) {
                m->ram_asked = m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu;
                m->pace_waiting |= LISA_PACE_RAM;
            } else {
                m->disk_asked = m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu;
                m->pace_waiting |= LISA_PACE_DISK;
            }
            m->pace_asks++;
            m68k_end_timeslice();
        } else if (r == LISA_CALL_NATIVE) {
            int status = nativeCall(m);

            if (status != LISA_NATIVE_SLICED) {     /* set aside: D0 and A0 stay for the instruction's next run */
                m68k_set_reg(M68K_REG_D0, (uint32_t)status & 0xffffu);
            }
            return 1;
        } else if (r == LISA_CALL_LTCP) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)ltcpCall(m) & 0xffffu);
            m68k_end_timeslice();
            return 1;
        } else if (r == LISA_CALL_FRAME) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)frameCall(m) & 0xffffu);
            return 1;
        } else if (r == LISA_CALL_COLOUR || r == LISA_CALL_COLOURS) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)colourCall(m, m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu,
                                                           r == LISA_CALL_COLOURS));
            return 1;
        } else if (r == LISA_CALL_PALETTE) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)colourPalette(m, m68k_get_reg(NULL, M68K_REG_D1)));
            return 1;
        } else if (r == LISA_CALL_COLOUR_HIDDEN) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)colourHidden(m, m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu));
            return 1;
        } else if (r == LISA_CALL_COLOUR_ON) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)colourSwitch(m, m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu));
            return 1;
        } else if (r == LISA_CALL_ZONE_RULE) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)zoneRuleCall(m, m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu));
            return 1;
        } else if (r == LISA_CALL_COLOUR_DRAW) {
            m68k_set_reg(M68K_REG_D0, (uint32_t)colourDraw(m, m68k_get_reg(NULL, M68K_REG_D1) & 0xffffu,
                                                           m68k_get_reg(NULL, M68K_REG_A0),
                                                           m68k_get_reg(NULL, M68K_REG_A1)));
            return 1;
        }
    }
    m68k_set_reg(M68K_REG_D0, callRegister(m, r));
    return 1;
}

/* The probe (lisa_board.h): EXG D0,D0 does what it always did, and then answers the one value. Musashi keeps a
 * handler for every opcode word in a table; lisaInit puts this one in that word's place and keeps the core's. */
extern void (*m68ki_instruction_jump_table[0x10000])(void);
static void (*exchange_d0_d0)(void);

static void probeInstruction(void)
{
    const struct LisaMachine *m = cur;

    exchange_d0_d0();
    if (m != 0 && !m->stock && m68k_get_reg(NULL, M68K_REG_D0) == LISA_PROBE_ASK) {
        m68k_set_reg(M68K_REG_D0, LISA_PROBE_ANSWER);
    }
}

/* ---------------- the machine ---------------- */

int lisaInit(struct LisaMachine *m, uint8_t *ram, const uint8_t *rom, const uint8_t *io_rom, const uint8_t *vsrom)
{
    memset(m, 0, sizeof(*m));
    m->speed16 = 16;
    m->speed_wanted = 16;
    m->host_busy = LISA_CALL_UNKNOWN;
    m->ram = ram;
    m->ram_size = LISA_RAM_MAX;
    memcpy(m->rom, rom, sizeof(m->rom));
    if (vsrom) {
        memcpy(m->vsrom, vsrom, sizeof(m->vsrom));
        m->have_vsrom = 1;
    }
    lisaMmuInit(&m->mmu);
    lisaVideoInit(&m->video, vsrom);
    m->via_kbd.ctx = m;
    m->via_par.ctx = m;
    m->via_par.port_b_changed = parPortB;
    m->via_par.port_a_read = parPortARead;
    m->via_par.ora_handshake = parHandshake;
    m->via_kbd.port_b_changed = kbdPortB;
    lisaProfileInit(&m->profile);
    lisaViaReset(&m->via_kbd);
    lisaViaReset(&m->via_par);
    lisaCopsInit(&m->cops, &m->via_kbd, LISA_CPU_HZ);
    lisaFdcInit(&m->fdc, io_rom, LISA_CPU_HZ);
    m->bad_parity_address = NO_ADDRESS;
    m->parity_mask = 1;
    cur = m;
    m68k_init();
    m68k_set_illg_instr_callback(illegalInstruction);
    if (m68ki_instruction_jump_table[LISA_PROBE_OPCODE] != probeInstruction) {
        exchange_d0_d0 = m68ki_instruction_jump_table[LISA_PROBE_OPCODE];
        m68ki_instruction_jump_table[LISA_PROBE_OPCODE] = probeInstruction;
    }
    if (m68ki_instruction_jump_table[0x4e73] != returnInstruction) {
        return_from_exception = m68ki_instruction_jump_table[0x4e73];
        m68ki_instruction_jump_table[0x4e73] = returnInstruction;
    }
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    return 0;
}

static void ramPace(struct LisaMachine *m);

/* with more than 2 MiB the MMU decodes the top byte of an address (lisa_mmu.h), so the CPU core must pass it on;
 * after every m68k_set_cpu_type, which sets 24 bits for the 68000 and 68010 */
static void addressBits(const struct LisaMachine *m)
{
    if (m->ram_size > LISA_RAM_MAX) {
        m68k_set_address_mask(0xffffffffu);
    }
}

int lisaSetRamSize(struct LisaMachine *m, unsigned megabytes)
{
    if (megabytes < LISA_RAM_MAX >> 20 || megabytes > LISA_RAM_LIMIT >> 20) {
        return 0;
    }
    cur = m;
    m->ram_size = megabytes << 20;
    lisaMmuSetExtra(&m->mmu, m->ram_size - LISA_RAM_MAX);
    addressBits(m);
    return 1;
}

/* 14 December 2026: a later CPU in the 68000's place, as a test (lisa_board.h) */
int lisaSetCpu(struct LisaMachine *m, unsigned model)
{
    static const struct {
        unsigned model;
        unsigned type;
    } types[] = {
        {68000, M68K_CPU_TYPE_68000}, {68010, M68K_CPU_TYPE_68010}, {68020, M68K_CPU_TYPE_68020},
        {68030, M68K_CPU_TYPE_68030},
    };

    for (unsigned i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        if (types[i].model == model) {
            cur = m;
            m->cpu_model = model;
            m68k_set_cpu_type(types[i].type);
            addressBits(m);
            m68k_set_68000_frames(0);
            m->cpu_compat = 0;
            m->cpu_frames_now = 0;
            ramPace(m);
            return 1;
        }
    }
    return 0;
}

static void cpuCompatNow(struct LisaMachine *m, int flags)
{
    m->cpu_frames_now = flags;
    m68k_set_68000_frames(flags);
}

void lisaSetCpuCompat(struct LisaMachine *m, int flags)
{
    if (flags & LISA_COMPAT_LOADER) {
        flags |= LISA_COMPAT_FRAMES;
    }
    m->cpu_compat = flags;
    cpuCompatNow(m, flags & LISA_COMPAT_ALL);
}

/* What the reset line reaches: the MMU (back to setup mode), video, the VIAs, the floppy controller and the
 * SCC. The COPS is not on it: it keeps the time and the keyboard through a reset. */
static void resetLine(struct LisaMachine *m)
{
    nativeForget(m);            /* a call set aside went with its program */
    lisaCardStop(m);            /* LisaTCP's clients went with the programs */
    colourReset(m);             /* and the colours they drew in */
    m->frame_owner = 0;         /* and so did the stack that had claimed the frames */
    if (m->cpu_compat & LISA_COMPAT_LOADER) {
        cpuCompatNow(m, m->cpu_compat & LISA_COMPAT_ALL);   /* the ROM and the boot loader again */
    }
    lisaMmuReset(&m->mmu);
    m->video.base = 0x3f;
    m->video.big_on = 0;
    m->video.big_page = 0;
    m->video.big_high = 0;
    m->video.vtmsk = 0;
    m->video.pending = 0;
    m->hard_error = 0;
    m->parity_mask = 1;
    m->parity_force = 0;
    m->bad_parity_address = NO_ADDRESS;
    lisaViaReset(&m->via_kbd);
    lisaViaReset(&m->via_par);
    lisaFdcReset(&m->fdc);
    lisaSccReset(&m->scc);
    m->synced = m->cycles;
    m->speed_base_cpu = m->cpu_cycles;
    m->speed_base_cycles = m->cycles;
    m->fc = 6;
    m->irq_level = 0;
    m68k_set_irq(0);
}

void lisaReset(struct LisaMachine *m)
{
    cur = m;
    resetLine(m);
    serialHook(m);             /* Serial B's FujiNet, if the host offers it */
    lisaCopsPowerOn(&m->cops, m->cycles);
    m->powered = 1;
    m68k_pulse_reset();
}

/* A halted 68000 (a double bus or address error) resets the whole machine on a Lisa, and Lisa OS restarts
 * that way ("generate double address error; reset machine", GiveUpGhost in the OS's fsinit). */
static void haltReset(struct LisaMachine *m)
{
    resetLine(m);
    lisaViaSetPortB(&m->via_kbd, (uint8_t)(m->cops.crdy ? 0xff : 0xbf));
    m->halt_resets++;
    logf_(m, "lisa: the 68000 halted; machine reset at cycle %u", (unsigned)m->cycles, 0);
    m68k_pulse_reset();
}

uint64_t lisaRun(struct LisaMachine *m, uint64_t cycles)
{
    uint64_t start = m->cycles, end = m->cycles + cycles;

    cur = m;
    while (m->cycles < end) {
        uint64_t slice, budget;
        int used;

        syncTo(m, m->cycles);
        serialFast(m);
        updateIrq(m);
        slice = nextEvent(m);
        if (slice > end - m->cycles) {
            slice = end - m->cycles;
        }
        /* the CPU's cycles from where it is to the CPU cycle at which machine time reaches the slice's end */
        budget = m->speed_base_cpu + ((m->cycles + slice - m->speed_base_cycles) * m->speed16 + 15) / 16;
        budget = budget > m->cpu_cycles ? budget - m->cpu_cycles : 1;
        m->executing = 1;
        used = m68k_execute((int)budget);
        m->executing = 0;
        if (used <= 0) {
            used = (int)budget;
        }
        m->cpu_cycles += (uint64_t)used + m->native_charge;     /* and the ARM's time in native calls */
        m->native_charge = 0;
        m->cycles = machineAt(m, m->cpu_cycles);
        syncTo(m, m->cycles);
        if (m->colour_on) {
            colourRetrace(m);
        }
        if (m68k_is_halted()) {
            haltReset(m);
        }
    }
    return m->cycles - start;
}

/* What the memory's own pace costs each access of the RAM, in the CPU's cycles. The memory gives a slot of four
 * of the Lisa's cycles times 16/ram16; at the CPU's speed that is 4 * speed16 / ram16 of its own cycles, of
 * which the access already counts the bus cycle its instruction's timing holds: four on a 68000, three on a
 * 68020 or 68030. Nothing when the memory is no slower than the CPU. */
static void ramPace(struct LisaMachine *m)
{
    uint32_t own = m->cpu_model == 68020 || m->cpu_model == 68030 ? 3 : 4;
    uint32_t slot = m->ram16 != 0 ? (4 * m->speed16 + m->ram16 - 1) / m->ram16 : 0;

    m->ram_extra = slot > own ? slot - own : 0;
}

void lisaSetSpeed(struct LisaMachine *m, uint32_t speed16)
{
    if (speed16 < 16) {
        speed16 = 16;
    }
    m->speed_base_cycles = machineAt(m, m->cpu_cycles);
    m->speed_base_cpu = m->cpu_cycles;
    m->cycles = m->speed_base_cycles;
    m->speed16 = speed16;
    ramPace(m);
}

void lisaSetRamSpeed(struct LisaMachine *m, uint32_t ram16)
{
    m->ram16 = ram16 != 0 && ram16 < 16 ? 16 : ram16;
    ramPace(m);
}

int lisaSetDesktop(struct LisaMachine *m, unsigned width, unsigned height, int tall)
{
    if (width == 0 && height == 0) {
        m->video.big_width = 0;
        m->video.big_height = 0;
        m->video.big_on = 0;
        m->video.big_tall = 0;
        desktopBelow(m);
        return 1;
    }
    if (m->stock || width < 736 || width > 2048 || (width & 15) || height < 365 || height > 1536 ||
        width / 8 * height > LISA_DESKTOP_MAX_BYTES) {
        return 0;
    }
    m->video.big_width = (uint16_t)width;
    m->video.big_height = (uint16_t)height;
    m->video.big_on = 0;
    m->video.big_tall = tall != 0;
    desktopBelow(m);
    return 1;
}

int lisaScreenTall(const struct LisaMachine *m)
{
    int width = 0;
    int height = 0;

    lisaScreen(m, &width, &height);
    return width == 720 || m->video.big_tall;
}

const uint8_t *lisaScreen(const struct LisaMachine *m, int *width, int *height)
{
    uint32_t base = lisaVideoBase(&m->video);

    if (m->video.big_on) {
        /* the larger screen. It was inside RAM when it was switched on; asked again here, because on the Pi
         * another core draws the picture while the 68000 may be switching the screen off and moving it */
        uint32_t base = (uint32_t)m->video.big_page << 15;
        uint32_t bytes = (uint32_t)m->video.big_width / 8 * m->video.big_height;

        if (bytes != 0 && (uint64_t)base + bytes <= m->ram_size) {
            if (width) {
                *width = m->video.big_width;
            }
            if (height) {
                *height = m->video.big_height;
            }
            return m->ram + base;
        }
    }

    if (width) {
        *width = m->video.width;
    }
    if (height) {
        *height = m->video.height;
    }
    if (base + (uint32_t)m->video.width / 8 * m->video.height > m->ram_size) {
        return m->ram;
    }
    return m->ram + base;
}
