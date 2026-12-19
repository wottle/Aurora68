/* SPDX-License-Identifier: MPL-2.0
 *
 * psmac_native.c - native ARM calls from the Macintosh, on core 0 (13 December 2026, docs/08 items 192 and 193).
 *
 * The interface is in psmac_native.h. How a call runs:
 *
 *   1. The Mac writes a parameter block's address to the native page of the slot-9 window. The page is left out of
 *      the 68k's map (psmac_mmu.c, pi_phys), so the store is a data abort on core 0; SYSHandler emulates it through
 *      psmac_bus_write -> psmac_io_write, which hands it to psmac_native_access below. The 68k is stopped at that
 *      store until we return, which is what "the 68k waits" means: nothing else on core 0 runs meanwhile, and the
 *      exception has masked the interrupts.
 *   2. LOAD copies an ARM image out of the Mac's RAM into the arena (below), at a 4 KiB boundary so that the image's
 *      ADRP pairs stay right, applies its relocations, cleans the data cache and invalidates the instruction cache.
 *   3. CALL enters the image at EL0, the unprivileged level, through a68n_enter: every general register, the whole
 *      SIMD/FP file, FPCR, FPSR, SP, SP_EL0, TPIDR_EL0, ELR_EL1 and SPSR_EL1 are kept in a68n_saved (the kernel is
 *      built with x12-x29 and v19-v26 fixed for the JIT, registers the image's compiler treats as its own), the image
 *      gets the arena's stack and FPCR = 0, and ERET starts it with the interrupts masked. Its return address is a
 *      stub in the arena's environment page whose SVC brings the result back.
 *   4. The environment's functions (log, micros, mac_ptr) are stubs too: an SVC each, served by psmac_native_fault
 *      from SYSHandler, which checks every pointer the image hands over with AT S1E0R before the kernel reads it.
 *   5. Any other exception from the image (a bad pointer, an undefined or privileged instruction, a BRK, WFI, the
 *      stack's guard pages) ends the call with A68N_E_FAULT, and a line in the log says where; a call longer than
 *      mac.native.limit (2 s unless set; 0 for no limit) is stopped by the watchdog on core 2 (psmac_native_watch)
 *      and ends with A68N_E_TIMEOUT. The Mac goes on and the image stays loaded.
 *
 * The protection (item 193). Stage 1 (item 192) ran images at EL1, where a stray store could overwrite the kernel or
 * the JIT's code and a loop never ended. At EL0 the image reaches only what its page tables give EL0:
 *   - the arena, NATIVE_VA, an L1 slot of TTBR1's half of its own: the environment page (read-only, the stubs), the
 *     256 KiB stack (not executable) between unmapped guard pages, and the images (4 MiB, readable, writable and
 *     executable, so that images can still be one block of code and data);
 *   - the 68k's own map (TTBR0, the Mac's RAM, ROM and the windows the 68k sees, as the 68k sees them: emulated I/O
 *     pages are unmapped there, so ARM code cannot reach them and faults);
 *   - nothing of the kernel: its pages are EL1-only. Pages EL0 may read but not write (the JIT's read-only alias,
 *     the ROM) cannot be written.
 * EL0 may execute only in the arena: every other L1 descriptor of both halves gets UXNTable (bit 60; UXN on a
 *   block), checked again before each call because psmac_mmu.c and mmu.c may replace descriptors in between. This
 *   is what lets the watchdog stop any loop: it sets UXNTable on the arena's own descriptor and broadcasts a TLB
 *   invalidate, so core 0's next instruction fetch at EL0 faults. (UXN does not apply at EL1, so the JIT, which runs
 *   at EL1, sees no difference; EL0 runs nothing else in this kernel.)
 * SCTLR_EL1's UMA, nTWI and nTWE are cleared for the call, so that the image cannot unmask the interrupts or sleep
 * in WFI/WFE where the watchdog's TLB invalidate would not wake it.
 *
 * Off with mac.native=off, in Classic Mode (an accelerator card of 1990 had no ARM beside it), with mac.mmu=full
 * (the 68k's map then belongs to the guest and the window's page is not ours to leave out), and from the moment the
 * Aurora68 Accelerator panel turns it off (psmac_classic.c, alwaysoff=native): every call but FREE then answers
 * A68N_E_OFF, so a program built with sdk/native/mkdual.py frees its image and runs its 68k code.
 *
 * 14 December 2026: the Lisa mode calls the same machinery (psmac_lisa.c; docs/28-lisa.md section 28). A Lisa
 * program's block comes through the Lisa's information call instead of the slot-9 page, already copied
 * (psmac_native_block); the Lisa's MMU is emulated, so there is no 68k map for EL0 to see, and the Lisa's RAM is
 * mapped once in the arena's slot instead (ARENA_GUEST: readable and writable, never executable). An image's
 * mac_ptr then answers a pointer into that mapping for an address the Lisa's own MMU gives the program as RAM, and
 * nothing for its I/O space or ROM. Off there with lisa.native=off; the limit is lisa.native.limit.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "support.h"
#include "tlsf.h"
#include "A64.h"
#include "mmu.h"
#include "psmac.h"
#include "psmb.h"
#include "psmac_native.h"
#include "../alice/alice_psmac.h"

const char *psmac_option(const char *key);                                      /* psmac_bus.c */
int psmac_classic_on(void);                                                     /* psmac_classic.c */
int psmac_classic_native_off(void);                                             /* psmac_classic.c: the panel's */
int psmac_mac_copy(uint32_t logical, void *buf, uint32_t len, int to_mac);      /* psmac_mbox.c */
uint8_t *psmac_mac_span(uint32_t logical, uint32_t len);                        /* psmac_mbox.c */
extern int psmac_mmu_full;

#define NATIVE_IMAGES     64u                    /* images loaded at once */
#define NATIVE_BYTES      (4u << 20)             /* the arena's room for images */
#define NATIVE_STACK      (256u << 10)           /* the stack an image runs on */
#define NATIVE_PAGES      (NATIVE_BYTES >> 12)
#define NATIVE_LONG_US    500000u                /* a call this long is logged: the Mac stood still for it */
#define NATIVE_LIMIT_MS   2000u                  /* mac.native.limit's default */
#define NATIVE_LOG_LINES  64u                    /* log lines one call may write */

/* the arena: virtual layout (EL0 sees these addresses) and where each part is in the arena's memory */
#define NATIVE_VA         0xffffffd000000000ull  /* L1 slot 320 of TTBR1's half: nothing else is mapped there */
#define ARENA_ENV         0x000000u              /* the environment and the stubs: one page, EL0 read-only */
#define ARENA_STACK3      0x080000u              /* the third stack (15 December 2026), for a call while one waits
                                                    for an answer and a Lisa program's is set aside (a slice);
                                                    0x1000-0x7ffff and 0xc0000-0xfffff are unmapped */
#define ARENA_STACK       0x100000u              /* the stack; 0x140000-0x17ffff is unmapped */
#define ARENA_STACK2      0x180000u              /* the second stack, for calls while one waits for an answer (an
                                                    ask); 0x1c0000-0x1fffff unmapped */
#define NATIVE_STACKS     3
#define ARENA_IMAGES      0x200000u              /* the images */
#define ARENA_GUEST       0x1000000u             /* the Lisa's RAM (psmac_native_guest_map): up to 128 MiB, not executable */
#define MEM_STACK         NATIVE_BYTES           /* in the arena's memory: images first (2 MiB aligned), stacks, env */
#define MEM_STACK2        (NATIVE_BYTES + NATIVE_STACK)
#define MEM_STACK3        (NATIVE_BYTES + 2u * NATIVE_STACK)
#define MEM_ENV           (NATIVE_BYTES + 3u * NATIVE_STACK)
#define MEM_BYTES         (MEM_ENV + 4096u)
#define STUB_EXIT         0x100u                 /* svc #0: the image's return address */
#define STUB_LOG          0x108u                 /* svc #1; ret */
#define STUB_MICROS       0x110u                 /* svc #2; ret */
#define STUB_MAC_PTR      0x118u                 /* svc #3; ret */
#define STUB_ASK          0x120u                 /* svc #4; ret */

#define EL0_RWX   (MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_CACHED)
#define EL0_RO    (MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_READ_ONLY | MMU_ATTR_CACHED)
#define HI_PXN    0x20u                          /* descriptor bit 53, as mmu_map's attr_high */
#define HI_UXN    0x40u                          /* bit 54 */
#define D_UXNTABLE (1ull << 60)
#define D_UXN      (1ull << 54)
#define KERNEL_ALIAS 0xffffff9000000000ull       /* all of the Pi's RAM, EL1 only (psmac_mbox.c and others) */

struct native_image {
    uint32_t off;                                /* in the arena's images, 4 KiB aligned */
    uint32_t pages;                              /* 0: a free slot */
    uint32_t bytes;                              /* size + bss */
    uint32_t entry;
    uint32_t crc, size;                          /* to know the same image loaded again */
    uint32_t users;                              /* LOADs not yet FREEd */
    uint16_t seq;                                /* in the handle, so that a stale one is refused */
    uint32_t calls, faults, asks;
    uint32_t flags;                              /* the image's A68N_IMAGE_* */
};

static struct native_image images[NATIVE_IMAGES];
/* 14 December 2026: the Lisa mode's memory in the Mac's place (psmac_native.h, psmac_native_guest_set), or NULL */
static const struct psmac_native_guest *guest;
static uint32_t images_bytes;
static int native_state = -1;                   /* -1 not decided yet, 0 off, 1 on */
static uint32_t native_limit_ms = NATIVE_LIMIT_MS;
static int32_t last_status;
static uint16_t next_seq = 1;
static uint32_t native_errors_logged;

static uint8_t *arena;                          /* the arena's memory, through the kernel's own pointer (tlsf) */
static uint32_t page_map[NATIVE_PAGES / 32];    /* the images' pages in use */
static uint64_t *arena_l1;                      /* the arena's L1 descriptor (TTBR1's table) */

volatile int psmac_native_depth;                /* 1 while an image runs, 2 it faulted, 3 it ran out of time, 4 it asks,
                                                   5 it is set aside at the end of a slice */
static uint64_t native_fault_esr, native_fault_far, native_fault_elr;
static int native_fault_el0;
static struct native_image *native_running;
/* for Aurora68 Status's dial (psmac_native_stats): core 0's time in ARM code, written by core 0, read by core 3.
   run_t0 is set while a call runs, so a long call shows while it runs; at its end run_t0 is cleared before
   run_us grows, so a reader may miss the call's time for one reading but never counts it twice */
static volatile uint64_t run_us, run_t0;
static volatile uint32_t run_calls;
static uint32_t native_log_lines;
static volatile uint64_t native_deadline;       /* psmac_boot_now_us() at which the watchdog stops the call; 0 none */
static volatile uint64_t native_limit_at;       /* when the call runs past the limit (A68N_E_TIMEOUT); 0 none */
static volatile uint64_t native_slice_at;       /* when a Lisa program's call is set aside (A68N_SLICED); 0 never */
static volatile int native_watch;               /* 0 idle, 1 the watchdog is stopping the call, 2 it has */

/* what a68n_enter keeps: x0-x30, sp, q0-q31, fpcr, fpsr, elr_el1, spsr_el1, sp_el0, tpidr_el0 */
uint64_t a68n_saved[32 + 64 + 6] __attribute__((aligned(16)));

/* A call that asks (env->ask, SVC #4) is stopped and kept here until the Mac answers with RESUME: the image's
   x0-x30 at 8*n, q0-q31 at 256 + 16*n, fpcr 768, fpsr 776, sp_el0 784, tpidr_el0 792, the PC after the SVC 800,
   the SPSR to return with 808. One at a time: it keeps its stack, and calls made meanwhile run on another one. */
uint64_t a68n_asked[104] __attribute__((aligned(16)));
/* 15 December 2026: the owner found that a Lisa program's ARM call stops the Lisa ("W[e] need to fix using the ARM
   CPU stopping the 68K"): the 68000 and the ARM code take turns on core 0, and while a call runs the Lisa takes no
   interrupt, so the pointer, the keys and the clock stand still. A Lisa program's call (psmac_native_block_sliced)
   now runs for lisa.native.slice ms (10 unless set) at a time: the watchdog stops it as it stops a call that runs
   too long, but the call is kept here, as an asked one is, with the instruction it was stopped at (800) and its
   flags (808), and native_run answers A68N_SLICED. The Lisa takes its interrupts and runs the call's instruction
   again; lisa_board.c then goes on with it (psmac_native_more). Its own stack, like an asked call's. */
uint64_t a68n_sliced[104] __attribute__((aligned(16)));
uint64_t *a68n_frame = a68n_asked;              /* where a68n_park keeps the call and a68n_resume finds it */
static struct {
    struct native_image *im;                     /* the image whose call was set aside, or NULL */
    uint32_t handle, sel;
    int stack;
    uint64_t used_us;                            /* its ARM time so far */
    uint32_t slices;
} sliced;
static uint32_t native_slice_ms = 10;            /* lisa.native.slice (psmac_native_slice_set); 0: never */
static int native_slice_now;                    /* the call now made may be set aside */
static uint32_t native_ran_us;                  /* the last operation's time in ARM code (psmac_native_run_us) */
static struct {
    struct native_image *im;                     /* the image whose call waits for an answer, or NULL */
    uint32_t handle, sel;
    int stack;                                   /* the stack it holds: 0, 1 or 2 */
    uint32_t code, arg[5];                       /* what it asks */
} asked;

uint64_t a68n_enter(uintptr_t entry, uintptr_t env, uint32_t sel, const uint32_t *args, uintptr_t stack_top,
                    uintptr_t exit_stub);
uint64_t a68n_resume(void);
extern char a68n_back[], a68n_recover[], a68n_park[];

/* a68n_enter's and a68n_resume's first half: the kernel's registers into a68n_saved (x16, x17 scratch) */
#define A68N_SAVE_KERNEL \
"       adrp    x16, a68n_saved                 \n" \
"       add     x16, x16, :lo12:a68n_saved      \n" \
"       stp     x0, x1, [x16, #0]               \n" \
"       stp     x2, x3, [x16, #16]              \n" \
"       stp     x4, x5, [x16, #32]              \n" \
"       stp     x6, x7, [x16, #48]              \n" \
"       stp     x8, x9, [x16, #64]              \n" \
"       stp     x10, x11, [x16, #80]            \n" \
"       stp     x12, x13, [x16, #96]            \n" \
"       stp     x14, x15, [x16, #112]           \n" \
"       stp     x16, x17, [x16, #128]           \n" \
"       stp     x18, x19, [x16, #144]           \n" \
"       stp     x20, x21, [x16, #160]           \n" \
"       stp     x22, x23, [x16, #176]           \n" \
"       stp     x24, x25, [x16, #192]           \n" \
"       stp     x26, x27, [x16, #208]           \n" \
"       stp     x28, x29, [x16, #224]           \n" \
"       mov     x17, sp                         \n" \
"       stp     x30, x17, [x16, #240]           \n" \
"       add     x17, x16, #256                  \n" \
"       stp     q0, q1, [x17, #0]               \n" \
"       stp     q2, q3, [x17, #32]              \n" \
"       stp     q4, q5, [x17, #64]              \n" \
"       stp     q6, q7, [x17, #96]              \n" \
"       stp     q8, q9, [x17, #128]             \n" \
"       stp     q10, q11, [x17, #160]           \n" \
"       stp     q12, q13, [x17, #192]           \n" \
"       stp     q14, q15, [x17, #224]           \n" \
"       stp     q16, q17, [x17, #256]           \n" \
"       stp     q18, q19, [x17, #288]           \n" \
"       stp     q20, q21, [x17, #320]           \n" \
"       stp     q22, q23, [x17, #352]           \n" \
"       stp     q24, q25, [x17, #384]           \n" \
"       stp     q26, q27, [x17, #416]           \n" \
"       stp     q28, q29, [x17, #448]           \n" \
"       stp     q30, q31, [x17, #480]           \n" \
"       mrs     x17, fpcr                       \n" \
"       str     x17, [x16, #768]                \n" \
"       mrs     x17, fpsr                       \n" \
"       str     x17, [x16, #776]                \n" \
"       mrs     x17, elr_el1                    \n" \
"       str     x17, [x16, #784]                \n" \
"       mrs     x17, spsr_el1                   \n" \
"       str     x17, [x16, #792]                \n" \
"       mrs     x17, sp_el0                     \n" \
"       str     x17, [x16, #800]                \n" \
"       mrs     x17, tpidr_el0                  \n" \
"       str     x17, [x16, #808]                \n"

/* The trampoline. a68n_saved: x0..x30 at 8*n, sp at 248, q0..q31 at 256 + 16*n, fpcr 768, fpsr 776, elr 784,
   spsr 792, sp_el0 800, tpidr_el0 808. x16 and x17 are the only registers a caller in this kernel lets a function
   change without restoring them (x4-x11 are callee-saved here, x12-x29 fixed), so they are the trampoline's
   scratch. a68n_enter(entry, env, sel, args, stack_top, exit_stub) ERETs to entry at EL0 (SPSR 0x3c0: EL0t, DAIF
   masked) with x0 = env, w1 = sel, w2-w7 = args[0..5], x30 = exit_stub and every other register zero. The call
   comes back to a68n_back from psmac_native_fault, at EL1 with x0 the result (the SVC of the exit stub), or to
   a68n_recover after an exception. */
__asm__(
"       .text                                   \n"
"       .balign 16                              \n"
"       .globl a68n_enter                       \n"
"a68n_enter:                                    \n"
A68N_SAVE_KERNEL
"       msr     fpcr, xzr                       \n"
"       msr     fpsr, xzr                       \n"
"       msr     sp_el0, x4                      \n"
"       msr     elr_el1, x0                     \n"
"       mov     x17, #0x3c0                     \n"
"       msr     spsr_el1, x17                   \n"
"       msr     tpidr_el0, xzr                  \n"
"       mov     x30, x5                         \n"
"       mov     x16, x3                         \n"
"       mov     x0, x1                          \n"
"       mov     w1, w2                          \n"
"       ldp     w2, w3, [x16, #0]               \n"
"       ldp     w4, w5, [x16, #8]               \n"
"       ldp     w6, w7, [x16, #16]              \n"
"       mov     x8, xzr                         \n"
"       mov     x9, xzr                         \n"
"       mov     x10, xzr                        \n"
"       mov     x11, xzr                        \n"
"       mov     x12, xzr                        \n"
"       mov     x13, xzr                        \n"
"       mov     x14, xzr                        \n"
"       mov     x15, xzr                        \n"
"       mov     x16, xzr                        \n"
"       mov     x17, xzr                        \n"
"       mov     x18, xzr                        \n"
"       mov     x19, xzr                        \n"
"       mov     x20, xzr                        \n"
"       mov     x21, xzr                        \n"
"       mov     x22, xzr                        \n"
"       mov     x23, xzr                        \n"
"       mov     x24, xzr                        \n"
"       mov     x25, xzr                        \n"
"       mov     x26, xzr                        \n"
"       mov     x27, xzr                        \n"
"       mov     x28, xzr                        \n"
"       mov     x29, xzr                        \n"
"       eret                                    \n"
"       .globl a68n_back                        \n"
"a68n_back:                                     \n"
"       adrp    x16, a68n_saved                 \n"
"       add     x16, x16, :lo12:a68n_saved      \n"
"       add     x17, x16, #256                  \n"
"       ldp     q0, q1, [x17, #0]               \n"
"       ldp     q2, q3, [x17, #32]              \n"
"       ldp     q4, q5, [x17, #64]              \n"
"       ldp     q6, q7, [x17, #96]              \n"
"       ldp     q8, q9, [x17, #128]             \n"
"       ldp     q10, q11, [x17, #160]           \n"
"       ldp     q12, q13, [x17, #192]           \n"
"       ldp     q14, q15, [x17, #224]           \n"
"       ldp     q16, q17, [x17, #256]           \n"
"       ldp     q18, q19, [x17, #288]           \n"
"       ldp     q20, q21, [x17, #320]           \n"
"       ldp     q22, q23, [x17, #352]           \n"
"       ldp     q24, q25, [x17, #384]           \n"
"       ldp     q26, q27, [x17, #416]           \n"
"       ldp     q28, q29, [x17, #448]           \n"
"       ldp     q30, q31, [x17, #480]           \n"
"       ldr     x17, [x16, #768]                \n"
"       msr     fpcr, x17                       \n"
"       ldr     x17, [x16, #776]                \n"
"       msr     fpsr, x17                       \n"
"       ldr     x17, [x16, #784]                \n"
"       msr     elr_el1, x17                    \n"
"       ldr     x17, [x16, #792]                \n"
"       msr     spsr_el1, x17                   \n"
"       ldr     x17, [x16, #800]                \n"
"       msr     sp_el0, x17                     \n"
"       ldr     x17, [x16, #808]                \n"
"       msr     tpidr_el0, x17                  \n"
"       clrex                                   \n"
"       ldr     x1, [x16, #8]                   \n"
"       ldp     x2, x3, [x16, #16]              \n"
"       ldp     x4, x5, [x16, #32]              \n"
"       ldp     x6, x7, [x16, #48]              \n"
"       ldp     x8, x9, [x16, #64]              \n"
"       ldp     x10, x11, [x16, #80]            \n"
"       ldp     x12, x13, [x16, #96]            \n"
"       ldp     x14, x15, [x16, #112]           \n"
"       ldp     x18, x19, [x16, #144]           \n"
"       ldp     x20, x21, [x16, #160]           \n"
"       ldp     x22, x23, [x16, #176]           \n"
"       ldp     x24, x25, [x16, #192]           \n"
"       ldp     x26, x27, [x16, #208]           \n"
"       ldp     x28, x29, [x16, #224]           \n"
"       ldp     x30, x17, [x16, #240]           \n"
"       mov     sp, x17                         \n"
"       ret                                     \n"
"       .globl a68n_recover                     \n"
"a68n_recover:                                  \n"
"       mov     x0, #-6                         \n"     /* A68N_E_FAULT, as the 64-bit result */
"       b       a68n_back                       \n"
/* An ask: psmac_native_fault sends the SVC's return here, at EL1 with the image's registers as they were (the
   exception's short context restored, x19-x29 never touched, the SIMD registers not used by the handler's C). Keep
   them all in a68n_frame (a68n_asked) and leave the call as if it had returned: native_run sees psmac_native_depth
   4. The end of a slice comes here the same way from the watchdog's instruction abort (a68n_sliced, depth 5). */
"       .globl a68n_park                        \n"
"a68n_park:                                     \n"
"       stp     x16, x17, [sp, #-16]!           \n"
"       adrp    x16, a68n_frame                 \n"
"       ldr     x16, [x16, :lo12:a68n_frame]    \n"
"       stp     x0, x1, [x16, #0]               \n"
"       stp     x2, x3, [x16, #16]              \n"
"       stp     x4, x5, [x16, #32]              \n"
"       stp     x6, x7, [x16, #48]              \n"
"       stp     x8, x9, [x16, #64]              \n"
"       stp     x10, x11, [x16, #80]            \n"
"       stp     x12, x13, [x16, #96]            \n"
"       stp     x14, x15, [x16, #112]           \n"
"       ldp     x0, x1, [sp], #16               \n"
"       stp     x0, x1, [x16, #128]             \n"
"       stp     x18, x19, [x16, #144]           \n"
"       stp     x20, x21, [x16, #160]           \n"
"       stp     x22, x23, [x16, #176]           \n"
"       stp     x24, x25, [x16, #192]           \n"
"       stp     x26, x27, [x16, #208]           \n"
"       stp     x28, x29, [x16, #224]           \n"
"       str     x30, [x16, #240]                \n"
"       add     x17, x16, #256                  \n"
"       stp     q0, q1, [x17, #0]               \n"
"       stp     q2, q3, [x17, #32]              \n"
"       stp     q4, q5, [x17, #64]              \n"
"       stp     q6, q7, [x17, #96]              \n"
"       stp     q8, q9, [x17, #128]             \n"
"       stp     q10, q11, [x17, #160]           \n"
"       stp     q12, q13, [x17, #192]           \n"
"       stp     q14, q15, [x17, #224]           \n"
"       stp     q16, q17, [x17, #256]           \n"
"       stp     q18, q19, [x17, #288]           \n"
"       stp     q20, q21, [x17, #320]           \n"
"       stp     q22, q23, [x17, #352]           \n"
"       stp     q24, q25, [x17, #384]           \n"
"       stp     q26, q27, [x17, #416]           \n"
"       stp     q28, q29, [x17, #448]           \n"
"       stp     q30, q31, [x17, #480]           \n"
"       mrs     x17, fpcr                       \n"
"       str     x17, [x16, #768]                \n"
"       mrs     x17, fpsr                       \n"
"       str     x17, [x16, #776]                \n"
"       mrs     x17, sp_el0                     \n"
"       str     x17, [x16, #784]                \n"
"       mrs     x17, tpidr_el0                  \n"
"       str     x17, [x16, #792]                \n"
"       mov     x0, xzr                         \n"
"       b       a68n_back                       \n"
/* RESUME: the kernel's registers kept as a68n_enter keeps them, then the asked call's back (x0, its answer, put in
   a68n_asked[0] by native_resume) and an ERET to the instruction after its SVC; or a call set aside, back at the
   instruction it was stopped at, with its flags (a68n_frame = a68n_sliced) */
"       .balign 16                              \n"
"       .globl a68n_resume                      \n"
"a68n_resume:                                   \n"
A68N_SAVE_KERNEL
"       adrp    x17, a68n_frame                 \n"
"       ldr     x17, [x17, :lo12:a68n_frame]    \n"
"       add     x16, x17, #256                  \n"
"       ldp     q0, q1, [x16, #0]               \n"
"       ldp     q2, q3, [x16, #32]              \n"
"       ldp     q4, q5, [x16, #64]              \n"
"       ldp     q6, q7, [x16, #96]              \n"
"       ldp     q8, q9, [x16, #128]             \n"
"       ldp     q10, q11, [x16, #160]           \n"
"       ldp     q12, q13, [x16, #192]           \n"
"       ldp     q14, q15, [x16, #224]           \n"
"       ldp     q16, q17, [x16, #256]           \n"
"       ldp     q18, q19, [x16, #288]           \n"
"       ldp     q20, q21, [x16, #320]           \n"
"       ldp     q22, q23, [x16, #352]           \n"
"       ldp     q24, q25, [x16, #384]           \n"
"       ldp     q26, q27, [x16, #416]           \n"
"       ldp     q28, q29, [x16, #448]           \n"
"       ldp     q30, q31, [x16, #480]           \n"
"       ldr     x16, [x17, #768]                \n"
"       msr     fpcr, x16                       \n"
"       ldr     x16, [x17, #776]                \n"
"       msr     fpsr, x16                       \n"
"       ldr     x16, [x17, #784]                \n"
"       msr     sp_el0, x16                     \n"
"       ldr     x16, [x17, #792]                \n"
"       msr     tpidr_el0, x16                  \n"
"       ldr     x16, [x17, #800]                \n"
"       msr     elr_el1, x16                    \n"
"       ldr     x16, [x17, #808]                \n"
"       msr     spsr_el1, x16                   \n"
"       ldp     x0, x1, [x17, #0]               \n"
"       ldp     x2, x3, [x17, #16]              \n"
"       ldp     x4, x5, [x17, #32]              \n"
"       ldp     x6, x7, [x17, #48]              \n"
"       ldp     x8, x9, [x17, #64]              \n"
"       ldp     x10, x11, [x17, #80]            \n"
"       ldp     x12, x13, [x17, #96]            \n"
"       ldp     x14, x15, [x17, #112]           \n"
"       ldp     x18, x19, [x17, #144]           \n"
"       ldp     x20, x21, [x17, #160]           \n"
"       ldp     x22, x23, [x17, #176]           \n"
"       ldp     x24, x25, [x17, #192]           \n"
"       ldp     x26, x27, [x17, #208]           \n"
"       ldp     x28, x29, [x17, #224]           \n"
"       ldr     x30, [x17, #240]                \n"
"       ldr     x16, [x17, #128]                \n"
"       ldr     x17, [x17, #136]                \n"
"       eret                                    \n"
);

/* ---- helpers ---- */

static uint32_t crc32_bytes(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xedb88320u & -(c & 1u));
    }
    return ~c;
}

/* PAR_EL1 after the stage-1 translation of va for an EL0 read or write: bit 0 set if EL0 may not */
static inline uint64_t el0_par(uint64_t va, int write)
{
    uint64_t par;
    if (write)
        __asm__ volatile("at s1e0w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    else
        __asm__ volatile("at s1e0r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}

/* 1 if EL0 may read (or write) all len bytes at va; device memory too only if device_ok */
static int el0_range_ok(uint64_t va, uint64_t len, int write, int device_ok)
{
    if (!len) len = 1;
    if (va + len < va) return 0;
    for (uint64_t pg = va & ~0xfffull; pg < va + len; pg += 4096u) {
        uint64_t par = el0_par(pg, write);
        if (par & 1u) return 0;
        if (!device_ok && ((par >> 56) & 0xf0u) == 0) return 0;     /* MAIR attribute 0x0X: device memory */
    }
    return 1;
}

static int el0_read8(uint64_t va, uint8_t *b)
{
    if (!el0_range_ok(va, 1, 0, 0)) return 0;
    *b = *(volatile uint8_t *)(uintptr_t)va;
    return 1;
}

static int el0_read64(uint64_t va, uint64_t *v)
{
    if ((va & 7u) || !el0_range_ok(va, 8, 0, 0)) return 0;
    *v = *(volatile uint64_t *)(uintptr_t)va;
    return 1;
}

/* the guest's memory: the Lisa's when the Lisa mode gave its own, the Mac's otherwise */
static int guest_copy(uint32_t logical, void *buf, uint32_t len, int to_guest)
{
    return guest ? guest->copy(logical, buf, len, to_guest) : psmac_mac_copy(logical, buf, len, to_guest);
}

static const char *guest_name(void)
{
    return guest ? "Lisa" : "Mac";
}

static uint64_t native_micros(void)
{
    return psmac_boot_now_us();
}

/* env->mac_ptr(addr, len): the Mac's address as the image's pointer. EL0 sees the 68k's map, so the address is the
   pointer, if EL0 may read every byte; in 24-bit mode a pointer with flags in its top byte is tried without them. */
static uint64_t native_mac_ptr(uint32_t addr, uint32_t len)
{
    if (!len) len = 1;
    if ((uint64_t)addr + len > 0x100000000ull) return 0;
    if (guest) return guest->ptr(addr, len);
    if (el0_range_ok(addr, len, 0, 1)) return addr;
    if (addr >> 24) {
        int v1, v2;
        uint32_t m = addr & 0x00ffffffu;
        if (psmac_mmu_l2p(addr, &v1) == psmac_mmu_l2p(m, &v2) && v1 && v2 && el0_range_ok(m, len, 0, 1)) return m;
    }
    return 0;
}

/* env->log(fmt, ...): printf's formats, with every pointer checked; the variadic arguments are x1-x7 (ctx) and
   then the image's stack, 8 bytes each (AAPCS64) */
struct log_args { const uint64_t *ctx; uint64_t sp; unsigned n; int bad; };

static uint64_t log_next(struct log_args *la)
{
    uint64_t v = 0;
    if (la->n < 7) return la->ctx[1 + la->n++];
    if (!el0_read64(la->sp + 8u * (la->n++ - 7u), &v)) la->bad = 1;
    return v;
}

static void log_put(char *buf, unsigned *o, unsigned cap, char c)
{
    if (*o + 1 < cap) buf[(*o)++] = c;
}

static void log_num(char *buf, unsigned *o, unsigned cap, uint64_t v, unsigned base, int upper, int neg, int width,
                    int zero, int left)
{
    char t[24];
    int n = 0, len, pad;
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do { t[n++] = dig[v % base]; v /= base; } while (v);
    len = n + (neg ? 1 : 0);
    pad = width > len ? width - len : 0;
    if (!left && !zero) while (pad) { log_put(buf, o, cap, ' '); pad--; }
    if (neg) log_put(buf, o, cap, '-');
    if (!left && zero) while (pad) { log_put(buf, o, cap, '0'); pad--; }
    while (n) log_put(buf, o, cap, t[--n]);
    while (pad) { log_put(buf, o, cap, ' '); pad--; }
}

static void native_log(const uint64_t *ctx)
{
    char buf[256];
    unsigned o = 0;
    uint64_t fmt = ctx[0], sp;
    struct log_args la = { ctx, 0, 0, 0 };
    __asm__ volatile("mrs %0, sp_el0" : "=r"(sp));
    la.sp = sp;

    if (native_log_lines >= NATIVE_LOG_LINES) {
        if (native_log_lines++ == NATIVE_LOG_LINES)
            kprintf("[NATIVE] image %p: further log lines from this call left out\n", (void *)native_running);
        return;
    }
    native_log_lines++;
    for (unsigned i = 0; i < 1024; i++) {
        uint8_t c;
        if (!el0_read8(fmt + i, &c)) { kprintf("[NATIVE] env->log: the format is not readable at %p\n", (void *)fmt); return; }
        if (!c) break;
        if (c != '%') { log_put(buf, &o, sizeof(buf), (char)c); continue; }
        int left = 0, zero = 0, width = 0, prec = -1, lng = 0;
        for (;;) {
            if (!el0_read8(fmt + ++i, &c)) c = 0;
            if (c == '-') left = 1; else if (c == '0') zero = 1; else if (c == '+' || c == ' ' || c == '#') ; else break;
        }
        if (c == '*') { width = (int)(int32_t)log_next(&la); if (!el0_read8(fmt + ++i, &c)) c = 0; }
        while (c >= '0' && c <= '9') { width = width * 10 + (c - '0'); if (!el0_read8(fmt + ++i, &c)) c = 0; }
        if (c == '.') {
            prec = 0;
            if (!el0_read8(fmt + ++i, &c)) c = 0;
            if (c == '*') { prec = (int)(int32_t)log_next(&la); if (!el0_read8(fmt + ++i, &c)) c = 0; }
            while (c >= '0' && c <= '9') { prec = prec * 10 + (c - '0'); if (!el0_read8(fmt + ++i, &c)) c = 0; }
        }
        while (c == 'l' || c == 'h' || c == 'z' || c == 'j' || c == 't') {
            if (c == 'l' || c == 'z' || c == 'j' || c == 't') lng = 1;
            if (!el0_read8(fmt + ++i, &c)) c = 0;
        }
        if (width > 64) width = 64;
        switch (c) {
        case 'd': case 'i': {
            uint64_t v = log_next(&la);
            int64_t x = lng ? (int64_t)v : (int64_t)(int32_t)v;
            log_num(buf, &o, sizeof(buf), x < 0 ? (uint64_t)-x : (uint64_t)x, 10, 0, x < 0, width, zero, left);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            uint64_t v = log_next(&la);
            if (!lng) v = (uint32_t)v;
            log_num(buf, &o, sizeof(buf), v, c == 'u' ? 10 : c == 'o' ? 8 : 16, c == 'X', 0, width, zero, left);
            break;
        }
        case 'p':
            log_put(buf, &o, sizeof(buf), '0'); log_put(buf, &o, sizeof(buf), 'x');
            log_num(buf, &o, sizeof(buf), log_next(&la), 16, 0, 0, width, zero, left);
            break;
        case 'c':
            log_put(buf, &o, sizeof(buf), (char)log_next(&la));
            break;
        case 's': {
            uint64_t sv = log_next(&la);
            unsigned k = 0, start = o;
            uint8_t ch;
            if (!sv) { const char *nl = "(null)"; while (*nl) log_put(buf, &o, sizeof(buf), *nl++); break; }
            while ((prec < 0 || (int)k < prec) && k < 200 && el0_read8(sv + k, &ch) && ch) { log_put(buf, &o, sizeof(buf), (char)ch); k++; }
            if ((prec < 0 || (int)k < prec) && k < 200 && !el0_read8(sv + k, &ch)) {
                const char *bad = "(bad string)";
                o = start;
                while (*bad) log_put(buf, &o, sizeof(buf), *bad++);
            }
            break;
        }
        case '%':
            log_put(buf, &o, sizeof(buf), '%');
            break;
        case 0:
            i--;
            break;
        default:
            log_put(buf, &o, sizeof(buf), '%'); log_put(buf, &o, sizeof(buf), (char)c);
            break;
        }
        if (la.bad) { kprintf("[NATIVE] env->log: an argument on the image's stack is not readable\n"); return; }
    }
    buf[o] = 0;
    {   /* lisa.logtime=on (18 December 2026): the time since power-on in front of every line a native program logs, so that
           how long a FujiNet fetch took reads off the log (Lisa Store's slowness on the Pi 4, docs/08 item 199) */
        static int logtime = -1;
        extern const char *psmac_option(const char *key);
        extern uint64_t psmac_boot_now_us(void);

        if (logtime < 0) {
            const char *v = psmac_option("lisa.logtime");
            logtime = v != 0 && v[0] == 'o' && v[1] == 'n';
        }
        if (logtime) {
            uint64_t us = psmac_boot_now_us();
            kprintf("[t=%u.%03u] ", (uint32_t)(us / 1000000u), (uint32_t)(us / 1000u % 1000u));
        }
    }
    kprintf("%s", buf);
}

int psmac_native_enabled(void)
{
    if (guest) return native_state > 0;
    return psmac_native_present() && !psmac_classic_native_off();
}

/* the Mac sees native calls (the Gestalt INIT installs 'a68n'): not with mac.native=off, mac.mmu=full or in Classic
   Mode, but turned off by the panel it does, so that a program is told A68N_E_OFF and they can come back on */
int psmac_native_present(void)
{
    if (guest) return native_state > 0;
    if (native_state < 0) {
        const char *o = psmac_option("mac.native");
        const char *l = psmac_option("mac.native.limit");
        native_state = !(o && o[0] == 'o' && o[1] == 'f') && !psmac_mmu_full;
        if (l && l[0] >= '0' && l[0] <= '9') {
            uint32_t v = 0;
            while (*l >= '0' && *l <= '9' && v < 100000000u) v = v * 10u + (uint32_t)(*l++ - '0');
            native_limit_ms = v;
        }
        if (native_state && native_limit_ms)
            kprintf("[NATIVE] native ARM calls from the Mac: on (core 0 at EL0, the 68k waits; calls stopped after %u ms)%s\n",
                    native_limit_ms, psmac_classic_native_off() ? "; turned off for now by the Aurora68 Accelerator panel" : "");
        else
            kprintf("[NATIVE] native ARM calls from the Mac: %s%s\n", native_state ? "on (core 0 at EL0, the 68k waits; no time limit)"
                    : psmac_mmu_full ? "off (mac.mmu=full)" : "off (mac.native=off)",
                    native_state && psmac_classic_native_off() ? "; turned off for now by the Aurora68 Accelerator panel" : "");
    }
    return native_state && !psmac_classic_on();
}

/* the Aurora68 Accelerator panel's view (alice_psmac.h ALICE_NAT_*), from core 3 */
uint32_t psmac_native_state(void)
{
    psmac_native_present();                      /* decides native_state, if the Mac has not asked yet */
    uint32_t r = 0;
    if (!native_state) r |= ALICE_NAT_CMDLINE;
    if (psmac_classic_on()) r |= ALICE_NAT_CLASSIC;
    if (psmac_classic_native_off()) r |= ALICE_NAT_PANEL;
    return r ? r : ALICE_NAT_ON;
}

/* Aurora68 Status (alice_psmac_status.c, core 3): microseconds core 0 has spent in ARM code since boot, the call
   running now included, and the calls made */
uint64_t psmac_native_stats(uint32_t *calls)
{
    /* run_us first: a call that ended between the two loads then counts once (its run_t0 is already 0) or not yet */
    uint64_t us = __atomic_load_n(&run_us, __ATOMIC_ACQUIRE);
    uint64_t t0 = __atomic_load_n(&run_t0, __ATOMIC_ACQUIRE);
    if (t0) {
        uint64_t now = psmac_boot_now_us();
        if (now > t0) us += now - t0;
    }
    if (calls) *calls = __atomic_load_n(&run_calls, __ATOMIC_RELAXED);
    return us;
}

static struct native_image *image_of(uint32_t handle)
{
    uint32_t i = (handle & 0xffu) - 1u;
    if (i >= NATIVE_IMAGES || !images[i].pages || images[i].seq != (uint16_t)(handle >> 8)) return NULL;
    return &images[i];
}

/* ---- the arena ---- */

static inline uint64_t *l1_table(int upper)
{
    uint64_t ttbr;
    if (upper) __asm__ volatile("mrs %0, TTBR1_EL1" : "=r"(ttbr));
    else       __asm__ volatile("mrs %0, TTBR0_EL1" : "=r"(ttbr));
    return (uint64_t *)(uintptr_t)(KERNEL_ALIAS + (ttbr & 0x0000fffffffff000ull));
}

static inline uint64_t no_exec_bit(uint64_t d)
{
    return (d & 3u) == 3u ? D_UXNTABLE : D_UXN;         /* a table descriptor, or a 1 GiB block */
}

/* EL0 may execute only in the arena: UXNTable (UXN on a block) on every other valid L1 descriptor of both halves.
   Set once and left, as nothing but native calls runs at EL0; checked again before each call because psmac_mmu.c
   swaps the 68k's descriptors and mmu.c may replace others. Core 0's TLB is invalidated only if one changed. */
static void native_fence(void)
{
    int changed = 0;
    for (int upper = 0; upper < 2; upper++) {
        uint64_t *t = l1_table(upper);
        for (int i = 0; i < 512; i++) {
            uint64_t *e = &t[i];
            uint64_t d = __atomic_load_n(e, __ATOMIC_RELAXED);
            if (!(d & 1u) || e == arena_l1 || (d & no_exec_bit(d))) continue;
            __atomic_fetch_or(e, no_exec_bit(d), __ATOMIC_RELAXED);
            changed = 1;
        }
    }
    if (changed)
        __asm__ volatile("dsb ishst\n\ttlbi vmalle1\n\tdsb nsh\n\tisb" ::: "memory");
}

static int arena_init(void)
{
    if (arena) return 1;
    uint8_t *mem = tlsf_malloc_aligned(tlsf, MEM_BYTES, 2u << 20);
    if (!mem) {
        kprintf("[NATIVE] no room for the arena (%u KiB)\n", MEM_BYTES >> 10);
        return 0;
    }
    memset(mem, 0, MEM_BYTES);
    uintptr_t phys = mmu_virt2phys((uintptr_t)mem);
    mmu_map(phys, NATIVE_VA + ARENA_IMAGES, NATIVE_BYTES, EL0_RWX, HI_PXN);
    mmu_map(phys + MEM_STACK, NATIVE_VA + ARENA_STACK, NATIVE_STACK, EL0_RWX, HI_PXN | HI_UXN);
    mmu_map(phys + MEM_STACK2, NATIVE_VA + ARENA_STACK2, NATIVE_STACK, EL0_RWX, HI_PXN | HI_UXN);
    mmu_map(phys + MEM_STACK3, NATIVE_VA + ARENA_STACK3, NATIVE_STACK, EL0_RWX, HI_PXN | HI_UXN);
    mmu_map(phys + MEM_ENV, NATIVE_VA + ARENA_ENV, 4096u, EL0_RO, HI_PXN);

    /* the stubs: instructions are little-endian whatever the data's order */
    uint32_t *stub = (uint32_t *)(mem + MEM_ENV + STUB_EXIT);
    stub[0] = LE32(0xd4000001u);                 /* svc #0 */
    stub[1] = LE32(0xd4200020u);                 /* brk #1: never reached */
    stub[2] = LE32(0xd4000021u);                 /* svc #1 */
    stub[3] = LE32(0xd65f03c0u);                 /* ret */
    stub[4] = LE32(0xd4000041u);                 /* svc #2 */
    stub[5] = LE32(0xd65f03c0u);
    stub[6] = LE32(0xd4000061u);                 /* svc #3 */
    stub[7] = LE32(0xd65f03c0u);
    stub[8] = LE32(0xd4000081u);                 /* svc #4 */
    stub[9] = LE32(0xd65f03c0u);
    struct a68n_env *env = (struct a68n_env *)(mem + MEM_ENV);
    env->version = 2;
    env->log     = (void (*)(const char *, ...))(uintptr_t)(NATIVE_VA + ARENA_ENV + STUB_LOG);
    env->micros  = (uint64_t (*)(void))(uintptr_t)(NATIVE_VA + ARENA_ENV + STUB_MICROS);
    env->mac_ptr = (void *(*)(uint32_t, uint32_t))(uintptr_t)(NATIVE_VA + ARENA_ENV + STUB_MAC_PTR);
    env->ask     = (uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)
                   (NATIVE_VA + ARENA_ENV + STUB_ASK);
    arm_flush_cache((uintptr_t)(mem + MEM_ENV), 4096u);
    __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");

    arena_l1 = &l1_table(1)[(NATIVE_VA >> 30) & 511u];
    arena = mem;
    kprintf("[NATIVE] arena at %p (EL0): %u KiB for images, three %u KiB stacks between guard pages\n",
            (void *)NATIVE_VA, NATIVE_BYTES >> 10, NATIVE_STACK >> 10);
    return 1;
}

/* the first run of n free pages, or -1 */
static int pages_find(uint32_t n)
{
    uint32_t run = 0;
    for (uint32_t i = 0; i < NATIVE_PAGES; i++) {
        if (page_map[i >> 5] & (1u << (i & 31u))) { run = 0; continue; }
        if (++run == n) return (int)(i + 1 - n);
    }
    return -1;
}

static void pages_mark(uint32_t first, uint32_t n, int used)
{
    for (uint32_t i = first; i < first + n; i++) {
        if (used) page_map[i >> 5] |= 1u << (i & 31u);
        else      page_map[i >> 5] &= ~(1u << (i & 31u));
    }
}

/* ---- the operations ---- */

static int native_load(struct a68n_block *b)
{
    uint32_t addr = b->arg[0], len = b->arg[1];
    struct a68n_image h;

    if (len < sizeof(h) || len > NATIVE_BYTES + (1u << 20)) return A68N_E_IMAGE;
    if (guest_copy(addr, &h, sizeof(h), 0)) return A68N_E_ADDRESS;
    if (h.magic != A68N_IMAGE_MAGIC || h.version != 1 || h.header < sizeof(h) || h.header > len) return A68N_E_IMAGE;
    uint64_t need = (uint64_t)h.header + h.size + 4ull * h.relocs;
    if (need > len || h.entry >= h.size || (h.entry & 3u) || (uint64_t)h.size + h.bss > NATIVE_BYTES) return A68N_E_IMAGE;
    if (!arena_init()) return A68N_E_MEMORY;

    uint32_t bytes = h.size + h.bss, npages = (bytes + 4095u) >> 12;
    int first = pages_find(npages);
    uint32_t slot = NATIVE_IMAGES;
    for (uint32_t i = 0; i < NATIVE_IMAGES; i++) if (!images[i].pages) { slot = i; break; }
    if (first < 0 || slot == NATIVE_IMAGES) return A68N_E_MEMORY;
    uint8_t *k = arena + ((uint32_t)first << 12);                    /* the kernel's view of the image */
    uint64_t va = NATIVE_VA + ARENA_IMAGES + ((uint32_t)first << 12); /* the image's own */

    if (guest_copy(addr + h.header, k, h.size, 0)) return A68N_E_ADDRESS;
    uint32_t crc = crc32_bytes(k, h.size);
    if (h.crc && crc != h.crc) return A68N_E_IMAGE;

    /* the same image again: one more user of the copy already here (not for a private one, which keeps state that
       a second program must not find: a copy of its own each time) */
    for (uint32_t i = 0; i < NATIVE_IMAGES && !(h.flags & A68N_IMAGE_PRIVATE); i++) {
        if (images[i].flags & A68N_IMAGE_PRIVATE) continue;
        if (images[i].pages && images[i].crc == crc && images[i].size == h.size && images[i].bytes == bytes
            && images[i].entry == h.entry) {
            images[i].users++;
            b->handle = ((uint32_t)images[i].seq << 8) | (i + 1u);
            return A68N_OK;
        }
    }

    /* relocations: each names a 64-bit word in the image that holds an offset from its start */
    uint32_t roff = addr + h.header + h.size;
    for (uint32_t r = 0; r < h.relocs; r++) {
        uint32_t at;
        if (guest_copy(roff + 4u * r, &at, 4, 0)) return A68N_E_ADDRESS;
        if (h.size < 8u || (at & 7u) || at > h.size - 8u) return A68N_E_IMAGE;
        uint64_t *w = (uint64_t *)(k + at);
        *w += va;
    }
    memset(k + h.size, 0, ((size_t)npages << 12) - h.size);
    arm_flush_cache((uintptr_t)k, npages << 12);
    __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");

    struct native_image *im = &images[slot];
    pages_mark((uint32_t)first, npages, 1);
    im->off = (uint32_t)first << 12; im->pages = npages; im->bytes = bytes; im->entry = h.entry; im->crc = crc;
    im->size = h.size; im->users = 1; im->calls = 0; im->faults = 0; im->asks = 0; im->flags = h.flags;
    im->seq = next_seq++; if (!next_seq) next_seq = 1;
    images_bytes += npages << 12;
    b->handle = ((uint32_t)im->seq << 8) | (slot + 1u);
    kprintf("[NATIVE] image %08x loaded: %u bytes of code and data, %u of bss, %u relocations, at %p (EL0)%s\n",
            b->handle, h.size, h.bss, h.relocs, (void *)va, (h.flags & A68N_IMAGE_PRIVATE) ? ", private" : "");
    return A68N_OK;
}

static int native_free(struct a68n_block *b)
{
    struct native_image *im = image_of(b->handle);
    if (!im) return A68N_E_HANDLE;
    if (--im->users) return A68N_OK;
    if (asked.im == im) {
        kprintf("[NATIVE] image %08x freed while its call waited for an answer: the call is dropped\n", b->handle);
        asked.im = NULL;
    }
    if (sliced.im == im) {
        kprintf("[NATIVE] image %08x freed while its call was set aside: the call is dropped\n", b->handle);
        sliced.im = NULL;
    }
    kprintf("[NATIVE] image %08x freed after %u calls (%u stopped, %u asks)\n", b->handle, im->calls, im->faults,
            im->asks);
    images_bytes -= im->pages << 12;
    pages_mark(im->off >> 12, im->pages, 0);
    im->pages = 0;
    return A68N_OK;
}

static const char *fault_kind(uint64_t esr, uint64_t far)
{
    switch ((uint32_t)(esr >> 26)) {
    case 0x00: return "an undefined or privileged instruction";
    case 0x01: return "WFI or WFE";
    case 0x0e: return "an illegal execution state";
    case 0x15: return "an SVC the kernel does not serve";
    case 0x18: return "a system register EL0 may not use";
    case 0x20: return "a jump outside its code (the arena)";
    case 0x22: return "a misaligned PC";
    case 0x24:
        if (far >= NATIVE_VA && far < NATIVE_VA + ARENA_IMAGES) return "a stack overflow (the guard pages round the stacks)";
        return "a bad data address";
    case 0x26: return "a misaligned SP";
    case 0x2c: return "a floating-point trap";
    case 0x3c: return "a BRK";
    default:   return "an exception";
    }
}

/* a call (resume 0), the rest of an asked one (resume 1) or of one set aside (resume 2): run the image until it
   returns, asks, is stopped or is set aside */
static int native_run(struct a68n_block *b, struct native_image *im, int resume)
{
    static const uint32_t stack_at[NATIVE_STACKS] = { ARENA_STACK, ARENA_STACK2, ARENA_STACK3 };
    uint64_t va = NATIVE_VA + ARENA_IMAGES + im->off;
    uint64_t before_us = 0;
    uint32_t slices = 0;
    int stack;
    if (resume == 1) {
        stack = asked.stack;
        asked.im = NULL;                         /* it runs again: no longer waiting, so it may ask once more */
        a68n_frame = a68n_asked;
    } else if (resume == 2) {
        stack = sliced.stack;
        before_us = sliced.used_us;
        slices = sliced.slices;
        sliced.im = NULL;
        a68n_frame = a68n_sliced;
    } else {                                     /* a new call runs on a stack no waiting call holds */
        uint32_t held = (asked.im ? 1u << asked.stack : 0u) | (sliced.im ? 1u << sliced.stack : 0u);
        for (stack = 0; stack < NATIVE_STACKS && (held & (1u << stack)); stack++)
            ;
        if (stack == NATIVE_STACKS) return A68N_E_STATE;
    }
    ((struct a68n_env *)(arena + MEM_ENV))->mac_ram = guest ? guest->ram : psmac_ram_size();
    native_running = im;
    native_log_lines = 0;
    if (!resume) im->calls++;
    native_fence();

    /* EL0 may not unmask interrupts (UMA), nor sleep in WFI/WFE (nTWI, nTWE) */
    uint64_t sctlr, sctlr_call;
    __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
    sctlr_call = sctlr & ~((1ull << 9) | (1ull << 16) | (1ull << 18));
    if (sctlr_call != sctlr) __asm__ volatile("msr SCTLR_EL1, %0\n\tisb" :: "r"(sctlr_call));

    uint64_t t0 = psmac_boot_now_us();
    __atomic_store_n(&run_t0, t0 ? t0 : 1, __ATOMIC_RELEASE);
    if (!resume) __atomic_store_n(&run_calls, run_calls + 1u, __ATOMIC_RELAXED);
    psmac_native_depth = 1;
    uint64_t limit_us = (uint64_t)native_limit_ms * 1000u;
    uint64_t limit_at = native_limit_ms ? t0 + (limit_us > before_us ? limit_us - before_us : 1u) : 0;
    uint64_t slice_at = native_slice_now ? t0 + (uint64_t)native_slice_ms * 1000u : 0;
    __atomic_store_n(&native_limit_at, limit_at, __ATOMIC_RELAXED);
    __atomic_store_n(&native_slice_at, slice_at, __ATOMIC_RELAXED);
    __atomic_store_n(&native_deadline, !slice_at ? limit_at : !limit_at || slice_at < limit_at ? slice_at : limit_at,
                     __ATOMIC_RELEASE);
    uint64_t r = resume ? a68n_resume()
                        : a68n_enter(va + im->entry, NATIVE_VA + ARENA_ENV, b->sel, b->arg,
                                     NATIVE_VA + stack_at[stack] + NATIVE_STACK, NATIVE_VA + ARENA_ENV + STUB_EXIT);
    __atomic_store_n(&native_deadline, 0, __ATOMIC_RELEASE);
    int how = psmac_native_depth;
    psmac_native_depth = 0;
    a68n_frame = a68n_asked;
    uint64_t us = psmac_boot_now_us() - t0;
    native_ran_us = us > 0xffffffffull ? 0xffffffffu : (uint32_t)us;
    __atomic_store_n(&run_t0, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&run_us, run_us + us, __ATOMIC_RELEASE);

    if (sctlr_call != sctlr) __asm__ volatile("msr SCTLR_EL1, %0\n\tisb" :: "r"(sctlr));
    /* the watchdog may be stopping this call right now: wait for it, then make the arena executable again */
    while (__atomic_load_n(&native_watch, __ATOMIC_ACQUIRE) == 1)
        ;
    if (__atomic_load_n(&native_watch, __ATOMIC_ACQUIRE) == 2) {
        __atomic_fetch_and(arena_l1, ~(D_UXNTABLE | D_UXN), __ATOMIC_RELAXED);
        __asm__ volatile("dsb ishst\n\ttlbi vmalle1\n\tdsb nsh\n\tisb" ::: "memory");
        __atomic_store_n(&native_watch, 0, __ATOMIC_RELEASE);
    }

    if (how == 5) {                              /* set aside at the end of its slice: the Lisa runs, then goes on */
        sliced.im = im; sliced.handle = b->handle; sliced.sel = b->sel; sliced.stack = stack;
        sliced.used_us = before_us + us;
        sliced.slices = slices + 1u;
        b->time_us = us > 0xffffffffull ? 0xffffffffu : (uint32_t)us;     /* this slice's time */
        return A68N_SLICED;
    }
    us += before_us;                             /* the call's whole time */
    b->time_us = us > 0xffffffffull ? 0xffffffffu : (uint32_t)us;
    if (how == 4) {                              /* it asks: keep it (a68n_park did) and tell the Mac what it wants */
        im->asks++;
        asked.im = im; asked.handle = b->handle; asked.stack = stack; asked.sel = b->sel;
        b->result_hi = 0; b->result_lo = asked.code;
        for (int i = 0; i < 5; i++) b->arg[i] = asked.arg[i];
        b->arg[5] = 0;
        return A68N_ASKS;
    }
    if (how >= 2) {
        im->faults++;
        uint64_t at = native_fault_elr;
        uint32_t ec = (uint32_t)(native_fault_esr >> 26);
        char where[48], far[48];
        unsigned wo = 0, fo = 0;
        const char *w = "at image+";
        if (at >= va && at < va + (im->pages << 12)) at -= va;
        else if (at >= NATIVE_VA + ARENA_ENV && at < NATIVE_VA + ARENA_ENV + 4096u) w = "in an env-> call", at = 0;
        else w = "at 0x";
        while (*w) log_put(where, &wo, sizeof(where), *w++);
        if (at || where[wo - 1] == '+' || where[wo - 1] == 'x') log_num(where, &wo, sizeof(where), at, 16, 0, 0, 0, 0, 0);
        where[wo] = 0;
        if (ec == 0x20 || ec == 0x21 || ec == 0x22 || ec == 0x24 || ec == 0x25) {
            const char *f = " at address 0x";
            while (*f) log_put(far, &fo, sizeof(far), *f++);
            log_num(far, &fo, sizeof(far), native_fault_far, 16, 0, 0, 0, 0, 0);
        }
        far[fo] = 0;
        if (how == 3)
            kprintf("[NATIVE] image %08x selector %u stopped after %u ms (%s.native.limit=%u) %s; the %s goes on\n",
                    b->handle, b->sel, (uint32_t)(us / 1000u), guest ? "lisa" : "mac", native_limit_ms, where,
                    guest_name());
        else
            kprintf("[NATIVE] image %08x selector %u stopped: %s%s (ESR %08x), %s%s; the %s goes on\n",
                    b->handle, b->sel, native_fault_el0 ? fault_kind(native_fault_esr, native_fault_far)
                    : "an exception in the kernel's service", far, (uint32_t)native_fault_esr, where,
                    native_fault_el0 ? "" : " (EL1)", guest_name());
        b->result_hi = 0xffffffffu;
        b->result_lo = (uint32_t)(how == 3 ? A68N_E_TIMEOUT : A68N_E_FAULT);
        return how == 3 ? A68N_E_TIMEOUT : A68N_E_FAULT;
    }
    if (us >= NATIVE_LONG_US && slices == 0)
        kprintf("[NATIVE] image %08x selector %u ran %u ms; the %s stood still for it\n", b->handle, b->sel,
                (uint32_t)(us / 1000u), guest_name());
    b->result_hi = (uint32_t)(r >> 32); b->result_lo = (uint32_t)r;
    return A68N_OK;
}

static int native_call(struct a68n_block *b)
{
    struct native_image *im = image_of(b->handle);
    if (!im) return A68N_E_HANDLE;
    if (asked.im == im) {                        /* a new call of an image whose last call still waits: that one is over */
        kprintf("[NATIVE] image %08x called again while its call waited for an answer: the waiting call is dropped\n",
                b->handle);
        asked.im = NULL;
    }
    if (sliced.im == im) {                       /* the same for one set aside (psmac_native_more never came) */
        kprintf("[NATIVE] image %08x called again while its call was set aside: that call is dropped\n", b->handle);
        sliced.im = NULL;
    }
    return native_run(b, im, 0);
}

/* the Mac's answer to an ask: arg[0], which env->ask returns */
static int native_resume(struct a68n_block *b)
{
    struct native_image *im = image_of(b->handle);
    if (!im) return A68N_E_HANDLE;
    if (asked.im != im) return A68N_E_STATE;
    a68n_asked[0] = b->arg[0];
    b->sel = asked.sel;
    return native_run(b, im, 1);
}

static int native_info(struct a68n_block *b)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < NATIVE_IMAGES; i++) if (images[i].pages) n++;
    b->arg[0] = A68N_VERSION; b->arg[1] = n; b->arg[2] = images_bytes;
    b->result_hi = 0; b->result_lo = psmac_native_enabled() ? A68N_INFO_ON : 0;
    return A68N_OK;
}

static void native_to(void *label)
{
    __asm__ volatile("msr ELR_EL1, %0\n\tmsr SPSR_EL1, %1" :: "r"(label), "r"((uint64_t)0x3c5));   /* EL1h, DAIF masked */
}

/* SYSHandler, while an image runs: its SVCs (the exit and the environment's services) and every exception it
   causes, or the kernel causes while serving it. 1 if taken. */
int psmac_native_fault(uint64_t vector, uint64_t esr, uint64_t far, uint64_t elr, uint64_t *ctx)
{
    uint32_t v = (uint32_t)vector & 0x780u;
    if (psmac_native_depth != 1 || (v != 0x200u && v != 0x400u && v != 0x480u && v != 0x500u && v != 0x580u))
        return 0;
    /* past the limit: stopped (A68N_E_TIMEOUT); past the slice only: an SVC is served as ever, and the watchdog's
       instruction abort sets the call aside */
    uint64_t now = psmac_boot_now_us();
    uint64_t limit_at = __atomic_load_n(&native_limit_at, __ATOMIC_ACQUIRE);
    uint64_t slice_at = __atomic_load_n(&native_slice_at, __ATOMIC_ACQUIRE);
    int over = limit_at && now >= limit_at;
    int slice_due = !over && slice_at && now >= slice_at;
    int late = over || (__atomic_load_n(&native_watch, __ATOMIC_ACQUIRE) == 2 && !slice_due);

    if (v == 0x400u && (esr >> 26) == 0x15u && !late) {
        switch (esr & 0xffffu) {
        case 0: native_to(a68n_back); return 1;                 /* the image returned: x0 (ctx[0]) is the result */
        case 1: native_log(ctx); return 1;
        case 2: ctx[0] = native_micros(); return 1;
        case 3: ctx[0] = native_mac_ptr((uint32_t)ctx[0], (uint32_t)ctx[1]); return 1;
        case 4:                                                 /* env->ask: park the call, the Mac answers with RESUME */
            if (asked.im) { ctx[0] = 0xffffffffu; return 1; }   /* another call already waits (it holds the other stack) */
            asked.code = (uint32_t)ctx[0];
            for (int i = 0; i < 5; i++) asked.arg[i] = (uint32_t)ctx[1 + i];
            a68n_asked[100] = elr;                              /* the instruction after the SVC */
            a68n_asked[101] = 0x3c0u;                           /* EL0t, DAIF masked */
            a68n_frame = a68n_asked;
            psmac_native_depth = 4;
            native_to(a68n_park);
            return 1;
        default: break;
        }
    }
    if (slice_due && v == 0x400u && (esr >> 26) == 0x20u) {    /* the slice is over: keep the call for later */
        uint64_t spsr;
        __asm__ volatile("mrs %0, SPSR_EL1" : "=r"(spsr));
        a68n_sliced[100] = elr;                                 /* the instruction not yet run */
        a68n_sliced[101] = (spsr & 0xf0000000u) | 0x3c0u;       /* its flags, EL0t, DAIF masked */
        a68n_frame = a68n_sliced;
        psmac_native_depth = 5;
        native_to(a68n_park);
        return 1;
    }
    native_fault_esr = esr; native_fault_far = far; native_fault_elr = elr; native_fault_el0 = v != 0x200u;
    psmac_native_depth = late ? 3 : 2;
    native_to(a68n_recover);
    return 1;
}

/* core 2's service loop (psmac_bus.c), every turn: stop a call that has run past mac.native.limit by making the
   arena not executable at EL0 (UXNTable on its L1 descriptor, TLBs invalidated on every core); core 0's next
   instruction fetch in the image faults, psmac_native_fault sees the time and native_call puts the bit back */
void psmac_native_watch(void)
{
    uint64_t d = __atomic_load_n(&native_deadline, __ATOMIC_ACQUIRE);
    if (!d || !arena_l1 || __atomic_load_n(&native_watch, __ATOMIC_RELAXED) || psmac_boot_now_us() < d) return;
    int idle = 0;
    if (!__atomic_compare_exchange_n(&native_watch, &idle, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    if (__atomic_load_n(&native_deadline, __ATOMIC_ACQUIRE) != d) {     /* that call ended meanwhile */
        __atomic_store_n(&native_watch, 0, __ATOMIC_RELEASE);
        return;
    }
    uint64_t e = __atomic_load_n(arena_l1, __ATOMIC_RELAXED);
    __atomic_fetch_or(arena_l1, no_exec_bit(e), __ATOMIC_RELAXED);
    __asm__ volatile("dsb ishst\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" ::: "memory");
    __atomic_store_n(&native_watch, 2, __ATOMIC_RELEASE);
}

/* a block's operation: its status, in the block too */
static int native_block(struct a68n_block *b, uint32_t from)
{
    int st;
    if (b->op == A68N_OP_INFO) st = native_info(b);
    else if (b->op == A68N_OP_FREE) st = native_free(b);    /* also once turned off: the program gives back its image */
    else if (!psmac_native_enabled()) st = A68N_E_OFF;
    else switch (b->op) {
        case A68N_OP_LOAD: st = native_load(b); break;
        case A68N_OP_CALL: st = native_call(b); break;
        case A68N_OP_FREE: st = native_free(b); break;
        case A68N_OP_RESUME: st = native_resume(b); break;
        default:           st = A68N_E_OP; break;
    }
    b->status = (int16_t)st;
    last_status = st;
    if (st < 0 && st != A68N_E_FAULT && st != A68N_E_TIMEOUT && native_errors_logged < 32) {
        native_errors_logged++;     /* for the program's author: the Mac sees only the number (faults have their own line) */
        kprintf("[NATIVE] operation %u (handle %08x selector %u) from the block at %08x: status %d\n", b->op, b->handle,
                b->sel, from, st);
    }
    return st;
}

/* the native page's registers; 1 if the access was ours */
int psmac_native_access(uint32_t addr, int size, int write, uint32_t data, uint32_t *val)
{
    uint32_t reg = addr & 0xfffu;

    if (!write) {
        switch (reg) {
            case A68N_REG_ID:      *val = psmac_native_present() ? A68N_MAGIC : 0; break;
            case A68N_REG_VERSION: *val = A68N_VERSION; break;
            case A68N_REG_STATUS:  *val = (uint32_t)last_status; break;
            default:               *val = 0; break;
        }
        if (size == 1) *val >>= 24; else if (size == 2) *val >>= 16;
        return 1;
    }
    if (reg != A68N_REG_CALL || size != 4) return 1;
    if (psmac_native_depth) { last_status = A68N_E_OP; return 1; }

    struct a68n_block b;
    if (psmac_mac_copy(data, &b, sizeof(b), 0) || b.magic != A68N_MAGIC) { last_status = A68N_E_BLOCK; return 1; }
    native_block(&b, data);
    psmac_mac_copy(data, &b, sizeof(b), 1);
    return 1;
}

/* ---- the Lisa mode (14 December 2026; psmac_lisa.c, emu68/src/lisa/lisa_board.h) ---- */

void psmac_native_guest_set(const struct psmac_native_guest *g, int on, uint32_t limit_ms)
{
    guest = g;
    native_state = on ? 1 : 0;
    native_limit_ms = limit_ms;
}

/* the guest's RAM where EL0 reads and writes it and runs nothing: its address there, or 0 */
uint64_t psmac_native_guest_map(uintptr_t phys, uint32_t bytes)
{
    /* 16 MiB until 14 December 2026; and since 15 December the Lisa's network card's block after its RAM */
    if (bytes > (128u << 20) + (64u << 10) || (phys & 0xfffu) || !arena_init()) return 0;
    mmu_map(phys, NATIVE_VA + ARENA_GUEST, (bytes + 0xfffu) & ~0xfffu, EL0_RWX, HI_PXN | HI_UXN);
    __asm__ volatile("dsb ishst\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" ::: "memory");
    return NATIVE_VA + ARENA_GUEST;
}

/* one parameter block, already in the kernel's memory: its operation done, its status */
int psmac_native_block(struct a68n_block *b)
{
    return psmac_native_block_sliced(b, 0);
}

/* the same; with may_slice a CALL or RESUME runs for lisa.native.slice ms at a time and may answer A68N_SLICED */
int psmac_native_block_sliced(struct a68n_block *b, int may_slice)
{
    if (psmac_native_depth) return A68N_E_OP;
    if (b->magic != A68N_MAGIC) return A68N_E_BLOCK;
    native_slice_now = may_slice && guest && native_slice_ms;
    native_ran_us = 0;
    int st = native_block(b, 0);
    native_slice_now = 0;
    return st;
}

/* the next slice of the call set aside, b the block that made it: as CALL, or A68N_SLICED again */
int psmac_native_more(struct a68n_block *b)
{
    if (psmac_native_depth) return A68N_E_OP;
    struct native_image *im = image_of(b->handle);
    if (!im || im != sliced.im) {
        b->status = A68N_E_STATE;
        return A68N_E_STATE;
    }
    if (!psmac_native_enabled()) {
        sliced.im = NULL;
        b->status = A68N_E_OFF;
        return A68N_E_OFF;
    }
    native_slice_now = native_slice_ms != 0;
    native_ran_us = 0;
    b->sel = sliced.sel;
    int st = native_run(b, im, 2);
    native_slice_now = 0;
    b->status = (int16_t)st;
    last_status = st;
    return st;
}

/* the call set aside will not be gone on with (the Lisa was reset, or its program called from elsewhere) */
void psmac_native_drop(void)
{
    if (!sliced.im) return;
    kprintf("[NATIVE] image %08x selector %u: its call set aside after %u slices is dropped\n", sliced.handle,
            sliced.sel, sliced.slices);
    sliced.im = NULL;
}

/* how long the last operation ran ARM code, in microseconds (this slice's only, for a call set aside) */
uint32_t psmac_native_run_us(void)
{
    return native_ran_us;
}

/* lisa.native.selftest (15 December 2026): a check of the slices with real ARM code, for QEMU and for a Pi. A
   loop whose answer needs its flags (ADDS, then ADC), a SIMD register and callee-saved registers to come through
   every time it is set aside runs in slices of 1 ms, each gone on with at once; the answer is checked against the
   same sums done here, and one line in the log tells how it went. The branch between the ADDS and the ADC is there
   for QEMU, which looks at a page's permissions only where a block of code starts: without it a slice always ended
   at the loop's top, where no flags are live, and a kernel that lost them still passed. */
static const uint32_t selftest_code[] = {
    0xaa0203f3, 0xd2800012, 0xd2800015, 0x6f00e400, 0xd2800029, 0x9e670121, 0xd2800069, 0x4e181d21,
    0xd29e01b4, 0xf2b95fd4, 0xf2d7ddf4, 0xf2fbd5b4,
    0x8b130252, 0xca140252, 0xab1402b5, 0x14000001, 0x9a1f0252, 0x4ee18400, 0x93d40694, 0xf1000673, 0x54ffff01,
    0x4e083c09, 0x4e183c0a, 0x8b090240, 0x8b0a0400, 0x8b150000, 0xd65f03c0
};
static uint8_t selftest_image[sizeof(struct a68n_image) + sizeof(selftest_code)];

static int selftest_copy(uint32_t logical, void *buf, uint32_t len, int to_guest)
{
    if (to_guest || logical > sizeof(selftest_image) || len > sizeof(selftest_image) - logical) return 1;
    memcpy(buf, selftest_image + logical, len);
    return 0;
}

void psmac_native_selftest(uint32_t rounds)
{
    const struct psmac_native_guest *was = guest;
    struct psmac_native_guest test;
    struct a68n_image h;
    struct a68n_block b;
    uint32_t limit = native_limit_ms, slice = native_slice_ms, slices = 0;
    uint64_t sum = 0, carry_sum = 0, k = 0xdeadbeefcafef00dull, want, got, t0;
    int st;

    if (!was) return;
    memset(&h, 0, sizeof(h));
    h.magic = A68N_IMAGE_MAGIC; h.version = 1; h.header = sizeof(h); h.size = sizeof(selftest_code);
    h.flags = A68N_IMAGE_PRIVATE;
    memcpy(selftest_image, &h, sizeof(h));
    for (uint32_t i = 0; i < sizeof(selftest_code) / 4; i++) {
        uint32_t w = LE32(selftest_code[i]);
        memcpy(selftest_image + sizeof(h) + 4 * i, &w, 4);
    }
    for (uint64_t n = rounds; n; n--) {
        uint64_t t;
        sum += n;
        sum ^= k;
        t = carry_sum + k;
        sum += t < carry_sum;
        carry_sum = t;
        k = (k >> 1) | (k << 63);
    }
    want = sum + rounds + 6ull * rounds + carry_sum;

    test = *was;
    test.copy = selftest_copy;
    guest = &test;
    native_limit_ms = 0;
    native_slice_ms = 1;
    memset(&b, 0, sizeof(b));
    b.magic = A68N_MAGIC; b.op = A68N_OP_LOAD; b.arg[1] = sizeof(selftest_image);
    st = psmac_native_block_sliced(&b, 0);
    if (st == A68N_OK) {
        b.op = A68N_OP_CALL; b.sel = 0; b.arg[0] = rounds;
        t0 = psmac_boot_now_us();
        st = psmac_native_block_sliced(&b, 1);
        while (st == A68N_SLICED) {
            slices++;
            st = psmac_native_more(&b);
        }
        got = (uint64_t)b.result_hi << 32 | b.result_lo;
        kprintf("[NATIVE] self-test of the slices: %s (status %d, %u rounds in %u slices, %u ms of ARM time, %u ms in "
                "all; %08x%08x, wanted %08x%08x)\n", st == A68N_OK && got == want && slices > 0 ? "passed" : "FAILED",
                st, rounds, slices, b.time_us / 1000u, (uint32_t)((psmac_boot_now_us() - t0) / 1000u),
                (uint32_t)(got >> 32), (uint32_t)got, (uint32_t)(want >> 32), (uint32_t)want);
        b.op = A68N_OP_FREE;
        psmac_native_block_sliced(&b, 0);
    } else {
        kprintf("[NATIVE] self-test of the slices: FAILED, the image was not loaded (status %d)\n", st);
    }
    native_limit_ms = limit;
    native_slice_ms = slice;
    guest = was;
}

/* lisa.native.slice: ms an ARM call of a Lisa program runs before the Lisa takes its turn; 0 never */
void psmac_native_slice_set(uint32_t ms)
{
    native_slice_ms = ms;
}
