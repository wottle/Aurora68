/* psmac_xhci.c - the Pi 4's USB-A ports for the Lisa: the carving of the xHCI driver's DMA pool and its start. MPL-2.0.
 *
 * A Pi 4's four USB-A ports sit behind a VL805 on the BCM2711's PCIe link. The driver (src/alice/xhci/frf_xhci.c,
 * Alice68's, GPL-2.0-only, run on core 1 in a polled loop) needs a 2 MiB pool of memory both the CPU and the VL805
 * see. The VL805 reaches RAM by physical address and is not cache-coherent, so the pool is taken from the kernel's
 * own heap (2 MiB aligned), its cache lines are cleaned, and it is mapped a second time, uncached, at a window of
 * kernel addresses of its own; the driver reaches it there and gives the controller the physical address. Kernel
 * addresses are never unmapped by the Mac MMU shim, as the low 4 GiB are (psmac.h).
 *
 * Added 18 December 2026 (docs/08 item 197). Not run on a Pi when it was written.
 */
#include <stdint.h>
#include "support.h"
#include "tlsf.h"
#include "mmu.h"
#include "A64.h"
#include "psmac.h"

extern void *tlsf;                                   /* the kernel heap */
extern uintptr_t frf_dma_phys, frf_dma_virt;
extern int frf_xhci_wanted(void);
extern void __attribute__((noreturn)) frf_xhci_main(void);

#define XHCI_POOL_BYTES 0x200000u
#define XHCI_POOL_VA    0xffffffe900000000ull        /* above the peripherals' window (0xffffffe8...), below the kernel's alias */

int psmac_is_pi4(void)
{
    uint64_t midr;
    __asm__ volatile("mrs %0, MIDR_EL1" : "=r"(midr));
    return ((midr >> 4) & 0xfffu) == 0xd08u;          /* a Cortex-A72: the BCM2711 */
}

/* core 1, from psmac_usb_start on a Pi 4: never returns */
void __attribute__((noreturn)) psmac_xhci_main(void)
{
    uint8_t *mem = tlsf_malloc_aligned(tlsf, XHCI_POOL_BYTES, XHCI_POOL_BYTES);
    if (!mem) {
        kprintf("[USB] no room for the xHCI DMA pool (2 MiB): the USB-A ports stay off\n");
        for (;;) __asm__ volatile("wfe");
    }
    uintptr_t phys = mmu_virt2phys((uintptr_t)mem);
    arm_flush_cache((uintptr_t)mem, XHCI_POOL_BYTES);   /* nothing dirty may be written back over the controller's data later */
    mmu_map(phys, XHCI_POOL_VA, XHCI_POOL_BYTES, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, (1u << 21) | (1u << 22));
    __asm__ volatile("dsb ish; isb" ::: "memory");
    frf_dma_phys = phys;
    frf_dma_virt = XHCI_POOL_VA;
    kprintf("[USB] Pi 4: xHCI DMA pool at physical %08x, mapped uncached at %p\n", (uint32_t)phys, (void *)XHCI_POOL_VA);
    if (!frf_xhci_wanted()) {
        kprintf("[USB] the xHCI driver does not start (no pcie0 in the device tree?)\n");
        for (;;) __asm__ volatile("wfe");
    }
    frf_xhci_main();
}
