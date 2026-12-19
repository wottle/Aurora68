<!-- SPDX-License-Identifier: MPL-2.0 -->
# 28. An Apple Lisa mode: design note

*13 December 2026.* After 0.23.1 the owner asked: "should we add an Apple Lisa mode to this? And would it be difficult
for original Lisa ROMs, not xl", then "I know the Lisa is very fussy about CPU speed", and then: "write the Lisa design
note in docs and make this a totally different branch at this stage. Get underway with the MMU design for this. There
is open source Lisa emulation right? And FPGA implementation". This note is the answer and the start of that work. It
lives on the branch `lisa`, cut from `main` at b7a49ed, and nothing in it touches the Macintosh modes. What was built
that day is the MMU model (section 6) and its host test. Everything else here is a plan. Where something is our
reading and not an observation, it says *inference*.

## 1. What exists, and what we may use

There is open-source Lisa emulation, and there is a working FPGA Lisa. Each was read on 13 December 2026. Their
licences decide what each one can be to us.

| Project | What it is | Licence | Its use here |
|---|---|---|---|
| **LisaEm** (Ray Arachelian; github.com/arcanebyte/lisaem, read at 01787fd, 14 Oct 2026) | The long-standing Lisa emulator, C, with a 68000 core derived from Generator. This fork's own table marks MacWorks XL 3.0 working, Lisa Office System 3.x with issues (its installer stops on an odd-address exception) and Xenix and UniPlus untested. Its author died in 2023; 1.2.7 stopped at RC4. | `LICENSE.txt` GPL-3; `COPYING` GPL-2 | **Reading only.** GPL-3 cannot go into an MPL/GPL-2 kernel. Its Lisa OS error-code table (`los-error-codes.c`) is useful for reading crashes. |
| **MAME** `lisa` driver (`src/mame/apple/lisa.cpp`, `lisammu.cpp`, `lisammu.h`, master) | A rewrite with a separate MMU device. Machines: Lisa, Lisa 2, Lisa 2/10, Mac XL. | BSD-3-Clause | Reading. Could be used with attribution; we wrote our own instead (section 6), because MAME's and the schematic's readings differ in places. |
| **LisaFPGA** (Alex Anderson-McLeod; github.com/alexthecat123/LisaFPGA, read at 1ff2ee5, 3 Dec 2026) | A Lisa 1 or 2/5 in an Artix-7, re-created from the schematics, with fx68k as its 68000, a 6502 core for the floppy controller and the T400 core for the COPS. ProFile and floppy emulation on board. Boards sold since May 2026. | No licence file; the README says "fully open-source" | **Reading only** until it has a licence. `CPU_board.sv` is the best account of the CPU board we have: it was read for the MMU's decode. |
| **Apple-Lisa_MiSTer** (github.com/MiSTer-devel/Apple-Lisa_MiSTer, 69060a5, 21 Jul 2026) | The MiSTer port of LisaFPGA. | "Follows the licensing of the upstream LisaFPGA project" | Reading only. Its `rtl/` names the ROM files a user must supply. |
| **Lisa Hardware Reference Manual**, July 1981 (archive.org text) | Apple's preliminary manual: the MMU, the memory map, the latches. | Apple document | The design reference for section 5. |
| **Lisa OS 3.1 source** (Computer History Museum, 2023) | The operating system, Pascal and assembly. | Apple Academic License | **Study only.** It is never copied into this repository or redistributed. It is the place to settle the stack-expansion question (section 6.5). |
| **Musashi** (68000 interpreter) | A cycle-counted 68000/010/020 core in C. | MIT | A candidate CPU core (section 3). |

The ROMs (boot ROM, I/O board disk ROM, video state ROM, and the COPS firmware if the COPS is emulated at that
level) are Apple's. The user supplies them, as with the Macintosh ROM. They are never committed.

## 2. Which Lisa

The owner asked for the original Lisa's ROMs, not the Mac XL's. MAME's driver comments sort the machines like this:

- **Lisa (Lisa 1):** two Twiggy drives, the old motherboard (parallel-port VIA on the 500 kHz E clock), I/O board
  disk ROM `40`, boot ROMs A to F.
- **Lisa 2 (2/5):** one 400K Sony drive, the old motherboard, disk ROM `A8`, boot ROMs up to H.
- **Lisa 2/10:** the new motherboard (parallel-port VIA at 20.37504 MHz / 16 = 1.27 MHz), internal Widget disk,
  disk ROM `A8`, boot ROM F, G or H.
- **Macintosh XL:** boot ROM `3A`, disk ROM `88`, a different screen aspect, and no serial number in the video
  state ROM, so Lisa Office will not run on it.

The order we plan is in section 8. The first target is a **Lisa 2/5 with boot ROM H**. It is one of the two machines LisaFPGA
re-creates, its 400K Sony floppy is close to the IWM work Aurora68 already has, and the ProFile hard disk is a simple
parallel protocol. The Lisa 1's Twiggy drives come last.

The serial number matters. Lisa Office reads it from the video state ROM through the MMU's register reads (bit 15,
section 5). The board must therefore present a VSROM image with one.

## 3. The 68000

On the Mac SE, Emu68's JIT runs the 68000's programs as 68020/68030 code at ARM speed. A Lisa cannot run that way.

- **Every access goes through the MMU.** Its segments start on 512-byte boundaries, and a page can be absent or past
  its limit. The JIT's memory accesses are direct loads and stores on ARM pages of 4 KiB (docs/23), and they cannot
  follow that (section 6.4).
- **The 68000 is not a 68020.** A Lisa expects 6-byte exception frames (no format word), MOVE from SR allowed in
  user mode, no VBR, address errors on odd word accesses, and the 68000's 14-byte bus-error frame. Lisa OS restarts
  instructions after a bus error (section 6.5). How exact that frame must be is not yet known.
- **Timing matters** (section 4).

There are three ways to run the CPU:

1. **Emu68's JIT with software translation inline.** Every load and store becomes a segment-table lookup, limit
   compare and add: about 8 ARM instructions per access, plus a way out to the bus-error path. It is the fastest
   option, but it is invasive. It would touch the JIT's every memory opcode. It also does not give cycle counts.
2. **Emu68's interpreter with a 68000 personality.** It exists, but it was not written to count cycles.
3. **A dedicated 68000 interpreter, cycle-counted, with the MMU on its bus.** The Lisa needs about 0.7 MIPS. An
   interpreter on one Cortex-A53 core at 1.4 GHz has more than ten times that to spare (*inference*, to be
   measured). The way Aurora65 runs its 6502 on its own core (`psmac_a2.c`) is the model.

**Recommendation: option 3**, either Musashi (MIT) or one written for the purpose. The first spike should measure an
interpreter running the boot ROM's memory test on the Pi before anything is committed to. The MMU model is written so
that any of the three can use it: plain C, no kernel calls, one call per access.

## 4. Speed and timing

The owner is right that the Lisa is fussy. The clocks all come from one 20.37504 MHz crystal (MAME, LisaFPGA):

| What | Clock |
|---|---|
| 68000 | 20.37504 MHz / 4 = **5.09376 MHz** |
| Video | 20.37504 MHz dot clock; the CPU and video share the RAM in alternate slots |
| VIAs, old motherboard | the 68000's E clock, 20.37504 / 40 = 509 kHz |
| Parallel-port VIA, new motherboard | 20.37504 / 16 = 1.27 MHz |
| COPS (I/O board and keyboard) | 3.93216 MHz COP421s |
| Floppy controller | a 6504 on the I/O board, with its own disk ROM |

MAME holds every CPU memory access to a 4-cycle boundary (`lisammu.cpp`: an access at a cycle count not divisible by
4 waits for the next). That is the video interleave seen from the CPU. LisaFPGA acknowledges a CPU memory cycle only
in the CPU's half of the RAM's time (`CPU_board.sv`, `_CDACK`). The plan:

- **Run the 68000 at 5.09376 MHz by its own cycle count.** Each instruction is charged its 68000 cycles, and each
  memory access is rounded up to the next 4-cycle slot. The core then waits on the ARM's timer to keep in step with
  real time.
- **Time every device from its own clock**, counted in CPU cycles: the VIAs' timers, the COPS's messages, the
  floppy controller's handshake, the ProFile's. A device answers when the CPU's cycle count says it would have, and
  not when the ARM gets round to it.
- **No turbo at first.** LisaFPGA offers up to 3.75 times speed, so some of the software tolerates more. That can
  come later as an option, the way `mac.accel=` does on the Mac.

## 5. The MMU, as the hardware has it

Confirmed in the 1981 manual and in both re-creations:

- **Addresses.** 24 logical bits: 128 segments of 128 KiB (A23-A17), each 256 pages of 512 bytes (A16-A9).
- **Contexts.** Four sets of 128 segment registers. Supervisor accesses use context 0. User accesses use the context
  chosen by the SEG1 and SEG2 latches. In I/O space, $E008 and $E00A clear and set SEG1, and $E00C and $E00E clear
  and set SEG2. (The addresses here are I/O-space addresses. With I/O space in segment 126, as the boot ROM maps it,
  the CPU sees them at $FCE0xx.)
- **Registers.** Each segment has a 12-bit **origin** (SOR, in 512-byte units) and a 12-bit **limit** register (SLR:
  bits 7-0 the limit SLIM, bits 11-8 the control).
- **Physical address** = (SOR << 9) + (logical & $1FFFF), in 21 bits (2 MiB). The board's adder has no carry out,
  so the sum wraps. MAME does not wrap; we follow the board.
- **The limit is a carry.** The board adds the page number to SLIM.
  - For a normal segment, a carry out of 8 bits means the page is past the end. A segment of L pages has SLIM = 256 − L.
  - For a stack segment the adder's carry-in is 1. *No* carry means the page is below the stack. The pages
    255 − SLIM to 255 are allowed, and the stack grows down.
- **Control codes** (SLR 11-8, active-low _MEM _IO _RO _STK): $4 read-only stack, $5 read-only, $6 read/write stack,
  $7 read/write, $9 I/O space, $C not present, $F special I/O. The manual calls the rest unpredictable. We treat them
  as not present.
- **SETUP.** SETUP is set at reset; $E010 sets it and $E012 clears it. That is the manual's table ("$00E010 SETUP
  Register Set", "$00E012 Reset") and MAME's. LisaEm's `cops.h` names the two addresses the other way round
  (`SETUPRESET` $FCE010, `SETUPSET` $FCE012). We follow the manual. In SETUP, an address with bit 14 clear is
  special I/O, decoded from the *logical* bits 16-15:
  - 00: the boot ROM (its low 14 bits);
  - 01: the MMU registers. The segment is A23-A17, the context is the SEG latches, and bit 3 selects the origin (1)
    or the limit (0);
  - 1x: nothing.

  An address with bit 14 set is translated as usual. That is how a ROM in SETUP still runs from RAM it has mapped.
- **Special I/O through a segment** ($F) outside SETUP behaves the same way. It is not limit-checked and the origin
  is not added. This is the schematic's reading (LisaFPGA). MAME limit-checks it and adds the origin to the ROM's
  address.
- **Register reads** return the serial-number bit from the video state ROM in bit 15.
- **Bus errors** come from a not-present segment, a page past the limit, a write to a read-only segment, or I/O past
  its limit. An I/O access that nobody answers ends after about 200 µs (a 555 timer) as a bus error.

The CPU board's own latches ($E000-$E01E: diagnostic, soft and hard memory errors, vertical retrace mask; $E800
video base; $F000 the parity error address; $F800 status) sit in I/O space beside the MMU's. They belong to the
board model, not the MMU.

## 6. The MMU, as Aurora68 does it

`emu68/src/lisa/lisa_mmu.[ch]`, written on 13 December 2026.

### 6.1 The shape

`struct LisaMmu` holds the four contexts' SOR and SLR exactly as written, plus a **decoded segment table** beside
them, `struct LisaSegment { base, first_page, last_page, kind, writable }`. The table is recomputed whenever a
register is written. An access then needs no arithmetic on the limit: index by context and segment, compare the page
with two bytes, check writable, add the base.

The functions:

- `lisaMmuTranslate(mmu, logical, write, supervisor, &out)` returns `LisaTarget`: RAM or I/O with a physical address,
  the ROM with an offset, an MMU register, nothing, or a bus error.
- `lisaMmuRegisterRead/Write` take the logical address of a register access (byte masks for byte writes).
- `lisaMmuControlAccess` takes any access to I/O space $E008-$E013 and says whether it was the MMU's.
- `lisaMmuReset` handles the 68000's RESET.

### 6.2 What it does not do

- It does not decide what is at a physical address. RAM size and mirroring, the I/O board and the latches belong to
  the board model.
- It does not raise the bus error. It returns `LISA_BUS_ERROR`, and the CPU core builds the frame.

### 6.3 Tested

`tools/lisa_mmu_test.c` (in `make -C mac check`):

- **Every control code × every SLIM × every page × read and write** (with random origins and offsets) against a
  second statement of the hardware written the board's way: the 8-bit add with its carry, and the 21-bit sum.
- **The sequences a ROM and an OS go through:**
  - the reset vectors from the ROM in SETUP;
  - loading context 0 through the special I/O addresses, then clearing SETUP;
  - RAM, I/O and special segments;
  - normal and stack limits at their edges;
  - read-only writes and not-present segments;
  - the 2 MiB wrap;
  - user contexts against the supervisor's context 0;
  - SETUP again from RAM;
  - byte writes to registers, the serial bit, and RESET.

The first run found two mistakes, both in the test. One was an address with bit 16 set. The other loaded registers
outside SETUP: the segment loaded is the address's own A23-A17, so outside SETUP only segment 127's registers can be
reached. The result: **2,097,264 checks, 0 failures.**

### 6.4 Why not the ARM's MMU

docs/23 runs the 68030's MMU on the ARM's own page tables through a soft TLB of 4 KiB pages. Lisa segments start
anywhere on a 512-byte boundary and end on any 512-byte page. Two segments can share an ARM page, so the ARM cannot
tell them apart. The only way to use ARM pages would be to give each 512-byte page its own 4 KiB ARM page in a
sparse map, eight times the memory and a remap on every register write. A software table per access is simpler and,
for a 5 MHz machine, fast enough (*inference*, to be measured in the CPU spike).

### 6.5 Bus errors and Lisa OS

Lisa OS grows stacks automatically. Its error 10197, "Automatic stack expansion fault occurred in system code
(Check_Stack)" (LisaEm's table), shows a check made in software. What is not known yet is whether Lisa OS also
relies on a bus error from a stack segment's lower limit and restarts the faulting instruction from the 68000's
frame. The 68000 cannot restart instructions in general, which is why the 68010 was made, so the OS more likely
checks first (*inference*). Reading Lisa OS's stack code at the CHM settles it. Until then, the CPU core must at
least build the 68000's 14-byte group-0 frame exactly: function code, access address, instruction register, SR, PC.

## 7. The rest of the machine

Section 10 says what was built of this on 13 December 2026; the table is the plan as written before.

| Part | What it needs |
|---|---|
| RAM | 512 KiB to 2 MiB physical behind the MMU. The boot ROM tests the parity circuit (it writes a word with bad parity forced and expects an NMI on reading it), so parity is modelled for that one word. |
| Video | 720 × 364 mono from RAM at the video base latch, shown on the HDMI screen and, in a real Lisa later, on its own monitor. The vertical retrace interrupt is timed from the dot clock. |
| VIAs | Two 6522s: the COPS's and the parallel port's (ProFile). |
| COPS | Keyboard, mouse, clock, power. First as a high-level model of its messages; the T400-level emulation with the user's COPS ROM is an option. |
| Floppy | The I/O board's 6504 runs its disk ROM against shared RAM. The disk ROM is the user's, so the 6504 is emulated (Aurora65's 6502 core is the start), with the Sony drive's IWM-like timing from Aurora68's IWM work. |
| ProFile / Widget | The parallel ProFile protocol with an image on the card (the ESProFile protocol notes are useful reading). |
| Serial | The SCC (Aurora68's Z8530 model). |
| Sound | The VIA's shift register into the speaker, as on the Lisa. |
| Input | USB and Bluetooth keyboards and mice through the COPS model. |

## 8. Stages

1. **The MMU model and its test** (this branch, 13 December 2026).
2. **The CPU spike.** A cycle-counted 68000 interpreter on one Pi core, measured running the boot ROM.
3. **Lisa 2/5, boot ROM H, on the Pi alone.** Its self-test passes, the boot screen shows, the keyboard and mouse
   work. On the host, the self-test passed and the Startup From menu showed on 13 December 2026 (section 10); the
   same day the bare-metal kernel did the same in QEMU's Raspberry Pi 3, with USB keys reaching it (section 11).
4. **Floppy and ProFile.** Lisa OS 3.1 from a ProFile image, then Lisa Office.
5. **Boot ROM 3A and MacWorks** (the XL), then **the Lisa 1 with Twiggy**.
6. **In a real Lisa:** the Pi in the CPU board's place. This is a hardware project of its own.

## 9. Open questions

- How exact the bus-error frame must be for Lisa OS (section 6.5).
- Whether the COPS must be emulated at instruction level for the clock and power-off to satisfy Lisa OS, or whether a
  message-level model is enough.
- How a real VSROM lays out its serial number (section 10.2 has the ROM's side of it), and how a user's own Lisa's
  VSROM is read.
- Whether MAME's limit check on special segments matches any machine. It differs from the schematic reading. A boot
  ROM listing would show which one the ROM depends on.
- The interpreter's speed on a Pi 3A+ against a Pi 4 (stage 2).

## 10. Bring-up on the host, 13 December 2026

The whole board was written and run on a PC before any Pi kernel, as `tools/lisa/lisarun` (built by
`tools/lisa/build.sh`), with the owner's own ROMs: boot ROM H (341-0175-H and 341-0176-H) and the Lisa 2/5 I/O
board's disk ROM (341-0290-B). Their SHA-1 sums match MAME's. No video state ROM, COPS ROM or floppy state PROM
was available. The ROMs stay outside the repository.

### 10.1 What the board is

| Part | File | State |
|---|---|---|
| 68000 | `emu68/src/lisa/musashi/` | Musashi 4.60 (MIT), 68000 only, with the 68000's bus-error frame added (its `README.md`). |
| MMU | `lisa_mmu.[ch]` | As in section 6, unchanged. |
| Board | `lisa_board.[ch]` | Memory map, I/O space, CPU-board latches, status register, parity, interrupts, the run loop. |
| VIAs | `lisa_via.[ch]` | A full 6522: timers, shift register, handshakes, interrupts. |
| COPS | `lisa_cops.[ch]` | Message level, from the 1981 hardware manual: commands, reset codes, clock, mouse, keys. |
| Video | `lisa_video.[ch]` | The VSROM unrolled into a frame; a built-in 720 × 364 frame without one; the serial number. |
| Floppy controller | `lisa_fdc.[ch]`, `lisa_6504.[ch]`, `a65/` | The 6504 (Aurora65's 6502 core) runs the disk ROM against the shared RAM; the drive came later (section 12). |
| SCC | `lisa_scc.[ch]` | A Z8530 at register level, with local loopback. |

On the PC it runs some 60 times faster than a Lisa (60 emulated seconds in about one second), so speed on the Pi is
not the first worry.

### 10.2 What the boot ROM needed, in the order it asked

Each of these was found by running the ROM, reading where it stopped in a disassembly of the ROM, and fixing the
model. None came from LisaEm's or LisaFPGA's code.

1. **The COPS reads its command after CRDY rises.** The ROM drives port A about 100 CPU cycles after it sees CRDY fall,
   often after the 20 µs low time is over, and holds the command there for about 28 µs after CRDY rises. A model that
   reads the port while CRDY is low lost three of the ROM's four commands. It now reads until 12 µs after the rise.
2. **Musashi takes interrupts only when a time slice starts.** The parity test reads a word with bad parity and expects
   the NMI before its next instruction; the NMI came a slice late, after the ROM had put its normal handler back
   (error 44). The board now ends the slice whenever the interrupt level changes.
3. **The serial number (error 42).** After the retrace interrupt the ROM reads the MMU registers 2 × 56 times, one read
   per video state, and takes bit 15 as bit 7 of the VSROM: two 56-bit loops, each an 8-bit run of ones and 12
   nibbles. Decoded, bytes 24 to 26 are three decimal digits equal to the sum of bytes 0 to 23 and 27, less 60 (the two
   sync bytes). MAME's older Lisa code (0.230, 0.250) notes that the Lisa's CPU timing is not a bare 68000's here
   because of video collisions, and Musashi does not time the reads inside one MOVEM, so the model does not sample by
   cycle: it serves the bits in order, counted from the interrupt's edge. Without a VSROM the board makes up a number with a valid
   checksum. With a VSROM, the loops are taken from it by a rule that is untested until a real VSROM is supplied.
4. **The SCC (error 56).** The ROM reads back register 2 on channel A, then sets channel B to local loopback and sends
   every byte from 0 to 255 to itself. A stub that answered fixed values failed; the Z8530 model passes.

With those, the CPU, memory and I/O boards pass and the ROM shows its Startup From menu.

### 10.3 What is next

- The floppy drive: the state machine PROM (341-0172-A) and the Sony drive with disk images, so the disk ROM sees a
  drive. The menu shows no floppy yet.
- A ProFile on the parallel port, with an image on the card.
- Keys and the mouse from the host into the COPS model; the Pi kernel (HDMI screen, USB and Bluetooth input). Done
  in the kernel the same day: section 11.

## 11. In the kernel: `mac.cpu=lisa`, 13 December 2026

After the host bring-up the owner set the order: the Lisa and Lisa OS first and foremost (the Macintosh is already
there, so MacWorks matters little), on bare metal, and the 68000's speed set from inside the Lisa. The board went
into the Aurora68 kernel the way AuroraPPC's PowerPC did (`docs/ppc/05-kernel.md`), as `emu68/src/psmac/psmac_lisa.c`.

### 11.1 How it is put together

| Core | What it does in the Lisa mode |
|---|---|
| 0 | `psmac_lisa_boot` (from `start.c`, before the 68k Macintosh is set up): the ROMs from the container, 2 MiB of RAM carved from the pool, then the run loop: input into the COPS, 1 ms of Lisa time, then wait for real time to catch up. Falling more than 50 ms behind gives the time up rather than running to catch up. |
| 1 | The USB controller's start, then its enumerations (`psmac_lisa_core1`). |
| 2 | The serial log and a heartbeat every 5 s: Lisa time, PC, speed, how busy core 0 is, time lost, keys, frames. |
| 3 | USB and Bluetooth polls and the picture (`psmac_lisa_core3`). |

- **ROMs.** They go in the initramfs container with the Bluetooth firmware. For example:
  `tools/mkcontainer.py -o lisa.cpio 341-0175-H 341-0176-H 341-0290-B BCM43430A1.hcd`. The kernel finds them by part
  number in the file name: 0175 and 0176 (8 KiB each), 0290 (4 KiB) and 0229 (the video state ROM, 256 bytes).
- **The picture.** The 720 × 364 frame goes into a VideoCore buffer as 720 × 546, each row shown once or twice in turn,
  so the Lisa's tall pixels keep their shape. The buffer is widened to the monitor's aspect, and the firmware scales it.
  Rows are compared with what was last drawn, and only the changed ones are written, at most 30 times a second and for
  a third of a millisecond per turn, so the USB polls keep their time.
- **Keys.** Lisa key codes are the Hardware Reference Manual's row times 16 plus column. Shift goes to Shift, Alt to
  Option, and the Windows/Command keys to the Apple key. Caps Lock is the locking Alpha Lock. The PC's arrows go to the
  numeric pad's arrow keys, Escape and ` go to ` ~, and F11 is the Lisa's Enter. The mouse goes through the COPS as
  movement and one button.
- **Hooks.** These sit where AuroraPPC's are, and each asks `psmac_lisa_active()` first: `start.c`, `psmac_bus.c` (core
  2, and the options wait), `alice_psmac.c` (cores 1 and 3), `psmac_adb.c` (input), `psmac_card.c` (no Macintosh disk
  images) and `psmac_usbdisk.c` (no PiDisk volumes).
- **The build.** CMake builds Musashi's `m68kmake` with the host's compiler and generates `m68kops.c/.h` in the build
  directory. Musashi is compiled with its FPU off (the F-line exception, as on a 68000) and with GCC's built-in setjmp,
  so it needs no C library.

### 11.2 The 68000's speed

The board counts the 68000's own cycles and turns them into machine cycles at `speed16 / 16` (`lisaSetSpeed`). Video,
the VIAs, the COPS and the floppy's 6504 keep the real machine's time while the 68000 runs faster, as an accelerator
card would. Above 1× instructions no longer wait for the video's memory slots.

- **The panel.** F12 opens it over the Lisa's screen. It offers 1×, 2×, 4×, 8× and MAX, and shows the 68000's clock
  and how busy the Pi is. Left and Right, or 1 to 5, choose; F12, Escape or Return close. Keys go to the panel while
  it is open.
- **MAX.** Once a second the speed rises by an eighth while core 0 has more than 15 % to spare. It falls while Lisa time
  is being lost, between 1× and 64×.
- **At the start.** `lisa.speed=1|2|4|8|max` in `cmdline.txt` sets the speed.
- **`lisa.dns=A.B.C.D`** (19 December 2026): the name server the FujiNet's card asks first, before the ones DHCP gives. For a network whose
  DHCP cannot give one device another server, or whose local server does not answer the Pi (docs/08 item 199). Needs the kernel and
  `lisa-net.a68` of that day or later (the card of an older kernel ignores it).
- **Do not use MAX on a Pi 4B (19 December 2026).** The Lisa's own clock stops (`+0 ms a second`, `loop sleeping until real time`,
  the wake count no longer rising) for 10 to 50 seconds and then starts again by itself, at 212 to 238 s of Lisa time, with
  the processor speed changing every second. The Pi does not answer ping or the remote while it lasts. It looked like a hang,
  and like a slow Lisa Store (the click is answered when the Lisa wakes). Seen three times on 19 December with MAX
  (and twice on the 18th, item 200), not in the sessions at a fixed 8x (about ten minutes each on the 18th; after the
  change on the 19th about four minutes, a short run). The cause is not known (docs/08 item 200). Use a fixed speed:
  `lisa.speed=8`. On 19 December the remote's `/state` said `"speed": "max"` with `lisa.speed=4` in `cmdline.txt`, and
  the log shows `lisa-speed.txt` written to the card when the speed was changed; whether that file overrides
  `cmdline.txt` was not checked.
- **The memory and the ProFile** have speeds of their own since 14 December 2026, for a Lisa as slow as a Lisa
  or a fast processor on a Lisa's own memory: section 36.

On the host (`lisarun --speed`), boot ROM H passed its self-test and showed Startup From at 1×, 2×, 4× and 8×.

### 11.3 Tested, and not yet

In QEMU's Raspberry Pi 3 (`tools/run-solo.sh` with `CONTAINER=lisa.cpio` and `mac.cpu=lisa`), the kernel showed boot
ROM H's Startup From menu on the emulated HDMI screen. Lisa time kept up with real time (+1000 ms a second, none
lost), with core 0 busy about 45 % at 1×. With QEMU's USB keyboard, F12 opened the panel and two presses of Right chose
4×. QEMU could not keep up at 4× (core 0 at 100 %, a fifth of Lisa time lost); how far a real Pi 3 or 4 goes is for
the owner's hardware to show. Closing the panel restored the Lisa's screen.

Not yet:
- a real Pi;
- Bluetooth input in this mode;
- the speed chosen in the panel kept across starts;
- a Lisa OS tool for the speed (it needs the Lisa Workshop);
- sound;
- the floppy drive in the kernel (on the host: section 12), and the ProFile.

## 12. The floppy drive, and Lisa OS from a floppy, 13 December 2026

The owner then asked for Lisa OS booted from floppy images. The 68000 stays Musashi: it is already in the kernel and
on bare metal.

### 12.1 The drive

| Part | File | What |
|---|---|---|
| State machine | `lisa_fdc.c` | The 341-0172-A PROM run as the IWM's ancestor does, two clocks per 6504 cycle, a bit cell every 8 clocks. The PROM is read from the card like the ROMs (`lisaFdcSetProm`); without it the controller reads $FF, as with no disk. |
| Drive | `lisa_sony.[ch]` | A single-sided 400 KB Sony: the status and control registers as on the Macintosh's drive, five speed zones, tracks built as GCR bit streams from the image and decoded back into it when written. |
| Images | `lisa_sony.c` | DiskCopy 4.2 (data and the 12-byte tags) or a bare 400 KB image (tags zero). |
| Test | `tools/lisa/sonytest.c` | Every track read as the head sees it, the image's copy wiped, the bits written back as the controller would, and the decoder must give back the same sectors and tags. |

Found by running the disk ROM (341-0290-B) and reading a disassembly of it:

1. **The state machine runs always.** Latch bit 5 looked like its clock enable, but the disk ROM sets it only around
   writes; with the machine gated on it, every status read returned 0.
2. **The drive's SEL is the inverse of latch bit 4 (/HDS).** The other way round, the registers were read in the
   wrong half and the head ran out to track 79.
3. **The speed check.** The disk ROM times the tachometer against minimum and maximum tables (at $1100 and $110A) for
   each zone, and sets the speed itself through a serial byte (CA0 data, MT1 clock). The drive turns at the middle of
   each window: 407, 443, 489, 545 and 613 rpm from the outer zone in, with 2 µs bit cells.
4. **Sectors.** Address fields carry track, sector, side and format $02; data fields carry 524 bytes (the tags first)
   in the 6-and-2 code, with the c1/c2/c3 checksums sent c4, c3, c2, c1. Sectors are laid out 2:1 interleaved, 12 to
   8 a track, and an image holds them in block order.

With the PROM and a disk at power-on, the drive recalibrates, passes the speed check, and the Startup From menu offers
the floppy (the plug icon, ⌘2). `lisarun` gained `--prom`, `--floppy`, `--floppy-ro`, `--insert-at`, `--key`
(Apple-2 is `--key 32:7f+71`), `--every`, `--save` and `--rom-watch`.

### 12.2 Lisa OS

With the Lisa Office System 3.0 disk 1 (the owner's image, not in the repository), Apple-2 started the floppy, the
loader read its blocks and the hourglass appeared. Then Lisa OS stopped twice:

1. **10707** (the file system volume could not be set up): the disk was offered write-protected. Lisa OS writes to its
   boot disk; it now goes in writable, and `--save` keeps what was written.
2. **10201** (a hardware exception in system code). A system call stored its result through a pointer into a
   read-only code segment. The cause was the bus error frame. Lisa OS swaps code segments in on demand: a JSR, JMP or
   RTS into an absent segment faults, and its handler (`BUS_ERR` in `SOURCE-EXCEPASM`) backs the stacked PC up by a
   fixed amount for each instruction (2, 4 for JSR d(An), 6 for JSR abs.L), and for an RTS puts the user's stack
   pointer back, then restarts it once the segment is in. A 68000 stacks that PC from inside the instruction, before
   a JSR pushes its return address. Musashi takes the fault on the next opcode fetch, with the target as PC and the
   return address already pushed, so the restart landed two bytes before the target and a subroutine was skipped.
   The bus error now stacks what a 68000 does (`musashi/README.md`). The same run at 1× failed the same way, so it
   was not a matter of speed.

After that, the disk boots to the Office System 3.0 installer (Finished, Repair, Install, Restore), with 40 code
segment faults handled on the way, at 1× and 4×.

Next: a ProFile on the parallel port with an image on the card, so Install has somewhere to go; then the drive in the
kernel, the PROM and images from the card.

## 13. The ProFile, 800 KB disks, and Lisa OS installed, 13 December 2026

Install, on the installer disk, needs a hard disk. The Lisa 2/5's is a ProFile on the parallel port.

### 13.1 The ProFile

`lisa_profile.[ch]` is the drive, written from the boot ROM's ProFile code ($FE1F70 to $FE2144) and from Lisa OS's
driver (PROFILEASM and PROFILE in the Lisa OS source, read for the protocol only). The parallel VIA's port B carries
the handshake lines (OCD, BSY, enable, direction, CMD), port A the bytes; BSY also drives CA1. Each step of a transfer
is a byte from the drive (`$01` ready for a command, `$02` read, `$03` write, `$04` write with verify, `$06` after
the data) that the Lisa answers with `$55`. Block $FFFFFF is the identity block, from which Lisa OS learns it has a
5 MB ProFile. Images are DiskCopy 4.2 with 532-byte blocks (20 tag bytes and 512 data).

Three things the board needed:

1. Lisa OS reaches the VIA at $FCD801 as well as $FCD901, and resets the drive through the keyboard VIA's PB7 at
   its alias $FCDC01. The I/O decode now takes both.
2. Reads through register 1 strobe the drive (CA2), as the ROM's handshake expects; offset $78 reads without one.
3. With a blank image, the ROM reads block 0 twice and stops with error 84 (no boot signature), as a new drive
   would.

### 13.2 800 KB disks

Office System 3.0 comes on five disks, and the third is a double-sided 800 KB disk. The disk ROM (341-0290-B) and
Lisa OS 3 handle double-sided drives: the ROM reads sense 6 for the number of sides, and formats with $22 instead of
$02. The drive in `lisa_sony.c` now has two heads, chosen by SEL as on the Macintosh. The address field's side byte
is $20 for the second head, with bit 0 the track's high bit. Lisa OS numbers the blocks of side 0 from track 0 out
to 79 and then side 1 from 79 back to 0. The image holds them in the Macintosh's order (each track's side 0 then its
side 1); the tag links between blocks confirmed it (505 of 505 at a constant offset). `sonytest` checks both heads,
and that a 400 KB disk's second side has no flux.

### 13.3 Installing

`lisarun` gained `--profile FILE` (a new 5 MB image if FILE does not exist, written back when Lisa OS writes),
`--click S:X,Y` (Lisa OS moves the pointer two screen pixels for three vertical counts, so the clicks scale Y by
3/2), a queue of up to eight `--floppy` disks that go in two seconds after each eject, and `--pm FILE`.

The run: Apple-3 for Startup From, Apple-2 for the floppy, Install, OK (the disk on the parallel connector),
Continue (erase it), Don't Share (with MacWorks). Lisa OS initialised the ProFile, asked for disks 2 to 5 and then
disk 1 again, and said "The Lisa Office System software has been installed": 14,297 blocks written, by about 480 s
of emulated time at 4×.

Booting from that ProFile then stopped with error 10738 (`stup_find_boot`, no driver found for the boot device).
Lisa OS looks up its boot device's driver in parameter memory, 64 bytes of the floppy controller's RAM from $C0
($FCC181 to the 68000), kept by the Lisa's battery, with a copy in the volume's MDDF. A new process started with it
empty. `--pm FILE` now keeps it from run to run, as the battery does, and the kernel will keep it on the card.

With parameter memory kept, the boot ROM stopped with error 91 (no card in slot 1) before reading the ProFile. The
ROM takes its boot device from the high nibble of byte 4 (BootVol), and it held 3. A trace of writes to that byte
found the 68000 writing all 64 bytes at once: Lisa OS had found parameter memory invalid and copied in the snapshot
from the installer disk's MDDF, which carries BootVol 3. A real Lisa with a flat battery does the same. The installer
writes BootVol only when Finished is clicked (slot × 3 + channel − 1 for a card, 2 for the parallel port), then asks
whether to turn the Lisa off or start up from the disk.

### 13.4 Restarting, and I/O at the Lisa's own speed

Clicking Start Up blanked the screen and left the 68000 halted. Lisa OS restarts a Lisa by making a double address
error ("generate double address error; reset machine", `GiveUpGhost` in the OS's `fsinit`), and the Lisa answers a
halted 68000 with a system reset. The board now does the same (`haltReset` in `lisa_board.c`, with
`m68k_is_halted()` added to Musashi): the MMU, video, the VIAs, the floppy controller and the SCC are reset; the COPS
is not, as it is not on that line.

At 1× the restart then reached the ProFile. At 4× the boot ROM stopped with error 42 (the CPU board). That test masks
and unmasks the vertical retrace interrupt and reads the status register at $FCF801 until bit 2 shows the retrace,
giving up after about 3,600 reads: a frame at 1×, a third of one at 4×. Whether it passes depends on where in the
frame it starts. The cold start happens to land well, and the restart did not. An access to I/O space now takes the
Lisa's bus time above 1×, as on an accelerator card: at least 30 machine cycles, a pass of such a loop at the Lisa's
own speed, whatever the 68000's speed. With that, restarts at 4× and 8× at several points in the frame all reached
Startup From. The install took about 30 s more of emulated time at 4×, since floppy and ProFile transfers now run at
the bus's pace.

### 13.5 The result

One run of `lisarun` at 4×, 900 s of emulated time: boot from
disk 1, Install, the five disks, "The Lisa Office System software has been installed", Finished, Start Up. The Lisa
restarts itself, shows "Lisa 7/7, Office System Release 3.1", and comes up on the Office System desktop from the
ProFile (the menu bar with Desk, File/Print, Edit and Housekeeping; Preferences, Wastebasket, Clipboard and the
disk). Later runs boot that ProFile image straight to the desktop, with `--pm` keeping parameter memory. Lisa OS then
says the clock/calendar is not set: the COPS clock starts at zero.

Next: set the COPS clock from the Pi's time; in the kernel, the ProFile image and parameter memory from the card and
saved back to it; then the same run in QEMU.

## 14. The disks and the clock from the card, and Lisa OS installed in QEMU, 14 December 2026

### 14.1 What the kernel takes from the card

The Pi has no floppy drive and no ProFile, so the kernel takes them from the SD card's root (`psmac_lisa.c`):

- **ROMs.** The boot ROM's halves, the floppy controller's ROM and the floppy state machine's PROM can be in the
  root as well as in the container, found by part number in the file name as before.
- **Floppies.** `lisa.floppy=A,B,...` names the disk images in the order they go in; without it, every DiskCopy 4.2
  or raw 400 KB or 800 KB image in the root goes in, by name. Each is read into memory. The next goes in two seconds
  after Lisa OS ejects the one before, as an installation asks for them. What Lisa OS writes to a floppy stays in
  memory (since 14 December 2026 it can go back to the card: section 25). `lisa.floppy=none` leaves the drive
  empty.
- **ProFile.** `lisa.profile=` names the image, `lisa-profile.dc42` by default. It is a DiskCopy 4.2 image of
  532-byte blocks, made empty by `tools/lisa/mkprofile.py`. It is read whole at the start. Each block Lisa OS writes
  is sent back to the card from core 3 (`lisa_profile.c` calls a `written` hook when a write ends).
- **Parameter memory.** The 64 bytes the Lisa's battery keeps are in `lisa-pm.bin`, read at the start and written
  when they change.

### 14.2 The video state ROM

With the video state ROM (341-0229) from the card, the boot ROM loops at $FE2DC6 to $FE2DCE with a white screen.
`lisarun --vsrom` does the same; without the ROM it boots. Our reading of the serial number the boot ROM takes from
that ROM is not yet right. Until it is, the kernel leaves the ROM out unless `lisa.vsrom=on`, and the board makes the
timing up as it did before.

### 14.3 The clock

A Lisa's COPS keeps the date while the battery lasts. Lisa OS reads it at start-up and says the clock is not set when
the year is out of its range. The COPS stores the year as one hexadecimal digit counted from 1980, and Lisa OS 3.1
takes 1981 to 1995 only. The Pi has no clock of its own either.

- **Where the time comes from**, in this order: `lisa.date=YYYY-MM-DD` (and `lisa.time=HH:MM`) in `cmdline.txt`;
  otherwise the later of `lisa-clock.txt` and the newest file date in the card's root. The kernel rewrites
  `lisa-clock.txt` every five minutes, so the next start goes on from about there. The newest file date is
  whatever the computer that last wrote the card stamped. Without any of them, the Lisa says its clock is not set,
  as one with a flat battery does.
- **The year it is told** (`lisa_date.c`). A date after 1995 goes to the year in 1981–1995 whose calendar is the
  same: January 1 on the same weekday, and a leap year for a leap year. The day of the year and the weekday then
  both match, so the Lisa's calendar shows the right month, day and weekday. 2026 is told as 1987. A leap year with
  no twin in that range uses the common year whose calendar matches up to February 28, then the one that matches
  from March 1. The 29th of February is shown as the 28th. `tools/lisa/datetest.c` checks every day from 1981 to
  2199 both ways.
- **Kept up.** Core 0 checks every 10 seconds and resets the COPS when it has drifted more than 2 seconds from real
  time. When the Lisa sets its own clock (Preferences), the kernel moves its real time by the same amount, and
  `lisa-clock.txt` is written at once.
- `lisarun --date YYYY-MM-DD[THH:MM]|now` does the same on the host.
- **Real years** (`lisa.years=real`, `lisarun --years real`), added the same day, for a Lisa OS built from source
  with the years rules (section 20). The COPS is told the real year's four bits instead of a stand-in. Only 2021
  to 2036 can be told; any other date leaves the clock unset. Apple's own Lisa OS reads real years as 1980–1995
  (2026 as 1994), so it keeps the default.
- **A clock never set** now reads as a real COPS's does after its battery is lost, `$0FFF FFFF FFFF`, rather than
  as 1980, day 1, 00:00:00. Lisa OS turns that pattern into the same 1980 date, so the default changes nothing
  there. A Lisa OS with real years needs the pattern: to it, the old answer's year bits of 0 mean 2028.

### 14.4 Installing in QEMU

The card for these runs held the ROMs, the five Office System 3.1 disks, an empty ProFile from `mkprofile.py` and no
parameter memory, with `lisa.speed=4`. QEMU's USB mouse goes through Lisa OS's acceleration, so the clicks were
placed by a closed loop: move a little, find the pointer on a screen dump, correct.

- **Run A.** ⌘3 opened Startup From, ⌘2 started the installer, and the install went as on the host (section 13.3).
  The run's 900 s limit ended it at "The Lisa Office System software has been installed", before Finished was
  clicked.
- **Run C,** from that card. The boot ROM stopped with error 91. Parameter memory still said the floppy (BootVol 3),
  since the installer writes the boot device only at Finished. Choosing the ProFile from Startup From gave error
  10738 (no driver for the boot device), as in section 13.3.
- **Run D,** a fresh card, with an hour's limit. The same install, then OK, Finished and Start Up. Parameter memory
  was written twice, with BootVol 3 and then 2. The Lisa restarted itself from the ProFile, onto the Office System
  desktop, with no note that the clock was not set. The kernel had taken the date from the newest file on the card
  (the day before) and told the Lisa 1987. About 14,300 ProFile blocks were written, all of them back to the card.
  Preferences opened. Its date and time line was below the bottom of the window as QEMU showed it, so the date was
  not read off the screen. The missing alert and the kernel's log are the evidence.
- **After installing,** the floppy queue put Office System disk 2 back in, and it showed on the desktop. After an
  install, `lisa.floppy=none` (or taking the disk images off the card) keeps the drive empty.

## 15. Faster, and a 68020 or 68030 in the 68000's place, 14 December 2026

These runs were on the host (`lisarun`), from a copy of the ProFile installed in section 13 and its parameter memory,
with `--date now`.

### 15.1 Speeds

At 8×, 16× and 64× the Lisa came up on the Office System desktop with no note about the clock, and a click on
Preferences selected it. A key held during the self-test (Apple-3) was taken at 4× and 8×: the boot ROM went on to
the ProFile. At 16× Lisa OS came up either way, so these runs do not show whether the key arrived. The keys
themselves go through the COPS at every speed (section 13.4).

At 1× the same ProFile did not boot. The boot ROM stopped with an icon and a question mark and never read a block;
2× and above were fine. The ROM gives the ProFile a number of passes of a loop that reads the parallel VIA. The
6522 VIAs sit on the 68000's synchronous bus (VPA), and an access waits for the E clock (the CPU clock / 10):
10 to 18 cycles in all, where the board gave 4. So at 1× the loop ran out before the drive answered. Above 1× the
board's floor of 30 cycles for any I/O access (section 13.4) had hidden it. An access to a VIA at 1× now takes 6
more cycles plus the wait for the next E clock edge (`ioBusTime` in `lisa_board.c`). With that, 1× boots the ProFile
to the desktop, and so do 2×, 4×, 8×, 16× and 64×. All of them read the same 1,297 blocks and wrote the same 270.

### 15.2 A 68010, 68020 or 68030

Musashi has all three. `lisaSetCpu` (`lisarun --cpu`, `lisa.cpu=` in `cmdline.txt`) puts one in the 68000's
place. For the 68020 and 68030 a bus error stacks the long bus fault frame (format $B), and RTE takes it. Since
Musashi cannot continue an instruction where it stopped, RTE runs the instruction again.

First, all three crashed the host program. A fault while stacking a fault halts the CPU, and Musashi marks that by
reading $FFFF01. On the Lisa that read is itself a bus error, which came back into the same function until the
stack ran out. The read is gone.

Then each stopped in the same way: Lisa OS loaded from the ProFile, and the CPU halted and the Lisa restarted, again
and again. A watch on the PC found the first wrong turn. A trap handler's RTE returned with the stack two bytes off,
and a later RTS took $FFFFFFFF. From the 68010 on, every exception frame has a format word that the 68000's does
not. Lisa OS's handlers were written for the 68000's frame. That is not a fault in Lisa OS: Apple sold no Lisa with
a later processor.

For the test, `lisaSetCpuCompat` gives the later CPU the 68000's frames. No real chip does that. With them, Lisa OS
started and stopped with its system error 10201. A watch for MOVE from SR in user mode found Lisa OS doing it. A
68000 allows that; from the 68010 on it is privileged. The switch now allows it too. With both, the 68010 reached
the desktop. The 68020 and 68030 still stopped with 10201. A watch on the bus error handler showed why: the code
that works out which PC to stack for a fault on an instruction fetch compared 32-bit values. The 68020's PC keeps a
top byte that the 68000 drops, and Lisa OS runs code at such addresses. Compared on 24 bits, the 68020 and 68030
also came up on the Office System desktop, and a click selected Preferences. Each read the same 1,297 ProFile blocks
as the 68000.

In the kernel, `lisa.cpu=68020` (or `020`, `68010`, `68030`) turns the switch on, and `lisa.cpu=68020-strict` leaves
the chip as it is. This is a test of what Lisa OS needs. `docs/29-lisa-source.md` lists what the source would have to
change to run on a real 68020 or 68030.

### 15.3 What is still open

- The 68020's timing in Musashi is its own cycle table, not the Lisa's bus. How it compares with the 68000 at the
  same clock has not been measured here.
- Only the desktop and a click have been tried on the later CPUs. LisaWrite, LisaCalc and the rest have not. (Since
  then the Calculator and the Clock have run on all three, section 17.5.)

### 15.4 The kernel in QEMU

The kernel with these changes booted the card from run D (section 14.4) with `lisa.cpu=020`, `lisa.floppy=none` and
`lisa.speed=4`. The clock came from `lisa-clock.txt`. The ProFile had been in use when run D was stopped, so Lisa OS
said the startup disk was in use when the Lisa failed, as it would after a power cut. After Don't Check it came up on
the Office System desktop with the drive empty and no note about the clock. QEMU's Pi 3 does not keep up at 4×
(section 11.3), so this run checks only that the kernel works, not its speed.

## 16. The speed kept from one start to the next, 14 December 2026

The speed panel (F12) set the 68000's speed only until the Pi was switched off. The next start took `lisa.speed=`
from `cmdline.txt` again. The kernel now writes the panel's choice to `lisa-speed.txt` in the card's root. The file
has two lines: the choice (`1x`, `2x`, `4x`, `8x` or `max`), and the `lisa.speed=` that `cmdline.txt` had when the
choice was made. At the next start the file wins only while `cmdline.txt` still says the same. If the owner edits
`lisa.speed=`, `cmdline.txt` wins and the log says so. That way an old choice can never overrule a new edit.

The first test in QEMU found a fault in the card writer. The kernel said the file was saved, but nothing could see
it. The test card had 512-byte clusters, so each cluster of its FAT32 root directory holds 16 entries. The file's long
name needed three entries, and only two were free. The writer did not add a cluster to the root's chain, so the file
was not written. Once the writer grew the chain, the file was written but still could not be read. The two free
entries began with a zero byte, which tells every reader that the directory ends there, so the new cluster was never
read. The writer now marks such entries ahead of a new name as deleted (0xE5). The recovery's own file writer had
the same fault and has the same fix. Cards formatted with larger clusters were less likely to meet it. A card with
4 KB clusters still fills its first root cluster at about 45 files with long names.

Tested in QEMU from a copy of the installed card. With `lisa.speed=4`, choosing 2× in the panel wrote
`lisa-speed.txt`; the root directory grew by a cluster, and `fsck.fat` found no errors. The next start ran at 2×,
"from lisa-speed.txt". A start with `lisa.speed=8` in its place ran at 8×, with "cmdline.txt wins" in the log.

## 17. The power switch, a script mode, and installing on a PC, 14 December 2026

### 17.1 The power switch

A Lisa is turned off with the soft power switch on its front. The COPS reports the press to the 68000 as its
reset code $80 followed by $FB. Lisa OS then puts the documents away, closes the disks, darkens the screen and
sends the COPS the command to cut the power. The COPS model already noted that command; nothing pressed the switch.
`lisaCopsPowerButton` now does. In the kernel, F10 is the switch (F11 was taken by the Lisa's Enter key). Once Lisa
OS has turned the power off, core 0 stops running the Lisa. Core 3 writes the last of the ProFile and parameter
memory and then logs that the Pi can be switched off. F10 again starts the Lisa from its reset.

Until now the only way to stop was to pull the power, and the next start then said the startup disk had been in use
when the Lisa failed (section 15.4). After F10 it does not.

### 17.2 lisarun's script mode

`lisarun --script FILE` (`tools/lisa/lisascript.c`) drives the Lisa from a text file. Each line is one command, and
each command waits for a condition rather than a fixed time:

- `quiet`: until the disks have not moved for a while;
- `still`: until the screen has not changed;
- `idle`: both;
- `until`: until part of the screen matches a picture;
- `ejected`: until the disk is out;
- `off`: until Lisa OS has turned the power off.

Between waits it can click, double-click, pull down a menu, press keys, type text, insert a disk (and write it back
if Lisa OS changed it), press the power switch and save the screen. The run ends with status 0 at the script's end,
or 1 with the line that failed. `${NAME}` is taken from the environment, so a script never names Apple's files.

### 17.3 Installing on a PC

`tools/lisa/lisa-install.sh --roms DIR --out DIR DISK1 ... DISK5` makes an installed ProFile from the owner's own
ROMs and Office System disks on a Mac or a Linux computer. It needs only a C compiler. It finds the ROMs by part
number, as the kernel does on the card, and builds `lisarun` if needed. It then runs
`tools/lisa/scripts/install-office-system.lsc`: the same clicks as the first installation (section 13.3),
each made when the Lisa is idle. The script ends by turning the Lisa off with the power switch. The second script,
`boot-desktop.lsc`, starts from the new ProFile, waits for the desktop's menu bar to match the one the installation
ended on, clicks Preferences and turns the Lisa off. The output, `lisa-profile.dc42` and `lisa-pm.bin`, goes
straight onto the Pi's card.

On this machine, at 4×, from an empty ProFile:

- the installation took 543 s of Lisa time (Office System 3.1, five disks);
- the whole command, install and check, took 37 s.

Section 13's installation used the same clicks at fixed times, which had to be found again for each speed.

### 17.4 On the Pi kernel in QEMU

A card held only the ROMs, plus the ProFile and parameter memory from section 17.3; it had no disk images.

1. The kernel started on the Office System desktop with no dialog.
2. F10: Lisa OS turned itself off. The last twelve cache slots went to the card, and the kernel said the Pi could be
   switched off.
3. F10 again: the Lisa started and came back to the desktop, with no note about the disk having been in use.

`fsck.fat` found the card clean.

### 17.5 The script at every speed, and a program on the later CPUs

At 1× the first script failed after 29 s. `idle` had found the disks still and the screen unchanged while the
self-test was running, before the boot ROM had read anything, and the click that followed went nowhere. A new wait,
`busy MAX`, waits until some disk has moved. Each script now waits for that before its first `idle`, and again after
the restart that ends the installation.

With it, `lisa-install.sh` installed the Office System and passed its check at every speed tried:

| Speed | Lisa time to the installed desktop | Whole command |
|---|---|---|
| 1× | 727 s | 40 s |
| 2× | 588 s | 34 s |
| 4× | 543 s | 37 s |
| 8× | 523 s | 39 s |
| 16× | 514 s | 46 s |

Every check read 1,254 ProFile blocks and wrote 305, and none showed the note about the disk having been in use. The
Lisa time falls less than the speed rises because most of it is spent waiting for the floppy drive and the ProFile,
which keep the Lisa's own pace.

Section 15 tried only the desktop and a click on the later CPUs. `tools/lisa/lisa-cputest.sh --roms DIR --profile
FILE --pm FILE --out DIR` goes further. For each CPU it starts a fresh copy of an installed ProFile and runs
`tools/lisa/scripts/calculator.lsc`, which:

1. opens the disk and the Calculator;
2. types 12*12 and clicks the Calculator's own = key (the keyboard's = is not one of its keys);
3. saves the screen;
4. opens the Clock;
5. turns the Lisa off.

The 68000 runs first, and its screen becomes the picture that the others must match (`expect`). For this, `until`
and `expect` now read their picture when the line runs, not when the script is loaded. At 8×:

| CPU | Result | Off after |
|---|---|---|
| 68000 | 144, the reference | 58.0 s |
| 68010 (with `--cpu-compat`) | the same screen | 57.8 s |
| 68020 (with `--cpu-compat`) | the same screen | 51.2 s |
| 68030 (with `--cpu-compat`) | the same screen | 51.2 s |

The whole test took 32 s. The 68020 and 68030 finish sooner at the same clock because Musashi gives them their own,
shorter cycle counts. The strict 68020 (no switch) never reached the desktop: it halted and restarted 129 times in
600 s of Lisa time, as section 15.2 explains.

## 18. The Workshop, and a program from the PC built on the Lisa, 14 December 2026

Lisa OS can only be built on a Lisa, with the Lisa Workshop (docs/29, section 2). This section records the first
three steps toward doing that unattended on a PC: installing the Workshop, putting text files into a Lisa volume
from outside, and having the Workshop compile, link and run one of them.

### 18.1 Installing the Workshop

The Workshop 3.0 came on nine disks. Its installer is on the first: the same program as the Office System's, with
its own buttons. It took disks 1 to 6 and then disk 1 again, said a minimal Workshop was installed, and offered to
start it from the ProFile. Disks 7 to 9 hold more tools and the examples, copied later if wanted. Three things
differed from the Office System:

- with an empty ProFile and nothing in parameter memory saying to start from the floppy, the boot ROM went to the
  ProFile and stopped with an error. Holding Apple-3 and then Apple-2 during the self-test (keys $7F with $72 and
  $71) makes it start from the floppy whatever parameter memory says;
- after the installation the disk stays in the drive until the Workshop has started;
- the Workshop's shell ignores the power switch (section 17.1). It is left by its own menu instead: Quit, Yes,
  then Power_off, after which the Lisa turns itself off as Lisa OS does.

`tools/lisa/lisa-workshop.sh --roms DIR --out DIR --disks DIR` does it with `tools/lisa/scripts/install-workshop.lsc`.
The disks are known by the volume names `lisafs.py` reads from them, so the user's files may be called anything.
`lisarun`'s script mode now keeps a `${NAME}` value with spaces in it as one word, for disk images called "disk image
1.img". At 8× the installation took 574 s of Lisa time and left 63 files and 5,907 free pages on a 5 MB ProFile.

### 18.2 Text files

The Workshop's source files are `.TEXT` files, as in UCSD Pascal: a 1,024-byte header, then 1,024-byte pages of whole
lines ending in a carriage return and padded with NULs, with leading spaces packed as DLE and a count.
`tools/lisa/lisatext.py` converts both ways. Its `check` command read and rewrote the 26 `.TEXT` files on the
Workshop's ninth disk: all gave the same lines, and 23 the same bytes. The other three differ only where the
Workshop's editor had left room at the end of a page.

### 18.3 Writing files into a volume

`tools/lisa/lisaput.py IMAGE OUT NAME=FILE ...` adds files to a ProFile volume. It was written from volumes Lisa OS
made itself and from `lisafs.py`'s reading of them; its header describes each structure. It:

- takes pages from the allocation bitmap;
- gives the file a free number in the s-list (searching up from the volume's hint, which Lisa OS leaves low);
- writes a hint page with the file's name, dates and a map of its pages;
- writes the data pages with their tags and check bytes;
- inserts the file's record into the catalog's B-tree, splitting a full node and adding a level when the root
  splits;
- writes the result as a new DiskCopy 4.2 image with its checksums.

Two tests:

1. Three text files were written into the installed Workshop's ProFile and read back the same by `lisafs.py`. The
   Workshop's file manager listed them, and the Pascal compiler, the linker and the program built from one of them
   ran on the Lisa.
2. 250 files were written in shuffled order. The catalog grew to two levels and 13 leaves, a check of every key's
   order and every link found nothing wrong, and the Lisa compiled the first, middle and last of them. After Lisa OS
   had added three object files of its own to the same tree, the check still found nothing wrong.

### 18.4 A program from the PC, built and run on the Lisa

`tools/lisa/lisa-buildtest.sh --roms DIR --profile FILE --pm FILE --out DIR` puts the whole chain together:

1. A short Pascal program, written on the PC, sums the numbers 1 to 100 and writes the answer to a new text file.
2. `lisatext.py` makes it a `.TEXT` file, and `lisaput.py` puts it on a copy of the installed ProFile.
3. `tools/lisa/scripts/build-test.lsc` has the Workshop compile it (Pascal, which runs the code generator after it),
   link it with the Pascal library (Linker), run it (Run), and turn the Lisa off.
4. `lisafs.py` copies the program's output file off the ProFile, `lisatext.py` turns it back into host text, and
   the test looks for the sum, 5050.

At 8× the program was compiled by 21.9 s of Lisa time, linked by 39.7 s and run by 70.2 s, and the Lisa was off at
86.9 s. Both commands together, installing the Workshop and then building and running the program, took 56 s on the
PC. The answer came back as 5050: Lisa OS, the Workshop and every tool in the chain ran from files that the PC had put
there, and what the Lisa wrote could be read on the PC.

### 18.5 What comes next

- The source of Lisa OS and its libraries is about 13 MB as host text, more than a 5 MB ProFile has free.
  `lisarun --profile-size 10` now makes a new ProFile of 10 MB, which the ProFile model reports as the 10 MB
  drive, and `lisa-workshop.sh --size 10` installs onto one. Lisa OS formatted it whole: after the Workshop it had
  15,616 pages free (about 7.6 MB), against 5,907 on the 5 MB drive, and the build test of section 18.4 passed on
  it. Even so, the source will go in a library at a time (docs/29, section 8).
- Copying the source in: Lisa names for the release's files, and the converter for each.
- The OS's own exec files, run by the Workshop.
- Writing floppies (12-byte tags), for the disks that come out of the build.

## 19. The Lisa OS kernel built from its source, 14 December 2026

Section 18 ended with the Workshop building a program that came from the PC. This section records the next step:
the Workshop compiling, assembling and linking the kernel of Lisa OS (`SYSTEM.OS`) from the owner's copy of
Apple's source release, and that kernel booting. Nothing built from Apple's source leaves the owner's computer,
and nothing of it is in the repository (docs/29, section 1).

### 19.1 The source on the ProFile

The release keeps each Lisa file as a host file whose name is the Lisa name with the first `/` written as `-`,
plus `.unix.txt` (for example `source-CD.TEXT.unix.txt` for `SOURCE/CD.TEXT`), in the Lisa's own character set
with host line ends. `tools/lisa/lisasrc.py prepare` turns each into a `.TEXT` file under its Lisa name in upper
case; where two folders hold the same name, the folder named first wins. The 1,090 files of the folders the
kernel needs come to 1,009 names, none longer than the 32 characters Lisa OS allows. `lisatext.py to-lisa --bytes`
does one file the same way, and gives the same lines as the release's own Lisa-format copies where it has them.

All of it, with the Workshop, fits on the 10 MB ProFile, so the kernel did not have to go a library at a time as
section 18.5 expected. `lisaput.py --list` writes the lot in one pass; `lisaput.py --replace NAME=FILE` rewrites
a file of the same length in place.

### 19.2 The plan

The release has two generations of exec files. Those in `LISA_OS/BUILD` match the Workshop 3.0: their compile
file takes the source, the object and the intrinsic library, and the compiler runs its code generator itself. The
older ones in `LISA_OS/OS exec files` answer prompts the 3.0 compiler no longer asks and fall out of step, so
they are used only for the kernel's link list.

`lisasrc.py plan` reads the sources to decide the order. Units are compiled after the units they use (Lisa
Pascal compares names by their first eight characters); then the programs; then every file with assembler
procedures. An object is named `OBJECT/` and the source's name, because the units' `uses` clauses look for their
objects there (the one exception, `SOURCE/VOLCHK` making `OBJECT/VOLCHECK`, is the name the link list wants).
`lisasrc.py script` turns the plan into a `lisarun` script. When the compiler cannot open a unit it needs it stops
and waits for a key; the keypad's Clear key ends that compile and the script goes on, so one failure costs one
object and shows in the list of what is missing.

Of the first 84 units, 83 compiled or assembled. The one that did not is a boot loader's file system, which
wants the object of the boot device's driver and is built per device with the loader, not with the kernel.

### 19.3 Linking, and why the first kernel did not boot

The release's link exec file hands the link list to the Linker in a form the 3.0 Linker does not accept, so the
script drives the Linker itself: the list by indirection (`<BUILD/LINKLIST`, 46 objects), no listing, and the
output name. The first link reported no errors and made a program of 24 code segments. Copied over `SYSTEM.OS`
(by the Workshop's own file manager, so the volume stayed Lisa OS's work), it did not boot, for two reasons found
one after the other:

1. The boot ROM's loader stopped with its error 10730, which the loader's source names as a bad OS file. The
   loader skips an anonymous linker record, a version block and a pack table, and wants the jump table next; the
   3.0 Linker had put an "OS data" block before it. Relabelling that block as an anonymous record (so that no
   other block moved) got past the loader.
2. The machine then restarted again and again. Each code block names the logical address its segment was linked
   for, and the loader maps the segment through the MMU segment that address falls in. The loader's constants put
   the kernel's code at MMU segment 17 and up; the new kernel's started at 1, where the loader maps real memory.
   Apple's own `SYSTEM.OS` starts at 17.

The Linker lists its options when asked, and two of them answer both: `-O` leaves out the OS data record, and `+F`
links for domain 0, which numbers the segments from 17. A community build of the release links the kernel with the
same two. Given each on its own line at the Linker's options prompt (on one line only the first took effect), the
kernel came out with its 24 segments in MMU segments 17 to 40, the same segment names in the same roles as Apple's,
and no OS data block. It booted the Workshop, and Quit, Yes, Power_off turned the Lisa off through the new
kernel's own shutdown path.

The new kernel is 208,896 bytes against 185,344 for the one on the Workshop disks: the compiler left each
procedure's name in the code for the debugger, which Apple's shipped kernel does not have.

`tools/lisa/lisaobj.py` describes a linked program: `blocks` lists its blocks, `segments` each code segment's
name, MMU segment and length, and `check` says whether the boot loader will take it as `SYSTEM.OS`, and if not,
which option is missing. It took Apple's kernel and the final one, and refused the first for the OS data block.

### 19.4 One command

`tools/lisa/lisa-osbuild.sh --roms DIR --src DIR --profile FILE --pm FILE --out DIR` does all of this on a copy of
a 10 MB Workshop ProFile from `lisa-workshop.sh --size 10`:

1. prepares the release's files and the plan, and writes both onto the copy;
2. runs the compile script, then lists what was made and what was not;
3. checks that every object of the kernel's link list is there;
4. links with `tools/lisa/scripts/os-link.lsc` (`-O`, `+F`, the release's link list), copies the result over
   `SYSTEM.OS`, and checks it with `lisaobj.py check` and against the file on the ProFile (since section 20 it
   links and installs the low-level drivers, `SYSTEM.LLD`, as well; since section 22 it first gives each
   assembled file its segment, and after the link says whether the kernel is laid out as Apple's);
5. boots it with `tools/lisa/scripts/os-boot.lsc`, which waits for the Workshop and has the OS turn the Lisa off.

It ends with status 0 only when the kernel built from source has booted and turned the Lisa off.

Its first run, from a fresh copy of the Workshop ProFile, put 199 files on it (7,863 pages left free), built 92 of
the 96 units in the plan, linked the kernel from the 46 objects of its link list, checked it, and booted it to the
Workshop's command line; the Lisa then turned itself off. The four that did not build are not part of the kernel:
the boot loader and its file system want the boot device's driver object, which is built with the loader for each
device; a keyboard test program asks for a unit by another file name; and the configuration program stops at a
character the compiler does not accept near its end, still to be looked at.

### 19.5 What comes next

- Real years in the kernel's clock calls (docs/29, section 4), now that a changed source can be built and booted.
  Done the same day (section 20).
- The boot loaders and the low-level drivers (`SYSTEM.LLD`), each linked with its own options. The drivers were
  done the same day (section 20).
- Floppies, for the disks that come out of the build.

## 20. Real years, built from source, 14 December 2026

The first change to Lisa OS made through the build: the clock reads today's year instead of a stand-in. It is
opt-in, `lisa-osbuild.sh --years real`, and the Lisa then runs with `lisa.years=real` on the Pi or
`lisarun --years real` (section 14.3).

### 20.1 Where the year is made

The COPS keeps the year as four bits, (year − 1980) mod 16. One routine of the low-level drivers, `ClockToDate` in
`LIBHW` `TIMERS`, turns them into a year, and everything goes through it: the kernel's clock calls and the file
system's time stamps alike. A first try changed only the kernel's clock calls (`SOURCE/CLOCK`). The Pascal
compiler's banner then showed 14-Dec-26, but a file made that day was still dated 1994, so the year had to change
in the drivers too.

The drivers now read the four bits as 2021 to 2036. That window holds today, and it ends where the time stamps do:
they count seconds from 1901 as an unsigned 32-bit number, which runs out in February 2037. The bits for 2021 are 9,
so the year is 2021 + (bits + 7) mod 16. Setting the clock needs no change in the drivers, which keep the four low
bits of year − 1980. The kernel's own limits move (`SOURCE/CLOCK`):

- intervals may run to the end of 2036;
- the clock can be set to 2021–2036;
- it can also be set to 1921–1936, the century the Workshop gives a two-digit year typed at its date prompt. These
  are stored 100 years on, since 100 is not a multiple of 16 and the bits would differ;
- it still takes the old 1981–1995. A shell that finds the clock unset sets a default date of its own (the
  Workshop's is 1983, day 1), and the Workshop reads the clock back before it asks for the real date. Such a date
  reads as the year in 2021–2036 with the same four bits until the date is set.

A clock never set still reads as 1980, which the kernel takes for a dead battery. The emulator gives it the pattern
of a real COPS whose battery was lost (section 14.3), because to these drivers the old answer's bits of 0 mean 2028.

### 20.2 The rules

The changes live in `tools/lisa/edits/years.edits`, as rules for `tools/lisa/lisaedit.py`: a file, a line, how many
lines and a hash of them, then the new lines. The rules keep none of Apple's text, so they can be published while
the source cannot. `lisasrc.py prepare --edits` applies them as it copies the owner's source in. A rule whose lines
are not found once and once only stops the build, so a different copy of the source cannot be changed in the wrong
place. (That the rules keep none of Apple's text was not yet true of all of them that day: section 24.5.)

There are four rules, one in `LIBHW/TIMERS` and three in `SOURCE/CLOCK`.

### 20.3 The drivers, linked

The drivers are now built too. The inputs are those of the release's `LIBHW/BUILDLLD` exec file: the assembled
drivers, the small Pascal main program and `IOSPASLIB`. A plain link adds the OS data block that the boot loader
rejects (section 19.3), so the link uses `-O`. With `+P` (physical) the result's header differed from Apple's, and
it was not needed. The loader maps the drivers to a segment of its own choosing, so they need no `+F`. Built from
the release, they differ a little in size from the Workshop's (an older or newer source).

Installed over `SYSTEM.LLD` with the kernel, they booted the Workshop. `lisa-osbuild.sh` now links both in
`scripts/os-link.lsc`, copies both into place, and checks both against the ProFile.

### 20.4 What was checked

Each run used the kernel and drivers built by `lisa-osbuild.sh --years real` and `lisarun --years real`:

- **Dates set from the host** (`--date`): today, 2021-01-01 00:05 and 2036-12-31 23:50. The Pascal compiler's
  banner showed each date, and a new object file was dated with it in the catalog (as `lisafs.py` reads it).
- **The clock never set.** The Workshop asked for the date, as it does with Apple's own system. Entering 12/14/26
  and 10:30 set the clock to 2026-12-14 10:30: the banner showed 14-Dec-26, and a new file was dated 2026-12-14
  10:30.
- **The Workshop's file manager** lists those dates with a five-digit year (`12/14/02026`). It also gets 31 December
  of any leap year wrong: 2024 shows as 2386 and 2036 as 2398, though the catalog holds the right date. The fault is
  in that program's own conversion. It is not in the release's source, so it stays.

### 20.5 Still to do

- The Office System's own checks: looked at later the same day, once the kernel built from source ran the Office
  System (section 22.4). The desktop raises no objection to a year in 2021 to 2036; the Clock shows it, but its
  year field takes only 81 to 95. (The Clock built from source takes 21 to 36: section 23.)

## 21. A Lisa OS kernel for the 68020 and 68030, built from source, 14 December 2026

Section 15 put a 68020 or 68030 in the 68000's place with a test switch that no real chip has: the 68000's
exception frames, and MOVE from SR allowed in user state. This section is the other way round: the chip as it is,
and Lisa OS changed to suit it. `lisa-osbuild.sh --cpu 68020` (or `68030`) builds the kernel with the rules in
`tools/lisa/edits/cpu020.edits` and boots it on that chip. The kernel it makes is for those chips only. (The
rules as first committed repeated thirteen of Apple's lines beside ours; they were written again that night,
section 24.5, and the kernel built and run again.)

### 21.1 What had to change

The reading in docs/29, section 6 held, with one thing it did not foresee:

- **Frames built or taken apart by hand.** The scheduler (`PROCASM`), the fake traps the exception code builds to
  reach user state (`EXCEPASM`), the two trap 7 handlers that set the status register (`MOVER`, `STARASM1`), the
  debugger's entry (`NMIHANDLER`) and the probe for expansion cards (`STARASM3`) all assume three words. Each now
  has the format word too, and where a frame can be either format 0 or format 2 (zero divide, CHK, TRAPV), the
  scheduler looks at the format before it takes the frame off.
- **Bus and address errors.** A small routine, `FRAME20`, turns the 68020's frame ($A or $B) into the 68000's,
  with a format word under it, before the handler reads it. A fault on an instruction fetch, which is how Lisa OS
  brings in a code segment, is made to look like a JMP (An) to the address that faulted. A fault on data looks like
  the TST of the stack probe, which is how the stack grows. The handler's own rules then do what they did on the
  68000, and the instruction is run again from its start, which a 68020 can do for any instruction.
- **MOVE from SR in user state.** It is privileged from the 68010 on. Lisa OS's system code runs in user state in
  domain 0, and its libraries read the status register this way too. The privilege violation handler now does the
  instruction for the program, as a 68000 would, for the forms used: to a data register, to -(A7) and to d16(A7).
  It reads the instruction and writes the user's stack with MOVES, through the user's own MMU context. MOVEC and
  MOVES are written as words, since the Workshop's assembler predates them.
- **The intrinsic unit calls** (not foreseen). Calls between intrinsic units go through an A-line trap, and its
  handler is not in the source: it comes ready-made in `INTRINSIC.LIB`, and `LOAD`'s `Setup_IUInfo` copies it into
  the shared segment at boot and points the A-line vector at it. It takes the 68000's three-word frame off and
  goes on in user state, so on a 68020 each intrinsic call left the format word behind. The supervisor stack crept
  down two bytes at a time until, well into the boot, it ran past its segment and the bus error handler looped
  into a halt. Tracing where the stack base moved, and which store set the vector, led to it. The fix puts a front
  of five instructions in the shared segment beside the handler: it lifts the SR and the PC over the format word
  and jumps on. The handler itself is untouched.

Apple's boot loader is not rebuilt, and it takes the 68000's frames. The emulator gives the chip those frames until
the kernel puts a bus error handler of its own in RAM (`lisarun --cpu-compat=loader`, `lisa.cpu=68020-loader` on
the Pi), and the chip's own from then on. `--cpu-compat=frames,sr` picks section 15's two halves one by one, and
`--cpu-compat` alone is both, as before.

The 68020's bus error frame in the emulator now carries what a real one does for a fetch fault: the stage B
address, and the SSW's FB and RB bits. `FRAME20` reads both.

### 21.2 What was checked

On the host, with the 10 MB Workshop ProFile and the owner's source:

- The six changed assembly units assembled and `LOAD` compiled on the Workshop without errors, and the kernel and
  drivers linked and installed (`scripts/os-link.lsc`).
- That kernel booted the Workshop on a 68020 and on a 68030 with `--cpu-compat=loader`, and quit and turned the Lisa
  off. The Workshop's screen was the same as the 68000's.
- On the 68020, the Workshop assembled the same six units and compiled `LOAD` again. Every object it made was the
  same, byte for byte, as the 68000's. It then linked the kernel from them, and that kernel was the same as the one
  linked on the 68000.
- Unchanged: the kernel built from the release without these rules still boots on the 68000, and on a 68020 with
  `--cpu-compat`.
- The whole build in one command, `lisa-osbuild.sh --years real --cpu 68020`, made the same kernel and booted it on
  the 68020.
- On the Pi kernel, in QEMU's Raspberry Pi 3: a card with the ROMs and that build's ProFile, and `lisa.cpu=68020-loader
  lisa.years=real lisa.date=2026-12-14 lisa.floppy=none lisa.speed=2` in the command line. The Lisa booted from the
  ProFile to the Workshop's command line.

While checking the objects, `lisafs.py` was found to read some files wrongly: it gathered every page tagged with a
file's number, and a deleted file's pages keep their tags. A file made again under a number used before could read
back as the old one's pages. It now counts only pages the allocation bitmap marks in use, which also changed one
object in the earlier build (`OBJECT/CDCHAR.OBJ`), now read correctly.

### 21.3 Not done

- The caches. A 68020's instruction cache and a 68030's two caches are off after a reset (CACR 0), and neither
  the source release nor these rules write CACR, so on real hardware too no code can run stale; the emulator has
  no caches. Turning them on for speed would mean clearing them (MOVEC to CACR) after each code segment is loaded
  and after the A-line front is written.
- The libraries and the Office System are still Apple's builds. They run because the kernel emulates MOVE from SR
  for them (the Office System on a 68020: section 22.4). The 68030's MMU is not used; the Lisa's own MMU does the
  mapping.
- A real Pi: so far only QEMU's.

## 22. The Office System on the kernel built from source, 14 December 2026

The kernels of sections 19 to 21 were only ever booted to the Workshop. Put on an Office System ProFile (in the
place of Apple's `SYSTEM.OS` and `SYSTEM.LLD`, with `lisaput.py --replace`, which that day learned to replace a
file with one of another length), every one of them brought the desktop up with its icons but without its menu
bar, and no click did anything. No alert was shown. Apple's own Workshop kernel, put on the same disk the same
way, ran the Office System as its own does, so the emulator and the way of installing were not at fault: the
difference was in how the kernel was built.

### 22.1 What the desktop was doing

Three things were compared between a run on Apple's kernel and a run on ours:

- **The blocks read from the ProFile**, mapped back to files. Both runs read the same files up to the printing
  library. Apple's went on to the Office System's shell, the drivers of two expansion cards and the printer's
  files; ours read nothing more.
- **The traps taken.** Ours took a `TRAP #4`, several times, at one address in the kernel's code. Nothing in the
  source uses trap 4. The two bytes there were letters: part of a procedure's name, which Lisa Pascal stores
  after each routine unless told not to.
- **How it got there.** A few instructions in the shared segment (MMU segment 124, which the kernel fills for the
  intrinsic units) jumped into the kernel at an address where Apple's kernel has the first instruction of a
  routine, and ours had the tail of the routine before.

So code outside the kernel was entering the kernel at places that are right for Apple's kernels and wrong for
ours. A linked Lisa program starts with a jump table, one six-byte jump for each routine that is called from
another segment, in segment order; the kernel's is loaded at a fixed address. Apple's Workshop kernel and its
Office System kernel both have 502 entries. The first kernel built here had 539.

### 22.2 Three differences from Apple's build

The source release is the kernel's version 13.3.1; the kernels on Apple's 3.0 disks call themselves 13.3.3. That
gap cannot be closed. Three others could be, each found by comparing the lengths of the 24 code segments with
those of Apple's Workshop kernel:

1. **Two build switches.** The release's two definition files (one for Pascal, one for the assembler) have the
   performance measurements (`DEBUG1`) and the Twiggy drive's driver (`TWIGGYBUILD`) switched on. Apple's 3.0
   kernels have neither: the Lisa 2 has no Twiggy drives. Each adds routines, and so entries to the table. The
   rules in `tools/lisa/edits/release.edits` switch both off. A first guess that the debugger support (`DEBUG`)
   was off too was wrong, and made the lengths fit worse.
2. **The segment of each assembled file.** With the switches right, some 4.5 KB of code still sat in the unnamed
   segment that Apple's kernel has in six named ones, and the debugger's segment came five places later in the
   list than Apple's. All of it was assembly code. Only one of the release's assembly files names a segment. The
   release's exec file for an assembly explains it: after the Assembler it runs the Workshop's ChangeSeg utility
   on the object, with a segment name given as a parameter. The exec files that called it with those names are
   not in the release. The names were recovered from Apple's kernel instead: each assembled file's code was
   looked for in each of that kernel's segments (`CDCONFIGASM` in `fs4`, `DBGASM` in `debugRes`, `PROCASM`,
   `INITRAP`, `EXCEPASM`, `MMASM` and `NMIHANDLER` in `kr_prims`, `MOVER` in `krgenio`, `STARASM2` in `init`,
   `STARASM3` in `initcd`; the rest stay unnamed). The release's own link map, a listing of a link of 13.3.1
   kept among its exec files, shows the same placing in its segment lengths.
3. **Procedure names.** Apple's kernels have none; the source sets no option either way, and the compiler's
   default is to put them in. `lisa-osbuild.sh --names off` starts every unit with the option that leaves them
   out. This turned out not to matter to the Office System (below), and makes the kernel about 7 KB smaller.

ChangeSeg is on a Workshop disk that the build's ProFile does not have installed, and all it does to an object
file is write a segment name into each module's header where there is none. `tools/lisa/lisaobj.py chseg` does the
same on the PC: `lisa-osbuild.sh` takes the ten objects out of the ProFile after the compile, names their
segments and puts them back before the link.

With all three, the kernel has 24 segments in Apple's order, 502 jump table entries, each into the same segment
as Apple's, and 19 of the 24 segments are exactly as long as Apple's. Of the other five, one is longer by the 62
bytes of the real-years rules (section 20), and four differ by 22, 118, 54 and 10 bytes, which is taken to be the
two versions between the release and what Apple shipped.

### 22.3 What the Office System needs

Two more runs separated the causes:

- The same objects linked **without** the segment names (525 entries) stalled the desktop as before; **with**
  them (502) the menu bar came up.
- A kernel with the names of its procedures left in, whose routines therefore all sit at other addresses than
  Apple's, but with the same 502 entries, ran the Office System too.

So it is the jump table's order that the Office System's files depend on, not the addresses behind it: they were
built against Apple's kernel and reach its routines by their place in the table. `lisaobj.py jumps` prints the
number of entries and a mark made from the segment each entry jumps into; `lisa-osbuild.sh` compares it with the
mark of Apple's layout after each link and says which kind of kernel it has made. `--switches source` builds with
the switches as the release has them, which gives a kernel for the Workshop only.

### 22.4 What was checked

On the host, with an Office System ProFile installed from the owner's disks (section 17) and its parameter
memory, the kernel and drivers from `lisa-osbuild.sh --years real` put in with `lisaput.py --replace`, and
`lisarun --years real --date now`:

- The desktop came up with its menu bar. The disk's window opened (File/Print, Open), and showed its three icons.
- The Clock opened and showed today's time and date, the year as 26. Preferences opened.
- The Clock set the day and the time: typing a new day and a new hour and minute changed the Lisa's clock, and
  the kernel took the date in 2026.
- **The Clock's year field** takes only 81 to 95. That rule is in the Clock program, which is still Apple's
  build. A year typed there reaches the clock chip as the same four bits it always did, and a real-years kernel
  reads them as 2021 to 2036: 95 typed is 2027 read back, and 2026 has to be typed as 94. The date normally
  comes from the Pi (docs/29, section 4), so the field is rarely needed. Changing the rule needs the Office
  System's programs built from source. (Done for the Clock that night: section 23.)
- **On a 68020.** The whole build with `--cpu 68020 --names off` made a kernel of the same layout (section 21's
  rules change code inside routines, not the table), and booted the Workshop on the 68020. On the Office System
  ProFile, with `lisarun --cpu 68020 --cpu-compat=loader`, the desktop, the disk's window, the Clock and
  Preferences all came up as on the 68000. The Office System's own programs and libraries are Apple's builds for
  the 68000; they run because the kernel does MOVE from SR for them (section 21.1).
- **On the Pi kernel**, in QEMU's Raspberry Pi 3: a card with the ROMs, that ProFile (the 68000 kernel) and its
  parameter memory, and `lisa.years=real lisa.date=2026-12-14 lisa.floppy=none lisa.speed=2` in the command line.
  The Lisa booted from the ProFile to the Office System's desktop, with its menu bar.
- The script's double click does not open an icon on the Office System's desktop, on Apple's kernel either; the
  runs open icons from the File/Print menu.

### 22.5 Using it

The build leaves the kernel and the drivers in its output folder as `system.os.obj` and `system.lld.obj`. To run
the Office System on them, they go over the two files of an Office System ProFile from `lisa-install.sh`:

    python3 -I tools/lisa/lisaput.py lisa-profile.dc42 new-profile.dc42 \
        --replace system.os=OUT/system.os.obj SYSTEM.LLD=OUT/system.lld.obj

The parameter memory file made with that ProFile stays with it. A kernel built with `--years real` is run with
`lisa.years=real` on the Pi (`lisarun --years real`), and one built with `--cpu 68020` with
`lisa.cpu=68020-loader`. The new ProFile holds Apple's files and files built from Apple's source, and like both
stays on the owner's computer.

### 22.6 Not done

- The Office System's programs and libraries, the boot loaders and the configuration program are still Apple's
  builds. With the kernel's layout right they need no change to run; a change to any of them (the Clock's year
  field is the first wanted) needs them built from source. (The Clock was, that night: section 23.)
- The four segments that differ in length from Apple's were not looked into further.
- A real Pi: so far only QEMU's.

## 23. One command, and the Clock built from source, 14 December 2026

### 23.1 The command

The owner had asked for one command that takes a user's own ROMs, disks and copy of the source and makes a Lisa
OS they can run, checking first that everything needed is there. The three steps had each become a script that
day. `tools/lisa/build-lisa-os.sh` joins them:

    tools/lisa/build-lisa-os.sh --roms DIR --src DIR --workshop DIR --office DIR --out DIR

`--src` is Apple's source release, unpacked (the folder that holds `LISA_OS`, that folder itself or the one
above; or the release's zip file). `--workshop` and `--office` are folders of DiskCopy 4.2 images; the disks are
known by the volume names on them, so the files may be called anything, and both may be the same folder.

**The check comes first and runs nothing.** It looks for a C compiler, Python 3.6 or later and the standard Unix
tools; the four ROMs, by part number; the folders of the source that the build reads, the kernel's link list and
the Clock's source; Workshop 3.0 disks 1 to 6 and Office System 3.0 disks 1 to 5; and about 100 MB of room. It
lists everything that is missing in one go, each with what it is, and stops. `--check` does only this.

**Then five steps**, each a script that can be run alone:

1. the Workshop installed on a new 10 MB ProFile (`lisa-workshop.sh`, section 18);
2. the kernel and the low-level drivers built from source on it and booted (`lisa-osbuild.sh`, sections 19 to
   22); the command stops here if the kernel's jump table is not laid out as Apple's;
3. the Office System installed on a ProFile of its own, as its disks have it (`lisa-install.sh`, section 17);
4. the Office System's Clock built from source (`lisa-clock.sh`, below);
5. the kernel, the drivers and the Clock put over Apple's on a copy of the Office System's ProFile
   (`lisaput.py --replace`), and the Lisa started from it until the desktop's menu bar is up.

The results are `lisa-profile.dc42` and `lisa-pm.bin` in the output folder, the two files the Pi's card takes,
and the command ends by printing the words to add to `cmdline.txt` (`lisa.floppy=none lisa.years=real`, and
`lisa.cpu=68020-loader` for a 68020 kernel). `--cpu 68020|68030`, `--years stand-in`, `--names off`,
`--switches source` and `--edits` are passed to the kernel's build. Real years are the default here.
(`--ram N` came later that night: section 24.) (A sixth step, Aurora68's own tool for the desktop, came the same
day: section 26.)

A step is not repeated when its results are in the output folder and were made from the same files with the same
options: each step leaves a line in `made.txt` that names its inputs (sizes and dates of the disks, the ROMs,
the source files and the step's own scripts, and the options). `--fresh` does everything again.

Nothing of Apple's is in the repository, and the command says at its end that what it made holds Apple's
software and software built from Apple's source and may not be passed on.

### 23.2 The Clock from source

With the kernel reading the clock's year as 2021 to 2036 (section 20) the Office System showed the right date,
but its Clock would let only 81 to 95 be typed in the year field, so 2026 had to be set as 94 (section 22.4).
The rule is in the Clock program. Its source is in the release (`APPS/APCL`), with a link map of Apple's own
build beside the other link maps.

**What it needs.** The Clock uses twenty units of the system's libraries. The release names each by the path of
its object file in Apple's build tree, and building those would have meant compiling much of the libraries. It
was not needed. A Lisa library file carries the interface of each of its units in a block of its own ($92), and
the copies of the libraries on the Workshop's disks have them (the Office System's copies do not, which is most
of why they are half the size). Named without a path, a unit is found by the compiler in the libraries through
the library directory. Two units are not in the libraries: the system calls, whose interface is a file on the
Workshop's disk, and the privileged system calls, whose interface is compiled with the kernel. So the Clock is
built on the ProFile the kernel's build leaves, with one rule that rewrites its list of units
(`tools/lisa/edits/clock.edits`), and nothing but the Clock itself is compiled. The link takes the Clock, the
Pascal library and the two libraries whose units it uses, the inputs Apple's link map lists
(`tools/lisa/scripts/clock-build.lsc`).

**Is it Apple's Clock?** Built with no other change (`lisa-clock.sh --years stand-in`), the Clock came out with
three code segments of the lengths in Apple's link map (2136, 6292 and 3028 bytes) and with the same unit table,
byte for byte, as the Clock on the Office System's disks. The code could not be compared directly: Apple shipped
the Office System's programs with their code packed. A packed segment is read from its end; flag bits say for
each word whether it is in the file as it is or as a one-byte index into a table of common words, which the
system keeps in a file of its own. `lisaobj.py code FILE [TABLE]` unpacks and prints a hash of each segment's
code. **All three segments of the Clock built here have the same code as Apple's**, so the Workshop, the
libraries' interfaces and the link reproduce Apple's build of this program exactly, and a change made to the
source changes only what it says. `lisa-clock.sh --years stand-in` makes this comparison each time.

**Real years** (`tools/lisa/edits/clock-years.edits`, three rules): the first digit of the year may be 2 or 3;
the two digits must make 21 to 36; and they are a year of this century when the clock is set. The kernel built for real years takes such a year and keeps its four low bits (section 20). The Clock's
alert texts are a file of Apple's on the Office System's disk; the one message that names the years is changed
in the owner's copy (the two numbers, found by their place in the file), so that the Clock says what it now
takes.

### 23.3 What was checked

- The check, with empty folders: every missing thing listed (four ROMs, the source, six Workshop disks, five
  Office System disks, a wrong `--cpu`), nothing run, exit status 2. With everything there: one line, status 0.
- The whole command, from nothing, for the 68000 with real years: all five steps passed, and the Office System
  started from the new ProFile to its desktop, the emulator's clock at 2026. Run again, steps 1 to 4 were found
  done and only the last was repeated.
- The whole command with `--cpu 68020 --names off`. The first run stopped at the Clock: that step started the
  build's ProFile, which by then holds the 68020 kernel, on a 68000. `lisa-clock.sh` was given `--cpu`, and the
  run, taken up again from that step, passed: the Workshop compiled and linked the Clock on the 68020 kernel on
  a 68020, the Clock came out the same file as the one from the 68000 run, and the Office System started to its
  desktop on a 68020 (`lisarun --cpu 68020 --cpu-compat=loader`).
- The Clock built for real years, on the ProFile the command made, in `lisarun --years real`: the Clock opened
  and showed the date with the year 26. 27 typed in the year field was taken, then 31 (the Lisa set the COPS
  clock both times, and the year bits ended as 3, which is 2031). 95 was refused, with the alert now reading
  that the year must be between 21 and 36. The same on the 68020 ProFile, on a 68020.
- The ends of the range, after the rules were rewritten in their final form: 3 then 7 left the field waiting (a
  second digit that is refused is dropped without an alert, as in Apple's Clock), and 6 then made 36, which was
  set and shown; 2, 0 (dropped), 1 made 21; a first digit of 1 brought the alert; and 26 put the year back. The
  Lisa set its clock three times and the year bits ended as 14, which is 2026.
- **On the Pi kernel**, built again from this tree, in QEMU's Raspberry Pi 3, with a card holding the ROMs and
  the two files the command made: for the 68000 with `lisa.years=real lisa.floppy=none lisa.date=2026-12-14
  lisa.speed=2`, and for the 68020 with `lisa.cpu=68020-loader` added. Both times the log gave the clock as 14
  December 2026 with the real year, and the Lisa started from the ProFile to the Office System's desktop with its
  menu bar and its four icons.
- `lisaput.py --replace`, found on the way: replacing a file a second time, after a first replacement of
  another length, stopped with a count of pages that did not add up. A replaced file's old pages are freed but
  keep their tags, as Lisa OS leaves them, and the rewrite in place took them for the file's own. It now looks
  only at pages in use.

### 23.4 Not done

- Only the Clock is built from source among the Office System's programs. The others need the same treatment
  (their units' interfaces are in the same libraries), and the libraries themselves, the boot loaders and the
  configuration program are still Apple's builds.
- What the Lisa does when its clock runs from 2036 into 2037 was not tried: the four bits wrap to 2021, and the
  time stamps end in February 2037 (section 20).
- A real Pi: so far only the emulator on a PC, and QEMU's Raspberry Pi 3 for the kernel with the finished
  ProFile (above).
- macOS: the command is written for it as for Linux (a POSIX shell, Python 3 and a C compiler), and was run only
  on Linux.

### 23.5 The card's files

`release/lisa/` holds what goes on a Pi 3's card beside the kernel for the Lisa mode: `READ-ME-FIRST.txt`
(setting up the card, installing from the disks, the build from source, the keys, the options), `cmdline.txt`
and `config.txt`. The archive made for the owner that day is these, `kernel8.img`, `tools/get-firmware.sh`, an
empty container, an empty ProFile image and the licences; nothing of Apple's is in it.

## 24. More than 2 MB: a wide mode, and a kernel for it, 14 December 2026

The owner's list had "more memory" on it beside the 68020. docs/29, section 5, had read the source twice and
called it the riskiest item with the least to show. With a kernel build down to one command it was tried that
night, and it works: a Lisa OS built from source with one more rules file runs the Workshop and the Office System
on an emulated Lisa with 3 to 8 MB, and a program on it is given the added memory. **None of this is a Lisa.** No
Lisa had more than 2 MB; the hardware described here is Aurora68's own, it is there only when asked for, and a
kernel built for it runs nowhere else.

### 24.1 Why a Lisa stops at 2 MB

Three things stop it, one in each layer:

- **The MMU.** A segment's origin register holds 12 bits of 512-byte pages, and the board's adder drops its carry
  (section 5). A segment cannot start, or reach, past 2 MB.
- **The boot ROM** tests and counts memory itself and knows no more than the two memory boards' 2 MB. It is not
  ours to change.
- **Lisa OS.** The kernel reaches physical memory through a window of sixteen 128 KB segments at one fixed
  place in its own context, and every one of that context's 128 segments has a use (`OS` `MMPRIM`, the constants
  at its head). Its page numbers are small integers, and a few places hold 2 MB's page count as a number.

### 24.2 What Aurora68 adds: the wide mode

`lisarun --ram N` and `lisa.ram=N` on the Pi (N from 2 to 8, megabytes) give the emulated Lisa more memory than
its two boards could hold. With more than 2 MB the board has one more latch in I/O space, beside the MMU's others,
and while that latch is off (as it is from reset) nothing differs from a Lisa: the boot ROM finds and tests
2 MB, Apple's boot loader loads into them, and an unchanged Lisa OS runs in them and never learns of the rest.

The latch is at $E0E0 (off) and $E0E2 (on) in I/O space, any access, as the Lisa's own latches work; a read gives
the memory's size in 128 KB segments. While it is on (`emu68/src/lisa/lisa_mmu.c`, `lisa_board.c`):

- **Wide origins.** An origin written keeps 16 bits, and that segment's physical address is the origin times 512
  plus the offset, in 25 bits. An origin written before the latch went on stays a 12-bit one that wraps at 2 MB,
  so what the boot ROM and the boot loader mapped goes on working. Lisa OS's own routine for the registers
  already writes a whole word.
- **128 more segments.** An address whose top byte is $01 is decoded: $01000000 to $01FFFFFF are segments 128 to
  255, with registers of their own in each context. Any other top byte is ignored, as the 68000's 24 address
  lines ignore it; Lisa programs put flags there. (The CPU core's address mask is 32 bits on such a machine, and
  the board does the ignoring.)
- **The split**, a page number written at $E0E4. The reason for it is in 24.3. A wide origin's page numbers
  below the split are the first 2 MB's own pages; the next ones, as many as there is added memory, are the added
  memory; and the page numbers after those are the first 2 MB's pages from the split on. A 12-bit origin and the
  video address latch know nothing of it.

Switching the latch off (a write to $E0E0, a reset, or the boot ROM coming back over low memory) makes every
origin a 12-bit one again and forgets the split; a wide origin in the top part first goes back to the page of
the first 2 MB it showed, so that the code that switches the latch off, and its stack, stay where they are
(24.6 has why). The host test (`tools/lisa_mmu_test.c`) covers the latch, the split's two bytes, the upper
segments, a wide origin, a stack segment that lies across the split, a segment of the top part, and the way
back.

### 24.3 Two designs dropped, and why the split

The first plan, written into docs/29 that afternoon, was a second free area: leave the first 2 MB as the loader
laid them out and give the memory manager the added memory as another piece. Reading the manager again before
writing any of it showed three places where that fails, all in code that would otherwise stay untouched:

- Its compactor (`OS` `MM2`, `CLEAR_SPACE` and `MOVE_SEG`) slides whatever region lies between two free ones to
  join them. Between the two free areas would lie what the loader put at the top of the first 2 MB: the
  kernel's resident code, the supervisor's stack and the screen. Nothing marks them as not to be moved.
- Freeing a region joins it to a free neighbour in the manager's chain (`MERGE_FREE`) without asking whether
  the two are neighbours in memory; in one piece of memory they always are.
- After a move the manager finds the segment's registers by looking for the region's old page number in the
  kernel's table of segments (`REMAP_SEGMENT`). Page numbers that mean two things would be found twice.

A free area only above 2 MB, with the old one given up, fails on the second and third in the same way. So the
memory manager's own assumption was kept instead: **one piece of free memory between what the loader put low and
what it put high.** The hardware lets the added memory in at the page where the loader's top part begins, so
that the page numbers run: the bottom part, the free memory with the added memory as its upper end, the top
part. That is the split. Nothing in the manager changes, and what was mapped above the split has page numbers
higher by the added memory, which the kernel puts right once at start-up.

### 24.4 The kernel's rules

`tools/lisa/edits/mem.edits`, used by `lisa-osbuild.sh --ram N` and `build-lisa-os.sh --ram N` for N from 3 to 8.
At start-up, where the kernel makes its free memory (`OS` `STARTUP`, `AVAIL_INIT`), it now first:

1. reads the latch, which switches the wide mode on and gives the size, and stops with the system error for no
   memory on a machine that has no such latch or no added memory (a real Lisa, or the emulated one with 2 MB);
2. writes the split: the page where its free memory ends;
3. goes through its table of segments and adds the added memory's page count to every memory segment whose
   origin lies at or above the split, writing each one's registers again, which also makes them wide;
4. maps a window on all of physical memory at $01000000, in the wide mode's upper segments. The routine that
   writes the MMU's registers is in the boot loader, which is not rebuilt, and it reads the table entry of the
   segment it is given; for a segment number of 128 and more in the OS's context that is an entry of the next
   context's, which is lent for the call and put back;
5. makes the free memory longer by the added pages, and moves the screen's data up with the rest of the top
   part.

Outside start-up five places change: the window's address as Pascal and as the assembler know it (`MMPRIM`,
`PASCALDEFS`), the end stop of the memory manager's chain, which stood at 2 MB's page count (`MM4`), the check a
code segment's first byte gets (`LOAD1`), the routine that turns a buffer's address into a region and an
offset (`MMPRIM2`, `CVT_BUFF_ADDR`), which looked the segment up in a table of 124 and now takes an address in
the window as an offset into physical memory directly, and a system error's way to the boot ROM (`STARASM1`,
`DISP_ERROR`), which switches the wide mode off first.

### 24.5 The edit rules, corrected

Writing these rules showed a fault in the rules tool, and in rules already on the branch. A rule could only
replace lines, so adding a line above or below one of Apple's meant writing Apple's line again among ours; the
68020's rules (section 21) held thirteen such lines, and the first draft of these held four. The rules are meant
to hold none of Apple's text. `lisaedit.py` now has `before` and `after`, which name lines by their hash, leave
them alone and put ours beside them; the 68020's rules and these were written again with them; and a rule whose
new line is, spaces and case aside, a line of the file it changes now stops the build. One instruction is still
restated, in `EXCEPASM`, where a label stood on the instruction that our line has to come before. The earlier
form of the 68020's rules is in the branch's history (commit d5f6c66); whether that history should be rewritten
is the owner's decision.

### 24.6 What was checked

The builds and the checks of the kernels they made were run three times: with the rules as first written,
after 24.5's rewriting, and after the system error's mending at the end of this list. The figures are the last
run's; the earlier ones differed only by the page the kernel grew by with that last rule. On a PC (`lisarun`)
unless it says QEMU.

- **The hardware model.** `tools/lisa_mmu_test.sh`: 2,097,396 checks, none failed, the wide mode's among them.
- **The kernel builds.** With `--ram 4` for the 68000, 10 of the 199 source files are changed by rules and the
  kernel is 193,536 bytes, 512 more than without; with `--cpu 68020 --ram 8`, 16 files and 194,048 bytes. Both
  have the jump table laid out as Apple's 3.0 kernels, and each booted the Workshop on its machine and turned the
  Lisa off.
- **The one command**, `build-lisa-os.sh --ram 4` and `--cpu 68020 --ram 8`: both went through, and the Office
  System reached its desktop on each (a 68000 with 4 MB, a 68020 with 8 MB), the picture the same byte for byte
  as the one taken after installing Apple's. With the first form of the rules the desktop was also reached with
  3 MB and with 8 MB on the 68000.
- **On 2 MB** the kernel stops at the boot ROM's error screen with 10701, as it is meant to.
- **The Clock**, built by the Workshop running on the 4 MB kernel, is the same two files byte for byte as from
  the 2 MB build, and on the Office System with 4 MB its window shows 12/14/26.
- **That the memory is used.** `tools/lisa/lisa-memtest.sh` has the Workshop compile and run a small program
  that asks the OS for its figures, then makes data segments of 256 KB with no disk space behind them, which
  the OS must keep in memory, as many as a program's sixteen data segment numbers allow, and writes and reads
  back a word in every page:

  | Kernel and machine | Free at the start | Segments kept in memory | Pages read back wrong | Free with them |
  |---|---|---|---|---|
  | from source without these rules, 2 MB | 1,657,344 | 6 (the seventh is refused) | 0 | 84,480 |
  | memory rules, 3 MB | 2,705,408 | 8 | 0 | 608,256 |
  | memory rules, 4 MB | 3,753,984 | 8 | 0 | 1,656,832 |
  | memory rules and 68020, 8 MB | 7,948,288 | 8 | 0 | 5,851,136 |

  The 4 MB kernel has 2,096,640 bytes more free than the 2 MB one: the added 2 MB, less the one page its own
  code is longer by. At the end of the 4 MB run 2,476 of the 4,096 added pages held something, and at the end of
  the 3 MB run all 2,048. (The run before the last rule also had the 68000 with 8 MB: 7,948,800 free, 8
  segments, none wrong.)
- **The Pi's kernel, in QEMU's Raspberry Pi 3.** With `lisa.ram=4` and a card holding the ROMs and the ProFile
  from the 4 MB build: the log says `RAM 4 MiB`, the Lisa read 1,279 blocks from the ProFile and wrote 109, and
  the Office System's desktop was on the screen; that was run for each of the three forms of the rules, the last
  time with the kernel as committed after the system error's mending (it reports `git:23a1ab4`). With
  `lisa.cpu=68020-loader lisa.ram=8` and the 68020 build's ProFile (the second form): `RAM 8 MiB`, 1,280 blocks
  read and 109 written, and the desktop. With `lisa.ram=3` and the kernel that raises an error on purpose
  (below): the boot ROM's error screen with 10799.
- **Apple's own Lisa OS on a machine with 4 MB** reaches the same desktop as on 2 MB, byte for byte, and the
  latch stays off: none of the added pages was touched.
- **A system error with the wide mode on**, the last thing tried and the one that found a fault. A kernel built
  with one more rule of our own, which raises system error 10799 as soon as the free memory is made, was put on
  both ProFiles. On the Workshop's, where Lisa OS's debugger is loaded, the error went to the debugger, which
  showed its registers and the error's number and took keys: it works in the wide mode. On the Office System's
  the error goes to the boot ROM, and there the screen stood still at the hourglass. Lisa OS maps the first 2 MB
  back one to one for the ROM before it jumps there; with the mode on those origins are wide ones, the split
  still stood, and the ROM drew its picture into the added memory (62 of its pages held it) and not onto the
  screen. Two changes mended it. The kernel switches the mode off just before the jump (24.4), and the
  hardware, when the mode goes off, puts a wide origin of the top part back on the page it showed, since that
  jump's own code and stack are there; without that a kernel for 3 MB, whose added page count is not a multiple
  of 4,096, would have lost them. After both, with 3, 4 and 8 MB, the ROM's error screen shows the Lisa with a
  cross and 10799 as it does on a real one, the mode is off and no added page was touched. Restart on that
  screen (Apple-1), tried with 3 MB, starts the Lisa from the ProFile again and ends at the same screen.

- **A system error late in a session**, later the same day, with scratch rules that were not kept. The first
  errors provoked came at start-up. For a late one the kernel was built to raise 10799 when the file system
  mounts a device other than the two it mounts while starting (their numbers were read off the error screen of
  two probing builds). With 4 MB the Office System reached its desktop, Preferences was opened, and a disk image
  was put in the drive: the mount raised the error, and the boot ROM's error screen showed the Lisa with a cross
  and 10799, the same picture as before, with the mode off. 721 of the 4,096 added pages held something by then.
  One step earlier, with the error at the second mount (the Office System's shell starting, 131 added pages in
  use), the screen was right as well.
- **The 68000 with 8 MB**, later the same day, when the owner asked for a card to try on a Pi 3. The kernel reads
  the memory's size from the latch, so the one built with `--ram 4` is the one for 8 MB too. On the PC the memory
  test passed with 7,948,288 bytes free at the start, 8 segments kept and none read back wrong, and the Office
  System's desktop is byte for byte the installed picture, 721 of the 12,288 added pages holding something. On
  QEMU's Raspberry Pi 3 with the kernel at `eb5f335` and `lisa.ram=8`: RAM 8 MiB, 1,279 blocks read and 109
  written, the desktop on the screen. `release/lisa/READ-8MB-FIRST.txt` (since renamed, section 27) is the sheet that went with that card's
  files; the card holds no ProFile, which the owner builds.

### 24.7 Not done

- **Lisa OS's debugger** was seen to come up and take keys on such a kernel; none of its commands was tried.
- **One program's reach.** A program's address space is as it was: its data segments have sixteen numbers of
  128 KB. The added memory lets more programs, and more of each, stay in memory; it does not let one program hold
  more than before.
- **More than 8 MB.** The rules stop at 64 segments; the kernel's page numbers are 16-bit integers and nothing
  larger was tried. (Tried later the same day, to 15 MB: section 27.)
- **A real Pi**, and macOS for the build, as in section 23.4.
- MacWorks and anything else that is not this kernel knows nothing of the added memory.

### 24.8 Using it

    tools/lisa/build-lisa-os.sh --roms DIR --src DIR --workshop DIR --office DIR --out DIR --ram 4

makes the ProFile; it ends by printing `lisa.ram=4` among the words for `cmdline.txt`. `--ram` goes with `--cpu`.
On a PC, `lisarun --ram 4` with the same ProFile. `tools/lisa/lisa-memtest.sh --roms DIR --profile
OUT/kernel/os-profile.dc42 --pm OUT/kernel/os-pm.bin --out DIR2 --ram 4` runs the test above.

## 25. Floppies written back to the card, 14 December 2026

Until now a floppy on the Pi was a copy in memory: Lisa OS could write to it, and the changes were gone at power
off. That was the last line but one of the read-me's known limits, and it meant that a document saved to a disk
was lost, and that a blank disk initialised in the Lisa was blank again the next day.

### 25.1 Asked for, not the rule

Lisa OS writes to every disk it mounts. With nothing done by hand, a disk that is in the drive when the Office
System starts comes out with one block changed. The disk images on a card are often the only copies a person has
of master disks, so writing back is switched on with a word in `cmdline.txt`:

    lisa.floppywrite=card

Without it everything is as it was. The kernel's line for each floppy says which holds
(`...; what Lisa OS writes goes back to the card`).

### 25.2 How

- **The drive** (`lisa_sony.c`) already decoded a written track back into the image when the head left the track
  or the motor stopped, and compared each block with what was there. It now also calls `written(context, block)`
  for each block that came back changed. Nothing else in the drive changed.
- **Core 0** (`psmac_lisa.c`, `floppyWritten`) turns the block into the sectors of the image file that hold its
  512 data bytes and, in a DiskCopy 4.2 image, its 12 tag bytes, and marks them in a bitmap of the disk's own,
  with atomic operations, as the ProFile's blocks are marked.
- **Core 3** (`cardService`) writes marked sectors through the card's image service, sixteen a turn at most for
  the ProFile and the floppies together, and marks a sector again if the card was busy. The loop that did this
  for the ProFile became `writeBack` and serves both.
- **The checksums.** A DiskCopy 4.2 header carries a checksum of the data and one of the tags. Lisa OS knows
  nothing of them, so the kernel makes them: when a disk's marked sectors have all gone to the card, core 3
  works them out from the copy in memory and, if they changed, marks the header's sector. They are worked out
  while the Lisa may be writing; a block that changes meanwhile is marked after it is copied, goes to the card,
  and the checksums are made again, so they end right.
- A disk that was ejected is still written: the bitmap belongs to the disk, not to the drive.
- The card serves eight files this way at most, and the ProFile is one, so seven floppies can be written back;
  an eighth is said to stay in memory. With `mac.card=ro` nothing is written, and the kernel's line says so.

### 25.3 What was checked

- **The drive's call** (`sonytest`, on the PC): every track of a 400 KB and of an 800 KB disk is read as the head
  sees it, wiped in the image, written back bit by bit and decoded. Each block that is not all zeros must be
  named once and no other block at all; with a pattern and with two disk images, all were.
- **The Pi 3 kernel in QEMU, a 400 KB disk.** The Office System on the kernel built from source, 4 MB, started
  with a disk image on the card and `lisa.floppywrite=card`. The kernel counted 12 sectors of the image written.
  The file taken off the card afterwards differs from the original in one data byte of block 28, one byte of that
  block's tag and the header's checksums, and is byte for byte the file that `lisarun --save` wrote from the same
  start on the PC (whose checksums are made by the same routine at the end of the run).
- **The same with an 800 KB disk**, found in the card's root by name and not through `lisa.floppy=`: 12 sectors
  again, one data byte of block 52, one byte of its tag and the checksums, and again byte for byte the PC's file.
- **Without the word**: the same run; the file on the card is byte for byte the original.
- **The kernel built from the committed tree** (`eb5f335`), both images in the card's root: the first, in the
  drive, ended as before; the second, served for writing but never in the drive, is byte for byte the original.

### 25.4 Not done

- **Initialising a blank disk, or saving a document to one,** on the Pi's kernel: what was written in these runs
  is what mounting writes. The path is the same for any block.
- **Raw images** (409,600 or 819,200 bytes, no header and no tags) take the same path without the checksums;
  not run.
- **Several disks in one session, a power cut while sectors wait,** and **a real Pi**.
- A file written back has the changes of a Lisa that was switched off in the proper way only if it was: as with
  the ProFile, switch the Lisa off from its own menu and wait a few seconds before taking the power away.


## 26. A Lisa program of Aurora68's own: the processor, the memory, the speed, 14 December 2026

With the Office System starting on a Pi 3 from the ProFile the one-command build makes, the owner asked: "Can we
create a Lisa Application that shows us information about the CPU, Memory etc.", then "also, let the app
slow/speed up the CPU", then "add this app into the Image". This section is that program, how it asks the machine
what a Lisa has no way to ask, and how a program gets onto the Office System's desktop without Apple's installer.

### 26.1 Asking the machine: one instruction

A Lisa program cannot find out that its 68000 is a Pi. The first design was a port in I/O space, at `$FCE0F0`.
A test program on the Workshop that read it was stopped with a bus error: Lisa OS maps I/O space for its kernel
and gives the programs it runs no way in. A port would have needed a driver in the kernel, and the kernel is not
ours to add to on every disk.

So the emulated processor has one instruction of its own, the word `$71A6`. It is a MOVEQ with bit 8 set, which
no 68000, 68010, 68020 or 68030 has an instruction for, and Musashi's illegal-instruction callback
(`M68K_ILLG_HAS_CALLBACK`, switched on in `musashi/m68kconf.h`) hands it to the board before an exception is
taken. It works the same in user and supervisor mode (`lisa_board.c`, `illegalInstruction`; the list is in
`lisa_board.h`):

- D0.W is the number of a register, and D0.L comes back as its value (0 for a number not known);
- with bit 15 of D0.W set, D1.W is written to the register first.

| Register | What it holds |
|---|---|
| 0 | the level of this list (1) |
| 1 | the processor less 68000: 0, 10, 20 or 30 |
| 2 | the speed running, in 16ths of the Lisa's own 5 MHz |
| 3 | the speed asked for, 0 for as fast as the host goes; **written to ask for a speed** |
| 4 | the memory, in segments of 128 KiB |
| 5 | 1 while the wide mode of section 24 is on |
| 6, 7 | the host: 1 `lisarun` on a PC, 2 the Pi's kernel; and the Pi's model (3, 4) |
| 8 | the share of the host's time the Lisa takes, in per cent (`$FFFF` not known) |
| 9, 10 | seconds the machine has run, low and high word |
| 11 to 14 | blocks read from the ProFile and written to it, low and high word each |
| 32 on, 64 on | the host's name and its version, two characters a register, to a zero |

(Level 4, later the same day, adds registers 20 and 21, the memory's and the ProFile's speed, written like
register 3: section 36.)

Only register 3 is written. The board does not change the speed itself: it notes what was asked and counts the
asking, ends the time slice, and the host acts between two calls of `lisaRun`. `lisarun` sets the speed at once.
The Pi's kernel (`psmac_lisa.c`, `programSpeed`) takes one of the five choices of its own speed panel (the
Lisa's own, 2, 4 and 8 times, the Pi's best) exactly as the panel takes it, keeps it in `lisa-speed.txt` on the
card as the panel does, and refuses anything else with a line in the log, so a program cannot set what F12 could
not undo. The kernel names the Pi by its board type and itself by its commit (`describeHost`).

On a real Lisa, or an emulator without the call, the word is an illegal instruction and Lisa OS ends the program
that ran it. Nothing else of the machine changes: no Lisa software uses the word.

### 26.2 The tool

`tools/lisa/a68info/a68info.pas` is a tool for the Office System in Lisa Pascal, about 500 lines, written for
this project; `a68call.asm` beside it is the seven lines of assembler that put the word where Pascal cannot. The
window shows eight lines and a row of boxes:

    Processor    Motorola 68000
    Speed        4 times a Lisa's, 20.3 MHz
    Memory       8 megabytes, all of it in use by Lisa OS
    Free         7849 K for programs and their data
    Running on   Raspberry Pi 3 Model B
    Aurora68     git:0d86cdf, busy 100 per cent
    ProFile      1320 blocks read, 109 written
    Switched on  0:01:18

    Set the speed  [1 x] [2 x] [4 x] [8 x] [Fastest]

"Free" is Lisa OS's own figure for the room left for programs and data (its memory call), so a kernel that
does not use the memory past 2 MB shows it here. The lines that change are drawn again once a second while the
window is the active one. The speed is set by a click in a box, from a Speed menu with a check mark at the one
running, or with the keys 1, 2, 4, 8 and F; the tool then waits until the machine says it has taken the speed.
The File/Print menu has Set Aside, which puts the tool away as the Clock's does.

What a tool owes the desktop was learned from the notes in the Office System's units, which the Workshop's
libraries carry as interfaces: it opens the window manager, takes the window the desktop made for it when told,
answers when the desktop asks for the window to be closed, and says goodbye when its process ends. The menus are
built in memory in the form the menu unit keeps them in, so the tool has no file beside its program. Lisa Pascal
reads the first eight characters of a name, so every name in the source differs within them.

`tools/lisa/lisa-a68info.sh` builds it: the two sources go onto a copy of the kernel build's ProFile as Lisa text
files, and the Workshop, driven by `scripts/a68info-build.lsc`, assembles the routine, compiles the program and
links the two with the Pascal library and the system's first library. The object is 6,656 bytes. It is linked
with Apple's libraries, so it stays on the owner's computer like everything else the Workshop makes; the
repository holds the source and the script.

### 26.3 Onto the desktop

A program file on the disk is invisible to the Office System. The desktop shows what its own list names, a small
database file on each disk, and a tool is a file `{Tn}obj` under a tool number `n` with an entry in that list.
Two ways in were tried.

- **Apple's installer's way.** A file under a second name of the list makes the Desktop Manager rebuild the list
  at the next start, and it then adds every `{Tn}obj` it finds, with the name it reads from a label in the
  program file's first page. That worked, but the rebuilt entry is a tool that makes documents: a pad of
  "Aurora68 Paper" appeared beside the icon.
- **Writing the entry.** `tools/lisa/lisadesk.py` adds the entry itself, as a tool without documents, which is
  what the Clock and the Calculator are, and `lisaput.py --tool-label` writes the label. The layout of the list
  (a header that counts the entries and holds the next number, one page of entries kept in order with their
  offsets at its end, 56 bytes and a name for each) was worked out from the file on installed disks, before and
  after the desktop had added entries of its own; it is set down at the top of `lisadesk.py`. Only a list of one
  page is written, which is a disk with a few dozen things on it; a longer one is refused.

The tool has number 68, which no tool of Apple's has, and the name Aurora68. It shows in the disk's window with
the desktop's plain icon for a tool it has no picture for.

The one-command build (section 23) now has six steps: the fifth builds the tool, and the sixth puts it on the
ProFile with the kernel and the Clock. `--tool off` leaves it out. By hand:

    tools/lisa/lisa-a68info.sh --roms DIR --build OUT/kernel/os-profile.dc42 --pm OUT/kernel/os-pm.bin \
        --out DIR2 --office lisa-profile.dc42 --installed new-profile.dc42

### 26.4 What was checked

- **The port, on the Workshop**: a bus error in user mode, which is why there is an instruction instead.
- **The instruction, from a test program on the Workshop** (`lisarun`, 4 MB): the level, the processor, the
  speed, the memory (32 segments), the wide mode and the host's name read back right; a speed asked for was the
  speed running at the next read, and `lisarun` logged the change.
- **The tool on the Office System** (`lisarun`, the kernel built from source, 8 MB): opened by a double click on
  its icon; every line right; a box, the Speed menu, and the keys each set the speed, each logged by `lisarun`;
  Set Aside puts the icon on the desktop and a double click there opens it again; the Lisa switched off with the
  window open, and at the next start the desktop put the window back, a click in it brought the tool back and
  its boxes worked.
- **Both ways onto the desktop**, as above; with the written entry the list read the same after a start as
  before it, and the disk's window showed Empty Folders, Clock, Calculator and Aurora68.
- **The Pi 3 kernel in QEMU**, the same disk, a USB keyboard and mouse: the window says Raspberry Pi 3 Model B,
  the kernel's commit and how busy the Pi is; the key 8 and a click on Fastest each changed the speed, with the
  kernel's line for each and `lisa-speed.txt` written to the card and read back. (QEMU's Pi is slow: its best
  was 1.1 times a Lisa's, and the window said so.)
- **The kernel built from the committed tree** (`94e294e`) in QEMU, with the ProFile the whole command made
  (below): the Disk's window opened by a double click, the tool by a double click on its icon; the window named
  the Pi and `git:94e294e`; the key 2 set twice the Lisa's speed, with the kernel's line and the file on the
  card.
- **`lisa-a68info.sh`** from the sources to a ProFile with the tool on it, and that ProFile started and the tool
  opened from its icon.
- **The whole command, from nothing** (`build-lisa-os.sh --ram 8`, the 68000, real years): all six steps
  passed; the Office System reached its desktop on the new ProFile, and the tool on it opened from its icon and
  set the speed. The Workshop disks were a second set of images of Workshop 3.0, another dump with other file
  names, found by their volume names as before; that set had built the five steps earlier the same day. The
  kernel is byte for byte the one the first set built.
- `sonytest` and `datetest` pass with the board's change.

### 26.5 Not done

- **A real Pi.**
- **The tool on a 68020 or 68030 kernel.** The call answers on all of them and the tool is the same program;
  not run.
- **A picture of its own for the icon.** A tool's icon comes from a small font file beside its program; the
  format has not been worked out.
- **A list of more than one page**, and a disk whose desktop has never started (no list yet): `lisadesk.py`
  refuses both.
- **Apple's kernel with 2 MB**: the tool needs nothing of the kernel built from source, but it was only run on
  that one.
- More registers (the temperature, the card's free room) are a matter of adding numbers to the list; the level
  in register 0 is there so that a tool can tell.

## 27. Fifteen megabytes, 14 December 2026

When the owner asked for the Workshop's disks to be brought in, the message ended: "Once this is working you need
to see about being able to use more memory with the Lisa as the 020 or 030 can address more RAM". Section 24 had
stopped at 8 MB without having tried more. This is what more turned out to need, and where it stops.

### 27.1 What sets the limit

It is not the chip. The wide mode of section 24 already reaches the added memory through a top address byte that
no 68000's pins could carry, the emulated 68000 passes it on as the emulated 68020 does, and the mode's origins,
16 bits of 512-byte pages, reach 32 MB. Three things in Lisa OS and in the rules of section 24.4 come first:

- **Page numbers in 16 signed bits.** The memory manager keeps where a region is and how long it is as counts of
  512-byte pages in 16-bit signed integers: 32,767 pages, one page short of 16 MB. Every region's record, the
  free list and the sums the manager does with them are of that type.
- **The window.** The kernel's window on all of physical memory is the 128 segments the wide mode adds at
  `$01000000`: 16 MB.
- **The size as a byte.** The kernel reads the memory's size from the latch as a signed byte of 128 KB
  segments: 127 at most.

So the most whole megabytes is 15: 30,720 pages, 120 segments. None of the three needed touching for that. The
change is one number in the rules (the most segments the kernel accepts, 120 where it was 64), the board's limit
(`LISA_RAM_LIMIT`), and the lists of sizes the scripts take. `lisarun --ram N`, `lisa.ram=N` and `--ram N` now
take up to 15. The kernel still reads the size at start-up, so one kernel serves 3 to 15 MB; a kernel built
before this refuses more than 8.

Past 15 MB the first of the three is the wall. Page numbers would have to become unsigned, or 32 bits wide,
through the memory manager and everything that reads its records; that is a rewrite of the manager's types and
not a rule or two, and unsigned would only buy 32 MB. A 68020 or 68030 does not help with it: Lisa OS's tables
are the limit, and a program's own address space stays the 24 bits Lisa OS lays out for it.

### 27.2 What was checked

On a PC (`lisarun`) unless it says QEMU.

- **The hardware model** (`tools/lisa_mmu_test.sh`): a 15 MB machine was added to the test, with the window's
  120 segments, a word past 8 MB, the added memory's last word, the top part after it and the window's end;
  2,097,653 checks, none failed.
- **The one command**, `build-lisa-os.sh --ram 15` and `--cpu 68020 --ram 15`: all six steps passed for both, the
  kernel booted the Workshop on its 15 MB machine, and the Office System reached its desktop on each. The
  kernels are 193,536 and 194,048 bytes, as with less memory.
- **That all of it is used.** The memory test of section 24.6 kept 2 MB of data in memory, which is all one
  program's sixteen segment numbers hold, and with 15 MB that left most of the memory untouched. It was given a
  second part: the program lets go of each segment's address but keeps the segment, makes another the same way,
  writes a word in every page and lets it go, until under 700 KB is free; then it takes each back in turn and
  reads every page again.

  | Kernel and machine | Free at the start | Held at once | Pages read back wrong | Free with them | Added pages holding something |
  |---|---|---|---|---|---|
  | memory rules, 68000, 15 MB | 15,291,392 | 56 segments, 14 MB | 0 of 28,672 | 609,792 | 26,624 of 26,624 |
  | memory rules and 68020, 15 MB | 15,291,392 | 56 segments, 14 MB | 0 of 28,672 | 609,792 | 26,624 of 26,624 |
  | memory rules and 68020, 3 MB | 2,708,480 | 8 segments, 2 MB | 0 of 4,096 | 611,328 | 2,048 of 2,048 |

  `lisarun` now also says how high the used memory reaches; in all three it is the top.
- **The Pi's kernel, in QEMU's Raspberry Pi 3**, built from the committed tree (`e5fb83a`), with
  `lisa.ram=15` and the ProFile from the 68000 build: the log says `RAM 15 MiB`, the Office System's desktop
  came up, and Aurora68's tool (section 26), opened from its icon, says 15 megabytes, all of it in use by Lisa
  OS, and 15,017 K for programs and their data. The same kernel with `lisa.cpu=68020-loader lisa.ram=15` and
  the ProFile from the 68020 build: the log names the 68020 and `RAM 15 MiB`, the desktop came up, and the
  tool says Motorola 68020, 15 megabytes and 15,017 K, at four times a Lisa's speed.

### 27.3 Not done

- **A real Pi**, and the 68030 (the 68020's rules are the 68030's; not run with 15 MB).
- **The Office System with a great many tools open**, which is how a person would fill the memory. The test
  above fills it from one program.
- **More than 15 MB**, for the reason in 27.1.

### 27.4 Using it

    tools/lisa/build-lisa-os.sh --roms DIR --src DIR --workshop DIR --office DIR --out DIR --ram 15

and `lisa.ram=15` in `cmdline.txt`, which the command prints at its end. The sheet that goes with a card for it
is `release/lisa/READ-MORE-MEMORY-FIRST.txt` (it was `READ-8MB-FIRST.txt` until this day).

## 28. The Pi's ARM for Lisa programs, a Mandelbrot set and a clock, 14 December 2026

With the tool of section 26 on the Pi and the 15 MB of section 27 behind it, the owner's next message read:
"What is a good useful app or game we could make to show off the new CPU speed? Can we also look to expose the
ARM CPU like we have on the Mac also? Create a nicer clock app also to show off the graphics and our new time
capabilities". This section is the three answers: a call that lets a Lisa program hand work to the Pi's ARM,
a Mandelbrot set that is drawn either way and timed, and a clock.

### 28.1 The native call

On the Macintosh, a program gives the kernel a block of 64 bytes and an image of ARM code, and the kernel runs
the image on the Pi's own processor in its unprivileged mode, inside an arena it can be stopped in (docs/08,
`emu68/src/psmac/psmac_native.c`, `sdk/native/README.md`). The Macintosh reaches the kernel through a write to an address.
A Lisa program has no address to write to (section 26.1), so the block goes through the instruction of that
section, and the list is now at level 2:

| Register | What it holds |
|---|---|
| 0 | the level of this list (2) |
| 16 | 1 while the host takes native calls; **written with A0 the address of a block: the call is made**, and D0.W comes back as its status |
| 17, 18 | milliseconds the machine has run, low and high word |

The block is the Macintosh's (`struct a68n_block`: the mark, the operation, the status, a handle, a selector,
six arguments, the result and the time taken), and so are the operations (what the host is, load an image, call
it, let it go) and the images: what `sdk/native/a68arm.h`, `a68arm.ld` and `mkblob.py` make runs unchanged.
The milliseconds are the machine's own time, which a Lisa program can ask Lisa OS for only in whole seconds.

What is the Lisa's own is how the ARM code reaches the program's memory. A Lisa program's addresses go through
the Lisa's memory management unit, 128 segments with an origin and a limit each, and the kernel must not trust
an address a program hands it. Two routines in the board (`lisaGuestSpan`, `lisaGuestCopy`) translate a range
page by page with the program's own context, without the side effects a real access has, and answer only when
every page is memory and the pages lie one after another in it. The kernel copies the block and the image in
and out through them. For the image's own pointer into the program (`a68_mac`, which a Lisa image uses under
the same name), the kernel maps the Lisa's memory, and nothing else of the Lisa, into the arena for the ARM to
read and write but not to run; the pointer is refused for a range that is not memory, such as I/O space or the
ROM. The watchdog on the third core that stops an image after `mac.native.limit` does the same here after
`lisa.native.limit=MS` (2000 unless set, 0 for none), and `lisa.native=off` takes the calls away. The Lisa
waited while an image ran: the 68000 and the image share one core. Since 15 December 2026 a call runs in turns
with the Lisa's interrupts (section 66).

On a PC there is no ARM to run. `lisarun --native` answers the calls with a stand-in that knows the one image
of 28.2 and does its work in C, so that the Lisa's side can be tried; without the option every block comes
back "off", which a program must take as "use the 68000".

A Lisa program carries its image as data. Lisa Pascal has no constant for a block of bytes, so
`tools/lisa/lisaarm.py` writes the image as a source file for the Workshop's assembler: the bytes as words
behind two functions that give Pascal its address and its length.

### 28.2 The Mandelbrot

`tools/lisa/a68mand` is a tool for the Office System that draws the Mandelbrot set, 512 by 224 pixels (a Lisa's
pixels are half again as tall as wide), and can draw it two ways:

- **with the 68000**, a row at a time, by `mandrow.asm`: 16-bit sums with 12 bits after the point and the
  68000's own multiply, which is what a program of 1983 would have done. It runs at whatever speed the
  processor is set to, and the tool's Speed menu sets that as the tool of section 26 does;
- **with the Pi's ARM**, 56 rows at a call, by `mandarm.c`: the same picture in double precision, written
  straight into the Lisa program's own buffer.

Under the picture are the time each took and how many times as fast the ARM was. A click in the picture goes
twice as close at that point; the 68000's numbers run out at 32 times, and the ARM goes on. Keys: 6 the 68000,
A the ARM, B both with the 68000 first, S stop, O a step back, W the whole set, and 1, 2, 4, 8, F for the
speed. Where the host offers no native calls the tool says so and draws with the 68000 alone. If the Pi stops
the ARM's work, the tool says that, with the status. The lines and the Draw menu name the processor the Lisa
runs on, by the information call's register 1: "The 68000", or "The 68020" with `lisa.cpu=68020-loader`.

It answers the owner's first question: the same picture at the Lisa's own speed, at eight times, and by the
ARM is the difference made visible, and it is our own code that is timed, not Apple's.

### 28.3 The clock

`tools/lisa/a68clock` is a second clock beside Apple's, which shows the time and the date as a line of
figures. This one draws a face with hour, minute and second hands, and beside it the day, the date with its
real year (section 20), the time in figures, the day of the year and the week, a calendar of the month with
today marked, and the moon with its lit side and its age.

- The face is round on the Lisa's screen, so an oval in pixels: 162 across for each 108 down. The hands stand
  at one of sixty places, from a table of sixteen sines; Lisa Pascal's real numbers are not used.
- The hour and minute hands are needles made of lines from across the middle to the point. They and the
  figures under them are drawn once a minute. The second hand is drawn by exchanging black and white along
  its line, so drawing it again takes it away and nothing under it is redrawn.
- The time is asked of Lisa OS whenever nothing else waits, and five times a second when another window is
  the active one, so the clock goes on behind other windows. Apple's Clock uses a second program as its
  timer; this one needs none.
- The calendar turns to any month from 1901 to 2399 (a click at either end of its heading, or the Calendar
  menu, or the keys `,` and `.`, `[` and `]` for a year, T for today), with weeks from Monday or from Sunday.
  The week's number is the one counted from Mondays.
- The moon's age is the mean one, from the new moon of 6 January 2000 in months of 29.531 days. The true moon
  runs up to half a day ahead of it or behind.

The clock asks only Lisa OS, so it would run on any Lisa with this Office System; its year is right only where
Lisa OS keeps real years.

### 28.4 Built and installed together

`tools/lisa/lisa-a68tools.sh` took the place of `lisa-a68info.sh` the same day: one run of the Workshop
assembles, compiles and links all three tools (`--tools` picks some), from a script the command writes for
the tools asked for, and `--office FILE --installed FILE` puts them on a ProFile, each under a tool number of
its own: 68 Aurora68, 69 Mandelbrot, 70 Aurora68 Clock. The Mandelbrot's ARM half is compiled first, for a
big-endian AArch64, by `aarch64-linux-gnu-gcc` or what `ARMCC` and `ARMLD` name; without such a compiler the
tool is built with an image the Pi refuses and draws with the 68000. The fifth step of the one command
(section 23) is now this, and `--tool` takes `off` or a list. The objects are 6,656, 9,216 and 10,752 bytes,
linked with Apple's libraries and so not for passing on.

    tools/lisa/lisa-a68tools.sh --roms DIR --build OUT/kernel/os-profile.dc42 --pm OUT/kernel/os-pm.bin \
        --out DIR2 --office lisa-profile.dc42 --installed new-profile.dc42

The script the command writes holds the keys the Workshop is to be given. Its first form was written with the
shell's `echo`, which on some systems turns the two characters `\n` into a line's end, and the Workshop was
never given its Return: nothing was assembled. It is written with `printf` now.

### 28.5 What was checked

On a PC (`lisarun`) unless it says QEMU. QEMU is its Raspberry Pi 3 with the Pi's kernel, a USB keyboard and
mouse.

- **The three tools built by the one command's fifth step**, and installed by its sixth, on the kernel built
  from source for 4 MB: the disk's window shows Mandelbrot, Aurora68 Clock and Aurora68 beside Apple's Clock
  and Calculator, and the Office System reached its desktop. Each was then opened from that disk: Aurora68
  with its eight lines, the clock at 10:36:14, and the Mandelbrot with the stand-in, whose third line on a PC
  reads "It was 1306 times as fast as the 68000."
- **The Mandelbrot with the stand-in** (`--native`, 16 times a Lisa's speed): the first picture by the
  stand-in in 0.005 s; with B, the 68000's in 6.9 s and the line that says how many times as fast; a click
  went twice as close, six clicks to 128 times with the line that the 68000's sums stop at 32; W back to the
  whole set; the Draw menu. Without `--native` the tool says the computer offers no ARM and the 68000 draws
  the first picture.
- **The first native call from a Lisa program, in QEMU** (the kernel built from the tree before its commit,
  8 MB, eight times a Lisa's speed): the log has the arena, "native ARM calls from Lisa programs: on" and the
  image loaded, 780 bytes; the window says "The ARM of the Raspberry Pi 3 Model B" and its time, 0.07 s; with
  B the 68000 took 13.8 s and the ARM was 201 times as fast; a click went closer and a change of speed began
  the 68000's picture again. (QEMU's Pi is a slow one: its best for the 68000 was 1.2 times a Lisa's.)
- **The ARM kept in its place, in QEMU**, with an image made to misbehave in the Mandelbrot's stead, one
  fault at each step closer: reading the kernel's memory, stopped, "a bad data address"; a loop without end,
  stopped after 2000 ms; writing past the Lisa's memory, stopped; asking for a pointer to I/O space and to the
  ROM, both refused. The tool showed the status each time (6, 9, 6), the Lisa went on, and the next picture
  was drawn by the same image.
- **The clock**: opened from its icon at 10:23:46 on 14 December 2026, a Monday, day 348, week 51, the moon a
  waxing crescent on its fifth day (the new moon was on the 9th); the second hand and the figures moved each
  second; the calendar turned to January 2027 and back; twelve hours with am; weeks from Sunday; after a
  click on the desktop, with the desktop's menus in the bar, the clock went on; Set Aside left its icon on
  the desktop.
- **The kernel of commit `dcb7737` in QEMU with the 15 MB disks**, the three tools on each (`lisa.ram=15
  lisa.speed=4`). The 68000's disk: the clock opened from its icon at 10:45:20, its hands and figures moving,
  and Set Aside from its menu left its icon on the desktop; the Mandelbrot, with B, 27.7 s for the 68000 at
  four times a Lisa's speed and 0.066 s for the ARM, 422 times as fast. The 68020's disk
  (`lisa.cpu=68020-loader`): the same picture in 15.0 s by the 68020 and 0.067 s by the ARM, 223 times; the
  first native calls from a Lisa with a 68020. The lines there still said "The 68000": the tool was changed
  that day to name the processor it runs on, and built again: on a PC with the 68020 it reads "The 68020 at
  16 times a Lisa's speed" and "as fast as the 68020."
- **Both at once**: the clock open behind the Mandelbrot while the 68000 drew, the same 6.9 s; the Lisa
  switched off with both open, and at the next start the desktop put the windows back and a click brought the
  Mandelbrot back.
- `sonytest`, `datetest` and the memory unit's test pass with the board's change.

### 28.6 Not done

- **A real Pi.** The times above are QEMU's; a Pi 3's ARM is many times faster than QEMU's model of it, and
  so is its 68000.
- **Native calls with the 68030**, and from the Workshop. The call is the same on all of them.
- **An image that asks the Lisa for something** (the Macintosh's "asks", for files and memory): the block
  carries them, but no Lisa program uses them yet, and the image's C library has no Lisa side.
- **Sound, colour, a game.** The picture is the Lisa's: black and white, 720 by 364.
- **Pictures of their own for the three icons** (section 26.5).
- **A test of its own on the host for the board's address check** (`lisaGuestSpan`): it was tried through the
  tool and the image made to misbehave, in QEMU, and not by a unit test.

## 29. One folder, and fetching what is missing, 14 December 2026

The owner ran the one command's check on a Mac for the first time (it ran: the first word from macOS) with
four folders that did not exist, then with four empty ones, and asked that the build make the folders it
needs and fetch and unpack what is missing.

### 29.1 What was added

- **`--home DIR`** in place of the five folder options: `DIR/roms`, `DIR/src`, `DIR/workshop`, `DIR/office`
  and `DIR/out`, each made if it is not there.
- **`--fetch LIST`**, or a `sources.txt` in `--home`'s folder: the check is run once by itself to learn
  which of the four kinds are missing, and `tools/lisa/lisafetch.py` fetches those with curl from the
  addresses in the list, a line each of `KIND ADDRESS` (roms, src, workshop, office). A zip of disks or ROMs
  is opened and its files put in the folder; the source release's zip is kept whole and unpacked by the
  build, which now also finds it lying in `--src`'s folder. Names are kept to letters, digits, dot, dash and
  underscore. Nothing already there is fetched again.
- **`tools/lisa/lisa-known.sha256`**: the SHA-256 sums of the files the build was tested with (the four
  ROMs, the nine Workshop disks, two readings of the five Office System disks, the source release's zip), so
  that `lisafetch.py` can say of each file it fetches whether it is one of them.

### 29.2 Why the list is not in the repository

What is fetched is Apple's: the ROMs, the Workshop and the Office System were never published for copying,
and the source release has a licence that lets its reader build it and not pass it on. The repository has
held nothing of Apple's and no address of an unofficial copy since the Lisa work began, and that rule was
kept: the build fetches, but from a list that is the owner's own file, beside the owner's Lisa files. The
sums are facts about the files and are in the repository.

### 29.3 What was checked

On Linux. From one empty folder holding only a list, `--home DIR --check` made the four folders, fetched
sixteen files (four ROMs, six Workshop disks from zips, five Office System disks, the source's zip), each
reported as one of the tested files, and the check passed; a second run fetched nothing. The ROMs and the
Workshop disks fetched are the same files, byte for byte, as the ones used since section 22, and the
source's zip holds the same 773 files. The Office System disks are another reading of the same five disks:
`lisa-install.sh` installed from them and the Office System started from the new ProFile. Later the same day
the whole build ran from that fetched folder in one run (`--home DIR --ram 15`, all six steps, exit 0), and the
Office System started from its disk.

### 29.4 The first build on a Mac

The owner ran `--home` on an Apple Silicon Mac the same evening: the fetch, the check and the unpacking of the
source worked, and the build stopped in its first step, compiling `lisarun`, with nine errors of one kind:
clang has no `__builtin_setjmp` and `__builtin_longjmp` for arm64. Musashi takes its bus-error and
address-error traps through them here, a change made for the kernel, which has no C library and is built with
GCC, which has them for arm64; the PC's compilers have them too, so the host build had never met the lack.

The fix (`musashi/m68kconf.h`, `m68kcpu.h`, `m68kcpu.c`; noted in Musashi's README): a hosted build with
clang for arm64 uses the C library's instead, and on a Mac or a BSD that is `_setjmp` and `_longjmp`, which
do not save the signal mask (plain `setjmp` there makes a system call each time, and the traps are taken for
every bus error the Lisa's memory manager lives on). Musashi's own answer to that, `sigsetjmp` under
`_BSD_SETJMP_H`, was written for one trap only and is switched off, so every host runs the same code.

Checked on Linux only: clang aimed at arm64 gave the owner's nine errors before the change and none after;
`lisarun` built with gcc (the builtins), with clang and the C library's `setjmp`, and with clang for arm64
(run under QEMU's user mode) started the Lisa from the same 15 MB disk for 150 seconds each, and the three
left the same screen (the Office System's desktop) and the same disk, byte for byte; `sonytest` and
`datetest` passed. The scripts were read for commands and Python features a Mac lacks and none was found,
which is not a test. Not done: any of it on a Mac; that is the owner's next run. Without an ARM cross
compiler (`aarch64-linux-gnu-gcc`, or `ARMCC` and `ARMLD`) the Mandelbrot is built without its ARM half,
as `lisa-a68tools.sh` says when it happens.

With that fix the owner's Mac built `lisarun` and ran four of the six steps the same night: the Workshop
installed, the kernel compiled, linked and booted with 15 MB, the Office System installed and started, and
the Clock was built. Lisa time ran at about the pace of the PC here. Two faults showed, both in paths never
taken on Linux:

- **Step 5 stopped.** With no ARM compiler `lisa-a68tools.sh` writes four zero bytes in the image's place,
  and `lisaarm.py`, which makes the image into assembler source, refused them as not an image. It now takes
  them and tells the program a length of 0; the load is then refused and the Mandelbrot draws with the 68000.
  Checked on Linux with `ARMCC` set to a name that does not exist: the tool built (8,704 bytes), was put on
  an Office System disk and drew the set on `lisarun --native`, its second line saying there is no ARM.
- **`tr: Illegal byte sequence`** in step 2. The kernel's link list is Lisa text, and a Mac's `tr` stops at a
  byte that is not UTF-8. The check that every object the list names was built therefore looked at nothing
  and passed; the link itself did not depend on it and was right. The three commands now run with
  `LC_ALL=C`, and an empty list stops the build.

## 30. Other screen sizes: what is fixed where, 14 December 2026

The owner asked whether the Lisa could be given other resolutions. This is a reading, not an implementation:
the source release, the board's code and the kernel's HDMI path were read for every place the screen's size is
held. Nothing was run. The short answer has two halves. How the 720 by 364 picture is put on a monitor is
ours to choose and cheap. A Lisa desktop of another size is possible, but the size is a constant in the first
system library and in the programs, not only in the kernel, so it needs more of Lisa OS built from source
than is built today.

### 30.1 Where 720 by 364 is held

| Layer | Where | Built here? |
|---|---|---|
| Boot ROM | the screen at the top of memory less 32 KB; its own screens | No: Apple's ROM |
| Boot loader | `OS` `LOADER`: a screen of 32,768 bytes and a 512-byte area below it, in one MMU segment (125) | In the release, not rebuilt |
| Kernel | `STARTUP` (maps that segment; error 10709 if it is longer than one 128 KB segment), `STARASM1` (clears it on a system error), `CONSOLEASM` (the text console: 88 columns, 32 rows, as constants) | Yes |
| Low-level drivers (`SYSTEM.LLD`, `LIBHW`) | `MACHINE` (the call that returns the size returns two constants), `DRIVERS`, `MOUSE` and `CURSOR` (the pointer's limits and the row's bytes) | Yes |
| LisaGraf (`LIBQD`, in `SYS1LIB`) | start-up takes the screen's address from the drivers but writes the bounds as constants; row bytes follow from the width | No |
| Window Manager, menus, alerts (`LIBWM`, `LIBAM`, in `SYS1LIB`) | the largest window, the dialog's width, the menu bar's clip, the screen dump to a printer | No |
| Other libraries (`LIBTK`, `LIBTE`, `LIBFC`, `LIBQP`) | 720, 364 and the 90 by 60 dots an inch in places | No |
| Programs | the Desktop Manager (`APDM`), LisaWrite, LisaCalc, LisaList, each with 720 and 364 of its own | No (the Clock is, section 23) |

Nothing in Lisa OS 3 knows the Macintosh XL screen kit's 608 by 431, or any size but one: the release was
searched for it. The kit, with its own ROM, was for MacWorks.

### 30.2 What can be offered

- **The picture on the monitor** (kernel only, no Lisa software changed). Today there is one path: a 720 by 546
  buffer, each Lisa row shown once and twice in turn, which the Pi's video chip scales to the monitor. Options
  worth having: whole-number scaling against scaling to fit, the Lisa's tall pixels against square ones, sharp
  against smooth, and the border's shade. An exact two-by-three picture is 1,440 by 1,092, which fits 1920 by
  1200 and 2560 by 1440 and is twelve rows too tall for 1080p. About a day; it can be tested in QEMU.
- **A larger desktop** (a build option). The emulated hardware would get a register of Aurora68's own for the
  screen's place and size, off at reset as the wide mode's latch is, so the boot ROM keeps its 720 by 364 and
  the picture changes when the kernel switches. The kernel's and the drivers' constants become rules. LisaGraf's
  two numbers and the Window Manager's are in `SYS1LIB`, which would have to be built from source and keep its
  interfaces and layout exactly, since Apple's programs are linked against it; the release has its sources and
  its build list. The screen and its 512-byte area must fit one 128 KB segment as the kernel stands: 1024 by
  768, 1152 by 870, 1280 by 800 and 1440 by 720 fit; the exact double, 1440 by 728, is 480 bytes too big.
  Then the Desktop Manager, or the desktop stays in the top left 720 by 364 of a larger screen. Programs that
  ask LisaGraf for the screen would follow; LisaWrite, LisaCalc and LisaList have numbers of their own and
  would need building, each a job like the Clock's. Several days for the first working desktop, with the risk
  in the library.
- **A smaller screen**, as for the Macintosh SE's own 512 by 342 (the owner's earlier question), is the same
  mechanism the other way and the harder case: dialogs and panels laid out 720 wide would be cut off.
- **Not realistic:** another size with Apple's libraries unchanged; another size for the boot ROM's own
  screens; grey or colour.

Nothing of this is started. The first item is the one to do first, and the second waits for the owner's word.
(The library the second item needs has since been built from source, unchanged and equal to Apple's: section
38. The rules that change it, and the larger desktop itself, came the night after that: section 41.)

## 31. The 68030 as a choice of its own, 14 December 2026

The owner's list for the night began with "68030 support". Sections 15 and 21 had put a 68030 in the
68000's place and built a kernel for it, and the Workshop ran on it; what had not been done was the whole
of what the 68000 has: the one-command build for it, the Office System, fifteen megabytes, the tools, and
the kernel on a Pi.

### 31.1 What was checked

- **The one-command build** (section 29) with `--cpu 68030 --ram 15`, from the fetched folder, all six
  steps, ended with the Office System at its desktop on a 68030 with 15 MB, and printed the Pi's options
  for it: `lisa.cpu=68030-loader lisa.ram=15 lisa.years=real lisa.floppy=none`. The rules changed sixteen
  files of Lisa OS for it; they are the 68020's (the 68030 takes the same exception frames).
- **On the PC emulator** (`lisarun --cpu 68030 --cpu-compat=loader --native --speed 16`) the information
  tool said "Motorola 68030", 15 megabytes, 15,017 K free. The Mandelbrot drew its first picture with the
  68030 at sixteen times a Lisa's speed in 3.745 s and with the stand-in ARM in 0.005 s.
- **The kernel in QEMU's Pi 3** with the same disk and `lisa.cpu=68030-loader lisa.ram=15 lisa.speed=4`
  started the Office System, and the information tool, opened with the mouse, said "Motorola 68030",
  "4 times a Lisa's, 20.3 MHz", "15 megabytes, all of it in use by Lisa OS", "Raspberry Pi 3 Model B".

### 31.2 Not done

- The Mandelbrot's ARM half was not run on the 68030 in QEMU (it was on the PC emulator, and on the
  68000 in QEMU: section 28.5); the call does not depend on the chip.
- The 68030's own additions are unused: its caches stay off (section 21), its MMU is not what the Lisa's
  memory goes through, and Lisa OS has no code that would know either. A 68030 here is a faster 68020.
- Nothing on a real Pi.

## 32. The remote control, 14 December 2026

The same list asked that `aurora68.py` "move files/disk images back and forward" for the Lisa, as it does
for the Macintosh (docs/13-remote-control.md). The Macintosh takes files through a small program of
Aurora68's that runs on it. A Lisa has none, and Lisa OS has no network; but the kernel holds the Lisa's
disks in memory, so the disk images are what moves, and a file travels inside one.

### 32.1 What the kernel does

With `remote=on remote.token=...` in cmdline.txt (as for the Macintosh), core 3 runs Aurora68's network and
the remote control beside its other work. The kernel takes its address by DHCP for itself and answers as
`aurora68-lisa.local` (with the Lisa's network card on the WiFi it shares the Lisa's address since 15
December: section 50). What the remote control served for the Macintosh it serves for the Lisa:

- **The picture** (`GET /screen.png`): the Lisa's 720 by 364 pixels, or with `src=hdmi` the 546 rows HDMI
  shows, which has the screen's shape.
- **The state** (`GET /state`): on or off, the processor, memory, speed, the program counter, the ProFile's
  counts, the floppy in the drive.
- **Keys and the pointer** (`POST /input`). Keys go in through the COPS as a keyboard's do; F10 is the power
  switch and F12 the speed panel. A Lisa's mouse says how far it moved and never where it is, so a click at
  a point is done as the script mode does it on the PC (section 17): the pointer is first sent into the top
  left corner, then walked to the point in small steps, and the click waits until it is there. Across the
  whole screen that takes a few seconds of Lisa time the first time, less afterwards, because the place
  is remembered until a real mouse moves. Since the evening of 14 December 2026 a step is sent only when
  the Lisa has taken the one before (section 36.8).
- **The log** and the restart of the Pi, unchanged.

The Macintosh's file requests are refused in words. In their place:

| Request | What it does |
|---|---|
| `GET /lisa/disks` | the ProFile, the floppies, what is in the drive, the power, sectors still to go to the card |
| `GET /lisa/profile` | the ProFile's image as it is in memory |
| `PUT /lisa/profile` | another image in its place: the same size and layout, and the Lisa off (`force=1` otherwise) |
| `PUT /lisa/profile?patch=1` | only the stretches that changed, with what they hold now (since 16 December 2026, section 82) |
| `GET /lisa/floppy?n=N` | a floppy's image (`name=NAME` too) |
| `PUT /lisa/floppy?name=NAME` | a floppy image into the list; `insert=1` also puts it in the drive |
| `POST /lisa/insert?n=N` | that floppy into the drive once the drive is empty |
| `POST /lisa/power` | the power switch; `to=on` or `to=off` presses it only if the Lisa is not so already |
| `GET`, `POST /lisa/speed` | the 68000's speed, the memory's and the ProFile's pace; `cpu=`, `ram=`, `disk=` set them (section 36) |
| `GET`, `PUT /lisa/pm` | the 64 bytes of parameter memory |

An image coming in is kept apart until it is whole and has been judged; a bad or broken upload changes
nothing. A ProFile image that replaces the old one goes to the card sector by sector, as Lisa OS's own
writes do. A pushed floppy lives in memory unless a file of its name and size is on the card and
`lisa.floppywrite=card` is set. There is no eject: a Lisa ejects its disks itself. From the first request
about a floppy, the remote control decides what goes into the drive, and the turn-taking that serves an
installation stops.

### 32.2 What the script does

`tools/aurora68.py` has a `lisa` group: `disks`, `pull profile|pm|floppy`, `push profile|pm|floppy`,
`insert`, `power [on|off] [--wait]`, and three that work on files: `ls`, `get NAME` and `put FILE [NAME]`.
Those pull the ProFile's image and read or write Lisa OS's file system in it on the PC, with the build's own
`lisafs.py` and `lisaput.py` (docs/29-lisa-source.md, section 3). `put` does the whole round: it presses the power switch,
waits until Lisa OS has put everything away and the card is written, pulls the image, adds the file, pushes
the image back and switches the Lisa on. `screenshot`, `click`, `type`, `key`, `state` and `log` are the
Macintosh's commands and work as they are.

A file put this way is a file on the volume: the Workshop sees it. The Office System's desktop shows only
what it has a record of, so a document or a tool needs more than the file (`lisadesk.py` for a tool).

### 32.3 What was checked

In QEMU's Pi 3, through the testbed's file channel (`mac.remotefile=`, which carries the same requests as
the network does), with the built Office System disk:

- `state` and `lisa disks` answered while the Lisa started; `lisa pull profile` before Lisa OS had read a
  block gave the card's image byte for byte, and `lisa pull pm` the card's parameter memory.
- `lisa push profile` while the Lisa was on was refused, with the reason.
- `screenshot` gave 720 by 364 and, with `--hdmi`, 720 by 546.
- `click 660 335 --double` opened the Disk window: the pointer went to the corner and then to the icon.
- `key f12` opened the speed panel and `key escape` closed it.
- `lisa put` of a 40-byte text file took 11 s: Lisa OS turned itself off, the image came and went back, the
  Lisa started again and reached its desktop, and `lisa get` returned the same 40 bytes. After the run the
  ProFile image on the test card held the file.
- `lisa push floppy ... --insert` put a Workshop disk in the drive and the Office System asked what to do
  with a disk that is not its own; `click` on Cancel made it eject the disk. `lisa pull floppy 1` returned
  an image of the pushed size.
- `lisa power off --wait` returned when the Lisa was off and nothing waited for the card.

### 32.4 Not done

- **The network path.** QEMU's Pi has no WiFi, so only the file channel was used. The HTTP server, the IP
  stack and the WiFi are the ones the Macintosh and the Power Macintosh modes use on a Pi; in the Lisa mode
  they have not run on one.
- A ProFile image of another size (a 10 MB one in a 5 MB one's place) is refused: the card's file cannot
  be made longer from here. It is copied to the card by hand.
- A new floppy image is not written to the card as a new file, for the same reason.
- The web page at `/` is the Macintosh's and names the Macintosh.
- Typing text into a Lisa program was not tried (the keys' path was, with F12 and Escape).

## 33. A network card: TCP/IP for the Lisa from Riptide, 14 December 2026

The owner's list for the day had "get a basic TCP Stack based on Riptide working in this system, telnet,
ping etc." Riptide is the owner's own TCP/IP stack (GPL-2.0, github.com/farsonic/riptide), written for the
Amiga's 68020 and since ported to the Macintosh.

### 33.1 Where the stack runs

Not on the Lisa's processor. Riptide is about 400 KB of 68020 code; the Lisa has a 68000, programs made of
segments of 128 KiB at most, and an operating system with no place for a network stack or for other
programs to call one. The Lisa's own years had the same trouble with TCP/IP on small computers, and one
common answer was a network card with a processor of its own that ran the protocols while the computer
talked to the card. Aurora68 already lets a Lisa program run ARM code on the Pi (section 28), so that is
what was built: **the Lisa's network card is Riptide running on the Pi's ARM**, and the Lisa has a terminal
to it.

Three parts:

| Part | What | Where it lives | Licence |
|---|---|---|---|
| The card's program | Riptide's core unchanged, a small OS layer, a console and the commands (ping, telnet, host, ifconfig, status, route, arp, netstat) | Riptide's tree, `src/lisa`, branch `lisa-port`; built there as `lisa-net.a68` (ARM) and `riptide-lisacard` (a PC process) | GPL-2.0 |
| The terminal | "Aurora68 Network", a Lisa Office System tool: a window of 80 by 24 characters, the keys typed and the bytes shown | `tools/lisa/a68net/a68net.pas`, tool 71, built on the Workshop by `lisa-a68tools.sh` with the other three | MPL-2.0 (the object, linked with Apple's libraries, stays on the owner's computer) |
| The host | Runs the card's program and moves Ethernet frames between it and the network | The Pi's kernel (`psmac_lisa.c`) and `lisarun` | MPL-2.0 |

Riptide is not linked into the kernel and not copied into Aurora68's tree: the owner had decided that
earlier, and the kernel only loads the file as it loads any Lisa program's ARM image. `lisa-net.a68` is a
file of its own on the SD card, with its own licence.

### 33.2 The interface

`emu68/src/lisa/lisacard.h` is the whole of it (Riptide's tree has a copy; the two must stay the same).
The terminal owns one block of 7,264 bytes in its own memory:

- from the terminal: its columns and rows, a break flag, up to 64 bytes typed;
- from the host: whether there is a network and a link, the Ethernet address, up to 3,072 bytes of frames
  received (each after its length);
- from the card: up to 1,024 bytes for the screen, up to 3,072 bytes of frames to send, and whether it has
  more to do at once.

The work goes in turns. The terminal loads the card's program (a native-call LOAD from the address
`$A68C0000`, which the host answers from the file it holds), calls it once with the block's address, and
from then on gives it a turn with RESUME each time round its event loop: the card works for a moment,
fills its part of the block and asks to be resumed. The host fills its part before a turn and takes the
frames out after it. A turn is a native call like any other: it runs at EL0, cannot touch the kernel and
is stopped after two seconds. The screen bytes are a glass teletype's: printable ASCII, return, line feed,
backspace, bell, tab, and form feed to clear. The prompt, the echo and the line editing are the card's.

The information instruction (`$71A6`, section 26) is at level 3 for this: register 19 says whether a
card's program is there and whether the host has a network for it.

### 33.3 On the Pi

Put `lisa-net.a68` in the SD card's root. The kernel says at the start that it found it. With it there,
core 3 also runs the Pi's network (it ran Bluetooth, USB and the picture): the wired port where the Pi has
one and its cable is in, else the WiFi; `lisa.net=wifi` or `lisa.net=ether` chooses, `lisa.net=off` leaves
the card out. The WiFi is set up as for the Macintosh (docs/13-remote-control.md) and `wifi=off` must not
be in `cmdline.txt`. Frames are received only while a terminal has the card's program loaded.

Open **Aurora68 Network** in the disk's window. The card greets, asks for an address by DHCP and shows a
prompt; `help` lists the commands. The Lisa has no Control key: **Apple with a letter** sends that control
character (Apple-] leaves a telnet session), and **Apple-period** stops a running command (it did nothing
until the change of section 43.3; the menu's command did). The Network
menu has Stop the Command, Clear the Window and Start the Card Again.

(Section 53, later the same day: the tool no longer shows the card's terminal. Its commands are its own, on
LisaTCP, and the menu's last item is Start the Network Again. The kernel keeps the card running from a
program's first exchange, so frames are received whether a tool is open or not.)

Building the card's program, in Riptide's tree:

    make -f Makefile.lisa arm AURORA68=/path/to/Aurora68

It needs the same ARM compiler the Mandelbrot tool's ARM half does (section 28). The image is 388 KB as a
file and 1.5 MiB in memory, of the 4 MiB the kernel keeps for loaded images.

### 33.4 On a PC

`lisarun --card COMMAND` runs the card as a process (Riptide's `riptide-lisacard`, built with
`make -f Makefile.lisa host`): the block goes to its standard input at each turn and comes back from its
standard output. `lisarun --net BASE` gives the card an Ethernet made of two files, `BASE.tx` and
`BASE.rx`, each frame after its length, the same pair the kernel's testbed uses in QEMU (`mac.net=BASE`).
`tools/lisa/lisanet.py BASE --dhcp` is the other end on Linux: a TAP device of the PC's own, so that the PC
answers the card's ping and a server on the PC takes its telnet, and a DHCP answer for the card. Without
`--net` the card runs with no network and says so.

### 33.5 What was checked

All on a PC; the addresses are a test range on a TAP device that reaches nothing but the PC.

- **Riptide's own tests of the card** (`tests/lisa/run.sh` there, a scripted terminal against the PC
  process on a TAP): DHCP, ifconfig, status, ping by address and by name, a ping stopped, host, a telnet
  session with its option negotiation, a line service, a refused connection, a static address, link down
  and up. Passed, also with the sanitizers.
- **The terminal against a stand-in card** in lisarun (a short script that echoes and prints forty lines):
  the tool built on the Workshop first time, its icon is in the disk's window, typing is echoed, the
  window scrolls, and the Lisa shuts down cleanly with the tool open.
- **The terminal against Riptide's card in lisarun** with `--net` and lisanet.py: an address by DHCP,
  `ifconfig`, `ping` of the PC (4 sent, 4 received), a telnet session to a line server on the PC (its
  greeting shown, a line sent and answered, the server closing the connection).
- **The Pi's kernel in QEMU's Pi 3** with `lisa-net.a68` on the card image and the testbed's Ethernet
  files: the kernel found the file, the tool loaded the image (385 KB of code and data, 1.1 MB zeroed, 792
  relocations) and Riptide greeted in the Lisa's window; an address by DHCP; `ping` of the PC (4 of 4);
  the same telnet session; the power switch with the tool open, and the Lisa turned itself off with
  everything on the card.

Two mistakes on the way, for the record. The terminal's first run could not load the card: the address
`$A68C0000` had been written in the Pascal source as a negative decimal number that was 65,536 out. The
error was in the arithmetic done by hand, though for an hour the compiler was blamed for it and a
workaround written; the number was corrected and the workaround taken out. And the first run in QEMU got
no DHCP answer because the kernel starts its frame file afresh where lisarun adds to it, and the bridge
went on reading from the old place; lisanet.py now follows a file that has been started again.

### 33.6 Not done, and the limits

- **Nothing has run on a Pi.** The kernel's path from the card to the WiFi or the wired port is the one the
  Macintosh mode's network board uses, but in the Lisa mode it has only moved frames through QEMU's file
  bridge. The WiFi joining with only the card wanting it, and the remote control (section 32) and the card
  sharing one Ethernet address with two IP stacks, are untried.
- **The card works only while its terminal is the active window.** Lisa OS gives a tool its turns then.
  Set aside, the card's clock stands still and a connection is not answered; a long absence loses it.
- **Only the terminal uses the network.** No other Lisa program can open a connection: there is no call
  for it, and Lisa OS has nowhere to put one. Files are not moved by the card (the remote control moves
  files, section 32).
- **A dumb terminal.** No cursor addressing, so a shell and line programs work over telnet and full-screen
  ones do not. Riptide's notes (docs/LISA.md there) list what the card does with a server's options.
- **No Riptide on the 68000.** A port to the Lisa's own processor would need the stack cut to fit segments
  of 128 KiB and a way for Lisa OS programs to share it; it was not attempted.
- In lisarun the card's clock is the PC's while the Lisa's own time runs as fast as the PC allows, so a
  ping's second is a real one and many of the Lisa's.
- Nothing is saved: the card has no disk and starts from DHCP each time its program is loaded. An address
  set by hand lasts until the tool is closed.

## 34. A hundred and twenty-eight megabytes, 14 December 2026

The owner's list for the night had, as its second line, "Support for 128MB of RAM (020 and/or 030)". Section 27
had stopped at 15 MB that same day and said why: Lisa OS's page numbers. This is the same machine with that wall
taken down, by a second file of rules for the kernel and four more parts in the emulated hardware. It reaches
128 MB on the 68000, the 68020 and the 68030 alike on a PC, and the Pi's kernel takes `lisa.ram=128` (34.4, the
last item); no Pi has run it.

### 34.1 What set the limit, and what was found on reading

Section 27.1's three limits were confirmed in the source before anything was changed, and three more things
were found that the design study written beforehand had not seen or had put differently.

- **Page numbers in 16 signed bits**: so it is, in the record every segment and every free region has, in the
  count of free pages and in some forty variables and parameters a page number passes through.
- **The window**: 128 segments at `$01000000`, 16 MB. A free region's record lies in the free memory itself and
  is reached through the window, segments are moved through it, and disk buffers are addressed in it.
- **The size as a byte.**
- **Lisa OS's table of segments keeps 16 bits of an origin**, and the routine that writes the MMU's registers
  from it belongs to the boot loader, which is not rebuilt. So the bits above 16 cannot travel in the table.
- **That routine writes a stack segment's origin as origin + length - 128 KB, summed in 16 bits.** The sum can
  borrow from bits the routine does not have.
- **A private data segment is 896 KB at most** (seven segment numbers; a megabyte is refused), which matters
  only to the test: filling 128 MB takes 150 of them.

A 68020 or 68030 is not needed for any of it. The top byte of an address already reaches the emulated MMU on
every processor (section 24), and a program's own address space stays Lisa OS's 24 bits.

### 34.2 The hardware

In `emu68/src/lisa/lisa_mmu.c` and `lisa_board.c`, all inside the wide mode of section 24, and none of it seen
by a kernel that does not ask:

- **The size as a word** at `$FCE0E6`, in 128 KB segments (1,024 for 128 MB). The byte the latch gives stops at
  120. Until a kernel *takes* a size, by writing the word back with the latch on, the split lets in 13 MB of
  added memory and no more: a kernel built for 15 MB runs on a 128 MB machine exactly as on a 15 MB one.
- **The origins' high bits**: 512 entries at `$FCE400`, one for each segment of each of the four contexts, in
  the order of Lisa OS's own table. An origin written in the wide mode takes its bits 16 to 18 from its entry
  at that moment. The entries stay as written; they are not a one-shot latch, as the study had them, because
  the loader's routine rewrites whole runs of registers from the table and each must find its own.
- **The stack correction**: where the 16 bits written, plus the first page the limit allows, carry out of 16
  bits, the loader's sum borrowed, and the entry counts one less. The hardware does this, since the kernel
  cannot reach into the routine.
- **A window without registers**: once a size is taken, `$01000000` up to the size is, in context 0 and outside
  setup mode, the memory itself by page number, the split applied. Elsewhere and past its end, addresses decode
  as before.
- `LISA_RAM_LIMIT` is 128 MiB; `lisarun --ram N` takes 2 to 128. Switching the latch off forgets the size
  taken, the window and the entries.

### 34.3 The rules

`tools/lisa/edits/mem128.edits`: 50 rules in 13 of the kernel's files (the memory manager's eight, the data
segment calls, the loader's unit in the kernel, start-up and two assembly files). They stand in the place of
`mem.edits`, not beside it; as with every rules file, the lines replaced are known by their hash only and the
new lines are ours. What they do:

- a region's first page and its length are 32 bits in the record, which grows by 4 bytes (the assembler's
  offsets into it move with it), and so are the count of free pages and every variable a page number passes
  through;
- wherever the kernel puts an origin in the table of segments it writes the bits above 16 to the machine's
  entry as well, and where it looks a segment up by its page it compares both halves;
- real memory is reached through the new window (one constant for Pascal, one for assembly);
- start-up reads the size word, writes it back, sets the split and lays out memory with 32-bit sums;
- the end stop of the chain of regions, which stood at 2 MB's page count, stands past any page of 128 MB;
- **one flag is looked at later.** A free region keeps the links of the free chain where the other regions keep
  their flags. Through the old window a link's top byte was always 0. Through the new one it is 1 to 8, and 2
  is the flag "to be released": a free region whose neighbour lay past 16 MB was handed back to the kernel's
  pool, and Lisa OS stopped with system error 11901. It showed only from 32 MB up and only after the compiler
  and linker had run in the same session, well after the test program had read every page back correctly. The
  one walk that read the flag before looking at the kind of region now looks at the kind first.

**One kernel or two.** Two rules files, and so two kinds of kernel: `--ram 3` to `15` builds with `mem.edits`
as before, which changes seven places where the new file changes fifty, and whose kernels are the ones the
earlier sections tested; `--ram 16` to `128` builds with `mem128.edits`. A kernel of the second kind reads the size at
start-up, so one of them serves every size: the one built with `--ram 128` passed at 3, 8, 15, 16, 32, 64 and
128 MB. It needs the hardware of 34.2, and so a `lisarun` or a Pi kernel from this day on.

### 34.4 What was checked

On a PC: `lisarun`, and at the end the Pi's kernel in QEMU.

- **The hardware model** (`tools/lisa_mmu_test.sh`): machines of 64 and 128 MB were added, with the size word
  read and taken, the 13 MB let in before, the entries and their read-back, an origin past 32 MB, the stack
  correction with and without a borrow, the window's first and last word and what lies past it, the window
  shut in other contexts and in setup mode, and the latch off; 2,723,347 checks, none failed. The floppy and
  date tests pass as before.
- **A kernel for 15 MB on more**: kernels built with `mem.edits` (68000 and 68020) on machines of 15, 64 and
  128 MB: 15 MB taken, 28,672 pages written and read, none wrong.
- **The memory test** (`tools/lisa/lisa-memtest.sh`, section 27.2), whose second part now asks for segments of
  896 KB when more than 20 MB is free, up to 200 of them. One kernel for each processor, built with
  `--ram 128`, run at each size. The three processors gave the same figures wherever they were run:

  | Machine | Free at the start | Held at once | Pages written and read | Read back wrong | Added pages holding something | Highest | 68000 | 68020 | 68030 |
  |---|---|---|---|---|---|---|---|---|---|
  | 3 MB | 2,703,360 | 8 | 4,096 | 0 | 2,048 of 2,048 | 3.00 MB | passed | passed | passed |
  | 8 MB | 7,946,240 | 28 | 14,336 | 0 | 12,288 of 12,288 | 8.00 MB | passed | passed | not run |
  | 15 MB | 15,286,272 | 56 | 28,672 | 0 | 26,624 of 26,624 | 15.00 MB | passed | passed | not run |
  | 16 MB | 16,334,848 | 60 | 30,720 | 0 | 28,672 of 28,672 | 16.00 MB | passed | passed | passed |
  | 32 MB | 33,112,064 | 42 | 63,744 | 0 | 61,440 of 61,440 | 32.00 MB | passed | passed | passed |
  | 64 MB | 66,666,496 | 80 | 129,280 | 0 | 126,972 of 126,976 | 64.00 MB | passed | passed | passed |
  | 128 MB | 133,775,360 | 151 | 260,352 | 0 | 258,041 of 258,048 | 128.00 MB | passed | passed | passed |

  "Passed" is the whole run: compile and link on the Lisa, the test, its file read back from the disk, and the
  Lisa turned off from the Workshop. At 32 MB on the 68000 it was also run with 256 KB segments only
  (`--big 1000`): 124 held at once, 63,488 pages, none wrong; that is the run that had ended in error 11901.
  The handful of added pages that hold nothing at 64 and 128 MB are the last under 700 KB the test leaves free.
- **The one command**, `build-lisa-os.sh --cpu 68020 --ram 128`: all six steps passed, the kernel (194,048
  bytes, the jump table laid out as in Apple's) booted the Workshop on 128 MB, and the Office System reached
  its desktop. Aurora68's tool (section 26), opened from its icon, says Motorola 68020, 128 megabytes, all of it
  in use by Lisa OS, and 130,729 K for programs and their data.

- **The one command for the other two processors**, after the merge with section 33's tool: `--ram 128` alone
  (the 68000) and `--cpu 68030 --ram 128` each passed all six steps and reached the desktop with 128 MB.
- **The Pi's kernel.** It reaches the Lisa's memory through the same model as lisarun does, so the hardware of
  34.2 came with the merge; what it had of its own was the option's limit, which follows `LISA_RAM_LIMIT`, and
  the map of the Lisa's memory that a native ARM image sees (section 28), which stopped at 16 MiB and is now
  128. In QEMU's Pi 3, with the disk the one command built for `--cpu 68020 --ram 128` (after the merge, with
  the four tools of section 33) and `lisa.cpu=68020-loader lisa.ram=128`: the kernel took 128 MiB for the
  Lisa, the Office System reached its desktop, the Aurora68 tool said Motorola 68020, 128 megabytes, all of it
  in use by Lisa OS, 130,729 K for programs and their data, and with it still open the network tool loaded
  Riptide's ARM image, took an address, pinged the PC (4 of 4) and held a telnet session; the power switch,
  and the Lisa turned itself off with everything on the card.

### 34.5 Not done

- **A Pi.** Nothing here has run on one. A Pi 3 has 1 GB, of which the Lisa then takes 128 MB.
- **The parity error's page** is still 16 bits where the interrupt handler passes it on; the emulated memory
  has no parity errors.
- **The Office System with a great many tools open.** The test fills the memory from one program; the desktop
  with one tool open is all that was run there.
- The 68030 at 8 and 15 MB with the kernel for 128.
- **More than 128 MB.** Origins are kept to 19 bits of pages, 256 MB, and the end stop allows for more; nothing
  past 128 was tried.

### 34.6 Using it

    tools/lisa/build-lisa-os.sh --roms DIR --src DIR --workshop DIR --office DIR --out DIR --cpu 68020 --ram 128

`--ram` takes 2 to 128 and `--cpu` may be left out, or be 68030. On a PC, `lisarun --ram 128` with the disk the
command names. On the Pi it is `lisa.ram=128` in `cmdline.txt`, which the command prints at its end. To test a kernel by itself:

    tools/lisa/lisa-memtest.sh --roms DIR --profile OUT/kernel/os-profile.dc42 --pm OUT/kernel/os-pm.bin --out DIR --cpu 68020 --ram 128

## 35. The archive of Lisa software in the build, 14 December 2026

### 35.1 What was asked

The owner pointed at an item of the Internet Archive that calls itself "just about every piece of software
created for the Lisa", and asked: "Lets incorporate this into our build process and get it into the
image...well the lisa software that makes sense, not other OS's etc." The image is the ProFile the one-command
build makes (section 22 and after): the Lisa Office System 3.0 on a Lisa OS kernel built from source.

### 35.2 What the archive holds

One zip of 415 MB with 785 entries: 220 disk images (DiskCopy 4.2), 77 recordings of disks' magnetic flux,
147 photographs of disks and labels, and firmware, source and text files. By group:

| Group | What it is | In the image? |
|---|---|---|
| Office System 3.0: LisaWrite (two disks), LisaCalc, LisaDraw, LisaGraph, LisaList, LisaProject, LisaTerminal | the seven tools Apple sold for the Office System the build installs, a disk each | **yes**: this is the Lisa's own software |
| Applications "for 7/7": Label List, Lisa Calendar, Lisa Phone Book | three tools other people wrote for Office System 3 | **tried**: one is on the image, two are left out by the build (35.5) |
| LisaGuide 3.0 | the tutorial: a disk the Lisa starts from, not a tool to copy | no |
| Office System 3.0's five system disks | what the build already installs (fetched under the kind office) | already used |
| Office System 3.1: system disks, LisaProject 3.1, LisaWrite 3.1 disk 1 | the next release | no: the build installs 3.0 and its tools; 3.1 is a build of its own |
| Office System 1.0 and 2.0, and the Twiggy disks | older releases and the Lisa 1's own disk format | no: older versions, and Aurora68's Lisa is a Lisa 2/5 |
| MacWorks XL, MacWorks Plus, MacWorks with LisaBug | the Macintosh's system on the Lisa | no: another operating system |
| Xenix 3.0 (system, development and text disks, Lyrix, Multiplan) | Unix for the Lisa | no: another operating system |
| Monitor 9 to 12.3, the hardware interface disks | Apple's in-house development system | no: another operating system |
| Workshop 1.0, 2.0, 3.0 with its Supplement, the 3.9 update; BASIC-Plus 2.0, COBOL 2.0, Workshop C, QuickPort 2.0; the ToolKit 3.0 with its sources and Clascal; MacNosy | the programmer's side | not now: the build has its own Workshop ProFile (step 1), and a Workshop with the languages and the ToolKit on it is a possible later option, not part of the Office System's disk |
| Diagnostics and tests (LisaTest, burn-in, processor, peripherals and drive tests) | service disks | no: they test hardware the emulated Lisa does not have in that sense |
| Firmware (ROM contents, the I/O ROM's sources, the keyboard controller's and video ROMs) | what the owner's own ROM files already are | no |
| Flux recordings and photographs | the same disks in another form | no: the disk images are used |

Eleven disk images are taken, 400 KB each: the seven tools' eight disks and the three others.

### 35.3 How they are fetched

`tools/lisa/lisafetch.py` has a fifth kind, `software`. A line of the owner's list names one disk; the Archive
hands out a single file from inside a zip it keeps (the zip's address, a slash, the file's path in the zip),
so eleven files of 400 KB are fetched and the 415 MB are not. They go into a software folder (`--software
DIR`, or `DIR/software` under `--home`). The SHA-256 sums of the eleven files the work was done with are in
`tools/lisa/lisa-known.sha256`. No address is in the repository: the eleven lines were added to the owner's
own list, which stays outside it (29.2).

### 35.4 How they get onto the disk

The build has a seventh step, `tools/lisa/lisa-software.sh`, and `build-lisa-os.sh` takes `--software DIR`
(or `off`). With no folder, or a folder with no application's disk in it, the step is skipped with a line
that says so and the build is as it was; a second run does not repeat it.

The step installs each application the way a Lisa's owner did. The emulated Lisa is started from the finished
ProFile (`lisarun` in script mode), the diskette is put in the drive, its window is opened, each icon in it
is duplicated (File/Print, Duplicate) and the blinking duplicate is carried to the hard disk's icon. For one
of Apple's protected tools the Office System then says that this copy and all later ones can be used only
on this Lisa, and the script presses the button a person would press. LisaWrite's dictionary goes on on a
second diskette: the Lisa pushes the first out and asks for the next. Then the diskette is ejected from the
Housekeeping menu and the Lisa is switched off. One run of the Lisa for each diskette, from a copy of the
ProFile that is kept only if the tool is on it afterwards.

Nothing knows the applications by name. `tools/lisa/lisasoft.py` reads each diskette: which tool is on it,
how many pages it needs, whether a second diskette continues one of its documents, and where its icons lie
(from the desktop's own list on the diskette). Any other application's diskette for Office System 3 in the
folder is taken the same way.

A copy that is on the ProFile is not yet a tool that opens, so each copy is then tried, on a throw-away
copy of the ProFile: the ProFile's window is opened, a sheet is torn off the tool's pad of stationery and
opened (the tool itself, when it has no pad), and the menu bar is looked at. An open tool has put its own
menus beside Desk, File/Print and Edit; a refusal leaves the desktop's menus; a Lisa that went down has no
menu bar. A tool that is refused, or that brings the Lisa down, is LEFT OUT and named, in the build's
output and in `OUT/software/software.txt`.

The script language of `lisarun` (`tools/lisa/lisascript.c`) gained what this needed: `drag`; `blink` (the
pointer onto what blinks, which is how a duplicate is found); `mark` and `spot` (the pointer onto what is
new on the screen since the mark: a diskette's icon, a sheet torn off a pad); `next` (a second diskette
when the Lisa pushes the first out); `home`; and `click` and `dclick` where the pointer already is. The
pointer itself had to become exact. Lisa OS turns the mouse's counts into pixels a lot at a time, and what
a move came to depended on how the counts fell into lots: a script was right to a few pixels, which is
enough for a button and not for a menu's item or an icon 8 pixels high. A lot is now sent only when the
keyboard controller has passed the last one on, and is made of counts whose pixels are certain; the pointer
lands on the pixel the script names. `tools/lisa/scripttest.c` tests the finding of what blinks.

### 35.5 Apple's protection, and what was left out

Apple's tools are protected, and so are some of other makers'. Nothing in Aurora68 strips, patches or goes
round that: the copying is done by Apple's software on the emulated Lisa, which does what it does on any
Lisa. What it does was read off a diskette before and after its first copy, and is only ever read: each
protected program carries the number of the Lisa it is tied to, none until the first copy is made, and the
Office System writes the copying Lisa's number on the diskette and into the copy. The files in the software
folder are never written; the diskettes as the Lisa marked them are kept beside the results
(`OUT/software/disks`).

So the seven tools on the image are tied to Aurora68's Lisa, whose serial number is the same in `lisarun`
and on the Pi as long as the Lisa is given no video state ROM of its own (the Pi's kernel uses one only
with `lisa.vsrom=on`, `lisarun` only with `--vsrom`). With such a ROM the number comes from it, and the
tools would say they belong to another Lisa.

Two of the three other applications are not on the image:

- **Label List is tied to another Lisa.** Its diskette is a protected one that a Lisa copied from long ago,
  and carries that Lisa's number. The Office System copies from it without a word, and the copy then says
  it is "not licensed for use on this Lisa". The build reads the mark, leaves the diskette out before
  copying and says so. Nothing was done about it, and what to do is the owner's decision.
- **Lisa Calendar brings the Lisa down** on the kernel built from source: opening a sheet of its paper ends
  in system error 10201 (a hardware exception in system code) and the boot ROM's screen. On Apple's own
  kernel as the Office System's disks install it (2 MB, Apple's years) the same copy opens and shows its
  month. It fails the same way with 4 MB and with 15 MB, and with a date in 2022 as with one in 2026, so it
  is neither the memory nor the day. The last faults before the stop: an opcode $FFFF at $C04FE6 with a
  fault at $1F7D100, then a store in system code at $2E032C faulting at $F7A8AC. Not found further. The
  build's check sees the Lisa go down and leaves the tool out. (Found later that day, and it was the
  emulated hardware for added memory and not the kernel: section 37.6.)

Phone Dialer (the Lisa Phone Book diskette) is on the image and opens. Its diskette carries the entries of
whoever owned it, a private person's name, address and number among them, and they come onto the image
with it. The image stays on the owner's computer like everything else made from these disks; whether to
keep the tool is the owner's call.

### 35.6 Room on the disk

The eight applications that are on the image take about 2,360 of the 6,300 pages (512 bytes) that were free
on the 5 MB ProFile; 3,947 pages are free afterwards. All ten would have taken about 2,900. The 5 MB ProFile is
kept, and the image file is no bigger for it (5,175,380 bytes: a ProFile's image is always whole). A 10 MB one is possible where it is wanted: the ProFile's code takes any image of 532-byte blocks and
answers with the 10 MB drive's name above 9,728 blocks, `lisarun` has `--profile-size 10`, `lisa-workshop.sh`
has `--size 10`, and the Pi's side takes an image of up to 21 MB (a 10 MB ProFile's is 10.4 MB), so nothing
is needed there. What is missing is only the Office System's installation on a 10 MB ProFile:
`lisa-install.sh` has no size option, and that was not tried. (It has one since later that day, and the
build has `--disk 10`: section 37.5.)

### 35.7 What was checked

On a PC with `lisarun`, and one run of the Pi's kernel in QEMU's Raspberry Pi 3; nothing on a Pi.

- `scripttest`, `sonytest` and the date test pass after the changes to the script language.
- `lisafetch.py` fetched the eleven diskettes with the kind `software` from a list of eleven lines; a second
  run fetched nothing; all eleven are known by their sums.
- The whole one-command build ran with `--software` (68000, 15 MB, real years): 11 minutes 40 seconds from the second step
  on, of which the seventh step is 8 minutes 15 seconds (a run to copy and a run to open for each tool). Its earlier steps, which
  are driven by scripts too, passed with the new pointer code. A second run took 10 seconds and did not
  repeat the step. `--software off`, no option and an empty folder each skip it with their own line.
- On the image that build made, on the 68000 kernel built from source: LisaWrite, LisaCalc, LisaDraw,
  LisaGraph, LisaList, LisaProject, LisaTerminal and Phone Dialer each opened from the disk's window
  (pictures kept outside the repository). Label List was refused and Lisa Calendar brought the Lisa down,
  as above; the build now leaves both out by itself.
- LisaWrite's dictionary is whole on the ProFile (425,472 bytes from the two diskettes).
- After the branch was merged with the network card and the 128 MB work (sections 33 and 34), the step was
  run by itself on three disks the one-command build had made with `--ram 128` and all four Aurora68 tools,
  one for each processor, from a folder holding Apple's eight diskettes only (the three other makers' were
  kept out of it: the owner's own images were to carry no stranger's telephone entries, 35.5). On the
  68000, the 68020 and the 68030 kernel alike, with 128 MB: seven copied, none left out, each opened once
  by the check, 4,015 pages free afterwards; 7 minutes 14 seconds for the 68000 alone, some 10 minutes 40
  for each of the other two with another run beside it.
- The 68020 disk of those three under the Pi's kernel (the kernel of section 34, `lisa.cpu=68020-loader
  lisa.ram=128`) in QEMU's Raspberry Pi 3: the disk's window showed every tool with its pad and its folder
  of examples, a sheet torn off LisaCalc's pad opened as a spreadsheet with LisaCalc's menus, typing with no
  cell chosen brought LisaCalc's own "Before you type, make a selection", and the power switch then put
  everything on the card. So the copies made in `lisarun` are taken as this Lisa's own by the Pi's kernel:
  the number is the same in both, as 35.5 says it must be.
- The 68030 disk the same way, with the kernel built from this section's last commit of code (the one
  handed to the owner that night): a sheet of LisaWrite's paper opened with LisaWrite's menus, a line typed
  into it appeared, and the power switch put everything on the card.

### 35.8 Not done

- Nothing was tried on a Pi. The image is the same file there; the tools are tied to the Lisa's number,
  which the Pi's kernel shares without a video state ROM (seen in QEMU with LisaCalc on the 68020 disk and
  LisaWrite on the 68030 disk; the other five tools and the 68000 disk were not opened there; they were,
  later the same evening, LisaDraw on the 68020 disk and the rest on the 68000 disk: section 36.6).
- The "tied to another Lisa" refusal was seen with one diskette (Label List). A diskette tied to Aurora68's
  own number was not made and tried.
- Why Lisa Calendar brings the kernel built from source down. (Found since: section 37.6.)
- Each tool was opened; none was used further than a line typed into LisaWrite (nothing saved or printed,
  no LisaTerminal session).
- The applications were run on kernels built for 15 MB (68000) and for 128 MB (all three processors); not
  with 2 MB, which is Apple's own size and the tightest, and not on Apple's own kernel by the step.
- An Aurora68 tool cannot be added to a disk after the applications: `lisadesk.py` writes a desktop list of
  one page and refuses a longer one, and the applications make it longer. The build's order (tools in step
  6, applications in step 7) avoids that; adding a tool later means building again.
- The open check reckons where a pad lies in a ProFile window that has never been opened, up to seven rows
  of icons. Beyond that, or in a window that has been opened, a copy is kept unchecked and said to be.
- A window too small for the duplicates of two of its icons, and a list-view window whose document
  continues on a second diskette, are refused by the planner (such a diskette is left out with that
  reason). None of the eleven is like that.
- Office System 3.1 with its tools, the Workshop languages and the ToolKit: later options (35.2).
- The Office System on a 10 MB ProFile (35.6). (Done since: section 37.5.)

## 36. The memory's and the disk's speed: a Lisa as slow as a Lisa, 14 December 2026

### 36.1 What was asked

The 68000's speed had been the owner's to set since the first Pi kernel (section 11.2: the F12 panel,
`lisa.speed=`), and from the Lisa's own desktop since the Aurora68 tool (section 26). On the night of the
software archive he asked for the rest: "Update the aurora utility to also set the RAM speed and disk speed
to allow simulation of original Lisa speeds".

Two things stood between Aurora68's Lisa and an original one even with the 68000 at 1×. The ProFile answered
every block in half a millisecond, which no hard disk of 1983 did. And the memory was only as slow as a
Lisa's when the 68000 was: at 2× and above the board dropped the Lisa's memory timing altogether, so there
was no way to have a fast processor on a Lisa's own memory, which is what an accelerator card in a real
Lisa would have had to live with.

### 36.2 Three speeds

There are now three settings, each one of the same five choices: 1× (the original part's own pace), 2×, 4×,
8×, and no limit.

| | 1× is | no limit is | default |
|---|---|---|---|
| the processor | 5.09376 MHz | as fast as the Pi keeps up | `lisa.speed=` |
| the memory | a slot of four 5 MHz cycles for every access | as fast as the processor | no limit |
| the ProFile | an ST-506's seeks and turning | half a millisecond a block | no limit |

The defaults of the two new ones are what the machine did before, so nothing changes for a card that does
not ask. All three at 1× is the original Lisa; the tool and the command call that "an original Lisa" and
set it in one step.

### 36.3 The memory

The Lisa Hardware Reference Manual says the processor cannot use the memory while the video does, and that
the wait states this causes make every instruction a whole number of four-cycle slots long. The board has
done that at 1× since section 11 (`lisaCpuInstructionHook`), and still does.

The new setting (`lisaSetRamSpeed`, `ram16` in sixteenths of the Lisa's own) is for the processor that is
faster than the memory. The memory then gives one access in each slot of four of the Lisa's cycles, divided
by the memory's speed; the processor, at its own speed, has already counted the bus cycle the access is
part of (four of its cycles on a 68000, three on a 68020 or 68030); the board charges the difference to
every access of the RAM the processor makes (`ramPace`, `access`). At 8× on a Lisa's own memory that is 28
cycles more for each word read or written, instruction words included. ROM and I/O are not touched: I/O
already had its own rule (section 11.2). A processor no faster than the memory pays nothing, so 1× and 1× is
exactly the machine of section 11.

This is a model of a faster processor waiting for a Lisa's memory, not a copy of any accelerator: none was
measured, and none is known to have been sold for the Lisa.

### 36.4 The ProFile

A 5 MB ProFile is a Seagate ST-506 with Apple's controller. The figures are from the performance table of
Seagate's ST506/ST412 OEM manual (section 1.2.3): 3,600 turns a minute, 153 cylinders, 4 heads, 3 ms from
one track to the next, 15 ms for the arm to settle, and, settling included, 85 ms for an average seek and
205 ms for the longest. The ProFile's 16 blocks a track follow from its size: 153 cylinders of 4 tracks of
16 blocks are its 9,728 blocks and some spares.

`lisaProfileSetSpeed` gives the drive that mechanism to wait for (`lisaProfileMechanism` in
`lisa_profile.c`): the arm goes to the block's cylinder, the disk turns until the block comes under the
head, and the block passes. One turn is 16.67 ms and a block 1.04 ms of it; where the disk stands follows
from the machine's time alone. A write that is read back to verify takes one turn more. At 2×, 4× and 8×
every one of those times is divided.

What is a model and not a measurement:

- A seek of n cylinders takes 18 ms and 1.24 ms for each cylinder after the first: a straight line from the
  manual's one track (3 ms and the settling) to its longest seek. A third of the disk then takes 80 ms where
  the manual's average is 85.
- Blocks are taken to lie in order round a track and from one head to the next, with no interleave and no
  spared blocks moved elsewhere.
- The ProFile's own controller steps the arm itself; it is taken to be as quick as Seagate's table.
- The identity block the boot ROM asks for comes from the controller's ROM, without the mechanism.

No ProFile was timed for this. The drive's read-ahead of a track, if a ProFile has one, is not modelled.

### 36.5 Where they are set

- **The tool on the Lisa's desktop** (`tools/lisa/a68info`, section 26). Three rows of five boxes, Processor
  speed, Memory speed and ProFile speed, and a fourth row, All three, with "An original Lisa" and
  "Fastest". Beside the Speed menu there are a Memory and a ProFile menu, and the Speed menu has the two
  presets. Keys: 1, 2, 4, 8 and F for the processor as before, M and D step the memory and the ProFile
  through their five choices, O is an original Lisa and A is all three the fastest. On a host whose
  information call is older than level 4 the tool shows the processor's row alone, as it was.
- **The information call** (section 26.1). Level 4 adds register 20, the memory's speed, and register 21,
  the ProFile's, in sixteenths with 0 for no limit. They read what runs and are written to ask, as register
  3 is; the board notes what was asked and the host acts.
- **The F12 panel.** A line shows the memory's and the ProFile's choice. M and D step them, O sets all
  three to a Lisa's own.
- **`cmdline.txt`.** `lisa.ramspeed=1|2|4|8|max` and `lisa.diskspeed=1|2|4|8|max`. An original Lisa at
  power-on is `lisa.speed=1 lisa.ramspeed=1 lisa.diskspeed=1`.
- **`lisa-speed.txt`.** The file of section 16 has four more lines: `ram=` and `disk=` with the choice,
  each followed by the `lisa.ramspeed=` or `lisa.diskspeed=` that `cmdline.txt` had when it was made. Each
  of the three is judged by itself at the next start: the file's choice holds while its line of
  `cmdline.txt` is unchanged. A file of the old two lines still sets the processor alone.
- **The remote control.** `GET /lisa/speed` answers the three; `POST /lisa/speed?cpu=W&ram=W&disk=W` sets
  any of them (`1x`, `2x`, `4x`, `8x`, `max`). `aurora68.py lisa speed` shows them, `lisa speed original`
  and `lisa speed fastest` set all three, and `--cpu`, `--ram`, `--disk` set one. `/state` gives
  `ram_speed` and `disk_speed` beside `speed`.
- **`lisarun`.** `--ram-speed X` and `--disk-speed X` (a number of times, or `max`).

A choice made in the tool, the panel or by the remote control is taken at once and kept on the card.

### 36.6 What was checked

- `profiletest` (built by `tools/lisa/build.sh`): no mechanism costs nothing; the next block of a track
  follows at once; a block just missed takes a turn; one cylinder, 51 and 151 cylinders take the model's
  times; twice the pace halves them; a verified write takes a turn more; the identity block does not wait.
- In `lisarun`, the Office System of the 128 MB builds was started to the desktop, the Disk's window
  opened and the Lisa switched off with its power switch, all by script and all to a clean end: the 68000
  disk with all three at 1×; with the processor at 8× and at 16× on a 1× memory, a 1× disk, or both; with
  4×, 2× and 8×; the 68020 disk at 8×, 1×, 1× and the 68030 disk at 1×, 1×, 1×. A fast processor on a slow
  disk was the combination to watch, since section 15.1 found the boot ROM giving the ProFile a number of
  passes of a loop, not a time; none ran out.
- With neither new setting given, a run is the same to the cycle as before the change (the same emulated
  time at the script's end and the same last screen).
- The tool, rebuilt on the Workshop and put on the 68000 disk: in `lisarun` its window showed the three
  rows and the presets; O, a click on Memory 8×, a click on ProFile 2×, M, D, the Memory menu's first item
  and both preset boxes each did what they say, seen in the boxes and in `lisarun`'s log.
- The Pi kernel in QEMU's Pi 3 with `lisa.speed=8x lisa.ramspeed=1x lisa.diskspeed=1x`: the log named the
  three, the Office System started, the F12 panel's M, D and O changed and saved them, the tool showed the
  kernel's choices and its keys A, M, D and 4 changed them (the log: "a Lisa program: the memory at max"
  and so on), and F10 switched the Lisa off cleanly. `lisa-speed.txt` on the card then held six lines.
- A second start from that card with a file made by hand to tell the cases apart (`ram=2x` written for
  `lisa.ramspeed=1x`, `disk=2x` for `lisa.diskspeed=1x`) and `lisa.ramspeed=max lisa.diskspeed=1x` in the
  command line: the processor came from the file, the memory from `cmdline.txt`, the disk from the file.
- `aurora68.py lisa speed` through the testbed's file channel: shown, `--json`, `--ram 2x --disk 4`
  (changed; the same again: as it was), `original`, `fastest --cpu 8`, and a wrong word refused.
- The kernel of the commit itself (`e30e825`) in QEMU's Pi 3 with the 68000 disk that has the seven
  applications and the rebuilt tool, at 8×, 1×, 1×: the desktop, the Disk's window, the tool (which named
  that commit and the three choices), and a clean end with F10. This is where the remote control's pointer
  was seen to miss (section 36.8).
- The kernel with the pointer put right (`7effe1b`), the same disk and words: a click sent while the Lisa
  was still reading its disk landed on the pixel asked for and opened the Disk's window; the tool opened
  at its icon's own place; clicks on Memory 2×, ProFile 4× and "An original Lisa" each did what the box
  says (the log: "a Lisa program: the memory at 2x", "the ProFile at 4x", then the 68000, the memory and
  the ProFile at a Lisa's own). Then, with all three at a Lisa's own pace, a sheet was torn off LisaCalc
  Paper and opened as a spreadsheet, and F10 switched the Lisa off with everything on the card;
  `lisa-speed.txt` held `1x`, `ram=1x`, `disk=1x`. This is the first time an application of the 68000
  disk was opened under the Pi's kernel.
- The same kernel with the 68030 disk and the words of an original Lisa, `lisa.speed=1 lisa.ramspeed=1
  lisa.diskspeed=1`: the desktop, the Disk's window, the tool ("Motorola 68030", all three at 1×); a click
  on "Fastest" set all three free, F10 switched the Lisa off, and the file on the card said so.
- Two commits that change words only followed (the log and the F12 panel said "68000" whatever processor
  was fitted). The 68020 disk was run on each. On `160ec78`, started with `lisa.speed=4` and neither new
  word: `aurora68.py lisa speed original` set the three, the tool showed them, a click on Memory 4× and
  the panel's D changed one each. On `f54d250`: the panel named the 68020 and its M set the memory to 1×,
  a sheet was torn off LisaDraw Paper and opened as a drawing, and F10 switched the Lisa off;
  `lisa-speed.txt` held `4x`, `ram=1x`, `disk=max`, with the two command-line words it was made under
  written as absent.
- The four applications not yet opened under the Pi's kernel, on `f54d250` with the 68000 disk at 8×:
  a sheet torn off LisaGraph Paper, LisaList Paper, LisaProject Paper and LisaTerminal Paper, each opened
  (a graph with its table, an empty list asking for its columns, a chart with its start and end, a
  terminal's empty page) and set aside, then F10 to a clean end. All by the remote control's `click` and
  `drag`. Two things about driving the Office System this way: a double click on the Disk's icon does not
  bring its window forward while an application's covers it, and `drag 100 8 110 23` (File/Print, Set
  Aside Everything) does clear the screen, after which the Disk opens again. With these, each of the
  seven applications has been opened once under the Pi's kernel in QEMU, on one disk or another.

### 36.7 Not done

- Nothing was tried on a Pi.
- The floppy keeps its own timing (the 6504 and the drive of section 12), which was a Lisa's already; there
  is no setting for it.
- The widget of a Lisa 2/10 and a 10 MB ProFile have other mechanisms; the model is the 5 MB ProFile's
  whatever the image's size.
- The video's share of the memory is the manual's rule of four-cycle slots, not a cycle-exact model of
  when in a line the processor is shut out.
- How long anything of Apple's takes at each setting was not written down here: the Lisa OS source's
  licence does not allow benchmarks of it to be published.

### 36.8 What the slow disk showed: the remote control's pointer

The first run of the finished kernel in QEMU had the ProFile at its own pace, and the remote control's
second click missed: asked for the Aurora68 icon, the pointer stood nine pixels lower, on the window's
scroll bar. On a Lisa with nothing to do the same click was right to a pixel or two.

The reason is how Lisa OS reads its mouse (section 35's script work had met it on the PC already). The
keyboard controller hands the mouse's counts over in lots, and Lisa OS turns each lot into pixels by
itself: a count across is a pixel, a lot of n counts down is (5n + 5) / 8 pixels, and a lot of more than
eight counts is taken for a sweep of the arm and stretched. The kernel's remote control still did what the
script player had done before that work: two counts every hundredth of a second, whether or not the last
ones had been taken, reckoning three counts for two pixels. While the Lisa reads a block from a disk that
now takes a real drive's time it takes nothing from the controller, the counts pile up, the lots grow, and
the pointer goes further than was reckoned. With the disk at "no limit" the Lisa was never away long
enough for it to show.

`pointerStep` in `psmac_lisa.c` is now the script player's: a lot goes out only when the controller has
passed the one before on, and is made of counts whose pixels are certain (up to four across; one, a
pixel, or three, two pixels, down). After 400 looks without the lot being taken it is added to, so a Lisa
that reads no mouse does not hold the remote control for ever. Checked as section 36.6 says. One thing
that looked like a second miss was not: opening an icon half hidden at the window's lower edge makes the
Office System scroll the window to show it, so what is clicked next has moved.

## 37. Five changes to Lisa OS and its build, 14 December 2026

### 37.1 What was asked

With the applications on the image the owner asked three things at once: whether a new image now holds all
the Lisa's applications, "Can we change the version number of Lisa OS to be customised?", and "What other
changes should we make or patch in the OS". The answer to the last was a list of five, and the word back
was "Start work on all 5": the limit of 2030 that the release's notes give the time stamps, the years after
2036, why Lisa Calendar stops the kernel built from source (section 35.5), a 10 MB disk for the Office
System (section 35.6), and the first system library from source, which the screen sizes of section 30 wait
for. The library has section 38 to itself. The version number came first.

### 37.2 A version number of one's own

The kernel carries its version twice in one line of its start-up unit, as a number and as text: 1331 and
13.3.1 in the source release, 1333 on Apple's Office System 3.0 disks. The number is what a program is told
when it asks the system for the versions of its parts, and what the Workshop prints.
`lisa-osbuild.sh --osversion A.B.C` (and the same option of `build-lisa-os.sh`) writes both with one rule,
`tools/lisa/edits/osversion.edits`: the number is A × 100 + B × 10 + C, held in sixteen bits, so A goes
from 1 to 327 and B and C are a digit each. The Aurora68 tool asks for the versions and shows the kernel's
as a line of its window, "Lisa OS 13.3.1" on a kernel built without the option.

Nothing else reads the number that was found: the Office System and the seven applications start on a
kernel that calls itself 13.4.0.

### 37.3 The time stamps, and a fault of Apple's on the last day of a leap year

Lisa OS dates everything in seconds from 1 January 1901, 32 bits without a sign, which run out on 7 February
2037. A date is turned into that count and back by two routines of the low-level drivers (`LIBHW`,
`TIMERS`), and the release's notes give 2030 as the last year they are good for. Read through, their
arithmetic holds to the count's end: nothing in them stops at 2030.

To have the Lisa say so there is `tools/lisa/lisa-datecheck.sh`. It writes a small Pascal program, has the
Workshop compile, link and run it on a kernel built from source, and reads its answers back: every day the
stamps can hold is turned into a stamp and back, each a day's seconds after the one before, and the clock
is read three ways (through the drivers, through the kernel's call and through a stamp) on the last evening
of the kernel's sixteen years.

The first run did not pass, and not at 2030. Of 49,674 days, 34 came back wrong: the 31 December of every
leap year, which came back as day 4 of the year 365 years after the first of its four, 1992's as day 4 of
2354. Two lines of the routine that turns a stamp into a date put the two numbers for that one day, its
place in the year and its year in the cycle, in each other's halves of a register. The same answer came
from Apple's own Workshop 3.0 as its disks install it, so the fault is not the release's alone: Apple's
Lisa OS 3.0 dates the last day of a leap year wrongly wherever it turns a stamp back into a date. One rule
mends it (in `years.edits` and `years-from.edits`; the two lines are known by their hash and one line of
ours takes their place), and with it all 49,674 days go there and back.

A kernel built with `--years stand-in` keeps Apple's routine as it is, with the fault: that choice is for a
system as Apple shipped it.

### 37.4 The years after 2036

Two things end in 2036 on a kernel built with `--years real` (section 20). The clock chip keeps four bits
of the year, read as 2021 to 2036; and the stamps end in February 2037.

`--years YYYY`, with a year from 2022 to 2049, builds a Lisa OS for the sixteen years from that one
(`tools/lisa/edits/years-from.edits`, filled in by the build; `clock-from.edits` does the same for the
Office System's Clock). The four bits mean what they always did, the year less 1980 in sixteens, so the
emulator gives the clock chip the same bits whichever sixteen years are built; it is told which sixteen
with `lisa.years=YYYY` on the Pi and `lisarun --years YYYY`, for the dates the Lisa sets and to refuse a
date outside them. A Lisa can so be built again for later years when its sixteen run out.

Such a system counts its stamps from 1929 and not from 1901. 1929 is 28 years later and has 1901's
calendar, the same weekdays and the same leap years (2000 was one, and 2100 lies past the end), so the two
routines change by one number each and the stamps last until February 2065.

**The price** is that a date written by a system that counts from 1901, Apple's or one built with `--years
real`, is read 28 years late by one built this way: the files on Apple's disks, of 1984, show as 2012, and
a document moved from one kind of system to the other moves 28 years with it. That is why `--years real`
stays the default and stays as it was, and why this is the builder's choice.

A system built for years that today is not in can still be built and tried: `lisarun --date now` gives
such a Lisa today's day and time in the first of its years and says so. The Pi's kernel does not: a date
that lies outside the sixteen years is refused with a line in the log and the Lisa says its clock is not
set, so on a Pi such a system is given its date with `lisa.date=`.

### 37.5 A 10 MB disk

`build-lisa-os.sh --disk 10` makes the Office System's ProFile a 10 MB one (`lisa-install.sh --size 10`
underneath, which was the missing piece of section 35.6). Apple's installer takes the bigger drive without
a question. With section 35's applications and the four Aurora68 tools 13,720 pages (of 512 bytes) are free
on it, against some 3,900 on the 5 MB disk. The image is 10,350,676 bytes in place of 5,175,380 and goes
onto the card under the same name; the Pi's kernel takes it as it is and says so in its log. The 5 MB ProFile stays the
default: it is the drive the Lisa 2/5 was sold with, and its image is half the size.

One thing differs for a script: the disk's window, with all those icons in it, takes a while to open, and
a script that opens it has to wait for it (`lisa-syslib.sh` does).

### 37.6 Lisa Calendar: the cause, and it was ours

Section 35.5 left Lisa Calendar off the image: on the kernel built from source, opening a sheet of its
paper ended in system error 10201. The cause is found, and it is neither the kernel nor the build but the
emulated hardware for added memory (section 34).

Lisa Calendar is written with the Toolkit, in Clascal. The Pascal class library keeps a small number in the
top byte of the pointers in a class's table, 1 among them, and follows such a pointer as it stands when a
method calls the one it overrides. On a Lisa that is harmless: the 68000 has 24 address lines and the top
byte goes nowhere. Aurora68's wide mode, which a kernel built for more than 2 MB switches on, decoded a top
byte of exactly $01 as the second half of a longer segment table, segments 128 to 255, and did so in every
context. The program's read at $01F7D100 so went to a segment that does not exist and took a bus error.
Lisa OS took the bus error for the program's stack needing to grow, and what it then did left the stack's
mapping shorter than the stack: the next exception's frame could not be pushed. A fault in system code is
error 10201. On Apple's kernel, and on any built for 2 MB, the wide mode stays off, which is why the same
copy always opened there.

The mend is in the emulated MMU (`lisaMmuAddressFor`, `lisa_mmu.h`): the top byte counts in context 0, the
kernel's, where the window for the added segments is; an access in a program's context gets the 68000's 24
address lines whatever its top byte holds, as on any Lisa. The kernel built for 128 MB reaches its window
from supervisor state only, so nothing of section 34 changes. `tools/lisa_mmu_test.c` has the case.

The build's check for an application is whether it opens without the Lisa going down, so Lisa Calendar now
passes on its own account on a kernel built for more memory; whether it belongs on the owner's image is
still the owner's word, as with the other two of section 35.5.

### 37.7 What was checked

All on a PC, in `lisarun` unless QEMU is named.

- `tools/lisa_mmu_test.sh` with the new case (a program's context with $01 and with $A0 in the top byte;
  the supervisor still reaching segment 133 through the window): 2,723,352 checks, none failed. `datetest`
  with the movable sixteen years, `scripttest` and `profiletest`: no failures.
- Lisa Calendar on the kernel built for 128 MB with the mend: a sheet of its paper opens and shows its
  month, on the 68000 kernel and on the 68030's; LisaCalc opens there as before. Without the mend the same
  disk ends in 10201, as section 35.5 found.
- One build with everything at once, `build-lisa-os.sh --years 2037 --osversion 13.4.0 --disk 10` and the
  software folder: all seven applications copied and opened by the build, none left out, 13,720 pages
  free. Started with `--years 2037 --date now`, the desktop came up; the disk's window shows the seven
  applications with their papers, Apple's Clock and Calculator and the four Aurora68 tools. The Aurora68
  tool's window has the line "Lisa OS 13.4.0"; Aurora68 Clock shows Monday 14 December 2037, which is that
  day's weekday; Apple's Clock, built from source with the rules for those years, shows 12/14/37.
- `lisa-datecheck.sh --years 2037` on that kernel: 49,674 days, none wrong; the clock on 31 December 2052
  at 23:40 read as day 366 of 2052 through the drivers, through the kernel and through a stamp.
- A kernel built with the default, `--years real`, which has the leap-day rule too: built, booted to the
  Workshop, and `lisa-datecheck.sh` on it: 49,674 days, none wrong; 31 December 2036 at 23:40 read as day
  366 of 2036 all three ways.
- The same check with `--years stand-in` against Apple's own Workshop system: 34 days wrong, the fault of
  section 37.3, as shipped.
- The Pi's kernel in QEMU's Pi 3 with that disk on a card image and `lisa.years=2037 lisa.date=2037-12-14`:
  the log has the ProFile as 19,456 blocks (10 MB) and the clock as 2037-12-14 "the real year (lisa.years:
  2037-2052)", and the Office System's desktop came up. Nothing was opened there.

### 37.8 Not done

- Nothing was tried on a Pi.
- A Lisa built for later years was run for minutes. Nothing was left running across a year's end, a leap
  day or the end of its sixteen years.
- The 28 years between the two kinds of stamps are not converted anywhere: there is no tool that re-dates a
  disk's files from one count to the other.
- The Office System's own date checks were met only as far as the desktop, the two Clocks and the build's
  scripts go. The applications' date fields (LisaCalc's and LisaList's date formats, LisaProject's
  calendar) were not tried with years after 2036.
- The Workshop's date prompt takes two digits of the year; on a kernel built for later years it was used
  only by the build's own scripts.
- Lisa Calendar with the mend was opened, not used, and not on the 68020 kernel or under the Pi's kernel
  in QEMU. The network card's and the native calls' tools were not run again after the MMU change (their
  accesses are the kernel's own or go through 24-bit addresses, by reading).
- The 10 MB disk was built for the 68000 kernel at 2 MB. With `--cpu` and `--ram` it is the same step and
  was not run.
- The model of the ProFile's pace (section 36.4) is the 5 MB drive's whatever the image's size.
- The version: a number above 327.9.9 does not fit, and nothing checks what an application would make of a
  version below Apple's.

## 38. The first system library from source, 14 December 2026

### 38.1 Why

Section 30 found the screen's size held as constants in `SYS1LIB`, the first of the Lisa's system
libraries: LisaGraf, the Font Manager, the Window Manager, the menus, the alerts and dialogs, the scrap,
the standard units every program of the Office System draws and talks with. Apple's programs are linked
against it by number: each calls a routine as an entry in a numbered segment of a numbered library file. A
library built from source is only of use if it comes out with Apple's layout exactly. So before any rule
changes a line of it, it had to be built unchanged and compared.

### 38.2 What the release has, and what it has lost

The sources are there, 34 Pascal units and 36 assembly files in a dozen of the release's folders. The exec
files that compiled and linked the library are not. Three files say enough between them:

- Apple's own listing of the link, among the release's link maps: every input file in order, 70 objects
  and the Pascal library, and every segment with its size;
- the exec file that assembled the assembly files, which gives each the segment its code went into;
- the exec file that linked a cut-down library for the installer's disk, which has the Linker's map from
  the 80-odd segment names in the sources to the library's 23.

`tools/lisa/lisalib.py` reads the three from the owner's copy, so none of the lists is kept in the
repository, finds each source and what it includes, and puts the units in an order their USES clauses
allow. The Linker's dialogue for an intrinsic library was taken from the one such exec file the release
still has, the Toolkit library's.

Four things came out on the way, none of them written down in the release:

- One unit names another by a second path, so the system-call unit is compiled twice, once under each
  name.
- Apple's build ran a small program over one assembled file of LisaGraf: the assembler takes `MOVE` for an
  instruction, so the source spells a routine of that name with a Q and the name is put right in the
  object afterwards. It occurs three times; `lisalib.py fixmove` does the same.
- The Workshop's disks have no ChangeSeg, the program that gave each assembled file its segment;
  `lisaobj.py chseg` (section 22) does it, and now also for a file whose modules already name a segment
  each, which one of these does.
- Two segment names in the sources are in none of the release's maps and belong, by the sizes, to the
  utilities' segment; without a line for each the Linker refuses the whole library.

### 38.3 The build

`tools/lisa/lisa-syslib.sh` does it as the kernel's build does (section 19), each step a run of the Lisa:
the 88 source files and the release's two exec files for compiling and assembling go onto a copy of a 10 MB
Workshop disk; the Workshop compiles 38 times and assembles 36 files; the assembled objects get their
segments on the PC and go back; the Linker links 71 files into an intrinsic library and writes its listing;
the listing's segments and sizes are compared with Apple's. `--edits` takes rules as the kernel's build
does, for the changes this was built for.

### 38.4 The result

The first complete run compiled and assembled everything without an error. The first link the Linker
accepted reported no errors and "a usable IULibrary file": 1,069 modules, 1,252 entries, 23 segments,
164,858 bytes of code in a file of 275,968 bytes. Each of the 23 segments has the size Apple's listing
gives it.

Then the code itself. The library on the Office System's disk is packed; Apple's own unpacker on the
Workshop unpacks it, and `lisaobj.py code` compares code segment by segment. **The code of all 23 segments
is, byte for byte, the code of the SYS1LIB the Office System 3.0 disks install.** The library that comes
with the Workshop 3.0 is the same size but an older build: three of its segments differ from both, two of
them by 16 bytes.

One difference from Apple's listing remains and does not show in the result: the Linker names one segment,
the scroll bars', two places earlier in its list than Apple's did. Its number, its size and its code are
Apple's.

### 38.5 Putting it into a system

A library file is found through a directory, `INTRINSIC.LIB`, which holds for each segment of each library
its place in the file and its size, packed and unpacked. Apple's tool for it is the Workshop's IUManager,
and the build drives it: it reads a copy of the Office System's own directory, is pointed at our file in
the place of file 4, installs it, is pointed back at the name `SYS1LIB.OBJ` and writes the directory. The
new directory differs from the Office System's in 115 bytes, the places and packed sizes of the 23
segments: ours is not packed.

With `--office` the script then puts library and directory onto a copy of an Office System disk and starts
it. The Office System came up on the library built from source; the desktop's picture is, bit for bit, the
one the same disk gives with Apple's library, and so is the disk's window; Aurora68 Clock opened and the
Lisa turned itself off when told. The unpacked library costs the disk 291 pages.

### 38.6 What was checked

- The whole of the above twice: once by hand, step by step, and once as one run of `lisa-syslib.sh` from
  a Workshop disk and an Office System disk (the 10 MB one of section 37.7, built for the years from
  2037) to the desktop, with exit status 0.
- The sizes against Apple's listing and the code against the Office System's library, as 38.4 says.
- On the library built from source: the desktop, the disk's window with all its icons, one tool opened,
  the power switch. Nothing more: no application of Apple's was opened on it, nothing was printed, and
  the Pi's kernel was not run with it.

### 38.7 Not done

- **The screen-size rules.** This was the way there, not the thing itself: no line of the library is
  changed yet. That waits for the owner's choice among section 30.2's items.
- The library is not packed. Apple's disks pack it to save room; the Workshop has the unpacker only, and
  no packer is in the release's tools as they were found.
- The one-command build does not use it: `build-lisa-os.sh` still installs Apple's library from the
  owner's disks, and `lisa-syslib.sh` is run by hand on the disks that build leaves.
- The Pascal library the link takes in (`IOSPASLIB`) is Apple's object from the Workshop's disk, not built
  from source, and so are the second system library and the others (`SYS2LIB`, the printing and the
  Toolkit libraries).
- A library changed by rules will differ in size, and then the comparison with Apple's listing can only
  say where; whether Apple's programs run on it is what would have to be tried, segment by segment.
- Like everything built from the release, the library stays on the owner's computer: it is Apple's code.

## 39. Patches for everyone, a real Lisa, a 15 MB disk, 14 December 2026

The owner then asked for the changes to Lisa OS as patches anyone can apply, for all of it to be usable
on a real Lisa, whether the Pascal compiler has source, and how big a ProFile can be. That has a note of
its own, docs/30-lisa-patches.md. What changed here because of it:

- the rules of `tools/lisa/edits` are also kept as ed scripts in `tools/lisa/patches`, and the build
  changes the source by running those scripts (`tools/lisa/lisapatch.py`);
- the emulated CPU answers a probe that is safe on a real 68000, the three tools that ask the machine
  anything ask the probe first and carry on without Aurora68, and `lisarun --stock` is a Lisa without
  either, to try them on;
- `build-lisa-os.sh --vsrom FILE` runs every step as the Lisa whose video state ROM that is;
- `tools/lisa/lisaimage.py` turns the ProFile image into the `profile.image` of two ProFile stand-ins
  and back;
- `--disk 15` (and `--size 15`, `--profile-size 15`) is a ProFile of 30,000 blocks, the most Apple's
  driver takes. The Pi's kernel takes an image up to 21 MB, so it holds this one.

### 39.1 The build run again, from its first step

The same night the one-command build was run from its first step with `--years 2037 --osversion 13.4.0
--disk 15` and the folder of applications, on the 68000 with 2 MB. It is the first whole build that
changes the source by running the ed scripts, and the first with the 15 MB disk. All seven steps ended
well: the patch check said that the 37 scripts give what the build gets; the kernel was compiled (92
objects made and the usual four not, section 19.4) and linked; the Office System installed on the
30,000-block disk; the Clock and the four tools were built; the seven applications were copied by the
Office System; and the Office System started from the result. The volume has 29,992 blocks, and with the
applications and the tools on it 24,240 pages are free. The image is 15,960,084 bytes.

From that disk the Aurora68 tool was opened twice in lisarun, on the usual machine, where it showed
"lisarun on a PC", the three rows of speeds and "Lisa OS 13.4.0", and with `--stock`, where it showed
"a Lisa, or an emulator that is not Aurora68's", "not here: no speeds to set" and the same version, with
no speed boxes and no Speed, Memory or ProFile menu.

Not done: the 15 MB disk under the Pi's kernel or QEMU; the build with the 68020 or the memory rules
since the scripts took over (the source they prepare was compared with the old way's, and was the same).

## 40. A hundred megabytes of ProFile, 14 December 2026

The owner, the same night: "Let's try the larger desktop and also larger profile drives so we can install
every piece of software ever. 100MB? Can we make a patch to the OS to support larger profile disks with
this patch supporting real Lisa and profile systems also?" The disk is this section; the desktop is the
next. The reasoning, the patch and what it asks of a real Lisa are in docs/30-lisa-patches.md, section 8.
What changed here:

- `tools/lisa/edits/bigdisk.edits` (and its ed script in `tools/lisa/patches/bigdisk`): one line of the
  ProFile driver, the upper bound of the size it believes, from 30,000 blocks to the file system's
  262,136. Nothing in it is Aurora68's: it goes by the number the drive gives.
- `lisa-osbuild.sh --bigdisk` builds the driver, `SYSTEM.CD_PROFILE`, from source as well as the kernel
  and the low-level drivers (`tools/lisa/scripts/os-link-profile.lsc` links it, after the release's four
  driver link lists), puts it on the Workshop's disk and starts the Workshop from it.
- `lisa-install.sh --size 16` to `127` with `--driver FILE` installs the Office System on a disk of that
  many megabytes: from a copy of the owner's disk 1 on which the built driver has taken the place of
  Apple's, because it is the installer's own system that makes the new volume. `lisaput.py --replace`
  learnt to do that on a floppy image, same length for same length.
- `build-lisa-os.sh --disk 16` to `127` does both and puts the driver on the finished image; `--bigdisk`
  alone gives a smaller disk the driver. `lisarun --profile-size` and `mkprofile.py` take the same
  sizes (whole megabytes of 2,048 blocks), and lisarun now refuses a size it does not know.
- The Pi's kernel takes a ProFile image of up to 140 MB (it was 21 MB). It holds the image in memory, and
  the staging copy the remote control keeps for a new image is given up, with a line in the log, when
  there is no room for it.
- `lisaimage.py` says of an image past 30,000 blocks what system and what board it needs.

### 40.1 What was run

All in lisarun on the 68000 with 2 MB. The pieces first: the driver built from unchanged source against
Apple's file (the same form, two bytes more code in one routine); the patched driver against the
unpatched build (the constant only); the Workshop started from the built driver; the installer making a
volume of 204,792 blocks on an empty image of 204,800; and Lisa OS writing and opening applications near
block 164,000 of a disk whose low blocks had been filled from outside (docs/30, section 8.3).

Then the one command from its first step, `--disk 100 --years 2037 --osversion 13.4.0` with the folder of
seven applications. All seven steps ended well: the Workshop installed, the kernel, the low-level drivers
and the ProFile driver built, the Office System installed on the 100 MB disk from the changed disk 1, the
Clock and the four tools built, everything put on the image, the seven applications copied by the Office
System, and the Office System started from the result. The volume has 204,792 blocks and 130 files, and
198,694 pages are free. The image is 108,953,684 bytes.

The host tests were run again (the MMU test, the date, ProFile, script and floppy tests; the ProFile test
now also checks the sizes and the mechanism's arithmetic at the last block of 100 MB), and the patch check
(38 scripts). The Pi's kernel was compiled.

Not done: the 100 MB image under the Pi's kernel or in QEMU (the kernel was compiled with the larger
bound and not started); the build with the 68020 or the memory rules on a disk this size; the boot
loader reading a kernel that itself lies past block 65,535 (its reading routine takes a 32-bit block,
by the source; on the disks made here the kernel lies low); anything on a real Lisa or a stand-in board.
(Done since, the same night: the 100 MB disk under the Pi's kernel in QEMU, and a kernel for the 68020
with 128 MB on a disk this size; section 41.6.)

## 41. A larger desktop, 14 December 2026

The other half of the owner's message (section 40): "Let's try the larger desktop". Section 30 had read
Lisa OS for every place that holds 720 by 364 and called a larger desktop several days' work with the risk
in the system library. Since then the library has been built from source (section 38), which was the part
missing. This section is what was built that night, and it came out smaller than the reading feared: one
Lisa OS that asks the machine what screen it has, and a machine that can say.

### 41.1 The machine's side

A Lisa's video shows 720 by 364 from wherever a latch points, and nothing else. A larger screen is
therefore Aurora68's own, as the wide memory mode is: four words in I/O space, beside the wide mode's
(`emu68/src/lisa/lisa_board.h`).

| Word | Read | Written |
|---|---|---|
| `$E0E8` | the width on offer, in pixels; 0 for none | |
| `$E0EA` | the height on offer | |
| `$E0EC` | 1 if the pixels offered are the Lisa's shape, 0 if square | where the screen is, in units of 32 KB from the start of memory (taken only while the screen is off) |
| `$E0EE` | 1 while the larger screen is shown | 1 shows it, 0 goes back |

The host makes the offer (`lisaSetDesktop`): `lisarun --desktop WxH[,tall]`, and on the Pi `lisa.screen=WxH[,tall]`
in cmdline.txt. Without one the words read 0 and a write does nothing, and a Lisa with `--stock` has no
such words at all. The larger screen is off at reset, and goes off by itself when the boot ROM is put
back over low memory, so the ROM's own screens and Apple's own Lisa OS never see it. Switching on is
refused if the screen named would not lie inside the Lisa's memory. The screen's place is counted in the
Lisa's own first 2 MB whatever the wide mode does, which is where the kernel's free memory is.

What may be offered: a width that is a multiple of 16 from 736 to 2,048, a height from 365 to 1,536, and
no more than 130,048 bytes in all (section 41.3 says where that number comes from). 1024 by 768 is 98,304
bytes; 1152 by 870, 1280 by 800 and 1440 by 720 fit; 1920 by 1080 does not, by a factor of two. (16 December
2026: the most is 195,584 bytes now, and 1920 by 720 of the Lisa's pixels, shown as 1920 by 1080, fits:
section 84.)

`lisarun` writes its picture at the size the Lisa is showing. Of the script commands those that point
(`move`, `click`, `dclick`, `drag`, `menu`) and those that wait for the picture to stand still work at
any size; those that read letters off the screen (`until`, `expect` and the like) know the Workshop's
720 by 364 only. `tools/lisa/desktest.c` is the host test of the four words: what is offered and
refused, what they read, the place not moving while the screen is on, and the three ways it goes off.

On the Pi the HDMI buffer is made for the larger of the two pictures at start-up, and the kernel's
display code changes over when the Lisa does, to the centre of the buffer, and back (the boot ROM's
self-test and its error screens are the old size). Square pixels are shown one for one; pixels of the
Lisa's shape are shown as the Lisa's own are, each row once and twice in turn, so 1024 by 512 comes out
as 1024 by 768. The remote control's screenshot is the size shown.

### 41.2 The pixels' shape

A Lisa's pixels are half as tall again as they are wide, and every font and icon of the Office System is
drawn for that. On a screen of square pixels they come out wide and low: readable, and the most room,
but not how a Lisa looks. So the offer says which shape the pixels are, and both work:

- `1024x768`: square pixels. The most desktop for a monitor.
- `1024x512,tall`: the Lisa's pixels, shown as 1024 by 768. A Lisa's proportions, with twice the area of
  the Lisa's screen. `1440x720,tall` is shown as 1440 by 1080 and is the Lisa's screen exactly doubled
  each way, less eight rows.

The drivers need to know, for the mouse. Apple's mouse code evens the two directions out: a slow
movement goes five eighths as far down as across, and a fast one goes half as far again across. With
square pixels that is wrong both ways, so there a count is a pixel in each direction, and a fast movement
goes half as far again in both.

### 41.3 The changes to Lisa OS

Two patches, `desktop` for the kernel and the low-level drivers and `desktop-lib` for the first system
library (docs/30-lisa-patches.md, section 9, has them change by change). In short:

- **Start-up** (`STARTUP`, with a short routine added to `STARASM2`) asks whether the machine is Aurora68,
  with the probe that changes nothing on a real 68000 (section 39), and what screen it offers. For an offer
  it takes the screen from the top of free memory, on a 32 KB boundary since that is how the word counts,
  with the 512 bytes of console data that belong below a Lisa screen; copies those bytes from the
  loader's; clears the screen; and hands the new place to the lines of Apple's that map the screen's MMU
  segment a little further down. After they have run it moves the two pointers in low memory that say
  where the screen is, gives the drivers the size and the shape, tells the machine the place and switches
  over. The loader's screen at the top of memory stays mapped out and unused.
- **The drivers** (`LIBHW`: `DRIVERS`, `MACHINE`, `CURSOR`, `MOUSE`) get seven words at the end of their
  data area, which is 2,560 bytes of which they used 2,026: width, height, bytes a row, the last column,
  the last row, the cursor's last whole word, and the shape. They are set to the Lisa's own numbers when
  the drivers start. The call that tells everyone else the screen's size returns two of them, and the
  fifteen instructions of the cursor and the mouse that had 720, 364, 90 or a number made from them read
  a word instead.
- **LisaGraf** (`LIBQD`, `GRAFASM`): one line. Its start-up has the call that asks the drivers for the
  size written out beside the two numbers, and assembled out by a switch; the patch turns the switch.
- **The Window Manager and the Alert Manager** (`LIBWM` `MENUS` and `FOLDERS`, `LIBAM` `ALERTMGR`): ten
  places where the width or height stood as a number now take it from LisaGraf's screen: the menu bar,
  the edge a pulled-down menu stops at, the most a window can grow to, the desktop's own folder, the
  dialog box and the bar an alert flashes.

That is 36 changes in ten files, and nothing in the Desktop Manager or in any application.

Nothing happens on a machine that makes no offer. A real Lisa, lisarun without `--desktop` and an older
Aurora68 kernel all read as "no screen offered" (the first by the probe, the others by a 0), start-up
takes none of the new path, and the drivers' words hold 720 by 364. A library with `desktop-lib` on a
kernel without `desktop` draws as Apple's, because Apple's drivers answer 720 by 364.

**The limit, and the fault that set it.** The kernel maps the screen in one MMU segment, 128 KB, with
the 512 bytes of console data first. The first version let a screen fill what was left, 130,560 bytes.
At 1024 by 768 that kernel started the Office System, which reset the Lisa before the desktop was drawn,
twice running, while the same disk started well on 720 by 364. A list of the bus errors showed two reads
just past the last byte of the screen, and then the supervisor's stack running out as the fault was
handled. LisaGraf reads a little past the end of a bitmap it is copying; on a Lisa that does no harm,
because the 32,768 bytes the loader maps for the 32,760 of the screen leave eight to spare. The larger
screen now has a page of 512 bytes mapped after it too, which is why the most that can be offered is
130,048 bytes, and why `lisaSetDesktop` refuses 1280 by 813. (Until 16 December 2026: section 84 lets the screen run on
below its segment, and 1280 by 813 is taken now.)

### 41.4 The build

- `lisa-osbuild.sh --desktop` builds the kernel and the drivers with the `desktop` rules;
  `lisa-syslib.sh --desktop` builds the library with `desktop-lib`. Both are the same files for every
  size: the size is the machine's to say.
- `build-lisa-os.sh --desktop WxH[,tall]` does both, installs the library in the image (the step of
  section 38, which the ordinary build does not take), starts the result once on 720 by 364 and once on
  the size given, keeps the second picture as `start/boot-larger-desktop.pbm`, and adds `lisa.screen=` to
  the line it prints for cmdline.txt. The size in the command is only what that start and that line use.
- `lisa-osbuild.sh --bigdisk` with `--cpu` or `--ram` started the Workshop for its driver link on a
  68000 with 2 MB, from the kernel it had just linked for another machine, and stopped there. It now
  starts that run on the machine the kernel is for. This was in section 40's "not done", and was found
  by doing it.

### 41.5 What is not changed

- **The Workshop.** Its console writes its letters into the screen ninety bytes to the line, from code
  of its own. Start a Workshop without `--desktop`.
- **Printing the screen** from the Window Manager sends 364 bytes for each of 720 columns; on a larger
  screen it would print the top left corner.
- **LisaBug's second screen.** Start-up leaves the screens alone when there is one.
- **What applications assume.** Section 30 listed numbers of their own in the Desktop Manager, LisaWrite,
  LisaCalc and LisaList. None of them is changed. What was seen of them is in the next section.
- **The boot ROM, the loader, Apple's own Lisa OS**: 720 by 364, as ever.

### 41.6 What was run

In `lisarun` on a PC, and once under the Pi's kernel in QEMU's Raspberry Pi 3. Nothing on a Pi.

- **The four words by themselves**: `desktest`, 69 checks. The other host tests were run again (the MMU
  test, the date, ProFile, script and floppy tests), and the patch check: 48 scripts in thirteen patches,
  each giving what the build gets.
- **The pieces, by hand.** The kernel and drivers built with `--desktop` (25 changes) and the library
  with it (11 changes; nine of the library's segments then differ in their code from Apple's, as they
  must, and the library installs and starts). On the 5 MB Office System disk of the 68000: with no offer
  the desktop is the Lisa's 720 by 364, as before; with 1024 by 768 it fills the screen with the menu
  bar across the whole width, the disk's window was grown by its size box to nearly all of it and drawn
  there, and the Calculator opened over it with its window, its menus and its first note; with 1024 by
  512 of the Lisa's shape the same window was grown the same way, in a Lisa's proportions. Each run
  ended at the power switch with the disk in order.
- **An application on it.** At 1440 by 720 of the Lisa's shape a sheet was torn off LisaWrite's pad and
  opened: LisaWrite's menus across the bar, its window at the size it has on a Lisa. The window was then
  grown by its size box to nearly the whole screen, and LisaWrite drew its empty page, its caret and its
  scroll bars across all of it. Nothing was typed into it.
- **The fault that set the limit** (41.3) was met on the way: the first starts at a larger size ended
  with the processor halted and the Lisa reset, twice by `lisarun`'s count; with the page mapped after
  the screen there was none.
- **With the other rules.** The kernel step with `--cpu 68020 --ram 128 --bigdisk --desktop` built and
  started the Workshop once the driver link ran on the right machine (41.4), and that kernel with the
  library on the 100 MB disk of section 40 came up at 1024 by 768 with 128 MB taken, the wide mode on,
  and turned itself off in order.
- **The one command**: `build-lisa-os.sh --disk 100 --years 2037 --osversion 13.4.0 --desktop
  1440x720,tall` with the folder of seven applications, on the output of section 40's run (the Workshop
  step was not repeated). The kernel was built again with the rules, the Office System installed again,
  the tools put on, the seven applications copied and opened at the Lisa's own size, the library built
  and installed, and the result started twice: on 720 by 364, and on 1440 by 720, where the picture
  shows the disk's window with every tool, pad and folder of examples in it.
- **The Pi's kernel**, compiled with the display's changes, in QEMU's Raspberry Pi 3: a card holding the
  ROMs and the 100 MB disk that command had made, and `lisa.screen=1440x720,tall` in the command line.
  The kernel made its HDMI buffer 1,440 by 1,080, showed the boot ROM's screens at the Lisa's size in
  it, and when Lisa OS took the larger screen showed 1,440 by 720 with each row once and twice in turn:
  the same desktop as `lisarun`'s picture, the disk's window with every tool. This was also the first
  start of a 100 MB disk under the Pi's kernel (section 40 had left it undone). QEMU's card took some
  ten minutes to hand over the 103 MB before the Lisa's first instruction, where a 5 MB disk takes one;
  that is QEMU's card and says nothing of a real one, which was not timed. The mouse and the keyboard
  were not used in that run, and it was ended from outside, not at the Lisa's power switch.

Found on the way and left: with the 68020 and `--speed max`, `lisarun` stays in the low-level driver's
wait for the keyboard controller during start-up, on a Lisa OS built for the 68020; at a set speed (the
build's scripts use 16) and on the 68000 at any it does not. It has nothing to do with the screen, and
was only met because the first try of the 128 MB disk was made at full speed.

### 41.7 Not done

- Nothing on a Pi, on a monitor: what a monitor makes of a buffer of 1,440 by 1,080 or 1,024 by 768, and
  how long a real card takes to hand over 100 MB at start-up. In QEMU only the one size was started,
  with pixels of the Lisa's shape; square pixels on the HDMI side, the pointer, typing, an application
  and the way back to the card at power-off were not tried there on a larger screen.
- Of the applications, LisaWrite was opened and its window grown; LisaCalc, LisaDraw, LisaGraph, LisaList,
  LisaProject and LisaTerminal were not opened on a larger screen. The numbers of their own that section
  30 found in LisaCalc, LisaList and the Desktop Manager have not been looked for on the screen.
- The applications are copied and opened by the build at 720 by 364 (the step reads the Lisa's screen to
  know where things are), before the library goes in; they were not copied on a larger screen.
- The Workshop, the screen's print-out and LisaBug's second screen (41.5).
- Sizes other than the four named; the largest the words allow; a width of 2,048.
- The whole one-command build with `--desktop` for the 68020 or 68030, or from its first step.
- A real Lisa has no such words: there the patched system reads no offer and stays at 720 by 364. That
  path is the one every run without `--desktop` on the command line took, but no real Lisa was at hand.

## 42. A whole collection in the software folder, 14 December 2026

### 42.1 What was asked

While the larger desktop was being tried the owner asked two things about the folder of applications
(section 35). First: "how do I place the "applications" into the lisa software folder? Just unzip it".
The honest answer that evening was no: the build looked only at files lying in the folder itself, and
passed over every file with a space in its name, and an unpacked archive is folders inside folders with
spaces in most of the names. Then: "assume that "Lisa Software.zip" is there in that folder and the
script will process them". That zip is the whole collection of section 35.2: 415 MB, 220 diskettes, of
which eleven are applications for the Office System the build installs and the rest are other releases,
other systems, the Workshop and tests.

### 42.2 What the build does now

- **It looks everywhere in the folder** (`lisasoft.py gather`): in the folder, in the folders inside it,
  and in every zip among them. A file is taken for a diskette by its first 84 bytes, not by its name: a
  DiskCopy 4.2 image of at most 2 MB. Everything else is passed over without a word: flux recordings,
  photographs, texts, ROM contents, the entries a Macintosh adds to a zip. A zip inside a zip is not
  opened, and a member that cannot be unpacked is passed over by itself.
- **Diskettes the scripts cannot name as they lie** (in a folder below, in a zip, or with a space in the
  path) are copied to `OUT/software/in` under plain names, with the date of the file they came from, so
  that a second run of the build still sees that nothing has changed. A diskette lying in the folder
  itself under a plain name is used where it is, as before. The folder is only read.
- **Several diskettes of one tool.** A tool has the same number in every release of the Office System,
  and the collection holds four releases. Of several the one the build was tried with is
  taken (by its SHA-256 in `tools/lisa/lisa-known.sha256`: the 3.0 diskettes), then one no Lisa has
  copied from, then the first by name. A second diskette (LisaWrite's dictionary) is looked for among
  the tried ones first, for the same reason.
- **The rest is counted.** A few diskettes that are no application's are named one by one, as before,
  since a single one is likely a slip. More than twelve are counted in one line, and each is named
  with its reason in `OUT/software/software.txt` (lines that begin `aside`): another diskette of a tool
  already taken, a diskette the Lisa starts from, a diskette that is not the Office System's.
- **Nothing else is different.** Each tool is still copied by the Office System itself and opened once;
  a diskette tied to another Lisa, a tool the Office System refuses and a tool that stops the Lisa are
  left out and named (35.5). Apple's protection is not touched.

One thing follows that the owner should know: with the whole collection in the folder, every application
in it that Office System 3.0 takes ends up on the disk, the three by other makers too (35.2), and a
diskette brings what its last owner left on it. Section 35.7 kept those three out of the owner's images
for that reason. Whoever does not want one takes it out of the folder, or puts the copy in the Lisa's
Wastebasket.

### 42.3 What was run

The collection's own zip was not in hand (the eleven diskettes were fetched from inside it one by one,
35.3), so zips were made up from the eight diskettes of Apple's seven tools:

- A zip named with a space, holding the eight under names with spaces in folders with spaces, changed
  copies of four of them under names and in folders that sort before the real ones, a text, a picture,
  a file of 3 MB, a Macintosh's extra entry, and blank images that are no Lisa volume. Seven tools were
  planned, each from the diskette the build was tried with, LisaWrite with its tried second diskette.
- The same with fourteen more changed copies: the others came out as `aside` lines, the plan the same.
- The folder itself under a path with a space, with a zip and a loose diskette with a space in its name:
  listed, and the folder the copies were made in taken away again.
- The step itself, on the 100 MB Office System disk of section 40, from a folder holding one zip (LisaCalc
  and LisaWrite's two diskettes, changed copies of each, fourteen more copies and fourteen blanks):
  LisaWrite and LisaCalc were copied from the tried diskettes and opened, and "17 more disks in the
  folder were not for copying".
- The plain folder of eight gives the plan it gave before, and nothing is copied for it.

### 42.4 Not done

- The build has not been run on the collection's own zip. What that will meet and the made-up zips did
  not hold: the three other makers' tools together with Apple's seven on one disk in one run (each was
  tried alone or with Apple's, section 35); diskettes of tools that exist only in another release, which
  are tried like any other and left out if Office System 3.0 does not take them; and two hundred
  diskettes to read, some hundred megabytes of copies in `OUT/software/in`.
- A diskette is chosen by the build's own list or by its name. Nothing reads which release a diskette
  is from, so where the tried diskette of a tool is missing, an older release's may be the one taken.
- Zips inside zips, and archives of other kinds.

## 43. The four tools against Apple's Lisa User Interface Guidelines, 14 December 2026

### 43.1 What was asked

The same night the owner sent "some information on Lisa style guide for apps created": the address of a
copy of Apple's Lisa User Interface Guidelines on the GUIdebook gallery's site, and then a scan of the
same text, 24 pages dated 1983, from David T. Craig's papers. It was taken as: hold Aurora68's four Lisa
tools (Aurora68, Mandelbrot, Aurora68 Clock, Aurora68 Network; sections 26, 28 and 33) against it, and
change what departs.

### 43.2 What the guidelines hold, and the second yardstick

The copy is a fragment. It has the preface, chapter 1 (the principles: easy to learn, the same from one
application to the next, forgiving; no modes except where one is natural, as an alert or a long operation
is; select first, then choose the command; what is on the screen is what there is) and chapter 5, the
Desktop Manager's side of an application: what happens when a window is made active (5.2.1) and inactive
(5.2.2), Set Aside (5.2.3), Save & Continue (5.2.4), Save & Put Away (5.2.5), what the power switch does
to an open document and what switching on again gives back (5.2.6 to 5.2.8), and Revert (5.2.9). The
chapters on menus, the keyboard, dialogs and the Clipboard are not in it.

So a second yardstick was needed for everything those chapters would have said, and Apple's own two desk
tools are it: the Calculator and the Clock, as they behave on the emulated Lisa. The Calculator's menus
were looked at there. Its File/Print menu has Set Aside Everything, Set Aside with the window's title in
quotation marks, a line, Save & Put Away, a line, and three printing commands; its Edit menu has Undo,
Cut, Copy, Paste and two commands for its tape, most of them dimmed. How a tool asks for each of the
filing commands, how a menu item gets an Apple-key equivalent and how Lisa OS reports Apple-period were
read as facts from the interfaces of Apple's libraries (which the Workshop's disks carry) and their
source; no line of either is in the tools.

### 43.3 What was found, and what was changed

| The rule | The tools before | Now |
|---|---|---|
| File/Print is the same in every application | one command, Set Aside | Set Aside Everything, Set Aside "the window's title", a line, Save & Put Away, as in Apple's desk tools. The title is the one the icon has when the window opens |
| Set Aside leaves the document as it was (5.2.3) | the Mandelbrot gave up a picture it was drawing; the others kept theirs | the picture goes on from the row it had reached when the window is opened again |
| Apple-period stops what is running | the Network tool's menu said "Stop the Command (Apple-period)" and its code waited for that key. Lisa OS never hands that key to a program: it arrives as an event of its own kind. The menu command worked; the key had never done anything | the Network tool and the Mandelbrot take that event; Stop in both menus shows the key |
| A command is found in a menu; a key for it is shown there | every tool's keys were bare letters and figures, told only in the read-me | each command that had a key shows it in its menu as an Apple-key equivalent, and Apple with the key gives the command (below). The bare keys still work |
| A double click on the title bar's icon sets the window aside (5.2.3) | worked: the Desktop Manager does it and the tool gets the same request | unchanged, now tried |
| Made inactive, a window stays as it is and asks nothing (5.2.2) | held | unchanged |
| No modes | none found: the Mandelbrot takes clicks, keys and menus between the rows the 68000 draws, and a command in the Network window can be stopped | unchanged |

The Apple keys, which the menus now show: in Aurora68, 1, 2, 4, 8 and F for the processor's speed, O for
all three as an original Lisa, A for all three as fast as they go; in the Mandelbrot, 6 for the 68000, A
for the ARM, B for both, period for Stop, O for Step Back, W for The Whole Set, and the same five speeds;
in the Clock, S for the second hand, H for 24 hours, T for This Month, W for Weeks Begin on Sunday. The
Network tool's menu has only the period: there Apple with a letter is that control character for the far
end, as it was.

In the code (the same in each of the four, `tools/lisa/a68*/`): `PutKeyed` writes an item with its key,
`NameAside` reads the window's title when the window arrives and writes it into the second item,
`PutAway` answers Save & Put Away, and a key that comes with the Apple key down is looked up in the
menus instead of being read as the tool's own.

### 43.4 Where the tools still depart

- **Nothing is kept over the power switch (5.2.6 to 5.2.8).** A Lisa switched off with a document open
  shows it again, as it was, when switched on. Switched off with one of these tools open, the Office
  System shows the tool's window at the next start with its own line asking for a click in it, and the
  tool then starts afresh: the Clock's three choices back as they were built, the Mandelbrot at the whole
  set, a Network session gone. Apple's Calculator keeps what it needs in a file of its own. The tools
  would each need one, and the filing calls for it; about a day for the three that have something to
  keep. Not done.
- **No Edit menu.** None of the four has anything to cut or paste, and Apple's Clock has no Edit menu
  either (its Calculator has one, dimmed where it does not apply). For three of them that is the right
  answer. The Network window's text is the exception: a terminal's lines are something a person would
  want to copy to the Clipboard, and cannot.
- **File/Print has no printing commands,** which Apple's two tools have; the tools print nothing. And no
  Save & Continue or Revert: there is no document to save.
- **The bare keys stay** beside the Apple keys, because the read-me and the earlier disks taught them.
- **Not the active window, not working** for two of them: the Mandelbrot draws and the network card runs
  only while their window is the active one (section 33.6 for the card). The Clock goes on behind other
  windows.

### 43.5 What was run

In the emulator on a PC, at 1440 by 720 with tall pixels, on the 100 MB disk of section 41 with the four
rebuilt tools put on it in the old ones' places (`lisaput.py --replace`):

- All four built on the Workshop at the first try, and again after the Apple-period change.
- **Clock.** The three menus as described; Apple-S took the second hand away and Apple-H changed the
  figures to 12 hours; Set Aside "Aurora68 Clock" set it aside.
- **Mandelbrot.** The four menus; Apple-1 and Apple-6 started the 68000 at a Lisa's own speed; set aside
  at row 40 and opened again from its icon on the desktop, the picture was there and went on (row 48,
  then 72); a double click on the title bar's icon set it aside again; Save & Put Away closed the window
  and the icon was back in the disk's window. Apple-period: before the change the rows went on (40, then
  56 eight seconds later); after it the picture stood still.
- **Aurora68.** The menus; Apple-2 set the processor to 2 times a Lisa's.
- **Network.** The menu with the key beside Stop the Command; Save & Put Away. The emulator had no
  network card in these runs, so nothing was running that the key could stop.
- **Set Aside Everything** from the Clock's menu put the Clock and the disk's window on the desktop as
  icons.
- **The power switch with the Mandelbrot open,** and the Lisa started again: the window with the Office
  System's line asking for a click, as 43.4 says.

Not run: any of it on a Pi or in QEMU's Pi 3; the tools built for the 68020; a tool whose icon has been
given another name (the title is read, but the only titles read were the four the build gives); the
Network tool's Apple-period against a card with a command running.


## 44. Ready for a build on the owner's own computer, 14 and 15 December 2026

### 44.1 What was asked

After the tools' change of section 43 the owner asked for everything to be brought up to date so that
the disk could be built on their own computer, and for whatever new kernel that needs. Until then the
disks of sections 40 to 43 had been built here and handed over; from here on the owner builds them.

### 44.2 What was out of date, and what changed

- **The read-me's line on `--tool`** still spoke of three tools and listed three names. There are four
  since section 33 (`net`, Aurora68 Network). Mended.
- **The ARM compiler was named too late.** The Mandelbrot tool's ARM half is compiled on the PC by a GCC
  for the 64-bit ARM, and a computer without one gets a tool that draws with the 68000 alone
  (section 28). The build said so only at the end of the tools' step, after the Workshop and the kernel.
  `build-lisa-os.sh` now says it with its check, before anything is run: which compiler it found, or
  that there is none and what the package is called on a Mac and on Debian or Ubuntu. It is a note, not
  a refusal: the build goes on without one as before.
- **Which kernel a disk needs was only in the read-me.** A disk of more than 21 MB needs a Pi kernel of
  `e99c810` or later (section 40), a disk built with `--desktop` one of `7b31d62` or later
  (section 41). The build's closing lines now say so beside the words for cmdline.txt, when the disk
  made is such a one.
- **Building again after a change to this source** was not described. The read-me now says what the
  build already did: the same command with the same `--out` repeats only the steps whose files or
  options changed, and a disk made again is a new disk, with the pair it replaces left beside it as
  `.old`.
- **The note on more memory** (READ-MORE-MEMORY-FIRST.txt) still said that the kernel for more than
  15 MB was "not the one in this zip", which was true of the archive it was written for and of none
  made since. Mended.
- **Three shell scripts could not be started by their names.** `build-lisa-os.sh`, `lisa-memtest.sh` and
  `lisa-software.sh` were stored without the mark that lets a script be run as `tools/lisa/NAME.sh`, where
  the other scripts have it. The owner had set the mark on the first on their own computer to run it, and
  git then took the file for changed and refused the next pull. The three are marked in the repository now
  (`b6b7132`); on a computer where the mark was set by hand, `git checkout tools/lisa/build-lisa-os.sh`
  before the pull puts the file back as git has it.
- The read-me's account of what was tested gained what section 44.3 holds.

No file of the kernel changed. The last change to the kernel's code is `7b31d62` (the larger screen);
a kernel built from any later commit differs from that one only in the commit it names.

### 44.3 What was run

At `63dcb97`, on a PC:

- **The check,** three ways: with the ARM compiler there (it is named), with `ARMCC` set to a name that
  is not there (the note, and the check still passes), and with `--tool info,clock` (nothing said: the
  Mandelbrot is not built).
- **The whole command again, as the owner will give it after a pull:** the command and the `--out`
  folder of the 100 MB disk of section 41 (`--disk 100 --years 2037 --osversion 13.4.0 --desktop
  1440x720,tall`, with Apple's seven applications in the software folder). The Workshop, the kernel,
  the Office System's installation and the Clock were kept as they were; the tools were built again,
  the applications copied again (seven copied, none left out), the system library built again, and the
  Office System started from the new disk at 720 by 364 and at 1440 by 720. The four tools on that
  disk are, byte for byte, the four that section 43.5 tried. The closing lines name the kernel.
- **The Pi's kernel** built at that commit names itself `git:63dcb97`.
- **That kernel with that disk in QEMU's Raspberry Pi 3** (`lisa.screen=1440x720,tall`, the 68000 at four
  times a Lisa's speed, no floppy): the card's ProFile of 100 MB was found, the Lisa started from it, and
  the Office System's desktop stood at 1440 by 720 with the disk's window open and the tools and
  applications in it. A first run was cut off when the computer it ran on was restarted; the second ran
  to its end.

### 44.4 Not run

The build on a Mac at this commit (the owner has run earlier ones there; nothing in the shell scripts
changed but the lines of 44.2). The build from an empty `--out` folder at this commit: the last run
that did every step is the one that made this folder (sections 40 and 41), before the tools changed.
Anything on a Pi.

## 45. Windows anywhere on the larger screen: the Desktop Manager from source, 15 December 2026

### 45.1 What was reported

With the disk of section 44 on the larger screen the owner wrote that opening windows there was a
problem, and that windows could not be dragged down below certain points, though it could work on a
second try. Section 41 had tried the larger screen by growing windows with the size box; no window had
been dragged far across it, and none closed and opened again away from the top left.

### 45.2 What it was

Numbers for 720 by 364 in two programs, which section 41 had not changed.

- **The Window Manager's outline.** While a window is dragged by its title tab, the routine in the first
  system library that moves the grey outline holds the pointer's place inside the screen less twenty
  pixels, and has the two far limits written out: row 344 and column 700 (`LIBWM/FOLDERS`, lines 523
  and 525). On a larger screen the outline stopped there whatever the pointer did. The same two numbers
  stand a second time, in the routine that does this for a window with rounded corners (lines 673 and
  675): that one was found later in the day, when the Clock stopped at row 344 where the disk's window
  no longer did. Section 41's reading of the library had gone by the numbers 720 and 364 and had passed
  over these four. They are rules of `desktop-lib.edits` now, which makes fifteen changes to the library
  (`083e626`, `4890efa`).
- **The Desktop Manager's screen.** With the outline free the window still did not arrive. Dragged to
  row 420 it came out as a title bar with a scroll bar under it and nothing between; dragged to the
  right of column 720, as a stub. The Desktop Manager is the program that is the desktop (the disks'
  windows, the icons, the menus above them; `shell.Office System` on the disk, `APPS/APDM` in the
  release). It is told when a window has been moved and then cuts the window to the part of it that
  lies on the screen, and the screen is two constants of its first unit, 720 wide and 364 high. With
  the same two it keeps a dragged icon on the screen, draws a dialog's outline, and judges, before
  it opens a window, whether the place the window was left in is on the screen at all: one that is not
  gets a standard place and size. That last is the trouble with opening windows. Six uses in four
  files. Section 30 had named the program ("then the Desktop Manager, or the desktop stays in the top
  left 720 by 364 of a larger screen"), and section 41 had left it: it is in no library, and was Apple's
  program from the disks.

What made a second try work for the owner was not found. A window grown by its size box is not cut,
only one that is moved, which is how section 41's windows came to fill the screen without any of this
being seen. With the limits gone there is nothing left to try twice.

### 45.3 The Desktop Manager built from source

The release holds the program's source, two lists for compiling it and a link map, but no list for the
link. `tools/lisa/lisa-filer.sh` builds it on the Workshop, in the way of the Clock (section 23.2), on
the disk the library's build leaves: the Workshop on Apple's own kernel with the release's exec files
for the compiler and the assembler and the libraries to link with. Seven units are compiled, one file
assembled, and twelve files linked. What it took beyond the lists:

- **Three units that are in no library**, compiled first: the kernel's own list of system calls, under
  the two names the other units ask for it by; the privileged calls; and the Pascal library's privileged
  calls. The list of system calls in the libraries' folder is an older one than the kernel's own: a
  record in it lacks fields the Desktop Manager reads, and with it the compiler stops in the unit for
  documents.
- **An end mark in the middle.** The release's text files end with a mark, and in seven of them the
  mark is followed by one more line end, so that it is not the last byte, where the tools here take it
  off. The Desktop Manager's largest unit is one of the seven and ends by including another file: back
  from that file's last line the compiler read on, met the mark and stopped at a character it does not
  know. In the other six it has met the unit's end before it gets there. `filer.edits` takes the line
  out (line 7346, known by its number and hash).
- **Sixteen segments from twenty-six.** The source names twenty-six segments; the release's link map
  has sixteen. Ten lines to the Linker put each of the other ten into the segment where the link map
  has its routines, given in the order that numbers the segments as the map does.

Built so, with nothing else changed, each of the sixteen segments has to the byte the length the
release's own link map gives it. Beside the Desktop Manager on the Office System 3.0 disks, seven of the
sixteen segments are the same byte for byte; of the other nine, eight differ in length by between 4
and 168 bytes, some longer on the disks and some shorter, and the main segment has the same length and
other contents. The program on the disks is therefore a somewhat later build than the source in the release,
as the kernel on them is (section 22.2). What that later build changed is not known. The file made here
is not packed, as Apple's is, and is a third larger for it; the system loads either kind.

### 45.4 The change

`desktop-filer.edits`, four changes in two files, none of them to a line that uses the screen's size.

- The two constants go, and two functions of the same names take their place in the same unit, in the
  segment that is always in memory: they answer with the right and the bottom of LisaGraf's screen
  rectangle. A Pascal function without parameters is called by its name alone, so the six places read
  as they did and compile to a call. Three segments are longer for it.
- Two lines for the way back, before the program's own look at the place a window is to open in. A
  disk used on a larger screen can be started on a smaller one (the word taken out of cmdline.txt, the
  disk put in a real Lisa). Apple's test has nothing for a window left below the last row, because no
  window could be dragged there, and such a window opened out of sight; a window left to the right is
  caught by it and given the standard size with the standard place. The first form of our line did
  the same for a window left below, and the Clock came up as a sheet many times its size. Now a window
  left below the screen comes up to row 40 and one left to the right of it back to column 40, each at
  the size it has.

With the drivers and library of an unchanged Lisa OS the functions answer 720 and 364, and on a disk
that has only seen the screen it is on neither of the two lines does anything.

In `build-lisa-os.sh` the program is one more step of `--desktop`, after the library: built on the
disk the library's step leaves and put on the finished disk in place of `shell.Office System`, with
its own `made.txt`. The check asks for `APPS/APDM` in the release when `--desktop` is given. The two
rule files are published as ed scripts like the others, which makes 51 scripts in fifteen patches
(docs/30, section 9.8). The step is about a minute of the PC's time.

### 45.5 What was run

In `lisarun` on a PC, the 68000 with 2 MB, on the 100 MB disk of section 44 with the library and the
Desktop Manager built as above put on it. Every run ended at the Lisa's power switch.

- **The build,** twice without the changes and several times with them: the lengths against the link
  map and the comparison with the disks' program as in 45.3; two builds of the same source gave the
  same file byte for byte. The step's own lines from `build-lisa-os.sh` were run by themselves on the
  folders of section 44's build, twice: the first time they built, the second they found the result
  there. The command's check passes. The patch check: 51 scripts, each giving what the build gets.
- **At 720 by 364, beside Apple's.** One session (the desktop after start, the disk's window dragged
  to the middle, closed by its title bar's icon, opened again, dragged to the bottom edge) was run on
  two copies of the disk, one with Apple's Desktop Manager and one with ours. The five pictures are the
  same dot for dot, with the first build and again with the last.
- **At 1440 by 720 of the Lisa's shape.** The disk's window, dragged by its tab to rows 200 and 420,
  arrived whole; dragged to row 600 it was shortened to the screen's bottom edge, as Apple's does at
  its own; from there to column 900, it stood there. On a fresh copy: dragged to the middle, grown by
  its size box to about 1,050 by 400, closed, opened again from its icon, it came back in the same
  place at the same size. After the power switch and a new start it was there again. The Clipboard was
  dragged to the lower right corner and the Wastebasket to the lower left and stayed; Preferences was
  opened, and the disk's window opened again over it at its place. After another power-off and start
  both windows and both icons were where they had been left. The runs on the fresh copy were repeated
  with the last build and gave the same ten pictures. Preferences' window, dragged to row 520 (with
  the first build), closed and opened again, opened at row 520.
- **The Clock,** opened from the disk's window: with the library's first two rules alone it stopped at
  row 344 and column 700; with the two further ones it went to the lower right corner.
- **From the larger screen to the Lisa's.** With the Clock left at the right and the disk's window
  left low on 1440 by 720, the disk was started on 720 by 364: both were on the screen, at row 40, the
  Clock at column 40. Started on the larger screen again, they were where the smaller one had put
  them. Before the two lines of 45.4 the same start had shown a desktop with the disk's window
  nowhere on it.

### 45.6 Not run

- The whole one-command build with the new step in it, from its first line: the step's lines were run
  by themselves. (It was run later the same day, with more memory besides: section 47.)
- Anything in QEMU or on a Pi. The Pi's kernel is not touched by any of this: the disk of section 44
  built again is all a card needs.
- A system for the 68020 or 68030, or with more memory. The Desktop Manager is built on the Workshop's
  disk with Apple's kernel and is the same file for every such system; it was not started on one.
- Sizes other than 1440 by 720 of the Lisa's shape and 720 by 364.
- The applications' windows. LisaWrite and the others were not opened in these runs; their windows are
  dragged by the routine that was mended first, and where they open is each application's own matter
  (section 41.7).
- What the nine segments that differ from the disks' program do differently. Nothing was seen: the
  session at 720 by 364 is the only thing the two programs were put side by side for.

## 46. This Lisa: the memory, the programs and the disk in the Aurora68 tool, 15 December 2026

### 46.1 What was asked

The owner asked that the Aurora68 tool "show app usage/memory consumption as well as Profile size/usage",
and that it be kept "Lisa centric with perhaps some ideas from the 'About this Mac' window". That window,
on a Macintosh of System 7, gives the memory, the largest piece of it that is free, and a bar for each
program that is running, as long as the program's share and filled as far as the program uses it.

### 46.2 What Lisa OS tells a program

A Macintosh program has a share of the memory that is its own from start to end, and the system knows each
share. Lisa OS has no shares: every program has its own address space, its code and data are brought into
memory as they are wanted, and a program that is not at work may have its data written out to the disk.
What a program may ask (the calls are in the Workshop's interface to the system; the notes beside Apple's
source say what each gives):

- **Mem_Info**: for the program that asks, how much data it has bound to it, and how much room the system
  has beyond that which it could give this program. The two together are what programs and their data can
  have in all. Nothing about another program.
- **Info_Process**: for a process number, the path of the program's file, the number of the program that
  started it, its priority, whether it is active, suspended or waiting, and whether its data is in memory.
  Not its size. Lisa OS gives the numbers out in order from 0, and answers with an error for a number
  that is no program's, so the programs are found by asking about each number in turn. The tool asks
  about every number up to a hundred past the highest it has seen, every third second.
- **Lookup** on a disk's name: the volume's name, its size and its free room in blocks, and the count of
  files.

So one program's size can be shown, the tool's own, and for the others what Lisa OS says of them. A size
for every program is in tables only the kernel reads. The kernel this project builds could be given a call
that reads them out; that was not done here, and nothing is shown that Lisa OS did not say.

### 46.3 The window

Two pages, chosen in a new menu, Show (This Lisa, Apple-L; The Speeds, Apple-S; the bare keys L and S as
well, as for the tool's other keys). The window takes the height of the page it shows.

**This Lisa**, the page the window opens with:

- The processor and its speed in a line, Lisa OS's version, the computer underneath and Aurora68's
  version, as before.
- **Memory**: how much there is, and under it a bar in three parts: black for what Lisa OS holds and never
  gives up (the memory less what programs can have), grey for this tool's own data, white for the rest
  that programs can have. The line under the bar gives the two figures.
- **Programs**: a line for each program Lisa OS answers for, up to six ("and N more" in the sixth when
  there are more): its name, and what Lisa OS says of it: at work, waiting or suspended, and in memory
  or swapped out. The tool's own line gives the size of its data instead. A tool is named by its number:
  Apple's seven applications, Preferences, the Calculator and the Clock, and Aurora68's four; the Office
  System's own program is "The desktop"; anything else goes by its file's name (the Office System's
  first program and its print program are two such).
- **ProFile** (Disk, on a Lisa that is not Aurora68's): the name of the disk the tool was started from
  and its size, a bar with the used part black, and under it what is used, by how many files, and what
  is free.

**The Speeds** is the window as it was: the speed, the ProFile's blocks read and written, the time since
switching on, and the three rows of boxes with All three.

On a Lisa that is not Aurora68's there is the one page and no Show menu; the memory's line says that Lisa
OS does not tell how much there is, there is no bar for it, and the figure for programs is given alone.

What the Office System does with its programs shows in the list: the tool whose window is the active one
is at work, and every other tool and the desktop itself are suspended until their window is made active.

### 46.4 What was run

In the emulator on a PC, the tool built on the Workshop at the first try:

- On a 5 MB disk whose Lisa OS was built for 128 MB: 128 megabytes, 193 K held by Lisa OS, a bar with a
  sliver of black; four programs (the Office System's first program waiting, the desktop suspended, the
  print program waiting, Aurora68 at work with 159 K of data); the ProFile at 4.7 megabytes, 1.8 used by
  84 files (the size and the count are what `lisafs.py` reads from the same image: 9,720 blocks, 84
  files). The Show menu
  with its tick and both keys; The Speeds and back, the window changing its height each time.
- With the Calculator opened first: a fifth line, Calculator, suspended, in memory, and 85 files.
- On a 15 MB disk with Apple's seven applications, Lisa OS built for 2 MB: 2 megabytes, 195 K held by
  Lisa OS, the bar with its black and grey parts; the ProFile at 14.6 megabytes, 2.9 used by 130 files.
- The same disk in `lisarun --stock`, a Lisa without Aurora68: the one page as 46.3 says, with "Disk".

Not run: on a Pi or in QEMU's Pi 3; with the 68020 or 68030; with so many programs open that the sixth
line counts the rest; with a program whose data Lisa OS has swapped out (2 MB was never full in these
runs); from a diskette. The 100 MB disk on the larger screen with 128 MB came later the same day
(section 47).

## 47. The three together: 128 MB, the 100 MB disk and the larger screen from one command, 15 December 2026

### 47.1 What was asked

The owner, with the 100 MB disk and the larger desktop built on their own computer (section 44), wrote that
the build had only 2 MB of memory. That is what the command gives when it is not told otherwise: `--ram N`
(section 34) is the option, and `lisa.ram=N` the word for the Pi's `cmdline.txt`, which the command prints
at its end. Each of the three options had been run, and the disk and the screen together (section 44); more
memory had not been built together with the two, on a PC or under the Pi's kernel. And the Desktop
Manager's step (section 45) had not yet been run from the command's first line. The owner was
told the combination would be run here before they spent the time on it.

### 47.2 What was run

- **The one command,** for the 68000, with `--disk 100 --years 2037 --osversion 13.4.0 --desktop
  1440x720,tall --ram 128` and the seven applications, into the folder of section 44's build. The Workshop's
  disk and the Office System's installation on the 100 MB ProFile were found there and kept (neither depends
  on the memory); the kernel, the Clock, the four tools, the applications' copying, the first system
  library, the Desktop Manager and the two starts at the end were all done again. No step failed. The
  command's last lines name the 68000 with 128 MB, the library and the Desktop Manager from source, the
  seven applications, and `lisa.floppy=none lisa.years=2037 lisa.ram=128 lisa.screen=1440x720,tall` for the
  card. Its check (`--check`) with the same options passed before.
- **In `lisarun` with 128 MB at 1440 by 720 of the Lisa's shape.** The disk's window, dragged by its tab
  to row 400 and column 700, stood there whole (its lower edge at row 658, its right at column 1052: below
  and right of anything the Lisa's own screen has) and was scrolled there. After the power switch and a new
  start it was in the same place; a folder opened from it got its own window. On a fresh copy the Aurora68
  tool was opened from the window: Motorola 68000, Lisa OS 13.4.0, 128 megabytes, 349 K held by Lisa OS
  and 127.7 megabytes for programs, the four programs of 46.4, and the ProFile at 100 megabytes with 3.3
  used by 130 files and 96.7 free. The tool's window, dragged by its title to row 450 and column 900,
  followed the pointer there, its lower part beyond the screen's bottom edge; after the power switch and a
  new start its window was at that place again, with the Office System's line asking for a click in it.
- **The Pi's kernel in QEMU's Raspberry Pi 3** (the kernel of commit `63dcb97`: nothing in the kernel
  has changed since), with a card holding the four ROMs and this disk, and `lisa.ram=128
  lisa.screen=1440x720,tall lisa.years=2037 lisa.floppy=none`: 204,800 blocks, RAM 128 MiB, and the
  desktop at 1440 by 720 with the disk's window, the tools and the applications in it.

### 47.3 A stop that was none

The first run in QEMU ended at its limit of 800 seconds with the log's last line the one that names the
ProFile's image file, and looked like a kernel that had stopped. It had not. The kernel reads the whole
image into the Pi's memory before the Lisa's first instruction, and QEMU's card reader gives it about 0.14
MB a second: some twelve minutes for 104 MB, which the limit cut short. A look at core 0 every thirty
seconds showed the reading routine moving on through the card's cache; with a limit of half an hour the
Lisa started 708 seconds into the kernel's own count and reached the desktop. The run of section 44 with 2
MB had needed 705 and had just fitted. Nothing was changed for this. What a real card gives was not
measured here. With this much memory the Pi holds the Lisa's 128 MB, the image's 104 and the kernel's own
together: by the numbers that fits a Pi 3 with 512 MB as well as one with 1 GB, and QEMU's has 1 GB.

### 47.4 Not run

- On a Pi.
- The 68020 or the 68030 with the 100 MB disk and the larger screen.
- The applications' windows on the larger screen: none was opened (as 45.6 says).
- Keys and the mouse under the Pi's kernel in this run: the QEMU run was looked at, not worked.
- The same build on the owner's computer.

## 48. The Lisa's WiFi had no firmware on the Pi, 15 December 2026

### 48.1 What was reported

With the 128 MB build of section 47 running on their Pi 3, the owner wrote that everything worked except the
WiFi and the network.

### 48.2 Why

The WiFi chip and the Bluetooth chip need their firmware from the Pi's side before they start. For the
Macintosh the files go into the container, `aurora68.cpio`, or, since a 3A+ card was made for a 3B, are read
from the card's `wifi-firmware/` folder and its root (`wifi_fw_from_card()` in `psmac_card.c`). The Lisa's
package ships an empty container on purpose, and its read-me says to leave it so: `get-firmware.sh` leaves
the firmware in `wifi-firmware/` on the card. But `card_start()` returns early in the Lisa mode, before the
Macintosh's disk images are looked for, and the reading of `wifi-firmware/` came after that return. So in
the Lisa mode no firmware ever arrived: the kernel said `waiting for the firmware files` and `status: no
firmware`, and the network card of section 33 had nothing to send through. No run here had shown it: the
tests of section 33 used QEMU's file bridge, and QEMU has no WiFi chip.

### 48.3 The change

`card_start()` now calls `wifi_fw_from_card()` before the Lisa mode's return. The files it reads are the same
ones, chosen for the board in the same way (`fw_wanted()`), and the WiFi tries again when they come
(`fw_gen` in `alice_net.c`), so the order against the network's start does not matter. AuroraPPC's return
is as it was.

### 48.4 What was run

The Pi 3 kernel in QEMU, Lisa mode, with a card holding the four Lisa ROMs, a `wifi-firmware/` folder of
four stand-in files with the 3B's names (not firmware: a line of text each), Riptide's `lisa-net.a68` and
the WiFi words in the command line:

- **The new kernel:** `[CARD] 4 WiFi/Bluetooth firmware files read from the card (wifi-firmware/ and the
  root)`, each file `preloaded`; the WiFi then went on to start the chip (`starting the WiFi chip`, the
  board's power line, the SD host's clock) and stopped where QEMU's model ends, with no SDIO card to answer.
- **The kernel before it (`63dcb97`), the same card:** `the container has no WiFi firmware`, `waiting for
  the firmware files`, `status: no firmware`, and nothing after.

### 48.5 What was not run

- The WiFi on a Pi: whether the chip starts, joins and gets an address there is still to be seen (section
  33.6).
- The wired port of a Pi 3B (its LAN9514), which never needed the firmware and has no Lisa test either.
- A kernel without the change can be helped by putting the firmware into the container instead, as for the
  Macintosh (`tools/mkcontainer.py -o aurora68.cpio wifi-firmware/*` in the card's root); that was not run.

## 49. The time from the network, 15 December 2026

### 49.1 What was asked

With the WiFi fixed (section 48), the owner asked that the Lisa take its time from the network with NTP. The
Pi has no clock that runs while it is off; until now the Lisa's time came from `lisa.date=`, or from
`lisa-clock.txt` and the newest file on the card (section 14), which is only as good as the last start.

### 49.2 Where it runs

Not in the card's program. Riptide has an NTP client, but the card runs only while its terminal is the active
window (33.6), and the Lisa's clock is wanted at every start, with or without the terminal. The kernel has a
small IPv4 stack of its own, the remote control's (`psmac_ip.c`: ARP, DHCP, UDP, a little TCP). It gained a
time client: once the link has an address it finds the next hop by ARP, asks a name server for the time
server's address and asks the server (SNTP, RFC 4330). The server is `lisa.ntp=SERVER` alone if given,
otherwise the one the DHCP lease names (option 42), then `pool.ntp.org`; names go to the lease's name server
(option 6), or to the router. Each step is tried three times; a round with no answer is tried again after half
a minute, later every five minutes. The pieces that need no network (the packets, the DNS answer, the time
zones, the calendar) are in `psmac_ntp.c`. The NTP counter's first wrap in February 2036 is read as the next
era, so the answer stays right until 2104.

The answer is UTC. `lisa.tz=` makes it local: a plain offset east of Greenwich (`+10`, `-5`, `+5:30`), or a
POSIX rule with summer time (`AEST-10AEDT,M10.1.0,M4.1.0/3`), whose offsets count west as Unix writes them.
Without it the Lisa is given UTC and the log says so.

Core 3 asks; core 0 sets the clock between slices (`ntpTake` from `clockService`), as when the Lisa sets its
own: the real time the kernel keeps (section 14) becomes the network's, the COPS is set, and
`lisa-clock.txt` is written at once, so a later start without a network goes on from it. The kernel asks
again a day later.

### 49.3 Sharing the link with the network card

Without the remote control the stack runs for the time alone (`psmac_ip_quiet`): no mDNS name, no HTTP, and
the DHCP client identifier the card's program sends (type 1 and the MAC address), so the router gives it
the address the card will get. A WiFi access point may allow one address a station (section 32's
finding); this way there is only ever one. While a terminal runs the card the stack is set aside
(`psmac_ip_suspend`) and every frame goes to the card, which would otherwise have its TCP answered with
resets by the kernel; it is set aside too once the time has come, until the next day's question. With the
remote control on, the time client uses the remote control's stack as it is.

It is on when the Pi has a network for something else (`wifi.ssid=`, `lisa-net.a68` on the card,
`remote=on`). A Pi with only a cable and nothing else set up needs `lisa.ntp=on`. `lisa.ntp=off` leaves it
out.

### 49.4 What was run

- **`tools/ntp_test.sh`** (50 checks): SNTP answers (the request's nonce, the era after 2036, refusals:
  another request's answer, a kiss-o'-death, an unsynchronised server, a short packet), DNS answers (an
  address after a CNAME, compressed names, another question's answer, a cut-off message, no such name),
  time zones (plain offsets, a quoted name, Sydney's, New York's and London's changes to the minute on each
  side, a rule without dates, `Jn` days) and the calendar.
- **`tools/ip_test.sh`**, three new cases on the wired port: the time by DNS (DHCP, ARP for the name server,
  the question, ARP for the router, the SNTP request through it, a time in December 2036 taken), from the
  lease's server (no DNS question; another request's answer refused), and a silent server (three tries,
  the round given up and asked again in 30 s, a given address never looked up). The six older cases
  pass as before.
- **The Pi 3 kernel in QEMU** with the testbed's frame files and a stand-in network of a few lines on the
  PC (DHCP, ARP, DNS for every name, an SNTP server with a fixed time), `lisa.ntp=on` and Sydney's rule:
  DHCP, the router's ARP, `pool.ntp.org` looked up, the time asked, and `[LISA] clock: 2031-06-20
  12:20:00 from the network (pool.ntp.org ...), AEST/AEDT` over the `lisa.date=` it had started with
  (02:20 UTC in Sydney's winter). The testbed's frame files had been opened only for the card's program;
  they are now opened for the time too (`testbedNet`).

### 49.5 Not run

- A Pi with a real network and a real time server.
- The hand-over with the card's program: a terminal started while the time is being asked, and the same
  lease seen by both.
- The time in the Lisa's own windows (the Clock tool, the Preferences): the COPS was set as when the clock
  drifts (section 14), which those read, but no picture was taken.

## 50. The remote control on the Lisa's address, 15 December 2026

### 50.1 What was reported

The owner, with the Lisa on the WiFi and its network card running (the Lisa's own tool could ping out and
showed its address), set `remote=on` and a token and asked for a screenshot. Port 80 and port 8068 on the
Lisa's address were both refused, while a ping answered.

### 50.2 Why

Section 32 started the remote control's stack in the Lisa mode as Aurora68 Setup and Recovery does: on the
WiFi an address of the kernel's own, asked for by DHCP with a client identifier of its own. That was written
before the Lisa had a network card, when nothing else on the Pi had an address. With the card the Lisa has
one, and the remote control was never on it: the refusals came from Riptide, the Lisa's TCP/IP, which has
nothing on those ports. The kernel's own address was a second one on the same wireless station, which the
first real access point of section 32's Macintosh work (21 November) had already shown may never be
delivered.

### 50.3 The change

With `lisa-net.a68` on the card (`psmac_lisa_net_card`), the remote control starts in the Macintosh's shared
mode (`psmac_ip_init_lisa`): the Lisa's address, port 8068 for the kernel, every other port and the pings the
Lisa answers left to the Lisa. A Macintosh's address is learnt from its frames, and so is the Lisa's once a
Lisa tool runs the card; until then the kernel asks DHCP for it with the client identifier the card's program
sends (type 1 and the MAC address), which is the same lease, so the address is known from the start and stays
the same when the Lisa's program starts. The kernel keeps that lease renewed. If the Lisa sends from another
address the Lisa's wins. Without the card, on the wired port, or with `remote.wifi=own`, it is as before: an
address of the kernel's own, ports 80 and 8068.

So: `aurora68.py --url http://ADDRESS:8068 --token TOKEN lisa screenshot lisa.png`, with the address the
Lisa's network tool shows (or the router's list, where the lease carries the name the card's program sends).

### 50.4 What was run

- **`tools/ip_test.sh`**, two new cases on the WiFi: the Lisa with its card (DHCP with the card's client
  identifier, the lease taken as the shared address, a gratuitous ARP, ARP answered, a SYN to 8068 answered
  by the kernel, SYNs to 80 and 23 passed to the Lisa with no reset from the kernel, the Lisa's own frames
  from the same address changing nothing, the heartbeat line), and the Lisa without it (an address of its
  own, as before). The nine older cases pass as before.
- The kernel built.

### 50.5 Not run

- The owner's Pi and access point; the Lisa's program and the kernel holding the same lease on a real
  router.


## 51. Lagoon: network shares on the Lisa, 15 December 2026

### 51.1 What was asked

With the Lisa's network card working (section 33), the owner asked for Lagoon on the Lisa: their program
that mounts SMB, AFP and NFS shares on the Amiga (and, since November, the Macintosh). It was to "work with
the limited memory while still having functionality", be part of the image build, and follow the Lisa's
standards like the other tools.

### 51.2 How it is split

The Lisa does not hold the protocols. Lagoon's portable core (SMB 2/3 with signing and encryption, AFP, NFS
v3, mDNS and NetBIOS discovery) is linked into the card program on the Pi's ARM, next to Riptide, when that
program is built with Lagoon (`make -f Makefile.lisa arm LAGOON=DIR` in Riptide). Lagoon's `src/lisa` adds
the file service: three levels (servers on the network, a server's shares, a share's folders), the rows of
the level shown kept on the card, and the copying.

The Lisa's side is a tool, **Lagoon** (`tools/lisa/a68share/a68share.pas`, tool 72), in Lisa Pascal like the
other four. It holds the 16 rows its window shows at most, asks the card for them as it scrolls, and writes
or reads a Lisa file 4 KB at a time. The object is 17,920 bytes.

The two talk through the card block of section 33, made longer (`emu68/src/lisa/lisacard.h`, "The file
service"): a terminal block of version 2 is followed by two mailboxes of 4 KB, one for the tool's asks and
one for the card's says, each with a number that goes up by one per message. The kernel still moves only the
first 7,264 bytes (the frames); the card program on the ARM maps the whole block itself, so the kernel did
not change. A card program without Lagoon answers a version-2 block as it would a version-1 one, and the tool
shows what it says. What the asks and says carry is in Lagoon's `src/lisa/lisa_share.h`.

### 51.3 Using it

Open Lagoon in the disk's window. It looks for servers (mDNS and NetBIOS) and lists them; a double click
opens a server, a share, or a folder. The Lagoon menu:

| Item | Key | What it does |
|---|---|---|
| Open | Apple-O | the selected server, share or folder |
| Enclosing Folder | Apple-E | up a level |
| Copy to the Lisa... | Apple-L | the selected file onto the Lisa's disk |
| Copy from the Lisa... | Apple-F | a Lisa file into the folder shown |
| Connect to a Server... | Apple-K | an address: `smb://host/share`, `afp://host`, `nfs://host/export` |
| Find Servers Again | | looks again |
| Disconnect | | back to the servers |
| Stop | Apple-period | stops what the card is doing |
| Start the Card Again | | opens the card afresh (after it stopped, or was taken by another tool) |

Dialogs are a band at the top of the window, as in the Aurora68 tool: Tab moves between fields, Return is
the default button, Backspace edits. Passwords show as stars; the card keeps them while the server is open,
and Disconnect wipes them.

Text files (`.txt` and the like) are copied "as text": UTF-8 becomes the Lisa's characters (Mac OS Roman, the
Lisa's set for the upper half) and the file becomes a Workshop text file, `NAME.TEXT`, which the Workshop's
editor reads (LF, CR LF and CR all end a line); on the way back a `.TEXT` file becomes UTF-8 with LF line
ends. Characters the Lisa has no place for are left out and counted. Anything else is copied "as it is", byte for byte. The dialog shows the choice and it can be changed.

### 51.4 What was run

- Lagoon's host tests: `t_lisa_share` (138 checks: the three levels, connect with and without a password,
  rows in pieces, a copy each way as text and as it is, a stop, a disconnect, against Lagoon's in-memory
  server) and `t_lisa_text` (371 checks: the character set both ways, the Workshop's text format).
- Riptide's `tests/lisa/run.sh` (the terminal, as before) and `tests/lisa/files_run.sh`: the card built with
  Lagoon on a PC, a TAP interface, Lagoon's private Samba, and `filesterm.py` playing the tool.
- The tool in `lisarun` with Riptide's host card on a TAP and Lagoon's private Samba (`smbd`, one share with
  a folder, a 42-byte UTF-8 text with "café" in it and 20,000 random bytes): the Office System started from a
  15 MB ProFile with the built kernel (68020, 15 MB); Lagoon opened from the disk's window; Connect to a
  Server with a name and password; the share listed; the text copied to the Lisa (a `hello.TEXT`, read back
  from the disk image), the binary copied to the Lisa (20,000 bytes); both copied back under new names, and
  both were byte for byte the originals; a folder opened and Enclosing Folder; Find Servers Again; the power
  switch with Lagoon open (the Lisa switched itself off).

### 51.5 Mended on the way

- The Connect dialog's prompt ran past the window's text into the scroll bar's place, and what it left there
  was never erased: the header is now erased across the whole width, and the prompt, the title, the status
  line and the notes are cut with "..." to fit (`Fit`).
- The Copy dialogs read `Copy "" to the Lisa`: Lisa Pascal's `COPY (s, 1, 40)` gives an empty string when
  `s` is shorter than 40, as UCSD Pascal's does. Strings are now cut only when they are longer.
- With no servers found, the window said "2 servers" over the two notes: notes are no longer counted (in
  Lagoon's `lisa_share.c`, with a test).

### 51.6 Not run

- A real Pi with the card program built with Lagoon (`lisa-net.a68`) and a real NAS; AFP and NFS from the
  Lisa (both are tested by Lagoon's own tests against Netatalk and nfs-ganesha, not from the Lisa).
- Discovery finding a server: the test network had none answering mDNS or NetBIOS.

## 52. LisaTCP's first provider, 15 December 2026

### 52.1 What was asked

Riptide's `docs/LISATCP.md` is the standard written that day for Lisa programs that use TCP/IP, so that one
program runs unchanged on Aurora68, on an FPGA Lisa with a card of its own, and on a Lisa whose own 68000
runs the stack. The owner then asked to "finish the Lagoon tool and TCP work". This section records the
first step of the standard's plan.

### 52.2 What was done

In Riptide (branch `lisa-port`), the card's program now answers LisaTCP exchanges:

- `src/lisa/ltcp.h` and `ltcp.c`: the exchange's layout in C. Its test reads `LISATCP.md` itself and checks
  that every constant, result code, operation and offset in the document matches the header.
- `src/lisa/ltcp_prov.c`: the provider. Every operation of the standard except SECURE (no TLS) and WAIT,
  for 8 programs at once with 16 sockets each, IPv4 and IPv6, connections by name, lookups and echoes. No
  exchange waits for the network.
- `tests/lisa/ltcpterm.py`: the conformance test, which drives a provider through exchanges alone, so that
  a card's designer can point it at another provider.

The kernel does not yet carry exchanges for any number of Lisa programs (the plan's step 2). Until then a
Lisa program reaches the card as Lagoon's tool does: the card block's extension holds one exchange when the
block's version is 3. That is the only change here, in `emu68/src/lisa/lisacard.h` (`LISACARD_VERSION_LTCP`,
`struct lisacard_ltcp`, the same size as the file service's extension). The kernel, `lisarun` and the
tools are unchanged: they already hand the card the longer block.

### 52.3 What was run

On a PC, with Riptide's card as a process on a TAP interface: the conformance test passed (TCP both ways
with 100,000 bytes, UDP, listening, lookups, echoes, a refused connection, closing with data waiting,
clients that go away, eight clients at once), also under the address and undefined-behaviour checkers, and
in the card built with Lagoon, whose file-service test passed again. The ARM image with Lagoon and LisaTCP
is 3.21 MiB of the 4 MiB the kernel gives native images.

### 52.4 Not run

- The provider on QEMU's Pi or a real Pi.
- A Lisa program using it: that needs the LisaTCP unit in Lisa Pascal (the plan's step 3), with Aurora68
  Network's ping and telnet moved onto it and `ping` for IPv6.
- IPv6 to another machine: the PC had no IPv6; IPv6 was tried inside the card only.

## 53. LisaTCP for every Lisa program: the kernel's card and the unit, 15 December 2026

### 53.1 What was asked

After the first step of LisaTCP's plan (section 52) the owner asked to "start steps 2 and 3": the card's
program kept by the kernel and run on its own, with an exchange call any number of Lisa programs may use
(the standard's transport T1), and the LisaTCP unit in Lisa Pascal, built on the Workshop, with Aurora68
Network's ping and telnet moved onto it and `ping` for IPv6 coming with it.

### 53.2 The kernel's card

`emu68/src/lisa/lisa_board.c` and `lisa_board.h`, with `lisacard.h`, `emu68/src/psmac/psmac_lisa.c`,
`psmac_native.c` and `tools/lisa/lisarun.c`:

- **Room the Lisa cannot see.** Both hosts keep 16 KB after the Lisa's RAM (`LISACARD_SERVICE_BYTES`) and map
  it for native calls with the RAM. The card is told its block is at `LISACARD_SERVICE` (0xA6800000), an
  address no Lisa memory has; `lisaGuestSpan` turns that address into the hidden block only while the
  kernel runs the card's own turns (`service_reach`). To the card's program it is a version-3 tool's block
  like any other, so Riptide's card needed no change.
- **The call.** Information register 22, `LISA_CALL_LTCP`, at level 5 (`LISA_CALL_LEVEL`). Read, it says 1
  when the kernel can run a card (native calls on, the room kept, and the card's program: `lisa-net.a68` on
  the Pi, `--card` in lisarun).
  Written with `D0.W = $8016`, `A0` the exchange and `D1.W` its length (64 to 4160), it carries one LisaTCP
  exchange: at the first, the card is loaded and started (LOAD of `LISACARD_ROM`, CALL with the block); the
  exchange is copied into the block's extension and `req_seq` moved on; RESUME turns run (at most 8) until
  the card's `ans_seq` matches; the header and the data the answer carries come back. `D0.L` is 0, or -1 (not
  offered), -2 (a bad address or length), -3 (a tool has the card), -4 (the card did not answer or stopped;
  it is started afresh at the next exchange).
- **Turns while nobody asks.** `lisaCardIdle` runs a turn every 10 ms, or at once while the card says it
  has more (`LISACARD_C_MORE`) or frames wait (`LISACARD_H_MORE`): on the Pi from core 0's loop after
  each slice of 68000 time, in lisarun from its loop. Connections, echoes and lookups go on between a
  program's calls.
- **A tool's own card.** Lagoon's tool still loads the card for itself. When a Lisa program's native LOAD
  names the card, the kernel stops its own copy first (RESUME END, FREE); LisaTCP's calls then answer -3
  until the tool frees its card, and its clients find themselves forgotten (`neGone`). A Lisa program's
  native calls on the kernel's handle are refused (-5). A reset stops the kernel's copy (`lisaCardStop`).
- The network time and the remote control (sections 49 and 50) use whichever copy of the card is running;
  the log says which.

`tools/lisa/cardtest.c` (built by `tools/lisa/build.sh`) runs 68000 code, the same instructions a Lisa
program uses, against a stand-in card in C: the register's levels, the call refused before a card exists
and with bad lengths or addresses, the first call loading the card, the answer copied back to the caller's
length, idle turns at 10 ms and at once with more waiting, a tool's LOAD stopping the kernel's card and
the -3 that follows, the card's handle refused to a program, a card that stops (-4, then a fresh start),
and a reset. 67 checks, all passed.

### 53.3 The unit

`tools/lisa/lisatcp/lisatcp.pas` is UNIT LisaTCP with the interface of Riptide's `docs/LISATCP.md`, section 5,
word for word; `ltcpcall.asm` holds the call (`LTCPXCHG`), the register's probe and a byte copy. The
implementation builds each exchange in a 4160-byte record, maps the call's answers to the standard's
results (-3 to `neBusy`, -4 to `neGone`), splits sends and receives into the provider's data size, sleeps
20 ms at a time in NetWait (Lisa OS's `Delay_Time`) until the provider's event count moves, and parses and
writes addresses (IPv4, IPv6 with `::`, `[v6]:port`) without asking anyone. Only T1 is there; NetStart says
`neNoProv` on a Lisa that is not Aurora68's. Every name differs within eight characters (295 names).

A program says `USES {$U A68/LTCP.OBJ} LisaTCP` after SysCall and is linked with `LTCP` and `LTCA`;
`lisa-a68tools.sh` assembles `LTCA`, compiles `LTCP` before the tool and links the three.

### 53.4 Aurora68 Network on the unit

`tools/lisa/a68net/a68net.pas` keeps its window, menus and screen (80 by 24 in the 15-pitch type), and its
commands are now its own:

| Command | What it does |
|---|---|
| `ping NAME [COUNT]` | echoes over either family, one a second, 4 unless COUNT says; the time and the hop limit of each answer, then the count |
| `ping6 NAME [COUNT]` | the same over IPv6 only |
| `telnet NAME [PORT]` | a session, port 23 unless PORT says; the far end's offers to echo and to suppress go-ahead are accepted, everything else refused, its escape sequences left out; Apple with a letter sends that control character |
| `lookup NAME` | the addresses a name has |
| `info` | the provider's name, the address, mask, router, name server and IPv6 addresses |
| `clear`, `help` | |

Apple-period stops a ping or a lookup and ends a session. The Network menu has Stop the Command, Clear the
Window and Start the Network Again (NetStop and NetStart). When the window is opened the tool becomes a
LisaTCP client and shows `info`; when it ends it says BYE. While a command runs, NetWait sleeps between
looks, so the other processes run.

### 53.5 What was run

- `cardtest`: 67 checks passed. The Pi kernel builds (`make -C psmac-build`).
- The Workshop (the built 68020 OS with 15 MB) assembled `LTCA`, compiled `LTCP` (7,076 bytes of code) and
  the tool, and linked them: no errors; the tool is 19,456 bytes.
- In lisarun, the Office System on the built kernel with the tool installed, Riptide's card as a process
  and a TAP interface with DHCP (`lisanet.py`), and a telnet line server on the PC: the tool opened; `ping`
  of the PC, 3 sent, 3 answered; `ping6 ::1`, 2 answered; a literal address looked up; an unknown command
  answered; `telnet` to the line server: the server's WILL ECHO and WILL SGA answered DO and its DO TTYPE
  answered WONT, its bold escape sequences left out, a line sent and echoed back in capitals, the server's
  close reported, and the prompt back. Twice, the second time after two small changes (a hint when the
  address has not come yet; no hop limit for this machine's own echoes).

### 53.6 Not run

- The Pi kernel with `lisa-net.a68` and a real network (QEMU's Pi neither).
- IPv6 to another machine: the PC had no IPv6.
- Two Lisa programs using LisaTCP at once (the provider's eight clients were tested in section 52, through
  the block), and Lagoon's tool taking the card while Aurora68 Network has it.
- A name looked up: the test network had no name server. Apple-period during a ping.

## 54. Riptide on the Lisa's own 68000, 15 December 2026

### 54.1 What was asked

The owner asked to "start step 4, the native 68000 provider": LisaTCP should use the ARM card when Aurora68
offers it, and otherwise keep working, on Aurora68 with no card and on a real or emulated Lisa with none of
Aurora68's help, "highly optimised for use on stock Lisa" (a 5 MHz 68000, 1 or 2 MB).

### 54.2 Frames for a stack in the Lisa (information register 23)

`emu68/src/lisa/lisa_board.c` and `lisa_board.h`, `emu68/src/psmac/psmac_lisa.c`, `tools/lisa/lisarun.c`:

- **The call.** Register 23, `LISA_CALL_FRAME`, level 6. Read, it is 1 when the host has an Ethernet for
  the Lisa: on the Pi whenever its network is up, with or without `lisa-net.a68`; in lisarun with `--net`.
  Written with `D0.W = $8017`: `D1.W` the operation, `A0` a buffer, `D2.W` a length and `D3.L` a token.
  INFO (1) writes the host's flags and the hardware address; SEND (2) sends one frame; RECV (3) takes the
  next frame received; CLAIM (4) and RELEASE (5). Answers below zero: -1 no network, -2 a bad address or
  length, -3 taken.
- **One owner.** While a card (T1) runs, the frames are the card's and the call answers -3. Otherwise a
  program claims them with a token of its own (not 0); while they are claimed every other token is
  answered -3. The owner's calls keep the claim; a claim lapses when its owner has made no call for ten
  seconds (`LISA_FRAME_LEASE_MS`), so a program that ends without letting go frees the network. A reset
  clears the owner.

`tools/lisa/cardtest.c` adds the claim's checks: the owner's calls go on and another's are taken; release
and another claims; a lapsed claim lets a third claim; a claim needs a token; a reset lets go. 129
checks, all passed.

### 54.3 n68run: the image on the board's 68000

`tools/lisa/n68run.c` (built by `tools/lisa/build.sh`) loads Riptide's `LisaTCP.n68` into the board's
Musashi 68000 with a megabyte of memory, relocates it, and calls its entries as the unit does, counting
cycles. It speaks the card's process protocol, so Riptide's conformance test (`tests/lisa/ltcp_run.sh`)
runs the image on a 68000 as it runs the card on the PC. `N68RUN_STATS` writes the cycles of each kind of
call; `N68RUN_PROFILE` samples the program counter; `--selftest IMAGE` starts the stack, says HELLO and
INFO, and idles. Every bus or address error is reported with the access and the instruction. The figures
are in Riptide's `docs/LISATCP.md`, section 11.1.

### 54.4 The unit and the tool

- **`lisatcp.pas`.** NetStart uses T1 when register 22 says a card can run; otherwise it opens
  `LisaTCP.n68`, checks its header, makes a private data segment of the size the header asks (at most
  384 KB) on the highest three free segment numbers it finds (`INFO_LDSN`), reads the image into it,
  relocates it and starts it, with the frames when register 23 offers them and the time from registers 17
  and 18 or from `Get_Time`. Each exchange is then a call into the image (`LTNCALL` in `ltcpcall.asm`,
  four arguments). With frames, NetStart waits up to five seconds for an address, since the stack runs
  only while the program calls it. NetStop says BYE, stops the image and closes and kills the segment.
  Lisa Pascal does not clear globals, so "loaded" is a magic number, not a boolean.
- **Aurora68 Network** names the provider as it reports itself ("in this program on the Lisa's 68000"),
  and with neither a card nor the file says where each comes from.
- **The build.** `build-lisa-os.sh --native-net FILE` (or `DIR/LisaTCP.n68` with `--home DIR`) puts the
  file on the finished disk, after every other step. The file is Riptide's
  (`make -f Makefile.lisa native`); none of it is in this repository.

### 54.5 What was run

- The Workshop (the built 68020 OS with 15 MB) compiled and linked the unit and the tool with no errors
  (18,758 bytes of code segment). Two changes were needed on the way: CONCAT takes strings, not
  characters, and segment number 13 was taken (Lisa OS's error 304, a segment bound to the number),
  hence the search.
- lisarun, the Office System on the built 68020 kernel, the tool and `LisaTCP.n68` on the disk, `--net`
  on a TAP with DHCP and no card: the tool reported the address, mask, router and name server; ping of
  the PC 3 of 3; `ping6 ::1` 2 of 2; a literal looked up; telnet to the line server, a line echoed in
  capitals and the close reported.
- The same with no `--net`: "no link", and ping said so.
- The Office System on the kernel built for the 68000 and 2 MB, with `--stock` (no information call, as a
  real Lisa): the tool loaded the stack, named it, and reported no link.
- `cardtest`: 129 checks. The Pi kernel builds.

### 54.6 Not run

- A real Lisa, and a 1 MB one (the image needs 336 KB; the unit answers `neNoMem` if it cannot have it).
- The Pi kernel in QEMU or on a Pi with the frames and no card.
- Two programs at once: the second is answered `neBusy` by design (the claim), tested in cardtest and
  Riptide's tests, not on the Office System.
- A link for a Lisa with no Aurora68: SLIP on a serial port is the next step (Riptide's `docs/LISATCP.md`,
  section 15.6).

## 55. The Clock sets the time from the network, 15 December 2026

### 55.1 What was asked

The owner: "let's add an NTP sync option to the aurora clock, to validate using the stack". Aurora68 Clock's
Clock menu has a new command after a line, **Set the Time from the Network**. It is the first tool other than
Aurora68 Network to use LisaTCP, and the first to use UDP through it: a test of the interface a Lisa program
sees, whether the stack behind it is the Pi's (T1) or Riptide in the program on the 68000 (section 54).

### 55.2 How it works

- **SNTP** (RFC 4330): one datagram of 48 bytes to port 123, sent again each second for three seconds, as the
  first can go before the server's hardware address is known. The answer is taken only if it says it is a
  server's (mode 4) and synchronised (leap indicator not 3, stratum 1 to 15); its transmit time is the time. The
  32-bit seconds from 1900 are divided by 86,400 as 128 times 675, so that Lisa Pascal's 32-bit signed numbers
  never overflow, and a time before 1968 is taken as NTP's second era (from 7 February 2036).
- **The server** is pool.ntp.org, looked up through LisaTCP's name lookup; if it does not answer, the router
  that the DHCP lease named, as many home routers answer NTP. With no link or no address the Clock says so and
  asks nothing.
- **The zone.** NTP gives UTC. Lisa OS keeps no zone of its own: the local difference its `Convert_Time` uses
  is never set anywhere in Apple's source, so what it calls GMT is the place's own time, and that is what
  Preferences and the Pi (section 49, `lisa.tz=`) set. So the information call has a new register:
  **register 24, `LISA_CALL_ZONE`, level 7**, the host's zone now in minutes east of UTC, summer time included,
  as a signed word, `$8000` when the host was told none. The Pi kernel gives the zone of `lisa.tz=`; lisarun
  gives the host's zone when the clock was set with `--date now`. Where there is no register (a real Lisa,
  `--stock`) or it says `$8000`, the Clock keeps the clock's own zone: the difference between it and UTC to the
  nearest quarter hour when that is under 14 hours; otherwise it sets UTC and says the zone is not known.
- **Setting the clock**: Lisa OS's `SET_TIME`. Apple's takes only the years 1981 to 1995; the Lisa OS built
  here takes real ones (section 20). When the real year is refused, the Clock sets the year of Apple's sixteen
  with the same four bits, which is what Apple's Lisa OS shows for the clock chip's year; a year whose four bits
  are 0 (2028, 2044) cannot be set that way, and the Clock says so.
- **What the Clock says**, on a line across the foot of its window: "Set from pool.ntp.org (UTC+10:00):
  moved +3 s.", with "kept from the clock" or "zone not known" in the brackets when the zone did not come from
  Aurora68, or "No time from the network: " and the reason in LisaTCP's words. The window is a line taller for
  it.
- The Clock waits for the answer, three seconds a server at most, and the lookup five; Lisa OS shows the
  hourglass meanwhile. The Clock is linked with the LisaTCP unit and Aurora68's call (`lisa-a68tools.sh`,
  `link CLOK CALL LTCP LTCA`); it makes the call only after the probe says it may.

### 55.3 What was run

- The Workshop (the built 68020 OS, 15 MB) compiled and linked the Clock with no errors (a68clock.obj 20,480
  bytes). The first run showed two of our own mistakes, both fixed: the year came out as 1916 (the calendar's
  `YearDays` counts days to a year, not in it), and the name lookup was asked only once (the loop asked
  `NetFound` again only after a result of 0).
- lisarun, the Office System on that kernel, `LisaTCP.n68` on the disk and no card, `--net` on a TAP with DHCP;
  on the PC a stand-in server at the TAP's address answering every name with itself and SNTP with the PC's
  time plus 1 hour 2 minutes 3 seconds:
  - with the host in UTC+11 (`TZ=Australia/Sydney`, `--date now`): one name lookup, one SNTP exchange, the clock
    set to UTC + 11 hours, "Set from pool.ntp.org (UTC+11:00)", the clock moved by about 3,600 s;
  - the same in UTC−5 (New York) and UTC+1 (Berlin): the right local time each time;
  - with `--date 2026-12-15T21:30` (no zone from the host): "UTC+9:30, kept from the clock", the clock's own
    difference from the server's UTC;
  - before the lookup fix, pool.ntp.org's datagram went unanswered and the router answered: the fallback works.
- The Office System on the kernel built for the 68000 and 2 MB, with `--stock`: the Clock ran (no call was
  made), loaded the stack, and said "No time from the network: no link, or no address yet."
- `cardtest`: 135 checks, the zone register among them. The Pi kernel builds.

### 55.4 Not run

- The Clock through the Pi's card (T1): lisarun has no ARM. The Clock calls the same unit as Aurora68 Network,
  which ran through T1 on the owner's Pi (section 53).
- Apple's own Lisa OS (years 1981 to 1995), where the Clock sets the year with the same four bits: written, not
  run. A real Lisa.

## 56. SLIP, and a diskette for a real Lisa, 15 December 2026

### 56.1 What was asked

The owner: "might need to add SLIP to riptide I guess", then "can we back this up to a linux machine with serial
interface to test SLIP also. might need a menu option or settings for this", and "test 68000 builds also". Then:
"create a Lisa floppy image I can share with someone with a real 68000 Lisa for testing with SLIP", "include the
clock and instructions".

### 56.2 SLIP

Riptide's side (the framing, the point-to-point interface, the image's serial entry) and the unit's (the
settings file `LisaTCP.slip`, Lisa OS's serial driver, `NetLinkOS`, `NetMillis`) are described in Riptide's
docs/LISATCP.md, section 11.2. Here:

- **Aurora68 Network** has the command `serial a|b BAUD LISA PEER [DNS]`, `serial off`, and Serial Line Settings
  in its Network menu, which puts the command on the line to be edited. The command writes `LisaTCP.slip` and
  starts the network again.
- **lisarun** `--serial-b pty` puts Serial B on a pseudo-terminal of the PC and prints its name;
  `--serial-b DEVICE` a terminal device such as a USB serial adapter; `--serial-baud N` the rate the bytes come
  in at (19,200 by default), one at a time as the Lisa's time goes by.
- **The SCC's second address.** Nothing went out at first. The Lisa's SCC answers anywhere in $FCD200 to
  $FCD2FF and looks only at address lines A1 and A2: the boot ROM uses $FCD241 to $FCD247, Lisa OS's serial
  driver the copy at $FCD201 to $FCD207. Only the ROM's eight bytes had been decoded, so every write of the OS's
  driver was lost. `lisa_board.c` now decodes the whole page, in lisarun and on the Pi alike.
- **Time on a Lisa without Aurora68.** On the stock 68000, ping answered "0 ms" and never sent its second echo.
  Lisa OS's `Get_Time` keeps whole seconds (its milliseconds are always 0), and Aurora68 Network's own timer was
  0 for ever where Aurora68's registers are missing. The unit now takes Lisa OS's millisecond counter, `Timer`,
  and gives it to programs as `NetMillis`; Aurora68 Network uses it where there is no Aurora68.
- **The Clock's message** at the foot of its window was too long for a stock Lisa's window. Since this
  section it reads "Set from pool.ntp.org (UTC+10:00, own zone): +3 s." ("own zone" where section 55.2 said
  "kept from the clock", and the seconds without "moved").

### 56.3 The diskette

A Lisa with no network gets programs from a diskette, so the test for a real Lisa is a 400 KB diskette with
Aurora68 Clock and Aurora68 Network on it, made with the tools here and tried in lisarun the way its user will
use it.

- **The stack goes with the tool.** The Office System's desktop copies a tool together with every file whose
  name begins with the tool's prefix (`{T71}` for Aurora68 Network), and shows nothing else (read from Apple's
  Desktop Manager source, not copied). So the stack is `{T71}LisaTCP.n68` on the diskette, and the unit loads that
  name when there is no plain `LisaTCP.n68`.
- **A single-sided drive.** A Lisa 2/5's and 2/10's drive is a 400 KB single-sided one. lisarun's drive said it
  was double-sided, so the Office System formatted both sides of a blank disk and failed on a 400 KB image.
  `--drive-400k` makes it say single-sided (`lisa_sony.c`, the sides sense; `sonytest` checks both answers).
- **Files on a floppy.** `lisaput.py` wrote only ProFile volumes (20-byte tags). Volumes Lisa OS initialised in
  lisarun showed a floppy's 12-byte tag: version, kind, file number (the hint page's negative), the page within
  the file, then the next and the previous page in eleven bits each ($7FF none), with the bytes used split over
  the five bits above them, the top five above the next page and the low five above the previous one; no check
  byte; a page's block is its number plus the first block (28 on a 400 KB disk). lisaput now writes either kind,
  and `--volume-name` sets the volume's name.
- **A disk left in use.** The first blank was saved by lisarun while the Office System still had it, and the next
  Lisa said it "was in use when the Lisa failed". The MDDF's last field (byte 312) is Lisa OS's "left mounted"
  flag; clearing it alone was not enough (the Office System then called the disk "not in the standard Lisa Office
  System format"), because a disk is put away with more than that flag: the desktop's own list `{!CATALOG}` grew
  from one page to five. So the blank is made by Lisa OS from start to finish: initialised, then put away with the
  power switch (`power` in a lisarun script), which ejects it. lisaput still clears the flag on a floppy it writes.
- **On the desktop.** A file the desktop's list does not name is not shown: `lisadesk.py --tool 70` and `--tool 71`
  add the two tools' entries (section 26).

The diskette was made so:

```
lisarun --stock --drive-400k ... --script (insert a blank DiskCopy 4.2 image, Initialize, power, off)
lisaput.py blank.dc42 a.dc42 '{T70}obj=a68clock.obj' '{T71}obj=a68net.obj' \
    '{T71}LisaTCP.n68=LisaTCP.n68' --tool-label '{T70}obj=Aurora68 Clock' \
    --tool-label '{T71}obj=Aurora68 Network' --volume-name 'Aurora68 LisaTCP'
lisadesk.py a.dc42 b.dc42 --tool 70 'Aurora68 Clock'
lisadesk.py b.dc42 c.dc42 --tool 71 'Aurora68 Network'
```

It is not in this repository: the two tools are linked with the Workshop's libraries.

### 56.4 What was run

All in lisarun, Serial B on a pseudo-terminal at 19,200 baud, joined on the PC to a TUN by a small SLIP peer of
our own (RFC 1055), with a line server and a name and SNTP server on the PC's end:

- the Office System on the built 68020 kernel (15 MB): ping 3 of 3 at about 95 ms, a telnet session, and the
  Clock's time from `pool.ntp.org` (one name lookup, one SNTP exchange);
- the Office System as Apple made it, `--stock` (68000, 2 MB): ping 3 of 3 at 132 to 158 ms, telnet, the Clock's
  time ("Apple's years");
- the diskette on a stock Lisa with an Office System ProFile that had never had Aurora68's tools: the disk taken
  without a question, its window showing the two tools, both dragged to the ProFile (the stack came with
  Aurora68 Network), the computer turned off and started again, then Aurora68 Network: `serial b 19200
  10.68.76.2 10.68.76.1`, ping 3 of 3, telnet; Aurora68 Clock: Set the Time from the Network, which with no name
  server asked the Linux end and set the time;
- `cardtest` (135 checks), `sonytest`, `desktest`, `datetest`; Riptide's `make -f Makefile.lisa check` with
  `t_slip` (15,243 checks) and the native image through n68run (83,570 turns); the Pi kernel builds.

### 56.5 Not run

Linux's own `slattach` (the peer was ours), a real Lisa, the diskette written to a real disk, a 1 MB Lisa.

## 57. Building the tools without the Workshop, 15 December 2026

The owner found a Lisa Pascal cross compiler, TorZidan's LisaPascalCrossCompiler
(github.com/TorZidan/LisaPascalCrossCompiler: Python 3 with its standard library only, a compiler, an
assembler, a linker and disk tools, GPL-3.0), and asked whether it "can be used to speed up development also".

Tried on our own sources as they are, with the Workshop's libraries taken from our own kernel build's disk:

| Source | Compiled | Linked | Against the Workshop's object |
|---|---|---|---|
| LisaTCP (unit), a68call.asm, ltcpcall.asm | no errors | | |
| Aurora68 Clock | no errors | 21,504 bytes | identical |
| Aurora68 Network | no errors | 25,088 bytes | identical |
| Lagoon | no errors | 17,920 bytes | identical |
| Aurora68 (Info) | no errors | 14,336 bytes | no Workshop object at hand to compare |

All four take about 3 s on the PC; a Workshop run in lisarun takes about four and a half minutes of the Lisa's
time. `tools/lisa/lisa-lpcc.sh --lpcc CHECKOUT --build os-profile.dc42 --out DIR [info] [clock] [net] [share]`
does it; the objects go on a disk with lisaput.py and lisadesk.py as before. The Mandelbrot, with its ARM half,
stays with lisa-a68tools.sh, and so does everything that needs the Workshop's own run (the kernel, the system
library).

The compiler is a separate program we run, not part of Aurora68: GPL-3.0 code is never copied or linked here.
Its checkout carries copies of Apple's Workshop libraries; the script does not use them and takes the
libraries from the build disk, as lisa-a68tools.sh does. Its compiler has no extended, double or comp types
(SANE), which none of our tools uses.

## 58. Colour on the Lisa, 15 December 2026

The owner asked how colour could be added to Lisa OS "without breaking any existing software", and then for a
prototype. The constraint decides the design: the Lisa's screen stays what it is, one bit a pixel at 720 by 364
(or the larger screen of section 33), so every program draws as it always did and a real Lisa shows what it
always showed. Colour is kept beside the screen, by the host.

LisaGraf had colour from the start. A GrafPort carries fgColor and bkColor, ForeColor and BackColor set them, and
eight constants name the colours, whiteColor (30) to blueColor (409); the Lisa used them for a colour ribbon and
showed black and white. LisaDraw and Business Graphics keep colours with what they draw. What was missing is
somewhere for the colours to go on the screen.

**The colour plane.** Aurora68 keeps a pair of colours for each pixel, foreground and background: a pixel whose
bit is 1 shows its pair's foreground, one whose bit is 0 its background. A program tells the machine the pair
it is about to draw with, through the information call (section 37): register 25, `LISA_CALL_COLOUR`, level 8.
Read, it is 1 when the plane is offered. Written, D1.W is the pair, the foreground's code in bits 0-3 and the
background's in bits 4-7, the codes being LisaGraf's colours in the order of their constants:

| Code | Colour | LisaGraf | Shown as |
|---|---|---|---|
| 0 | white | whiteColor, 30 | FFFFFF |
| 1 | black | blackColor, 33 | 000000 |
| 2 | yellow | yellowColor, 69 | FCF305 |
| 3 | magenta | magentaColor, 137 | F20884 |
| 4 | red | redColor, 205 | DD0806 |
| 5 | cyan | cyanColor, 273 | 02ABEA |
| 6 | green | greenColor, 341 | 1FB714 |
| 7 | blue | blueColor, 409 | 0000D4 |

$01 is black on white, the default. D0 comes back 1 when taken, 0 when not (no plane, or a code past 7).

The machine keeps a copy of the screen's bits as they were at its last look, and gives the pixels that changed
since then the pair that is set. It looks at each such call, before the pair changes, and at each vertical
retrace. So a program sets a pair, draws, and sets $01 again, and what it drew is in its colours. The rules
that follow from that, all checked by `tools/lisa/colourtest.c` (84 checks):

- Nothing is looked at until a program first sets a pair other than the default: a Lisa whose programs never
  ask pays nothing. From then until a reset the machine compares the screen once a retrace (a still screen is
  364 memcmp calls of 90 bytes).
- A pixel takes the pair set while it changes. A shape painted over another is erased first, with a call
  between, or its pixels already black keep the colour under them.
- Lisa OS draws the pointer into the screen itself and puts back what was under it. Given the default pair,
  that would wipe colours off wherever the pointer went, so changes made under the default pair that fit in two
  boxes of 16 by 16 pixels (the pointer's old place and its new; a character typed, a caret) leave the pairs as
  they were. Anything larger is drawing and takes the pair.
- A pair other than the default lapses two seconds of the Lisa's time after it was set, so a program that stops
  without setting the default again does not leave the screen drawing in colour.
- A screen that moves or changes size (the larger screen switched on) starts the plane again, every pixel black
  on white; so does a reset.
- What other programs draw while a pair is set takes it too, and bits a program puts back without drawing them
  (a menu's saved bits) take the pair set then.

**LisaGraf's background.** On a one-bit screen LisaGraf draws every colour but white as black, the background
colour too: EraseRect with a yellow BackColor sets the bits instead of clearing them (found in the first run of
the demo, where a yellow banner came out black). So a program keeps LisaGraf's BackColor white and gives the
background colour to the plane alone, which shows it where the bits are clear. A colour behind text is made by
painting the area black under the default pair and erasing it with the colour as the plane's background.

**The hosts.** `lisaSetColour` gives the machine the host's buffer for the plane (`LISA_COLOUR_BYTES`, about
1.1 MB: a byte a pixel for the largest screen, the copy of the bits, a count a line). lisarun offers it unless
`--stock`, and its script verb `cshot FILE` writes the screen in colour (PPM). The Pi kernel offers it unless
`lisa.colour=off`; its renderer on core 3 draws each line's pixels in their pairs' colours (32-bit and 16-bit
buffers, in the firmware's byte order) and draws a line again when its count changes, and the remote control's
screenshots are in colour. Core 0 writes the plane and core 3 only reads it; at worst a line is a look late.

**Aurora68 Colours** (tool 73, `tools/lisa/a68color`, the Lisa name A68/COLR.TEXT) is the demonstration: the
eight colours as swatches with their names, a wheel of the eight, three rings over one another, a yellow banner
with blue text, and a cyan box with rings in it. Colours: Draw in Colour (Apple-K) draws the same window in
black and white; on a real Lisa, or with the plane withdrawn, it draws in black and white and says why.
Built by lisa-lpcc.sh (`colour`) and lisa-a68tools.sh (`colour`, in the default list, so the one-command build
installs it); the Workshop's object and the cross compiler's are the same code (the Workshop's has one more
block of zeros at its end, the file's last block). Run on the Office System built here (68020, 15 MB) in
lisarun: the window as described, and the pointer, left over the White swatch's name, left no marks.

**Not yet.** Only a program that calls register 25 is in colour. The next step is in LisaGraf itself: the
built system library could make the call wherever ForeColor and BackColor change thePort's colours (or at its
drawing bottlenecks, with thePort's fgColor), and every program that already sets colours, LisaDraw and Business
Graphics among them, would show them with no change of its own. LisaDraw sets black for the screen and its
colours only for printing, so it would need its own small change. Nothing here was run on a Pi yet.

**Other Lisas.** The interface is the register, not the Pi. Another Lisa that emulates the Lisa in hardware (an
FPGA Lisa) could offer the same register through the same instruction ($71A6 in its 68000 core, with the probe of
section 37), and could keep the plane in its own memory beside the screen. It need not compare screens: it can
stamp the pair on each write to the screen memory as the write happens, which is exact and costs nothing. The
pointer rule would still be needed there, since the pointer is written like anything else. A real Lisa has no
such register, and the tools draw in black and white on it.

## 59. Lisa TattleTale on the disk, 15 December 2026

The owner pointed at Lisa TattleTale (Tim O'Connor, github.com/GyroPilot/Apple-LisaTattleTale, MIT licence), a
system information tool for the Office System in the spirit of TattleTech, "good to add to our disk image". Its
release is an Office System 3 application disk (tool 419328), and the build's software step (section 44) already
reads it: `lisa-software.sh --list` names it, and with the disk in the software folder, or a `software` line
for its address in the owner's own list (lisafetch.py), the build copies it on. lisa-known.sha256 has the sum
of version 2.0.1, as its SHA256SUMS.txt gives it. The disk is not in this repository.

Run on the Office System built here (68020, 15 MB, lisarun), it opens and its Summary and Memory pages read.
What it shows is worth a look for the emulation itself, not yet looked into: memory 2,048 KB (the boot ROM's
count, where the machine has 15 MB), card ID 4095 in all three slots, and hard disks on ports 2 and 1 of
slot 1, where the machine has no slot cards. What a real Lisa's empty slot reads is to be checked before any
change. Its serial number shows as 4200 and its keyboard ID as $0F.

## 60. More colours, colour in the tools, icons, and a stall in the COPS, 15 December 2026

The same night the owner asked for colour in the tools one after another: "update our Aurora clock to have
colours!", then "might as well update the mandelbrot demo for colour. Can we do more than 8 colours?", then
"custom icons for our apps", a demonstration of the six-striped logo of 1977 "in the original colours", and
colour for a Tetris of their own (a ToolKit program they had been sent, not in this repository).

**Level 9: 256 colours.** Each pixel's pair became two bytes, the foreground's colour in the low byte and the
background's in the high, from a palette of 256 that belongs to the whole screen, as a colour Macintosh's did.
Register 25 (`LISA_CALL_COLOUR`) takes codes 0 to 15 in its two nibbles: 0 to 7 are LisaGraf's eight as in
section 58, 8 to 15 the other eight of the sixteen a colour Macintosh had at four bits a pixel (orange, purple,
dark green, brown, tan, light grey, grey, dark grey). Two registers are new, at level 9:

| Register | Name | Read | Written |
|---|---|---|---|
| 26 | `LISA_CALL_COLOURS` | 256 when the plane is offered | D1.W a wide pair, foreground in bits 0-7, background in 8-15 |
| 27 | `LISA_CALL_PALETTE` | - | D1.L = colour << 24 \| $RRGGBB, for colours 8 to 255 |

A reset sets the palette back: 0 to 15 as above; 16 to 231 a cube of six levels of red, green and blue ($00,
$33 .. $FF; colour 16 + 36r + 6g + b); 232 to 255 greys from $08 to $EE. Colours 0 to 7 cannot be changed: they
keep LisaGraf's meaning. A pair whose two colours are the same shows that colour whatever the pixel's bit. So
the answer to the owner's question is 256 colours on the screen at once, from 16.7 million. The information
call's D1 was a word until then; a long is passed with a third assembly function, `A68Long` in
`tools/lisa/a68info/a68call.asm` (the Lisa name A68/CALL.TEXT), as `A68Call` with D1 a long.

**The pointer, again.** Section 58's rule (changes under the default pair that fit in two boxes of 16 by 16
leave the pairs as they were) was not enough once tools drew in colour while the mouse moved. The first Clock
in colour showed it: the pointer, moved across the window while the Clock drew its second hand, left marks in
the face's colour, since its pixels changed while the Clock's pair was set. Three rules were added:

- Lisa OS draws the pointer from the mouse's interrupts. When an interrupt is taken while a pair other than the
  default is set, what changed so far is given that pair, and what changes until the RTE that brings the
  supervisor stack back to where it was is looked at as if the pair were the default. An interrupt that does
  not come back that way (Lisa OS may run another process after it) is ended at the next call or retrace.
- LisaGraf hides the pointer while a program draws and shows it again in the program's own time, so a pointer
  that moved meanwhile is drawn with the program's pair. When the mouse has moved within the last tenth of a
  second (the COPS's count of mouse reports), the changes are gathered into boxes, and a box no bigger than two
  pointers each way (the old place and the new, overlapping) keeps the pairs under it, whatever pair is set.
  What a program draws as small as that while the mouse moves keeps its old colour for a scan at worst.
- Under the default pair, a change larger than a pointer used to give black on white to the whole box around
  it. A non-rectangular erase (the Colours tool's rings) then left a black rectangle behind the shape, so each
  row of such a box now gets black on white only from its first changed pixel to its last.

`tools/lisa/colourtest.c` has 154 checks (section 58 had 84), all passing, the new ones for the wide pairs, the
palette, the interrupt bracket and a diamond erased out of a red block.

**The Clock in colour.** With 256 colours, a cream face in a navy rim, navy figures and hands, red hour marks
and a red second hand, a navy sky with a pale moon; with sixteen, yellow and blue. The calendar's day names are
navy, Saturdays and Sundays red, today in a navy box. Everything the second hand can cross is in one ink, which
the hand gives back as it moves on. Clock's Draw in Colour (Apple-K) draws it in black and white again.

**The Mandelbrot in colour.** Where 256 colours are offered, the 68000's routine (`M68Cnt` in
`a68mand/mandrow.asm`) and the ARM's (selector 2 in `mandarm.c`) leave a byte a pixel, the number of rounds a
point stayed, in a data segment of the tool's own (112 KB); each row is then erased and painted colour by colour
along a ramp through the palette's cube, deep blue through cyan and white to yellow, orange and red, the
pointer hidden meanwhile. The palette is not changed: it is every program's. The timings shown are of the sums
alone, as before; View's Draw in Colour goes back to black and white.

**Icons.** Aurora68's tools had shown the desktop's plain tool icon. A tool's icon is a file `{T<n>}ICON`
beside its object, a LisaGraf font of four characters 48 by 32: the icon, the same again, its mask, and a grey
square. Its layout was worked out from Lisa TattleTale's icon file (section 59, MIT licence); nothing of
Apple's is in ours. `tools/lisa/lisaicon.py` makes one from a drawing in text, 32 lines of 48 characters, and
works out the mask (every pixel not reached from the edge through white ones); `tools/lisa/icons/drawicons.py`
draws the six (Aurora68, Mandelbrot, Clock, Network, Lagoon, Colours). lisa-lpcc.sh makes the icons beside the
objects, and lisa-a68tools.sh and build-lisa-os.sh install `{T<n>}ICON` with each tool that has one. The
drawings mark inks by letter (y yellow, r red, n navy and so on) for a colour desktop later, but the desktop
draws icons in black and white and the plane cannot tell an icon from anything else on the screen, so for now
they are black and white. The Mandelbrot's dark ring was a black slab in black and white and became a checker.

**A stall in the COPS.** The first disk with five new icon files did not boot: the boot stopped part way through
a file. The catalog was not at fault (a simulation of the loader's search found every entry). A trace of the
blocks read and a look at the stalled loop showed Lisa OS waiting for the COPS: it writes a command, waits for
the COPS's ready line (CRDY) to rise, and then polls a few times for its fall. Aurora68's COPS raised and dropped
CRDY on a strict period of 500 µs, and with the disk's timing changed by the extra files the fall came, every
time, in the gap before the polls began; the loop then waited for the next rise, and the same thing happened
again. A real COPS's period wanders. `lisa_cops.c` now adds a small pseudo-random wander to the period (a fall
472 to 487 µs after the rise), and the disk boots.

**Six Stripes.** The owner asked for the six-striped logo of 1977 in its colours as a demonstration ("apple
doesnt care about a demo of their logo"). The Colours tool has a second view, Colours' Six Stripes (Apple-S;
Eight Colours, Apple-E, is the first): an apple shape of our own geometry (two ovals and a bite, a leaf), cut
into six bands of 20 rows, green, yellow, orange, red, purple and blue, with each band's $RRGGBB beside it. The
values are from memory, not from any reference, and labelled as such. The tool borrows palette colours 250 to
255 for the six and gives them back (the greys a reset gives them) when it changes view, is put away or ends;
with sixteen colours only, it uses LisaGraf's nearest (green, yellow, red, red, magenta, cyan). Switching views
paints the whole window black and then erases it, so that no colour of the other view is left.

**Six Stripes, redrawn.** The owner did not like the first apple ("Make the apple look like the real 80s logo
not the fat one here") and sent a picture of the logo. The view now draws a tracing of that picture:
`tools/lisa/a68color/sixstripes.py` finds the body and the leaf in it, follows each round its edge, smooths the
pixel staircase, scales the shape to the Lisa's tall pixels (the body 201 columns by 120 rows, about as wide as
the picture's on a Lisa's screen) and writes it as runs of pixels a row, which the tool paints as rectangles
of one row while each stripe's colour is set; the bite is part of the shape. The six colours are the picture's
($75BD21, $FFC728, $FF661C, $CF0F2B, $B01CAB, $00A1DE). The traced outline drawn as a LisaGraf polygon of 48
points hung inside PaintPoly part way through the first stripe (a polygon of 54 points of our own drawing had
worked), so the runs are what is drawn; why PaintPoly hung was not looked into. The picture is not in the
repository. Checked in lisarun: the apple in colour and in black and white, and the eight colours after it.

The SLIP test floppy of section 56 was published at the owner's word on its own branch, `lisa-floppy`, which
holds only the zip and its README (GitHub releases could not be made from here).

**Tetris.** The owner's Tetris draws each block as a framed square, from a few methods of its view. The change
sent back to the owner (not in this repository: the program is not ours and states no licence) adds three
calls to its unit of helpers (is the plane there; a piece's pair; black on white), keeps the type of the piece
each locked cell came from beside the board, and fills each block in its piece's colour before framing it:
I cyan, J blue, L orange, O yellow, S green, T purple, Z red, the preview too. Where the plane is missing the
game asks once and draws as before. Its helper unit and the assembly part were compiled with the cross
compiler; the rest needs the ToolKit's units and was not built here.

Later the same evening, after the owner asked for a screenshot, the whole game was built with the cross
compiler after all. Its checkout here had been sparse; the phrase-file compiler was there all along. Three things
had to be found. The main unit includes its second half by a bare name, so the compiler is run from the
sources' own folder. Clascal refused `SELF.tintOn := TintThere` (error 813, a function's answer put straight
into a field of a movable object), so the answer goes into a local first. And the program is linked against the
Workshop's ToolKit libraries, not the copies on the Office System disk: those are the packed run-time
libraries, with the same segments but no link symbols. Installed as tool 557 on a copy of the test disk, with
the window the game's author gives (0,31 to 720,364; our tools' smaller default cut off the bottom of the
well), it ran in lisarun with all seven pieces in colour. Two flaws remain open: once in a while a cell of the
preview kept the colour of the piece before, and at the game's end a few cells at the top were black. The
suspect is the board's pointer rule (small changes while the mouse is thought to be moving keep their old
pair): a run in which the script moved the mouse as a piece appeared showed far more of it. Nothing of the
game was added here.

**Checked.** In lisarun (68020, 15 MB, the Office System built here): the disk with the six icons boots and shows
them; the Colours tool's two views, in colour and in black and white, and switching between them; the
Mandelbrot drawn by the 68000 in colour and its window dragged afterwards with the title bar clean; the Clock in
colour. colourtest 154 checks, cardtest 135, desktest, datetest, profiletest, scripttest and sonytest pass, and
the Pi kernel builds. Nothing of this was run on a Pi yet.

## 61. The build on the cross compiler, 15 December 2026

Late on the same day the owner asked: "Can we change our build process to use the cross computer for the OS
patching and disk image creation, installing the cross computer also if needed". The cross compiler of section 57
had until then built only Aurora68's tools, against libraries taken from a disk the Workshop had made.

`build-lisa-os.sh` now builds on the cross compiler by default (`--compiler lpcc`; `--compiler workshop` keeps the
old way). Its first step fetches the compiler when it is not there (`tools/lisa/lisa-lpcc-get.sh`: a sparse git
checkout of its compiler, assembler and linker, about 2 MB, into `build/lpcc`, at the commit the build was checked
with; `--lpcc DIR` names a checkout of one's own) and takes the Workshop's eleven libraries straight off the
owner's Workshop disks 2, 4 and 6, with no Workshop installed. Then the kernel (92 objects, the segment table,
the links of `SYSTEM.OS`, `SYSTEM.LLD` and, with `--bigdisk`, `SYSTEM.CD_PROFILE`), the Clock and Aurora68's six
tools are compiled and linked on the computer itself, by a new helper, `tools/lisa/lisahost.py`. The emulated
Lisa still runs Apple's installer for the Office System, the copying of applications (so that their protection is
left as Apple made it), the system library's last step with `--desktop`, and the start of the finished disk that
tests it. docs/29-lisa-source.md, section 11, has the reasons and the checks.

**Checked.** Every object the cross compiler made was compared with the Workshop's for the same sources and
options: the kernel's 92 objects and its three linked files with the plain options and with every option at once,
the Clock for 2037 and as the release has it, and the tools Aurora68, Clock, Network and Lagoon. All are the same,
byte for byte. The Mandelbrot and Colours were not compared: a Workshop run on their present sources stopped with
its exec file's commands refused, a fault of that run's script, and was not repeated. Then the build was run as
the owner would run it, `--home` with only the ROMs, the source zip and the disks, and no compiler on the
computer. It fetched the compiler, built everything above, installed the Office System, and the finished disk
started to its desktop with the six tools in the disk's window.

The first of those runs found a fault in the build script: a step whose output went through a pipe (the kernel's
build through `tee`, the installation through `sed`) ended with the pipe's status, not its own, so a failed
kernel build was reported two steps later as a Python error, and its `made.txt` was written as if it had
succeeded. The step's own status is now kept and looked at, and a failed step stops the build there.

## 62. The colour icons in the system, 15 December 2026

After the build moved to the cross compiler the owner asked: "Once done see if we can patch the colour icons into
the OS". Section 60 had drawn the six tools' icons in colour, but only in a picture made on this computer: on the
Lisa the Desktop Manager, the program that is the Office System's desktop, drew them in black, as it draws every
icon.

**The Desktop Manager from source, on this computer.** It is built by `tools/lisa/lisa-filer.sh`, until now on the
Workshop and only for `--desktop` (section 45). With `--lpcc DIR --libs DIR` it is now compiled, assembled and
linked by the cross compiler, against the Workshop's libraries taken off its disks (section 61). Two things of the
Workshop's Linker had to be done another way. Its link list merges ten segments into six others (`dmMain` into
`flrAll`, and so on), which the cross compiler's linker does only for intrinsic libraries, so the objects'
segments are renamed before the link (`lisaobj.py merge`). And the Workshop's Linker numbers the six merged
segments first, in the order of the list, where the cross compiler's numbers every segment in the order it first
meets it; six modules of one instruction each, one in each of those segments and never linked, put first, give the
same numbering. Built so, the Desktop Manager is the Workshop's byte for byte: 162,304 bytes as the release has it
(each of its sixteen segments the length the release's own link map gives), and the same as the Workshop's with
`--desktop`.

**The icons.** `tools/lisa/edits/colour-icons.edits` (published as the patch `colour-icons`) adds a procedure to
the Desktop Manager, called where it draws an icon and where it draws one again after selecting it. When the icon's
font is one of `lisaicon.py`'s new ones, it draws each colour layer of the icon twice, exclusive-or, with the layer's
colour set through the information call: the pixels end as they were, and the colour plane gives the ones that
changed the layer's colour. Apple's icons, an icon font of the old form, and a machine that does not answer the call
(a real Lisa) are drawn as before. A selected icon is drawn inverted, black and white, as always: its colour pixels
are the white ones then. The Desktop Manager with the colours is 162,816 bytes; only `flrAll` is longer, by 426.

`lisaicon.py` makes the font: Apple's four characters as before (the icon, its mask and the grey square), then a
signature of two empty characters, a count, and one character per colour of the drawing, its width the colour's
number in the palette. A drawing in black alone gives the old 1,024-byte font, byte for byte.

**Level 10 of the information call.** Register 28 lets a program say that it has hidden the pointer. The plane's
rule for a moving mouse (section 60) keeps the old colours of small pieces that change while the mouse moves, since
the pointer itself is drawn into the screen; an icon's pins and figures are pieces that small. Written with 1 while
the plane is on and a pair other than black on white is set, it is taken (D0 1) and the rule is set aside until the
pair is set back to black on white, the pair's lease ends, the machine is reset, or 0 is written. Read, it gives 1
where the plane is offered. `colourtest` checks it (186 checks).

**Built and tested.** `build-lisa-os.sh` builds the Desktop Manager with the colours by default when it builds with
the cross compiler and the release has its source (`--filer colour`), and puts it on the disk as
`shell.Office System` in place of Apple's; `--filer apple` keeps Apple's, which is a somewhat later build than the
source (section 45). With `--desktop` both changes go in. The whole build was run with `--home`, as the owner
runs it: the Desktop Manager was built in the same step as the tools, and the finished disk started to
its desktop. In lisarun the disk's window then showed the six tools' icons in their colours; an icon selected was
black and white, inverted, and in its colours again when no longer selected; an icon dragged to another place was
drawn there.

The first of those runs showed the Aurora68 tool's icon, the first drawn, in black. The board was right: lisarun
was older than the board's level 10, and the scripts rebuilt it only when `lisarun.c` or `lisascript.c` had
changed. `tools/lisa/build.sh --if-old` now rebuilds it when it is older than any of its sources, and every script
that runs lisarun asks that way, as `build-lisa-os.sh` does before its last start.

## 63. Colour on an FPGA Lisa, 15 December 2026

The owner asked: "See if you can create a patch for Lisa FPGA for colour". LisaFPGA (github.com/alexthecat123/LisaFPGA)
is a Lisa 2 built in an Artix-7 100T from the schematics: the CPU board, the I/O board and the memory board in
SystemVerilog, ijor's fx68k as the 68000, and an HDMI output that takes the Lisa's video signal into a frame buffer
of its own and shows it at 1080p. Section 58 had said that such a machine could offer the same register through the
same instruction and stamp the pair on each write to the screen. `tools/lisa/fpga/` now does that, in two modules
of Aurora68's own (MPL-2.0) and a model of them in Python; its README says how they are wired in.

**Nothing in the CPU changes.** fx68k is meant to be exact, and is not ours to change. Everything happens on the
bus beside it:

- The probe: the three words of `MOVE.L #'A68?',D0` fetched in a row; the CPU is given `$3821` for the third, so the
  immediate it loads is `'A68!'`. Every tool asks this way.
- The call: `$71A6` is illegal on a 68000, so the CPU takes the illegal-instruction exception as it always would.
  When the logic has seen the word fetched at B, then a frame with PC B written to the supervisor stack, then vector
  4 read, it answers the fetches from the handler's address with nine words of its own: push D1 and D0, pop D0 (that
  read gets the register's value), drop D1, add 2 to the PC in the frame, RTE. A `$71A6` that is an immediate or a
  displacement is left alone, since nothing happens before the exception; the system's own handler is only read,
  never run; the condition codes come back as they were. A first design gave the CPU a `JSR` in place of the
  `$71A6` when it was fetched; it was dropped, as the bus cannot tell an opcode from an extension word, and on a
  68000 the address of the next fetch does not tell whether the instruction before branched over the word.
- Interrupts: from the CPU's interrupt acknowledge to the RTE that reads that interrupt's frame back (or 2 ms),
  writes are not stamped, as on the Pi (`colour_in_int`), and the call does not answer data reads, so an
  interrupt in the middle of the call (whose frame lands where the call's pushes are) is served as usual.

**The plane** is 720 by 364 entries of 9 bits, a colour and the pixel's bit when it was stamped: 64 of the chip's
135 block RAMs, with 8 more for a shadow of the screen. The memory board's SRAM pins show every write; a write to
the screen's page is compared with the shadow, and the pixels it changes are stamped with the pair that is set then.
Under the default pair the changed pixels, and the black ones of the bytes written, become plain. Shown, a pixel
whose bit is still the one stamped has its colour; any other is black or white as the Lisa draws it, so the pointer
uncovers what it covered. The Pi keeps a whole pair for each pixel and compares the screen at each retrace; the FPGA
keeps one colour and is exact to the write. The palette is the Pi's (the first sixteen, the cube, the greys), reset
with the machine. Register 6 answers 3 for an FPGA (`LISA_HOST_FPGA`, now in `lisa_board.h`), and the name is
"LisaFPGA".

**Tested only as a model.** No HDL simulator or synthesis tool was at hand, and none was installed. `a68fpga.py`
is the reference and `fpgatest.py` runs it against a small 68000 of its own, with a two-word prefetch, the
illegal-instruction exception and interrupts (96 checks: the probe; the call with every register, in three orders
of the frame's writes; a `$71A6` as an immediate and one branched over; another illegal instruction reaching the
real handler; an interrupt at each step of the call; the stamping rules; the tables in the Verilog against the
model's). The modules follow the model state for state and were checked by reading only. Nothing has been
synthesised, timed or run on a board: the plane is read at 148.5 MHz from 64 block RAMs in a row, which may need a
register more. LisaFPGA has no licence, so none of its code is in this repository; the change to its three files
(`CPU_board.sv`, `HDMI_Interface.sv`, `top.sv`, about 125 lines) was given to the owner as a diff.

## 64. The Tetris preview, 15 December 2026

The owner asked for the two flaws of section 60 to be fixed: a cell of Tetris's NEXT preview that now and then
kept the colour of the piece before, and cells shown black at the end of a game. Both had the cause suspected
there. A Tetris cell (15 by 12 pixels in the preview, 18 by 15 on the board) is smaller than the pointer, so a
cell drawn within a tenth of a second of the mouse moving fell under the board's pointer rule and kept the pair
its pixels had: the colour of the piece before, or the default pair, which shows black.

The first try only told the board, through register 28 (section 62), that the game had hidden the pointer.
Played with the mouse moving all the time, the board and the game's end came out right, but coloured outlines
of the pointer stayed behind on the black around the preview: the game had not hidden the pointer, LisaGraf drew
it meanwhile, and its pixels took the piece's pair, as the rule is there to stop. So the game now does what
register 28 says: it hides the pointer (HideCursor) around each coloured cell, sets the pair, writes register
28, paints, sets black on white and shows the pointer again. One flaw was then left: a preview cell painted
back to black, under the default pair, still kept its colour near the pointer, since register 28 is refused
under the default pair. Those cells are now painted under a pair that looks the same and is not the default:
colour 16, the colour cube's black, on white (a wide pair, register 26, section 60).

Checked in lisarun (68020, 15 MB, the board rebuilt from this tree) with a script that moves the mouse between
every key: before, a dozen board cells black and the preview's cells white or in the old colour; after, every
cell on the board and in the preview in its colour, no pointer outlines left, and the colour screen showing
the same picture as the black-and-white one. The change went to the owner only, as before; nothing of the game is in
this repository. On a board without register 28 (colour level 8 or 9) the game draws as it did after section
60, and on a real Lisa as it always did. Not run on a Raspberry Pi.

The owner then asked for a disk for the Pi with Tetris on it. Neither can be sent: the disk holds Apple's
software and the game, linked with Apple's libraries, is not ours. What went into the repository is the step
that puts any such program on a disk the owner's build has made, `tools/lisa/lisaaddtool.py`: its program,
phrase file and icon by lisaput.py, its entry in the desktop's list by lisadesk.py, as the build's sixth step does
for Aurora68's own tools, a program already there replaced, and the disk as it was kept beside it. lisadesk.py
learnt `--window`, where a tool's window first opens, since the game's must fill the screen (0,31 to 720,364).
The owner's package has a script that fetches the cross compiler with its phrase compiler and its copy of the
Workshop's libraries, builds the game, draws its icon and runs lisaaddtool.py. Checked here from a fresh fetch:
the game came out byte for byte as before, went onto a copy of the test disk twice (the second time replacing
it), and the disk started in lisarun with Tetris in its window, opened full screen and played in colour.

## 65. Colours that stay through menus and window moves, 15 December 2026

With the build of section 61 on the owner's Pi, the owner reported "some tearing of colours", desktop icons
that "were coloured initially" and "dropped back to 1 bit", and: "I can use an app with colour but if I move
the window it drops back to its original black and white". The colour plane gave each pixel the pair in force
when the pixel last changed. Lisa OS moves a window by copying its bits, and puts back what a menu covered from
the bits it saved, both while black on white is in force; so whatever was moved or put back came back black and
white.

The board now treats the pairs as belonging to the picture, not to the screen's places. When black-and-white
drawing covers a coloured pixel, the pair it had and its bit are kept, with room for one pair under that
(an icon under a colour program's picture). At each scan, a change bigger than the pointer is looked at in
tiles of 8 by 8 pixels. If the tiles are, bit for bit, the last scan's picture somewhere else, the window has
moved, and its pairs go with it; the board looks for a few tiles of the change among the places where the colours
are, needs four tiles with black and white in them to agree, and remembers the move for half a second, since
Lisa OS copies a window a band of lines at a time. If the tiles' kept pixels have their kept bits again, the
picture has been put back, and the kept pairs return. The dotted outline Lisa OS drags is rubbed out line by
line, and each line's run of pixels going back to their kept bits gets its pairs back too, however thin.

Only pixels kept while the mouse button was down may be put back. Without that rule the Colours tool's Draw in
Colour, turned off, drew the six-stripe apple in black and white and got its colours straight back: a program
rubbing out its own picture and drawing the same bits again looks exactly like a menu going away. Lisa OS pulls
a menu down and drags an outline with the button held; a program redraws with it up. The COPS model remembers
the button as it last sent it (`mouse_down`), on the Pi and in lisarun alike.

Measured in lisarun (68020, 15 MB, the test disk with Aurora68's tools) with a script that opens the Colours
tool, pulls the File/Print menu down over the desktop's colour icons, drags the tool's window 60 and 87 pixels
away, and then far away. Pixels wrong against the expected picture: after the menu, 818 before and 4 after;
in the moved window, 22402 before and 271 after (a small blue patch on the apple's yellow stripe); no colour
anywhere it should not be. The icons a window uncovers still come back black and white, as before: the board
cannot tell what was under a window from the window's own earlier picture, which the tool also rubs out when it
changes page, and trying to (three ways, each measured) brought the tool's old colours back onto icons and lines
of the desktop. A wrong colour is worse than none, so that is left for LisaGraf to say (below). The Colours tool's
black-and-white view and its return to colour came out as before the change. colourtest has 209 checks, among
them a menu put back, a move, and a picture rubbed out and drawn again with the button up. Tetris was not run
again: its disk was not at hand. Not run on a Raspberry Pi.

The buffer the board needs (`LISA_COLOUR_BYTES`) grew from 2.2 to 7.3 MB for the largest desktop: two pairs and
eight bitmaps a pixel more.

What would make it exact is LisaGraf saying what it moves. CopyBits and ScrollRect, and the menu manager's save
and restore, could tell the board the rectangles they copy, as ForeColor and BackColor tell it the pairs; the
board would then move the pairs with the bits and never guess. That is a patch to Apple's source, built by the
owner like the others (sections 39 and 58), and the next step if the guessing falls short on the Pi.

## 66. ARM calls in turns with the Lisa, 15 December 2026

The owner, after section 65: "Also W[e] need to fix using the ARM CPU stopping the 68K". A Lisa program's native
call (section 28) ran its ARM code on core 0, the 68000's own core, from start to end. For as long as it ran,
the 68000 ran nothing, not even its interrupts: the pointer stopped, keys waited in the COPS, the clock and the
vertical retrace stood still, and Lisa time fell behind real time by the call's length, which the pacing loop
then gave up. A long band of the Mandelbrot tool was enough to see it.

The ARM code still runs on core 0; what changed is that it now runs in turns. The kernel's watchdog on core 2
already stopped a call that ran past `lisa.native.limit`, by making the image's memory not executable so that
its next instruction fetch faults. It now does the same after `lisa.native.slice` milliseconds (10 unless set,
0 for the old way), but that fault no longer ends the call. The kernel keeps all of the call's registers, its
flags and the instruction it was about to run, in the same way it keeps a call that asks the program something
(section 28's asks), and answers the board "set aside" (`A68N_SLICED`, which no program ever sees). The board
then:

- puts the program's PC back on its call instruction and leaves D0 and A0 as they were;
- counts the ARM's time as the 68000's, so that the Lisa's timers, the retrace and the clock keep up with real
  time through the call;
- ends the 68000's slice, so that an interrupt that is due is taken now.

When the interrupt has been served and its RTE comes back to the call instruction, the instruction runs again
and the board goes on with the call it set aside, instead of making a new one. The program's block is copied
back once, at the end, with the call's whole ARM time in it. A call from anywhere else forgets the one set aside,
and so does a reset. The network card's own calls are never set aside. The kernel has a third stack for the
ARM code, so a call can be set aside while another waits for an answer to an ask and a third one runs.

What this does not do is let other Lisa programs run during the call. Lisa OS switches processes only when the
running one waits, and a program in the middle of its call has not waited. The pointer, the keys, the clock and
the disks go on, which is what a long 68000 loop allows too. A program that wants the rest of the Lisa to stay
live still splits its work into calls, as the Mandelbrot tool does with its bands.

The limit is now on the call's ARM time added up over its turns: 2 s unless `lisa.native.limit` says otherwise.

How it was checked:

- `slicetest`, on a PC. A stand-in host sets a call aside nine times and ends it the tenth. A retrace interrupt
  is let in at the first turn, and the handler records D0 and the block's answer field. The checks: the
  interrupt was taken in the middle of the call, with D0 and the block as the program left them; there was one
  call and nine goings-on; the answer came back once, at the end; the 50 ms of ARM time became Lisa time; a host
  that cannot go on with a call is never asked to set one aside; a call from elsewhere and a reset forget the
  call set aside. 24 checks. cardtest, colourtest, desktest and the other tests pass as before.
- `lisa.native.selftest=ROUNDS`, a kernel option for QEMU and for a Pi. Before the Lisa starts, the kernel runs a
  small ARM loop in 1 ms turns. Its answer depends on the flags between an ADDS and an ADC, on a SIMD register
  and on callee-saved registers all coming through every turn, and is checked against the same sums done in C.
  The result goes to the log in one line. In QEMU (raspi3b) 300 million rounds were set aside 1,560 times and
  gave the right answer. As a control, a kernel that dropped the flags at each turn gave a wrong answer, but only
  after a branch was put between the ADDS and the ADC: QEMU checks a page's permissions only where a block of
  translated code starts, and without the branch every turn ended at the top of the loop, where no flags are
  live.
- The kernel's fault path for a turn was read in the disassembly: from the exception to the saved registers
  it uses integer registers only, so the image's SIMD registers are as it left them.

Not checked: a Lisa program's call on a Raspberry Pi, and Lisa OS running the Mandelbrot tool in QEMU (the
desktop takes minutes to reach there). On a Pi, `lisa.native.selftest=20000000` in cmdline.txt puts the same
check in the log.

## 67. Slow redraws, colour left behind, colour off, the network held, and a terminal for BBSes, 16 December 2026

The owner sent five reports on the night of 15 to 16 December, from a Raspberry Pi 3 A+ running kernel `545d2e5`
with a desktop of 1440 by 720.

**"screen redraws etc seem way way slower now compared to before we had colour".** The colour plane looks at
the screen at every retrace, on the 68000's own core. To follow a window that moves (section 65) it searched the
last screen for twelve 8 by 8 pieces of the new one, and each search looked at every place inside the box that
holds all colour on the screen. With the coloured desktop icons in the corners (section 62) that box is the
whole desktop. On a PC one look cost 32 ms after a redraw and 180 ms during a window move; a Pi 3 is slower
still. Three changes:

- The searches look only where there is colour: once a look, the 8 by 8 tiles that hold a pair other than black
  on white are listed (two 64-bit compares a tile row), and a search tries only the places that start in or next
  to them.
- A look makes at most twelve searches. When the window being followed is already known, each piece is first
  tried at the place it moved to before, which costs one compare.
- Searching happens only while the mouse button is down, or within a second after it changed. Lisa OS moves
  windows, and scrolls, for a hand on the button.

On a PC, with the corner icons, a look now costs 0.16 ms with the button up, 0.7 ms with it down and 1.4 to
2.5 ms during a move. With a large coloured window on the screen as well it costs 5 to 7 ms (it was 42 ms).
Before and after, the QEMU test (section 65's three windows moved over coloured icons) scores the same: 4 menu,
271 moved, 1901 away, 0 stray. A first version that let any piece found in the same look vote scored 577
moved, so it was not kept.

**"Moving a window caused this ... Left rem[n]ants behind"** (a photograph: cream from the Clock's face over the
Aurora68 window and the desktop). When a coloured window moved, the plane gave its pairs to the window's new
place and marked the old place as "to be given back". A pixel of the old place whose bit did not change kept the
window's pair. When another move began, the marks were cleared, and those pixels kept the colour for good. Now
each such pixel is given back what was under it (or black on white) when another move begins, and also half a
second after the move ends. colourtest drags a black and yellow window, with white rows in its pair, 40 pixels
right and 20 down. It checks that the old place is black on white afterwards, the white rows included. Without
the change the test fails with 320 pixels left coloured.

**"in the Aurora68 App on the Lisa lets have the ability to disable colour also."** Level 11 adds register 29,
`LISA_CALL_COLOUR_ON`. It reads 0 with no plane, 1 when colour is on and 2 when it is off. Written with 0, the
plane is put away and the whole screen is drawn in black and white again; written with 1, colour is allowed
again. While it is off, programs' colour calls are still answered 1 and do nothing, so a program needs nothing
new and carries on in black and white. When colour is switched on again, what a program draws from then on is in
colour. The switch outlasts a reset of the Lisa but not a restart of the Pi; `lisa.colour=off` in cmdline.txt is
for that. The Aurora68 tool has a Colour menu (In Colour, Apple-C; Black and White, Apple-B) when the machine
has level 11 and a plane. colourtest checks the register, the redraw, the calls taken while off, the way back
and a reset: 253 checks.

**"Another tool has the network?"** (a photograph: in Aurora68 Network, a ping to a public address was
answered, then a telnet to a BBS by its name gave "NAME: another tool has the network."). The message comes before the
connection is tried, so the kernel's LisaTCP exchange call answered `LISA_LTCP_TAKEN`. The kernel answers that
only while a Lisa program has loaded the network card's program itself and not let it go. Aurora68 Shares does
this. The code does not show what held the card on the owner's Lisa between the ping and the telnet. It does show
that a program which ended without letting the card go blocked every LisaTCP program until the next reset. A
program's card now lapses after 10 s without a call from that program, as a claim on the frames already did
(section 54). The next LisaTCP exchange or frame call frees it and goes on, and the Pi's log says "a program's
network card was not called for N s: it is let go". cardtest checks it (146 checks). If the message comes again
with this kernel, that line in the Pi's log, or its absence, will tell which case it was.

**"Going to need ASCII colours in the terminal for BBS support" and "Command history also".** Aurora68
Network's telnet now acts on the ANSI escape sequences BBSes send. These are ECMA-48 as the PC's ANSI.SYS and
the VT100 used them:

- SGR colours: the eight, the bright eight, bold, reverse and xterm's 256;
- cursor movement and placement;
- erasing the screen and the line, in the current background colour;
- saving and restoring the cursor, and reporting where it is (`ESC [ 6 n`).

It answers telnet's terminal-type question with ANSI (RFC 1091) and gives its size as 80 by 24 (NAWS,
RFC 1073). Each cell keeps its colours. A row with colour is first washed black on white, then each run of one
colour is painted and erased in its pair and its text drawn, the way the Clock draws. A cell with no colour set
stays black on white. A cell with any colour set takes a BBS's defaults for the rest: light grey on black. The
PC's code page 437 line and block characters become `+ - | #`. On the command line, the up and down arrows bring
back the last eight commands. These are the numeric pad's arrows, which are the arrows on a PC keyboard plugged
into the Pi. In a session the four arrows are sent as a VT100's. The tool compiles with lpcc. It has not been run
against a BBS here.

Still open from the same night: a PiStorm in a real Lisa, and a 1920 by 1080 desktop, which needs the screen
across two of the MMU's 128 KB segments.

## 68. The Network tool's window left empty, 16 December 2026

The owner sent a photograph without words: the Network tool's new window, empty, under the desktop's alert "The
Aurora68 Network tool is having technical difficulties displaying "Aurora68 Network". Would you like the tool
to attempt to redisplay it?". The tool started the network from inside the desktop's open request, before it
went back to its events. On the Pi the card's first start, which loads Riptide's card program and starts it,
runs while the 68000 waits, and the desktop gives a tool only so long to draw a window it has opened.

In lisarun the same tool opened at once, with and without the card process (`--card`), on the 720 by 364 screen
and on a 100 MB disk built for 1440 by 720 with 128 MB, so the alert was not seen here. The tool now draws its
window, answers the open request, says "Starting the network...", and starts the network on the next turn of
its main loop. In lisarun the window shows the greeting, that line, the card's name and the prompt. Whether
this was the whole cause is for the Pi to show.

## 69. LisaGraf tells the colour plane what it draws, 16 December 2026

After section 67 the owner wrote "Copies are still messed up. I think you need to go deep into the display
manager and implement colour fully", then "Colours I mean". Until then the plane learned only what the screen
showed: the pixels that changed while a program had set a pair took that pair, and everything else (what a
window's move carried along, what a menu covered and gave back, what the pointer passed over) was guessed by
comparing the screen with itself, with the rules of sections 65 and 67. Every guess had a case it got wrong.

LisaGraf changes a bitmap in four routines only. RgnBlt fills or copies a rectangle clipped to three regions:
rectangles, regions, horizontal and vertical lines, ScrollRect, and every CopyBits whose source and destination
are the same size come to it. StretchBits does CopyBits (and with it a window's move, and a menu's bits saved
and put back) and draws text. DrawArc draws ovals, rounded rectangles and arcs; DrawLine the other lines. BitBlt
is called only from RgnBlt. So the library is built with one more set of rules, `tools/lisa/edits/colour-lib.edits`:
each of the four gets some forty lines at its start. They ask the probe, write register 30 (level 12,
`LISA_CALL_COLOUR_DRAW`) with the routine's kind, A0 pointing at its parameters and A1 at thePort, and the board
answers whether it wants to hear the end. If it does, the rest of the routine (under a new label, A68BODY) is
called with a copy of the parameters, and the board is told it has ended; if not (a real Lisa, colour switched
off, black and white drawing into a bitmap off the screen that has no colour) the routine goes on as if the lines
were not there. Every register comes back as the routine left it, since the assembly callers count on RgnBlt
changing only A0.

The first try renamed each routine (RGNBLT0 and so on) and added a routine of the old name in front of it. The
library linked, and the Office System drew its grey desktop on it and then started over and over, 91 times in
ten minutes. The library had five entries more than Apple's; the programs on the disk, linked against Apple's
library, reach it through its entries, and found other routines where they expected theirs. So nothing is added
that the Linker counts as an entry: the new lines are inside the four routines, and the label is the routine's
own.

At the start the board reads the parameters, the bitmaps (the screen is the one whose base is in the screen's
memory with the screen's row length), the rectangle and the boxes of the three regions, and keeps the screen's
bits there when the mode keeps what was under it. At the end it walks the regions line by line (QuickDraw's
inversion points) and, for each pixel the call could change, sets the pair as colour QuickDraw would have set
the pixel: the copy modes give it the pair drawn in, or for a copy the source's pair at that place (scaled for
StretchBits), so a window's move takes its colours with it and the desktop painted behind it is black on white;
OR gives a pixel it set the foreground, BIC a pixel it cleared the background; XOR leaves the pairs, unless a
pair is set (the desktop's colour icons, section 62, are drawn in XOR twice for that). Ovals and lines give what
they changed the pair. The pair drawn in is the program's own (register 25 or 26), else thePort's fgColor and
bkColor. A bitmap off the screen gets pairs of its own when colour is copied or drawn into it (a stash, kept by
where it is in RAM, its row length and bounds), trusted while its bits hash as they did after the last call that
drew in it: a menu's saved bits give back the colours under the menu, and saved bits a program changed behind
LisaGraf's back give black on white. From the first such call the screen is not scanned any more.

ColorMap, which turns LisaGraf's eight inks into black or white (or a separation by colrBit, for the colour
ribbon), leaves the mode as it is when register 30 reads 1 and colrBit is 0. An ink is then drawn as black is
and shown in its colour, so ForeColor and BackColor work for any program without the program asking anything.

The rules are for the library built from source with `--desktop` (section 41), which the owner's build makes; a
build without `--desktop` keeps Apple's library and the guesses of sections 65 and 67. `tools/lisa/drawtest.c`
lays parameters out in RAM as LisaGraf's callers push them and checks a pattern copy, thePort's colours, a
window moved over itself, a copy clipped to an L-shaped region, a menu's bits saved and given back, saved bits
changed behind LisaGraf's back, OR, BIC, XOR, a line clipped to visRgn, StretchBits's own RgnBlt not followed
twice, no scans while exact, the switch and a reset.

Tried in lisarun on the 720 by 364 test disk, with the library and the Desktop Manager built from source: the
Office System started, a disk's window opened with the tools' icons in colour, and Aurora68 Colours showed its
eight swatches, pie, ovals, target and text bar in their colours. The window was dragged by its title across
the disk's window and back: the colours went with it, nothing was left behind, and what it uncovered was black
on white. The File/Print and Desk menus were pulled down over it and let go outside them: each menu was black
and white, and the colours under it came back. Save & Put Away left its place plain.

One thing was found there. The icons that the moved window uncovered came back in black and white. A trace of
the calls showed why: the Window Manager records what a window draws as a Picture and plays the Picture back
when the window is to be drawn again. The desktop's TintIcon set each layer's colour with a call to the board;
that call happens while the Picture is recorded, which draws nothing, and is not in the Picture, so the layers
were played back with no colour set. A port's fgColor is kept in a Picture, so the board now also takes a
colour of the palette as an ink: fgColor or bkColor set to `LISA_COLOUR_INK(i)` (0x41360001 plus 256 times the
colour; bit 0 set as in blackColor, so a Lisa without the plane draws it as black). TintIcon sets each layer's
ink that way as well and puts the port's own ink back after. With that the uncovered icons came back in colour.
drawtest checks the played-back layer and that a code that is not quite the ink's is black.

## 70. The Network tool's window, the second time, 16 December 2026

With the library of section 69 on the Pi the owner wrote "Ok colour is working well now / Speed seems better"
and, with a photograph of the same alert over the same empty window, "This error opening aurora network in Pi,
if the window opens and I type info this pops up again". The change of section 68 had not cured it.

Answering the desktop's open request does not draw the window. The desktop shows it afterwards and sends the
tool the window's update, from its own process. The tool's main loop looked for an event, found none yet
because the desktop had not run, and started the network on that same turn, so the update waited behind the
card's start just as before. The text the tool had drawn while answering the request went nowhere, which is why
the window stayed empty. `info` (and any command typed while the network was down) started the network or asked
the card inside the key's event in the same way.

The tool now starts the network only from its main loop, after the window's first update since it opened has
been answered, or after 200 turns given to the other processes if no update comes. `info`, a command that finds
the network down and the menu's Start Again say "Starting the network..." where that is so and wait the same
way, three turns to the others first. No network call is made inside an event any more. While the start waits,
keys are not taken.

Two waits remain that hold the tool: on the Pi the first exchange loads and starts the card's program while the
68000 waits, and without a card LisaTCP's NetStart waits up to five seconds for an address. Both now come after
the window has been drawn, when the desktop has nothing to ask of the tool; a window moved over the tool's
during them would still bring the alert.

This container has no Lisa ROMs, no Lisa OS disks and none of the Workshop's units, so the tool was not compiled
or run here; the change was checked by reading. The disk has to be rebuilt; the kernel is unchanged.

## 71. The Network tool split in two: settings and a terminal, 16 December 2026

Looking at the tool of section 70 the owner wrote: "perhaps it needs to be a tool that just shows the IP address
details from DHCP or allow static assignment and device, SLIP or Aurora NIC and another app for the terminal
interactivity?", and then "Build the split".

**Two tools.** Aurora68 Terminal (tool 74, `tools/lisa/a68term/a68term.pas`, its own icon: a screen with a
green prompt over a keyboard) is the window of sections 53, 56, 67, 68 and 70 without the serial command and the Serial Line
Settings item: `ping`, `ping6`, `telnet` with a BBS's colours, `lookup`, `info`, `clear`, the eight commands
kept. Aurora68 Network (tool 71, `tools/lisa/a68net/a68net.pas`) is now a settings window in the manner of the
Lisa's Preferences, with the network's state under it:

- *Connection:* the Aurora68 network card, or a serial line (SLIP) with its port (Serial A or B) and speed (300
  to 19200 baud), each a box clicked.
- *IPv4 address:* by DHCP or by hand. By hand there are four fields (address, mask, router, name server; the
  last two may stay empty); the first time By hand is chosen they begin with what DHCP gave. A serial line's
  addresses are always by hand (this Lisa, the other end, a name server): SLIP has no DHCP.
- *Apply* (or Return): the fields are checked as IPv4 addresses, then written and put to use (below).
  *Test*: one echo to the router, or the serial line's other end, or the name server, and how long it took.
- *The state,* looked at again every three seconds, only the lines that changed drawn again: the provider,
  the link and its medium, the address and how it was set (by DHCP, by hand, the serial line's), mask and
  router, name server, the hardware address, up to three IPv6 addresses, and a note of what the last Apply or
  Test came to.

The Network menu has Apply the Settings, Test the Network, Stop the Test (Apple-period), Undo the Changes (the
files' settings again) and Start the Network Again. The window is 62 characters of the 12-pitch type wide and
about 290 pixels high, to fit a Lisa's own screen. The start keeps section 70's order: the network is started by
the main loop after the window's first update has been answered.

**Where the settings live.** Two files on the startup disk, read by the LisaTCP unit in every program's
NetStart: `LisaTCP.slip` (nine longs, as since section 56) and the new `LisaTCP.addr`, seven big-endian longs:
`LADR`, version 1, how (1 DHCP, 2 by hand), then the address, mask, router and name server as IPv4 longs, 0 for
none. Riptide's docs/LISATCP.md, sections 11.2 and 11.3, are the reference for both.

**An address by hand is a LisaTCP operation.** Riptide's `lisa-port` gains CONFIG, opcode 27 (commit cf394cc):
a0 0 for DHCP, 1 by hand with four 20-byte addresses in the data. The provider checks the setting (a mask of 8
to 30 contiguous bits, an address that is not the subnet's first or last, nor 0, 127 or multicast; a router in
the subnet and not the address itself) and refuses with BADADDR, changing nothing; the same setting sent again
changes nothing either, so the connections open stay open. DHCP again starts the client and drops what was set
by hand. A serial line answers NOCAP. The status record grows from 310 to 312 bytes: offset 310 says how the
address was set (0 not known, 1 DHCP, 2 by hand, 3 the serial line), and the capability bit 2048 says CONFIG is
there. The unit has `NetConfig`, `ncConfig`, `nh...` and `NetStatus.how`.

On the card one setting holds for every program. Each program's NetStart sends LisaTCP.addr's setting again
when it says by hand (and the provider has CONFIG), which on the card changes nothing; on a Lisa alone, where
each program runs Riptide inside itself from LisaTCP.n68, that is how every program's own stack takes it.

**What Apply does.** A change of connection, or of the serial line's settings, writes the files and starts the
network again, since the serial line is opened when the provider starts. A change of the card's address is sent
as CONFIG first and written to LisaTCP.addr only if the provider took it, so the file never holds a setting that
was refused; the refusal is said in words under the state.

**A serial line comes first.** Until now the unit chose the card whenever Aurora68 offered it, and LisaTCP.slip
was read only by the native provider. Now a serial line switched on in LisaTCP.slip makes NetStart pass over the
card and load LisaTCP.n68, so a Pi in a Lisa can use the serial line too; with it off the card is used as
before.

**Tested.** On the Riptide side, in this container: `t_ltcp` (247 checks) and the end-to-end test against the
host card over a TAP interface, now with CONFIG: six bad settings refused and nothing changed by them, by hand
reported as how 2, the same setting again keeping a TCP connection open, an echo and a name looked up with the
address by hand, by hand with no router or name server, DHCP again getting the lease back, DHCP while it runs
left alone. `make -f Makefile.lisa check` passed (SLIP 15243 checks). Not tested: the Lisa side. This container
has no Lisa ROMs, disks or Workshop units, so the unit and both tools were checked by reading, by the eight-letter
names check and by the comment check, not compiled. `lisa-net.a68` (for the Pi) and `LisaTCP.n68` (for a Lisa
alone) have to be built again from Riptide's `lisa-port`, then the disk; the kernel is unchanged.

**Open.** The owner added: "might as well look to remove IPv6 at some point as it just consumes memory that isn't
needed on this type of platform". What IPv6 costs in `LisaTCP.n68` and on the card is to be measured before
anything is taken out; the Terminal's `ping6` and the state's IPv6 lines would go with it.

## 72. The Clock's time zone, chosen as Linux chooses it, 16 December 2026

The owner asked: "add a settings screen for the Aurora clock with the ability to set the timezone using same
breakdown as Linux uses".

**The breakdown.** Linux takes its zones from the tz database (IANA's tzdata, public domain), and its choosers
(Debian's, Ubuntu's, `tzselect`) go by region and then place: Europe, then London. The Clock offers the same:
the ten regions Africa, America, Antarctica, Arctic, Asia, Atlantic, Australia, Europe, Indian and Pacific with
the places `zone.tab` lists for them (418 in tzdata 2026e), and Etc with Etc/UTC and the twenty-six fixed
offsets Etc/GMT+12 to Etc/GMT-14 (named as POSIX names them, west positive; the Clock says what each means in
UTC). 445 zones in all.

**What a Lisa keeps of a zone.** Not tzdata's history: only the rule in force, which every compiled zone carries
at its end as a POSIX TZ string (`AEST-10AEDT,M10.1.0,M4.1.0/3`), the same strings the kernel's `lisa.tz=`
takes (section 49). `tools/lisa/mkzones.py` (standard library only) reads them from a compiled tzdata into
`tools/lisa/a68clock/zones.txt`, which is committed with the tzdata version as its first line, so every build
makes the same disk. In 2026e every rule is of the M form (month, week, weekday, time). From that list it builds
the Clock's file, 44,756 bytes: a header with the regions (each one's first zone and count), then 100 bytes a
zone: the name and the rule as Pascal strings in 32 and 48 bytes, then ten words, the standard and summer offsets
in minutes east and the two changes as month, week, weekday and minutes. The build puts it on the disk beside the
Clock under the Clock's prefix (T70 in braces, then `zones`), so the Desktop Manager copies it with the tool.

**The sums.** The Clock works out summer time from those numbers itself (`RuleDay` and `ZoneAt` in
`a68clock.pas`), so it needs no Pi. `mkzones.py check` runs the same sums, written the same way in Python,
against Python's `zoneinfo` every half hour of 2027 to 2036 for every zone: 443 of 445 agree throughout. The two
that do not are Asia/Gaza and Asia/Hebron, whose clocks change around Ramadan; tzdata gives them a POSIX rule that
is only an approximation, and no rule can do better. The kernel's own parser of these rules (`psmac_ntp.c`) was
checked the same way earlier and agrees on the same 443.

**The window.** Clock's new item Time Zone... turns the Clock's window into the chooser, at the window's size
(534 pixels wide, to fit a Lisa's own screen): two lines at the top (the zone in use and its offset now; the place
chosen, its offset now and the other one of the year), the regions on the left, the region's places on the right
in two columns with the region's name left off (`Argentina/Buenos Aires`, underlines shown as spaces), Back and
More between pages, a letter typed to go to the first place from that letter on, Cancel (or Apple-period), and
Use This Zone with the heavier rim (or Return). The clock face comes back after either.

**Use This Zone** keeps the zone in a second file under the Clock's prefix, `tz` (`A68T`, version 1, the 100-byte
zone), so the Clock knows its zone on any Lisa; Set the Time from the Network then uses it before anything else.
Then:

- on an Aurora68 of level 13 the Pi is told (below): it keeps the zone on the card, its own network time and
  register 24 follow it, and if it has network time it sets the Lisa's clock to the new zone itself and answers
  2, and the Clock leaves the clock alone;
- otherwise the Clock moves the Lisa's clock by the difference between the zone before and the new one, when the
  zone before is known (chosen earlier, or the Pi's register 24); when it is not, the clock is left as it was and
  the line at the foot says so.

**Level 13: register 31, LISA_CALL_ZONE_RULE.** Read, it is 1 when the host offers the call. Written (D0.W
`$801F`), A0 is a block of 80 bytes, the zone's name and rule as Pascal strings in 32 and 48 bytes (the first 80
bytes of the Clock's zone record), and D1.W says what to do: 1, the host takes the zone (1; 2 taken and the host
sets the clock; 0 a rule it does not understand, a name or rule too long, or a character that is not printable
ASCII); 0, the host writes its own zone into the block (1, or 0 when it has none; a zone from `lisa.tz=` alone has
an empty name). `A68Zone` in `a68call.asm` makes the call from Pascal. The Pi kernel (`psmac_lisa.c`) keeps the
zone in `lisa-tz.txt` on the card's FAT partition (`Region/City RULE`, one line), written by core 3 when the zone
changes, and reads it at the start before `lisa.tz=`: the zone chosen on the Lisa wins, and the log says so.
When the Clock starts and its zone is not the Pi's (the disk moved to another card), it tells the Pi again.

**Tested.** In this container: `mkzones.py check` (above); the file's 445 records read back and compared with
the rules they were made from; the board's call in `cardtest` (182 checks, 22 of them the new call: not offered,
set, get, the name and rule kept, a rule the host refuses leaving the old one, names and rules too long, an empty
rule, a control character, D1 other than 0 or 1, the answer 2), and the other board tests; the kernel's file a
syntax check with clang against the kernel's headers (no new errors). Not tested: the Clock itself and the kernel
on a Pi. This container has no Lisa ROMs or Workshop units, so `a68clock.pas` was checked by reading, by the
eight-letter names check and by the comment and BEGIN/END checks, not compiled; the kernel was not built (no
aarch64 cross compiler here). The new kernel and a new disk are both needed.

## 73. "Technical difficulties" after every command: the history read entry -1, 16 December 2026

The first build with section 72 stopped in the LisaTCP unit: "Identifier not of the appropriate class" at a call
of `LtV4`. Section 71 had added a procedure of that name (an IPv4 long from `LisaTCP.addr` as an address) to a
unit that already had a function `LtV4` (an IPv4 address from text). It is now `LtLongAd`. The same kind of
mistake was in the new Clock: a variable `pickReg` and a procedure `PickReg`, one name to Lisa Pascal, which
ignores case (the procedure is now `ChooseReg`).

With that build the owner wrote: "anyt commands/actions in the new terminal bring up that error window", the
desktop's alert of sections 68 and 70. Pressing Return keeps the line in the command history (section 67), and
`HistKeep` asked `(histN = 0) OR (histText[histN - 1] <> cmdText)`. Lisa Pascal works out both sides of AND and
OR, so with no history yet it read `histText[-1]`; the range check stops a program that does that, and a tool
that stops with its window open is what the desktop reports as "having technical difficulties displaying" it.
Each redisplay starts the tool afresh with no history, so every command did it again. The old Network tool had
the same history from section 67, which is why `info` brought the alert in section 70: the waits blamed there
were not its cause. The test is now made in two steps, the entry read only when there is one.

The same reading found two more places where a test was meant to keep an index in bounds: Lagoon's `HostName`
could look at a name's character 0, and LisaTCP's IPv6 parser at character 256 of a 255-character text. Both are
now tested in two steps too.

**A check before the compiler.** None of these can be compiled in this container (no Lisa units), and each cost
the owner a build of ten minutes or more, or a session on the Pi. `tools/lisa/pascheck.py` (standard library only)
reads a Lisa Pascal source for: names declared twice at the outer level; a local or parameter with the name of a
routine declared before it; a `{` inside a comment or a `}` outside one, and BEGIN, CASE and RECORD against END;
and, as a warning, a condition with AND or OR whose array index steps from a name the same condition compares,
outside `{$R-}`. With `--unit` the LisaTCP unit's interface counts as declared too. Run on the sources as they
were, it finds all three faults above; on the sources now it finds nothing. `lisa-lpcc.sh` and `lisa-a68tools.sh`
run it on every Pascal source before compiling and stop on anything but a warning. Riptide's
`tests/lisa/names8.py` stays the check of names that differ only after eight characters.

Not tested on a Lisa: the tools were checked by reading and by these checks, not compiled here. The disk has to be
built again; the kernel of section 72 is unchanged.

## 74. Why a build with the cross compiler took ten minutes, 16 December 2026

The owner, after the builds of section 73: "the cross compiler seems slow...takes 10-15 mins for this". Section 63
had found the compiler itself quick (the Clock, Network, Aurora68 and Lagoon in about three seconds), so the time
was looked for around it. Three causes were found.

**The compiler waited for a key.** At an error the cross compiler prints "Type SPACE to continue, CLEAR to exit, E
to call Editor." and reads the terminal. `lisa-lpcc.sh` sent its words to a log, so the build only seemed to stop
until a key reached it; the owner's log of section 73 says "Elapsed time: 509.950 seconds" for a unit of 2,095
lines with six errors. Its compiler, assembler and linker are now given no input (`< /dev/null`, as
`tools/lisa/lisahost.py` already did for the kernel's build), and at the first error the compiler ends.

**Every tool was compiled again.** A change to one tool compiled all seven and the unit LisaTCP. `lisa-lpcc.sh` now
keeps beside each object a note of what it was made from (`NAME.made`: the tool's folder, the shared call, LisaTCP
for the Clock, Network and Terminal, the libraries, the compiler's sources, the script) and makes again only the
tools whose note no longer agrees; LisaTCP is compiled only when one of its three tools is made. Tried with a
stand-in compiler: a second run compiles nothing, a change to Lagoon compiles Lagoon alone.

**The tools went on the disk too early.** `build-lisa-os.sh` put the tools on the disk in step 6, before the
applications are copied (step 7, a Lisa's run for each disk) and before the system library and the Desktop Manager
are built for `--desktop` (each a Workshop run in lisarun). Step 7's note named the tools' note, and the system
library's named a checksum of the disk, so any change to a tool made all three again. The tools now go on last,
after the Desktop Manager and before `--native-net`, and step 7's note no longer names them: a change to a tool
makes the tool, puts it on the finished disk and runs the two starts that check the disk.

Not timed on the owner's Mac yet. The first build after this one still makes everything once, since the notes are
new.

## 75. The applications copied in one start of the Lisa, 16 December 2026

While the build of section 74 copied the applications (step 7, `tools/lisa/lisa-software.sh`), the owner asked:
"does it need to do a run for each one?" It did two for each: a start of the Office System that copied the disk,
and a second, from a copy of that ProFile, that opened the copy from the ProFile's window, so that a tool the
Office System copies and will not open (one tied to another Lisa) or that brings the Lisa down is left out
without harming the others. Ten disks were twenty starts. Nothing in the Lisa needs that: a person would put the
disks in one after another, and lisarun's scripts already insert and eject disks.

Now the disks no Lisa has copied from are copied in one start: `lisasoft.py batch` writes the steps of each disk
(those `script` wrote for it alone, its names ending `_1`, `_2` and so on) between one wait for the desktop and one
switching off; `lisasoft.py script` writes the same commands as before. Each copy is then opened from its own copy
of that ProFile, several Lisas at once (`LISA_JOBS`, by default the machine's cores up to four). A copy that does
not open is left out and the rest are copied again in one more start without it. Whatever this cannot settle goes
to the old run for each disk: a start that stops, a tool missing afterwards, a disk another Lisa has copied from;
`--one-by-one` takes that way for all of them. Ten disks become two starts and ten openings, run four at a time.

Tried with stand-ins for lisarun and the disks (all copied; one refused, the rest copied again; the start stopping;
one disk not taken; `--one-by-one`): each ended with the ProFile and `software.txt` the run for each disk gives.
Not tried yet with the Office System itself: whether a second disk is taken as well after the first has been
ejected in the same start is what the owner's next build will show. Changing these scripts makes step 7 run again
once.

## 76. The tools put on last left no disk, 16 December 2026

The owner's next build ended with no `lisa-profile.dc42` in its folder, only `lisa-profile.step1.dc42` and
`lisa-profile.step2.dc42` beside the parameter memory ("previous run generated three files?"). Those are the
halves of putting a tool on the disk: `lisaput.py` had put the first tool's program on, and `lisadesk.py`, which
adds its entry to the desktop's list, had stopped. Section 74 had moved that to the end, onto a disk to which the
Office System had by then copied ten applications, and `lisadesk.py` writes only a list of one page (about 25
entries, section 26). On the Office System's own disk, where the tools had always been put, the list is short.

So the entries go in at step 6 again, on that disk. To keep what section 74 was for, they are made from a copy
of the tools as they were when this list of tools (numbers, names, icons, zones) was first made, kept in
`OUT/a68first`: the disk of step 6, the applications copied onto it and the system library made from it stay the
same while only a tool's program changes. At the end the programs, icons and zones made now are put in place of
those (`lisaput.py --replace`, which keeps each file's number, dates and label, and the desktop's entry for it).
The size the desktop's entry gives for a tool is then that of its first copy, until the list of tools changes.

Tried with stand-ins for `lisaput.py` and `lisadesk.py`: the first copy is kept while a program changes, is
made again when an icon goes, and the end replaces every program, icon and zones file. The next build makes the
applications' step once more, since its note now names the list of tools. Nothing needs to be removed from the
output folder by hand: step 6 starts the disk afresh.

## 77. Copying without opening, or not at all, 16 December 2026

Asked whether the applications could be copied without starting a Lisa, the answer was no for Apple's seven:
their protection is written by the Office System as it copies (section 35's tie to the Lisa's number), and
writing it ourselves would be working around it, which this project does not do; the desktop's list of more than
one page is the Office System's to write as well. The owner then chose an option that leaves out the openings
of section 75: `--no-open-check` (build-lisa-os.sh and lisa-software.sh) copies the applications in one start
and opens none, `software.txt` saying "not tried: --no-open-check" for each, and a copy that does not open is
found on the Lisa itself. "how about an option to not copy the applocations also": that was already there,
`--software off`, which leaves the step out whatever is in the folder. Either option makes the system library
of `--desktop` once for the disk it gives, since the library's step is kept with what the disk was.
Tried with the stand-ins of section 75 (one start and no openings; the run for each disk with no openings).

## 78. The Terminal and a BBS's screens, 16 December 2026

The owner's photograph of the Terminal on a telnet BBS showed its menu and colours right and its banner, drawn in
the PC's block characters, as rows of `#`: section 67 had turned code page 437's blocks, shades and lines into
`#`, `+`, `-` and `|`. With it: "Terminal works, might need some serious work to be fully functional with
something like a telnet BBS".

What was added to `tools/lisa/a68term/a68term.pas`:
- **The PC's characters drawn.** A cell keeps the code of a block, half block, shade, line, corner or small
  square (176 to 223, and 254) and `TmCell` draws it into the cell: the blocks as rectangles, the light, medium
  and dark shades as patterns of a quarter, half and three quarters, the lines as arms from the cell's middle to
  its edges, one line or two (`boxTab` gives the arms of each of the forty line characters; it was checked
  against the characters' Unicode names). In colour each drawing is given the cell's pair as the text is. The
  accented letters and the Greek and mathematical signs become their nearest plain character (`pcTab`).
- **The VT100's line drawing** (`ESC ( 0`, as Linux programs use it) is drawn the same way; `ESC ( B` ends it.
- **More of ECMA-48 and the VT100:** the scrolling region (`ESC [ r`), lines inserted and deleted inside it (`L`,
  `M`), characters inserted, deleted and erased (`@`, `P`, `X`), the region scrolled (`S`, `T`), next and
  previous line (`E`, `F`), index, reverse index and next line (`ESC D`, `ESC M`, `ESC E`), a full reset
  (`ESC c`), and an answer to the device attributes (`ESC [ c`, a VT100's). Colours given as red, green and blue
  (`38;2;R;G;B`, `48;2`) take the nearest of the 256 instead of being read as other settings, as they were.
  Sequences with `>`, `=`, `<` or an intermediate byte are read to their end and not obeyed.
- **Telnet's binary option** (RFC 856) is taken both ways, so the eight-bit characters arrive as the BBS sends
  them.

Checked here by `pascheck.py` and Riptide's `names8.py`, not compiled (no Lisa units in this container) and not
seen on a screen. Still not there: the PC's characters 1 to 31 (arrows, card suits), blinking, a scroll-back,
and file transfers (ZMODEM, the BBS's way of sending files).

## 79. A PC's screen is black, 16 December 2026

The owner's photograph of the same BBS with section 78 in: the banner drawn in its blocks and shades, "It's a bit
better". What was still wrong was the ground: the text the BBS sends with no colour of its own (after `ESC [ 0 m`)
was black on white inside the BBS's black boxes, because the Terminal kept its own black on white for a cell with
no colour. A PC's ANSI screen is light grey on black until told otherwise, and a BBS's screens are drawn for
that. So from the far end's first `ESC [` sequence in a session (`bbsDark`) the whole window is painted black and
a cell with no colour is drawn light grey on black; when the session ends the window is drawn black on white
again. Checked by `pascheck.py` and `names8.py` only.

## 80. The rest of a terminal, from libvterm and st, and a BBS to test it against, 16 December 2026

The owner asked whether an open source client had the ANSI codes to be duplicated from ("Is there an open source
client (iterm?) that the ANSI codings ex can be duplicated from?"), and to the offer of libvterm and st answered
"Yea port it all", then, while it was being done, "If it helps set up a BBS locally to test against and ensure we
have full protocol coverage". iTerm2 and SyncTERM are GPL and were only read. libvterm (Copyright (c) 2008 Paul
Evans, MIT) and st (suckless.org, MIT/X Consortium, (c) 2014-2022 Hiltjo Posthuma and others) were read for what a
terminal does with each sequence, and that behaviour was written again in Lisa Pascal in `a68term.pas`; no source
was copied.

What the Terminal does now, beyond sections 78 and 79:

- **The parser.** Strings (`ESC ]` OSC, `ESC P` DCS, `ESC X`, `ESC ^`, `ESC _`) are passed over to their BEL or
  `ESC \`; a private mark (`?`, `>`) and an intermediate byte are kept apart, so `ESC [ ? 25 l` and `ESC [ 2 SP q`
  no longer look alike; a control met inside a sequence is obeyed as ECMA-48 has it; CAN and SUB end a sequence.
- **Modes** (`ESC [ h` and `l`): insert (4), new line (20), and with `?` the cursor keys (1: the arrows send
  `ESC O A`), origin (6), wrap (7), the cursor shown (25), the alternate screen (47, 1047, 1049) and the cursor
  kept (1048). The alternate screen is cleared on the way in and out: the screen under it is not kept, because
  another 7.5 KB would not fit among the globals (Lisa Pascal's globals are reached from A5 with 16-bit offsets),
  so after a full-screen program such as `less` the window is empty rather than as it was.
- **Tab stops** set, cleared and moved to (`ESC H`, `ESC [ g`, `ESC [ I`, `ESC [ Z`); the last character repeated
  (`ESC [ b`); the VT100's alignment test (`ESC # 8`); G1's characters by SO and SI (`ESC ) 0`).
- **Answers:** the terminal well (`ESC [ 5 n`), the cursor's place counted from the region in origin mode
  (`6 n`), device attributes as a VT100 with attributes (`ESC [ ? 1 ; 2 c`), the second device attributes
  (`ESC [ > c`), the text area's size (`ESC [ 18 t`). `ESC 7` and `ESC 8` keep the colours, the attributes and the
  characters with the place; `ESC [ s` and `u` keep the place only, as ANSI.SYS did.
- **Attributes:** underline, blink, concealed, struck through and dim (SGR 2, 4, 5, 8, 9 and their 2x) are kept in
  each cell (`cellAt`, 1.9 KB) and drawn: a line under or through the text, nothing for concealed text, a darker
  colour for dim. On a Lisa without the colour plane reverse is now shown, the cells inverted. Blinking text blinks,
  half a second shown and half hidden (`BlinkNow`, from the network's turn of the main loop, redrawing only the rows
  that have any), unless **Blink Means Bright (iCE)** is chosen in the new Screen menu: many BBS drawings use blink
  to reach the eight bright grounds, as the PC's iCE colours mode did.
- **Code page 437 below 32** is drawn: the two faces, the four suits, the bullet and circle, the triangles, the
  arrows, the bar, the right angle and the house (127) (`TmLow`); the double exclamation mark, pilcrow and section
  sign become `!`, `P` and `S`. The controls a PC obeys (BEL, BS, HT, LF, VT, FF, CR, SO, SI, CAN, SUB, ESC) are
  obeyed.
- **UTF-8** (Screen, UTF-8 Characters), for Unix hosts: Latin-1 as plain letters, the box drawing and block
  characters (U+2500 to U+259F) as code page 437's drawn ones (heavy, rounded and dashed lines as the nearest;
  `utfBox`, made from the Unicode names and checked against them), quotes, dashes, arrows, suits and signs as the
  nearest, marks that combine and zero widths left out, and a wide character (Chinese, Japanese, Korean, emoji)
  as two question marks, so the columns after it stay where the host expects them.
- **Scroll-back:** the last 40 lines to leave the screen's top (not lines deleted, not the alternate screen) are
  kept, 9.6 KB without their attributes. Apple and the up or down arrow, or Screen's Look Back, Look Forward and
  Show the Latest, look at them twelve lines at a time; output that arrives meanwhile does not move the view; any
  key typed brings the screen back first.
- **Keys:** Backspace Sends DEL (Screen menu) for hosts that want DEL; in telnet's binary mode Return sends CR
  alone, as SyncTERM does, CR LF otherwise.

The globals come to about 25 KB with all this, under the 32 KB they may take.

**The test BBS** (`tools/lisa/a68term/bbstest.py`, Python's standard library only). A real BBS shows what that BBS
sends; this one sends every sequence on purpose. Run on any machine the Lisa can reach,

```bash
python3 -I tools/lisa/a68term/bbstest.py --port 2323
```

and on the Lisa's Terminal type `telnet` with that machine's name and 2323. When a session starts it checks, by
machine, what the Terminal owes the far end: every telnet option answered (TTYPE, NAWS, ECHO, SGA, BINARY both
ways, and an unknown option refused both ways), the size 80 by 24, the type ANSI, and twenty-six answers to
`ESC [ 6 n` and its relations, each taken after a sequence that leaves the cursor at a known place: the corner
from `ESC [ 255 ; 255 H`, origin mode, the tab stops (every eight, set, cleared, forward and back, after `ESC c`),
wrap on and off, the repeat, `ESC 7` and `8`, `ESC [ s` and `u`, OSC, DCS, APC, PM and SOS strings passed over,
CAN, a control inside a sequence, private marks and intermediates, insert mode, the line drawing set and the
alternate screen. The results are shown on the Lisa and printed where the BBS runs. Then a menu of pages for the
eye: the colours and attributes, every character of code page 437, those below 32, lines and blocks (frames that
must close), editing (each line says what it must read), a scrolling region between two fixed lines, the
alternate screen, UTF-8, sixty lines for the scroll-back, and the keys (each key's bytes, with the cursor keys mode
turned on and off).

**The Terminal run on the host** (`tools/lisa/a68term/termmodel.py`). No Pascal compiler for the Lisa is here, so
`termmodel.py` translates `a68term.pas` itself into Python: the subset the program is written in, arrays checked
against their bounds as `{$R+}` checks them (and not under `{$R-}`), AND and OR with both sides worked out as Lisa
Pascal does, DIV and MOD truncating; the Lisa's units (QuickDraw, the window manager, LisaTCP) and the four routines
with VAR parameters do nothing. `bbstest.py --selftest` then runs a whole session of the BBS against the Terminal's
own code, drawing included (into nothing, but every `DrawRow`, `TmCell`, `TmLow` and `TmMarks` runs with its
indexes checked), and reads the screen it leaves:
that the session reached its end and all thirty-six machine checks passed against the Terminal's own answers; the
editing page reads as each of its lines says it must (insert and delete of characters and lines, ECH, EL 0 and 1,
the repeat, wrap off, `ESC 7` and `8` with the pen); the frames close with single and double corners, the VT100 set
and G1 by SO draw lines and SI ends them; UTF-8 becomes code page 437, Latin-1 plain letters, a wide character two
cells, combining marks nothing and a sequence cut short one `?`; the alternate screen comes and goes; forty lines
are kept for looking back. Then, without the BBS, the settings and the keys: blink as a bright ground under iCE and
as a blink without it (the row hidden and shown by `BlinkNow`), Backspace as DEL, the cursor keys as `ESC O A` in
their mode, Return as CR alone in binary and CR LF otherwise, reverse inverted when there is no colour plane,
looking back twelve lines and staying there while output arrives, and `ESC [ 3 J` forgetting the lines kept. On 16
December 2026 it printed `selftest: ok`: 36 checks of the BBS and 34 of the screen and the settings, none failed.

What that does and does not show. The Pascal passes `pascheck.py` and `names8.py` and runs, translated, with its
array bounds checked; it has not been compiled by lpcc or the Workshop yet, and nothing of it has been seen on a
Lisa, so the drawing of the new glyphs (the faces, suits, arrows, the house) and the underline and strike lines are
checked only for their indexes, not by eye. Left out on purpose: the screen under the alternate screen is not kept
(it would take 7.5 KB of globals more; programs that use it redraw on the way back), the scroll-back keeps
characters and colours but not attributes, and file transfers (ZMODEM) are still to come.

## 81. The Terminal that never opened, 16 December 2026

Built from section 80's commit and tried on a Pi, the Terminal did not start. The owner: "opening the terminal on
a Pi I get "Just a moment, please" and it never opens". Two limits had been passed; the first one found was not the
one that stopped it.

**The globals.** Lisa Pascal reaches a program's globals, and those of the regular units it uses, from A5 with
16-bit offsets: the main program's area lies just below A5 and each unit's below that, so together they may take
32,768 bytes. Section 80 had put the total at "about 25 KB" and LisaTCP's at about 4.5 KB; both were guesses. To
have the sizes exactly, the Terminal's declarations (its CONST, TYPE and VAR, with the Lisa's own types stood in
for by records of their size) were compiled on their own with lpcc, and the object's StartAddress block read with
lpcc's `lisadump.py`; the same for LisaTCP's VAR:

| Terminal | its globals | with LisaTCP's 5,782 |
|---|---|---|
| be3b009 (section 79, which ran on the Pi) | 15,154 | 20,936 |
| ebeae5a and f47b01b (section 80) | 27,038 | 32,820 |
| d6da3b9 and after | 24,038 (24,010 as linked) | 29,792 as linked |

LisaTCP's 5,782 bytes are its exchange area `ex` (4,160, 4,096 of them data), two `Pathname`s (512) and SLIP's two
512-byte buffers. lpcc's linker (`lisalinker.py`) adds a unit's base to each of its 16-bit offsets and keeps the
low 16 bits, so nothing complained: offsets past -32,768 became positive ones, above A5. The Terminal's heap, where
its menus' texts live, was `ARRAY [0..3000] OF CHAR`; an unpacked CHAR takes two bytes in Lisa Pascal, so the heap
was 6,000 bytes, not the 3,000 meant. It became `ARRAY [0..1500] OF INTEGER`, with `InitHeap (@myHeap[0],
@myHeap[heapSize], ...)` as every other Aurora68 tool calls it (a packed array would have done the same, but the
`@` of a packed array's element had not been tried with lpcc). `lisa-lpcc.sh` now reads the line the linker prints
(`main globals N, unit globals M`), refuses a program whose two add up to more than 32,768, and prints the total
for every tool. That was d6da3b9, sent to the owner as the fix before it could be tried.

**The code segment.** The owner then sent the addresses of the files the build takes ("FYI, all the files you need
are here": the Lisa's ROMs, the Workshop's disks 1 to 6, the Office System's five and the source release). With
them the whole build ran here, as the owner runs it (`--disk 100 --desktop 1440x720,tall --ram 128 --compiler
lpcc`, nine minutes), and lisarun started the disk and double-clicked the Terminal's icon. The window came up with
the desktop's "Just a moment, please..." and its hourglass and stayed so, 450 seconds of the Lisa's time: d6da3b9
was not the fix. The Terminal was then given marks (in a copy only): a call writing register 60, which a copy of
`lisa_board.c` printed. None came, not even the first line of `Initialize`, so the program never ran at all. With
its scroll-back cut to 4 lines (21,152 bytes of globals) still none came: not the globals. The linker's log had the
answer beside it: the Terminal's code was one segment of 38,710 bytes, where every other tool's is under 32 KB
(the Clock's, the largest, 29,048). Split in two with `{$S TmTwo}` (the drawing, `PlaneOf` to `DrawAll`, and the
far end's sequences, `AnsiPen` to `TelNow`: 14,112 bytes, leaving 24,598), every mark came, in order: `Initialize`,
the desktop's open request, the 24 rows drawn, the menus, the greeting, the network started. Lisa OS's loader, read
for the reason, keeps a shared code segment's size as `sSegSize : int2` (`SOURCE-LOAD`), a signed 16-bit field,
and passes over a segment whose size is not above 0 (`SOURCE-LOAD1`): 38,710 reads as -26,826.

`lisa-lpcc.sh` refuses a program with a code segment over 32,767 bytes too, naming the segment and its size.

**Checked.** In lisarun, on the 100 MB disk built here from the owner's files with this commit's sources (68000
kernel for 128 MB, the 1440 by 720 desktop): the Terminal opens, says "Starting the network...", reports no
network (lisarun was started without the card), and answers `help` with its list of commands. The guards' lines
run on their own against the logs above: one segment of 38,710 refused and two of 24,782 and 14,148 passed;
globals of 32,820 refused, 29,820 passed. The test BBS's `--selftest` still prints `selftest: ok`. Not checked
here: a telnet session through the card in lisarun, and the Pi.

## 82. Only the blocks that changed, 16 December 2026

The owner sent the Terminal of section 81 to their Lisa with the remote control (`aurora68.py lisa put
a68term.obj '{T74}obj' --replace`) and got, after the image had come over and the file had been put in it,
"404: this Lisa has no ProFile to replace (or no memory was kept for one coming in)", and asked "did that work?
Why can't we just delete and upload a new file to the lisa profile while it is running ?".

It had not worked. The kernel takes a ProFile image in a second copy of it, which it checks before it puts it in
the first one's place (`profile_staging`, section 32), and keeps memory for that copy only when there is room. On
the owner's Pi 3 A+ (512 MB) with a 100 MB disk and 128 MB for the Lisa there is none; the kernel had said so at
start ("[LISA] remote: no memory to take in a ProFile image of 100 MB; floppy images only"). The script had left
the Lisa off. Changing a file while the Lisa runs was answered no: Lisa OS keeps the volume's catalog, its
allocation map and the open files' maps in memory and writes them back when it pleases, and loads a program's
code segments from its file as they are needed, so a file changed under it makes the volume and the program
wrong in ways found later. What was offered instead: replacing one file changes a few dozen of the disk's blocks,
so send only those. The owner answered "yes".

**The patch.** `emu68/src/lisa/lisa_patch.c` (with `tools/lisa/patchtest.c`, built by `tools/lisa/build.sh`): a
patch is "A68P", the image's size, the number of stretches, then for each stretch its offset, its length, the
bytes it holds now and the bytes it is to hold, all big-endian. Every stretch is checked before any is written:
in order of offset, not overlapping, not empty, inside the image, and holding now what the patch expects. A patch
made from an image the Lisa has written to since is refused whole (409), and so is a broken one (400). The bytes it
expects make the patch twice the change, which is little: the Terminal replaced by the Clock, 30,720 bytes over
40,960, changes 37,376 bytes in the image in 11 stretches, a patch of 74,852 against an image of 108,953,684.

**The kernel.** `PUT /lisa/profile?patch=1` takes a patch into the memory kept for a floppy image coming in (about
820 KB, which the Pi 3 A+ has), refuses it while the Lisa is on unless `force=1`, puts it in place, and marks the
changed sectors for the card as the Lisa's own writes are. `GET /lisa/disks` says, for the ProFile, `whole_in`
(whether a whole image can come in) and `patch_bytes` (the most a patch may be, 0 for none).

**The script.** `aurora68.py lisa put` still pulls the image and adds the file with `lisaput.py` here; it then
compares the two images, 64 KB at a time and the differing ones 512 bytes at a time, and sends the patch when the
kernel takes one (`patch_bytes`) and it fits. Otherwise it sends the whole image as before; a patch too big for a
Pi with no room for a whole image is an error that changes nothing. A kernel from before this answers the whole
image with the same 404, which now ends "A kernel8.img from 16 December 2026 on takes only the blocks that
changed". And the Lisa is switched on again whatever happens after it was switched off, failure included.

**Checked.** `patchtest`: a patch of three stretches, the last at the image's last byte, is put in place; the same
patch on the image it made is refused as moved on, as are a byte changed under a stretch, a patch a byte short, its
head alone, one for an image a block longer, one not starting "A68P", stretches out of order or overlapping, an
empty one, one past the end, an offset that wraps 32 bits, a length the patch cannot hold, a count one too many and
bytes left over. With the build's 100 MB image of section 81: the patch `aurora68.py` makes is put in place by the
kernel's code (`patchtest OLD NEW PATCH`) and gives `lisaput.py`'s image byte for byte, in 1.9 seconds for the
comparison. `aurora68.py lisa put` against a stand-in for the Pi's endpoints: the patch path (the stand-in's image
afterwards equal to `lisaput.py`'s), the path of a patch too big, and of a kernel without patches (the 404 and its
note); each time the Lisa was switched off, and on again at the end. Nothing was sent when the file put was the one
already there. Not checked: the kernel itself, which could not be built here (there is no AArch64 GCC in this
container; clang, checking the syntax only, found nothing new in `psmac_lisa.c` beside the four complaints about
GCC's own forms in Emu68's headers that the file had before), and the Pi.

Later the same day the owner asked "previously you were providing the kernel8.img builds for me?!? What has
changed": the session had moved to a container without the AArch64 compiler. Ubuntu's own cross-compiler
packages (GCC 13.3, as `CLAUDE.md` asks) were fetched and unpacked beside the work, without installing them, and
`kernel8.img` was built from this section's commit with warnings as errors and sent to the owner. It was not
started here (there is no QEMU in this container either).

## 83. ZMODEM in the Terminal, 16 December 2026

The owner, after section 80's BBS: "Start zmodem". ZMODEM is how files move to and from a BBS or a Unix host
(`sz` and `rz`). It was written in `tools/lisa/a68term/a68term.pas` from Chuck Forsberg's description of the
protocol (1988); lrzsz, which is GPL, was only run beside it as the far end, never read for code.

**What it does.**
- Receiving starts by itself when the far end offers a file (ZRQINIT, `* * ZDLE B 0 0`, seen in the text it
  sends) and Transfer, Receive Automatically is checked, as it is at start; otherwise the status line says a file
  is offered and Transfer, Receive a File takes it. Any number of files come in one batch, each written as its
  pieces arrive, in the Terminal's working directory (seen by the Workshop, not as documents on the desktop).
- A received file's name is the far end's, made one for Lisa OS: what follows the last `/`, `\` or `:`, with a
  `-` (Lisa OS's separator in a path) and the controls made `_`, at most 32 characters. A name already on the
  Lisa gets `.1` to `.9`; with all those taken the file is skipped. No file of the Lisa's is replaced, and
  nothing a far end sends is run (ZCOMMAND is not answered).
- Transfer, Send a Lisa File asks on the status line "Send which Lisa file?"; Return sends it, under the part of
  its name after the last `-`. It goes in pieces of 256 bytes, with the 32-bit check when the far end can take
  it; ZRPOS from the far end (a piece it did not get whole) starts again from where it says.
- Transfer, Stop the Transfer (or Apple-period) cancels with eight CANs; a file half received is removed.
- The status line under the screen shows the file, how much has come and the result.
- The two checks, CRC-16 (CCITT) and CRC-32, are in 68000 assembly, `tools/lisa/a68term/zcrc.asm`: Lisa Pascal has
  no exclusive or. Every escape the description asks for is made (ZDLE, DLE, XON and XOFF with and without the
  top bit), and CR too, so that telnet's rules for a CR never meet a file's bytes; 255, telnet's IAC, is sent
  twice. When the far end asks for every control escaped (ESCCTL in its ZRINIT), they are.

**Room.** ZMODEM made the code a third segment, TmZm, as section 81 had made TmTwo (lpcc: `''` 25,622 bytes,
TmTwo 13,336, TmZm 9,566; each must stay under 32,768). The globals, with LisaTCP's, came to 31,600 of 32,768.
To make that room the first version had taken the Terminal's heap (where the menus' texts and the window's
regions live, `heapSize`) from 2,000 words to 1,000. The compiled Terminal then did not open in lisarun: Lisa OS
said "The Lisa is having technical difficulties starting the Aurora68 Terminal tool. The tool appears to be
damaged." That is the alert a tool's last wishes ask for when it ends before it has said it started, and the
heap was why: with a 1440x720 desktop the window manager's regions did not fit in 2,000 bytes. The heap is 1,500
words now (3,000 bytes, which opened), paid for with a smaller send buffer (`txMax` 1,200 to 640 bytes) and
smaller pieces sent (`zPiece` 512 to 256; one escaped piece, its end and check and a ZEOF, `zRoom`, 580 bytes,
must fit in what is left of the buffer).

**The status line.** In the first lisarun of an upload nothing was sent after a name was typed, and the status
line still read "The far end waits for a file". The name typed was `bbstest-16.bin`; the file received from the
BBS a moment before was on the Lisa as `bbstest_16.bin` (the `-` made `_`, above), so it was not found. The
error had been said, then overwritten at once by the BBS repeating its ZRINIT, which the Terminal announces. An
error now stays until the next Transfer action, and its text is shorter ("Lisa OS error 972 opening
bbstest-16.bin."), so that a name of 60 characters still fits the status line's 100.

**The test BBS.** `bbstest.py` has two more pages, written from the same description: D sends two files in one
batch (20,000 bytes with the 16-bit check, 45,000 with the 32-bit one) and spoils one piece on purpose, wanting it
asked for again; U waits two minutes for a file and checks its size against what ZFILE said. The selftest runs
both against `termmodel.py`'s translation of the Pascal (with a stand-in for Lisa OS's files), sends a Lisa file
that is not there first, and wants the error still on the status line after the BBS has offered again.

**Checked.**
- `bbstest.py --selftest`: ok; the BBS's 39 checks with none failed; both files on the Lisa whole, the spoiled
  piece asked for again (at 10,240), the upload whole at the BBS, the error kept.
- The Terminal (through `termmodel.py`) against lrzsz 0.12.20: `sz` sending 5,000, 30,000 and 200,000 bytes,
  with telnet's binary mode and without, with `-e` (every control escaped), `-o` (the 16-bit check) and both;
  `rz` taking 50,000 and 120,000 bytes, and with `--errors 6000` and `--errors 3000` (lrzsz spoiling what it
  receives). Every file the same at the other end.
- The BBS against lrzsz: `rz` takes page D's two files the same; `sz` (plain, `-8`, `-e`, `-e -8`) sends 70,000
  bytes to page U the same.
- The Terminal compiled with lpcc (50,688 bytes) in lisarun with 128 MB and the 1440x720 desktop, on the network
  of section 33 (`lisanet.py` with DHCP), against the BBS on the host: the opening checks passed; page D's two
  files received (the status line: "2 files received, the last bbstest_32.bin, 44 KB."), the spoiled piece asked
  for again; on page U, Send a Lisa File with `bbstest-16.bin` gave "Lisa OS error 972 opening bbstest-16.bin."
  and kept it while the BBS offered again; then `bbstest_16.bin` reached the BBS, 20,000 bytes as said. The Lisa
  was then turned off with its power button and stopped cleanly.

**Not done.** The far end's hex headers appear as text on the screen while it waits (as in other terminals);
YMODEM and XMODEM; resuming a file half received (ZCRECOV); sending more than one Lisa file at a time; choosing the
file from a list. Not tried on the Pi.

## 84. A desktop for a 1920 by 1080 screen, 16 December 2026

Offered the bus check or a larger desktop next, the owner answered "1920x1080". Their monitor is 1920 by 1080.

**Why not as asked.** 1920 by 1080 of square pixels is 259,200 bytes of screen, and the Lisa's letters and icons
were drawn for its own tall pixels (section 41.2). 1920 by 720 of the Lisa's pixels, half as tall again as wide,
is shown as 1920 by 1080 and fills the monitor; it is 172,800 bytes. Until now the most a screen could be was
130,048 bytes (section 41.3): the kernel maps it in segment 125, one MMU segment of 128 KB, with 512 bytes of
console data before it and a page after it.

**Looking for a second segment.** A list of every context's segments was taken from a run of `lisarun` with the
1440x720 desktop. What it showed, with Apple's source read beside it:
- the kernel rewrites segments 1 to 124 of a program's context each time it switches to one (`MAP_SPACE` asks
  for 1 to 124), so only 0 and 125 to 127 stay as start-up set them;
- the shared libraries' code holds most of 1 to 101 (the numbers in `INTRINSIC.LIB`), a program's own code takes
  the numbers left between them, 121 and 122 were in use in every program's context, and 81 too;
- 124 is the shared data of the libraries: 28 pages, 14 KB, the same in every context;
- 126 is the I/O space, 127 the boot ROM; the wide mode's segments past 127 cannot be named by a program, whose
  addresses are 24 bits.

So there is no free segment to put beside 125, and the screen cannot simply run on into 126.

**What was done instead.** Segment 124 is only 14 KB long, and the 114 KB past its end are never mapped. The
machine now lets the screen's memory show through there:
- start-up (`desktop`'s lines in `STARTUP`) places the block of 512 bytes, screen and page after it so that it
  ends at `$FC0000`, the end of segment 125, when it is longer than a segment. Segment 125 is mapped to the
  block's last 128 KB, and the two words that say where the screen is (`$160`, `$110`) are set to an address
  inside segment 124. A block may be a segment and a half, so a screen of 195,584 bytes at most; a smaller one
  is placed and mapped as before;
- the board (`lisaMmuSetBelow` in `lisa_mmu.c`, called from `lisa_board.c` whenever the larger screen is
  switched on or off, and cleared at reset) maps the first part of the block at the top of segment 124, in every
  context, but only on the pages past the segment's own end, or where the segment is not mapped at all. What
  the kernel maps there wins; nothing else is changed. For 1920x720 the block is 174,080 bytes, the part below
  segment 125 43,008, the console data at `$F95800` and the screen at `$F95A00`;
- one more place had the screen's address written into it: the cursor routines of the first system library
  (`LIBHW/HWINTL`) copy the pointer's picture and mask to the 512 bytes below the screen, written as `$FA0000`.
  With the new layout that is the middle of the screen, and the pointer would have drawn itself into it. Four
  lines now ask the drivers where the screen is (`_ScreenAddr`) and use the 512 bytes below that. On a Lisa, and
  with any screen that fits a segment, the answer is `$FA0000` as before.

`LISA_DESKTOP_MAX_BYTES` is 195,584 now (`lisa_board.h`), which is also what `lisarun`, the kernel's
`lisa.screen=` and `build-lisa-os.sh --desktop` take; 2048 by 764 is the largest at the widest. The Pi's HDMI
picture needed no change: it is made at the monitor's shape, and 720 rows of tall pixels are drawn as 1080.

**Checked.**
- `desktest`: 113 checks, all passed. New ones: 1920x720 and 2048x764 taken, 2048x765 and 1920x1080 refused; for
  1920x720 the console data and screen at `$F95800` and `$F95A00` in four contexts (one with segment 124 not
  mapped), the screen's last byte at `$F9FFFF`, a bus error just below the block and in segment 123, the
  libraries' data mapped as before, a segment 124 grown over the place keeping its own pages, the mapping gone
  when the screen is switched off, at reset and when the ROM is mapped over low memory.
- `tools/lisa_mmu_test.sh`: 2,723,352 checks, none failed; the other host tests as before.
- `lisapatch.py check`: 59 scripts in 17 patches, each the same as its rules.
- `build-lisa-os.sh --disk 100 --desktop 1920x720,tall --ram 128 --compiler lpcc`: the kernel, the system
  library and the Desktop Manager built from source; the Office System reached its desktop at 1920 by 720.
- In `lisarun` on that disk at 1920x720: the Calculator opened (with its note about its settings), the disk's
  window was dragged by its title from the top of the screen, which lies in segment 124, to the bottom right, in
  segment 125, and drawn whole there; the Edit menu pulled down; the Aurora68 Terminal opened from the window's
  new place and printed its greeting. The pointer was drawn in both parts of the screen.
- The same disk at 1440x720,tall and at the Lisa's own 720x364: the desktop, the Calculator and the pointer as
  before.
- The kernel built (warnings as errors). Not yet tried on the Pi.

**For the Pi.** The disk must be built again with `--desktop 1920x720,tall` (the kernel and the first system
library both change), cmdline.txt says `lisa.screen=1920x720,tall`, and the monitor runs at 1920 by 1080.

## 85. Shut down Lisa in the Housekeeping menu, 16 December 2026

The owner: "create a patch for the operating system to allow the user to shutdown the system from a menu (like the
special menu on a mac) there is no power switch on this Raspberry PI so can't trigger the soft shutdown. Perhaps in
the "Housekeeping" menu?" The Pi has had the switch as F10 since section 17.1, but nothing on the screen says so, and
a keyboard without function keys has none.

A Lisa's soft switch reaches the Desktop Manager as an event, and it answers with a routine of its own, `ShutDown`:
"The Lisa is putting everything away before turning off", every document put away, the disks taken off line, "The Lisa
is turning off", and then the power. Apple's debug menu already called the same routine from a menu command. So the
new patch, `shut-down` (rules `tools/lisa/edits/shut-down.edits`, docs/30-lisa-patches.md section 9.9), gives the
Housekeeping menu two more items, a line and Shut down Lisa, which calls `ShutDown` as the switch's event does. The
menus are read from the Desktop Manager's phrase file, which is Apple's and is not built here, and the Window Manager
has no call that adds an item, so a routine run at start-up appends the two to the menu's data, as the Desktop Manager
itself rebuilds its File/Print menu. It asks nothing of the machine, and does the same on a real Lisa. The item was
first called Turn Off, after the Lisa's own alerts; the owner, while it was being tried: "let call it "Shut down
Lisa"".

Two first tries taught something about the compiler. A line of ours that was the same as one of Apple's
(`len: INTEGER;`) was refused by `lisaedit.py`, which keeps Apple's lines out of the rules; it has a remark of its own
now. And the routine first wrote the three bytes after each item with range checks switched off and on again around
it, as Apple's own code does in one place; but the file switches them on and off in several places, and switching them
on there made eight of the program's segments longer by the checks. The bytes are now moved from two words with
`MoveLeft`, and only the program's main segment (+294 bytes, +302 with the longer name) and `flrAll` (+16) grew.

**Checked**, on the 1920x720 disk of section 84 rebuilt with it:
- `lisapatch.py check`: 61 scripts in 18 patches, each the same as its rules.
- In `lisarun`: Housekeeping pulled down showed the line and Shut down Lisa below Empty Wastebasket. Choosing Shut
  down Lisa with no power switch pressed: "The Lisa is turning off", and the Lisa turned itself off.
- With the Calculator open and the desktop made active: Shut down Lisa, and the Lisa turned itself off. Started again,
  the Office System came back with the Calculator's window where it had been, and without the note about a disk in use
  when the Lisa failed: as after the power switch.

**For the Pi.** The disk must be built again (`build-lisa-os.sh` with `--desktop`, or `--filer colour`); the kernel
does not change. Not yet tried on the Pi.

## 86. LisaGraph in colour, 16 December 2026

The owner, while the shut-down item was being built: "once you have built that, see about patching some of the
existing office Apps to have colour. LisaGraph being the obvious candidate". Asked where to find LisaGraph: "You can
download it from the sources I provided". The LisaGraph disk of 1984 (a DiskCopy image, one 400K disk) came from the
collection the owner had named, into the build's software folder, and the build copied it onto the disk.

**Unchanged, it is already in colour, partly.** LisaGraph (APPS/APBG, Business Graphics) gives each series a colour
(red, blue, green, cyan, orange, magenta, yellow, black, cyan) and sets it with ForeColor before filling a bar, an area
or a pie slice with the series' pattern. Since section 69 an ink is shown in its colour, so on Aurora68 Apple's own
LisaGraph drew its bars as red dots on white: the pattern's set bits in the colour. On paper it was more. When it
prints, LisaGraph also sets the series' colour as the back colour, so the pattern's clear bits print in the colour
too: a bar is solid, and the fifth series, red dots on yellow, is orange. On the screen it leaves the back colour
white, since Apple's LisaGraf draws any back colour but white as black on a one-bit screen and would fill every bar
black.

**The patch** (`colour-graph`, rules `tools/lisa/edits/colour-graph.edits`, docs/30-lisa-patches.md section 9.10)
gives the screen the back colour the printer had, where that is safe: not for the Clipboard's picture, not for black
or white, only on Aurora68 with the colour plane offered and on, and only once LisaGraf has been seen to leave a
colour's bits clear. That last test is made the first time: LisaGraph erases a bitmap of 16 by 2 pixels of its own,
off the screen, in red, and looks at the bits. The library built with `--desktop` (section 69) leaves them clear;
Apple's sets them, and then nothing changes. The colour goes back to white the next time LisaGraph asks for white or
black, which it does after each fill. Pie slices needed one more line: the colour plane gives an arc's colour only to
the pixels the arc changes, so a slice's clear pixels kept white; on a colour screen each slice is now filled solid
first and then with its pattern, and every pixel of it changes while its colour is set. The screen's bits are Apple's
patterns in every case. On a real Lisa, on an emulator without the plane, with colour off or with Apple's library,
LisaGraph draws exactly as before.

**Building LisaGraph.** It is five units of its own (GRAF2D, TTL, BG1A, BG1, BG) linked with LCORBGLIB, the intrinsic
library it shares with LisaCalc. The cross compiler could not compile TTL against the LCORBGLIB the Office System
installs: like the Office's other libraries, that copy holds no interfaces, only code (the Workshop's copies of the
system libraries carry them; there is no Workshop copy of LCORBGLIB). With that file off the boot volume the compiler
takes a unit's interface from its own object, so `tools/lisa/lisa-graph.sh` compiles ten of LisaCalc's units first
(BGENV, MATMGR, PARSER, COMPUTE, STUBS and the assembly LCASM, FEGLOBALS, COMGR, TEEXEC, LCFEXEC, with three small
units of the OS as for the Desktop Manager), and links them as LCORBGLIB, an intrinsic library, with the Office's
INTRINSIC.LIB for its numbers. The release's link map puts the library's modules in 16 segments, and which module
went where gave 37 moves of the objects' own segments into them. Each of the 16 then had the length the map gives it.
(The Office's own LCORBGLIB is a later build: each segment a few hundred bytes longer. Only the interface of the one
built here is used; at run time LisaGraph uses the Office's library, as Apple's LisaGraph does.)

A first try linked LisaCalc's units into LisaGraph itself instead, as plain units. It linked, and LisaGraph said it
was "having technical difficulties displaying" its document: those units belong in the shared library, with their
globals and segments where the library has them.

Built without the rules, with BGLineSc merged into BGStacke (the release's link has it in one segment) and the
segments numbered in the release's order (modules of one RTS each, as `lisa-filer.sh` does), LisaGraph is the program
on the LisaGraph disk byte for byte: ten segments of ten. The whole build takes about thirteen seconds.

**Checked** in `lisarun` (1920x720, 128 MB, the library and the Desktop Manager built from source), with the
LisaGraph Examples folder's Getting Started torn off and opened:
- Apple's LisaGraph: the bars red dots on white, the legend's box the same.
- Ours: the bars and the legend's box solid red.
- A second series typed in: its bar and legend box blue. As a pie: four slices solid red, blue, green and cyan, the
  black-and-white screen (the `shot` beside the `cshot`) Apple's four patterns. As stacked bars: the first series
  orange (red on yellow, as on paper), the second blue. As an area graph: solid red over solid blue.
- The disk the one-command build made (`build-lisa-os.sh --desktop 1920x720,tall --ram 128 --compiler lpcc`, the
  new step "building LisaGraph from source, in colour") has our LisaGraph as `{T2}obj` and shows the same.
- Not tried: colour switched off while LisaGraph runs (lisarun has no switch for it; the patch reads register 30 at
  every fill), and a Lisa without the plane (`--stock` takes no larger memory or screen).

**For the Pi.** The disk must be built again, with LisaGraph's disk in the software folder; the kernel does not
change. Not yet tried on the Pi.

## 87. LisaDraw in colour, 17 December 2026

With LisaGraph done, the owner was asked: "LisaDraw is the next candidate: it keeps colours but sets black for the
screen. Shall I patch it the same way?" The answer: "Yes". The LisaDraw disk of 1984 came from the same collection
as LisaGraph's, into the build's software folder.

**Unchanged.** LisaDraw (APPS/APLD) keeps two colours for every object, a line colour (also a text's colour) and a
fill colour, chosen from eight in its Color menu ("Background Color", "Line/Pattern Color", then white, black,
yellow, green, red, magenta, blue, cyan). They are for the printer: when it prints, the routine that sets the pen
for an object sets them as the ink and the back colour, so the fill's pattern prints in the line colour on the fill
colour. On the screen it sets black on white. With "Show Background Colors" it shows each fill colour as a grey
pattern of the colour's initial in place of the fill pattern; with "Show Fill Patterns" (the default) it shows no
colour at all. Unlike LisaGraph's bars, nothing of LisaDraw came out in colour on Aurora68 before the patch.

**The patch** (`colour-draw`, rules `tools/lisa/edits/colour-draw.edits`, docs/30-lisa-patches.md section 9.11)
draws on the screen what the printer drew. ShowObj, the routine that draws an object for good, decides once for
each object, with the tests of LisaGraph's patch (Aurora68, the colour plane offered and on, and LisaGraf seen to
leave a colour's bits clear), and never while the Clipboard's picture is made or a page printed. Then the pen
routine sets the object's two colours as it does for the printer, and the fill is the object's own pattern in both
of the Color menu's modes. The outlines that follow the mouse while a shape is drawn or moved are drawn in XOR by
another routine and stay black. Three things had to be added to that:
- Ovals, rounded rectangles and arcs are drawn by LisaGraf's DrawArc, to which the plane gives an arc's colour only
  at the pixels the arc changes (section 86's pie slices). They are now filled twice on a colour screen, first with
  the pattern turned over: in the second fill every pixel changes. (LisaGraph's slices are filled solid first; the
  turned pattern also changes a pixel that was black before.)
- The first test moved a striped shape across the drawing and let go. The shape was right except where the pointer
  stood when the mouse was let go: there the colour screen showed the pointer's outline, in black and white, while
  the Lisa's own bits were right. It was the plane's rule for a moving mouse (section 60): a change the size of the
  pointer, made within a tenth of a second of the mouse moving, keeps the colours it had. An object that is not
  black on white is now drawn as Tetris draws its cells (section 62): the pointer hidden, register 28 written once
  the object's colours are set, the pointer shown again after. The ghost is gone.
- A text object's fill is drawn by the text unit, which chooses between the pattern and the initial in the same way;
  it takes the object's own pattern too.
The bits on the screen are those Apple's LisaDraw shows with "Show Fill Patterns", in either mode. On a real Lisa,
on an emulator without the plane, with colour off or with Apple's library, LisaDraw draws exactly as before.

**Building LisaDraw.** It is nineteen units of its own and one assembly file (APLD/68K), linked with the Workshop's
libraries alone, so `tools/lisa/lisa-draw.sh` is shorter than `lisa-graph.sh`: SYSCALL and PSYSCALL of the OS for
their interfaces, the nineteen units in the order of the release's own build file (APLD/EXEC), and the link in the
order of its link list. Built without the rules it is the program on the LisaDraw disk byte for byte, all sixteen
segments, with no merges and no ordering modules: the release's link map and the cross compiler's agree as they
are. The whole build takes about seven seconds. The changes make the blank segment 38 bytes longer (the two calls)
and Core 588 bytes longer; Core is 25,718 bytes, under the 32,767 a segment may have.

**Checked** in `lisarun` (1920x720, 128 MB, the library and the Desktop Manager built from source), with the
disk the one-command build made (the new step "building LisaDraw from source, in colour" put ours there as
`{T4}obj`) and the LisaDraw Examples folder's Getting Started torn off and opened:
- The example as it was: black and white, as before (none of its objects has a colour).
- A rectangle given a green fill: solid green, its frame black. An oval drawn and given cyan: solid cyan.
- A rounded rectangle with a striped fill, yellow fill colour and red line colour: red stripes on yellow. An arc with
  a dotted fill, magenta and blue: blue dots on magenta, its edge blue. A text typed and given red: red.
- The same with "Show Background Colors": the same colours. The black-and-white screen (`shot`) in every case:
  Apple's patterns, as Apple's LisaDraw shows them with "Show Fill Patterns".
- The document closed with the Lisa's power and opened again: the colours as they were. The arc's line colour
  changed to green: green dots and a green edge, nothing of the blue left. The striped shape dragged across the
  drawing: drawn in its new place with no colours left behind, and (after the second change above) none missing
  under the pointer.
- The example's two boxes, Eastern and Western, and its title took no colour: they are locked, and Apple's LisaDraw
  (put back on the same disk) leaves them as they were too.
- Not tried: colour switched off while LisaDraw runs, a Lisa without the plane, printing, and the Clipboard.

**For the Pi.** The disk must be built again, with LisaDraw's disk in the software folder; the kernel does not
change. Not yet tried on the Pi.

## 88. LisaCalc in colour, 17 December 2026

After LisaDraw the owner said: "LisaCalc next". The LisaCalc disk of 1984 came from the same collection as the
other two, into the build's software folder.

**Where LisaCalc draws.** LisaCalc (APPS/APLC) names no colour anywhere, and it does not draw its cells. The table
editor in the second system library, SYS2LIB, does, for LisaCalc and for LisaGraph's and LisaList's tables: its
routine `shoCell` erases a cell, asks the program for the cell's text (LisaCalc's matrix manager), and hands the
text to the field editor of SYS1LIB to draw. What a cell holds (a number, text, a formula) is the program's; the
table editor sees only the text shown. So the colour went into SYS2LIB, and it is the one a spreadsheet's user
knows: **a number below zero in red.**

**The patch** (`colour-calc`, rules `tools/lisa/edits/colour-calc.edits`, docs/30-lisa-patches.md section 9.12) is
four changes to `LIBTE/SHOCELL`. Before the field is drawn, its text is looked at: a negative number is text that
holds a digit, nothing but digits and the characters a number is shown with (space, `$ % , . + - ( ) E e`), and a
minus sign or an opening bracket before its first digit. Such a cell is drawn in red if the port is the screen's,
Aurora68 answers the probe, and the colour plane is offered (register 26 reads 256) and on (register 30 reads 1),
with the pointer hidden and register 28 written, as LisaDraw's objects are (section 87); then the ink is black again
and the pointer shown. Everything else, and everything on a real Lisa, on an emulator without the plane, with
colour off or with Apple's library, is drawn as before; printing is untouched. The two calls are a small
assembly file, `tools/lisa/lisacalc/a68te.text`, linked into the same segment.

**Building SYS2LIB.** Like SYS1LIB (section 38), the release has lost the exec files that built it, and keeps the
link map of Apple's build ("Linkmaps and Misc. 3.0", 16 objects in order, and in which of the library's eight
segments each routine went) and the exec file that assembled its three assembly files (BUILD/MAKE/ASYS2LIB).
`tools/lisa/lisalib.py` now takes `--library sys2lib` and reads those, as it reads SYS1LIB's three files. Three
things were new:
- The units test compile-time variables that SYS1LIB's units set in their interfaces (`fSymOK`, in UnitStd). The
  Workshop's compiler takes them from the intrinsic library; the cross compiler took them only from a unit's own
  object, and stopped ("Undefined compile-time variable"). The plan now compiles the 24 units of SYS1LIB these use
  first, for their interfaces only (they are not linked).
- LIBTE/LCUT ends with a line holding only the byte $FF, after its last `end.`. The Workshop's compiler stops reading
  at `end.`; the cross compiler read on and stopped at the byte. That line is left out for SYS2LIB (not in general:
  a rule of the Desktop Manager's patch is placed by such a line).
- The release keeps no map of the sources' segment names to the library's (for SYS1LIB the installer's link file
  had one). It is worked out: each module of the 16 objects is looked up in Apple's link map, and a segment name
  goes where its modules went. The twelve names agree without exception: TEopen2 to TEcold, TEscrol to TESCROLL,
  TEwork2 to TEwork1, the rest to themselves.
The 40 units and 3 assembly files compile in about six seconds and link as an intrinsic library with the cross
linker (`-i`, the Office System's INTRINSIC.LIB for the unit and segment numbers). Built without the patch, six of
the eight segments are, byte for byte, the code of SYS2LIB on the Office System's disks; TEcold (32 bytes, a check
in the routine that writes a table to the Clipboard) and openclos (four bytes, and a routine's debugging name)
differ: the disks' library was built from slightly later source than the release's. TEwork1, where `shoCell` is, is
the same.

**Putting it on the disk.** Two properties of an intrinsic library decided how:
- Programs reach its routines through a jump vector at the start of each segment, one entry for each routine, in
  the order of the routines' names, and they were linked against those places. The two calls are named from Z
  (`ZA68TeTh`, `ZA68TeCa`), so their entries come after TEwork1's last (VISRGOFV); the build checks that the 90
  entries before them are those of the plain build, in order.
- The segments call each other's routines at their addresses, not through the vector: the patch makes TEwork1 342
  bytes longer, and the calls into it from TEcold and TESCROLL change with it. A first try that took TEwork1 alone
  from the build would have left Apple's TEcold and TESCROLL calling the old places.
So `tools/lisa/lisa-sys2lib.sh` builds the library twice, without and with the patch (fifteen seconds), and
`lisalib.py relink` makes the disk's library from the disk's own: TEwork1 and TESCROLL from the build with the patch
(both are Apple's byte for byte without it), Apple's TEcold with its 23 calls into TEwork1 moved to the new places
(accepted only because the same move turns our plain TEcold into our patched TEcold exactly, and moves 23 calls in
both), and the other five segments Apple's. Then the library directory, INTRINSIC.LIB, which tells the loader where
each segment lies in its file and how long it is, is changed as the Workshop's IUManager changes it
(`lisalib.py iuinstall`): IUManager's run in section 38 changed only those fields, and the host-side step gives,
from the same two inputs, IUManager's directory for SYS1LIB byte for byte. `build-lisa-os.sh` puts both files on
the disk with `--desktop`, the cross compiler and the colour Desktop Manager (the new step "building the second
system library (the table editor) from source, in colour").

**Checked** in `lisarun` (1920x720, 128 MB, both libraries and the Desktop Manager built from source), with the disk
the one-command build made (8 minutes 30, LisaCalc, LisaDraw and LisaGraph copied in one start). The Office System
started and LisaCalc Paper was torn off and opened:
- Typed in column A and B: 100, -42, -7.25, 3.5, -0.5, .001: the negative ones red, the others black. Text
  ("Net-loss", and "=A2*2" and "+A1*-1", which LisaCalc took as text) black. "(5)" typed as text is red too: the
  table editor cannot tell a number shown in brackets from text that looks like one.
- Formulas typed in the formula line: D1 = A2*2 showed -84 in red, D2 = A1+A2+A3 showed 50.75 in black. Then A2
  changed to 42 and A1 to -100: A2 and D1 (now 84) black with nothing of the red left, A1 and D2 (-65.25) red.
- The selected cell is inverted as before (white on black). The black-and-white screen (`shot`) in every case is the
  Lisa's own, as Apple's library draws it.
- Not tried: colour switched off while LisaCalc runs, a Lisa without the plane, printing, LisaGraph's and LisaList's
  tables, scrolling a sheet with red cells.

**For the Pi.** The disk must be built again, with LisaCalc's disk in the software folder (the library is changed
for every build with `--desktop` and the cross compiler, LisaCalc or not); the kernel does not change. Not yet tried
on the Pi.

## 89. LisaList and LisaWrite in colour, 17 December 2026

Asked whether LisaList should be next, the owner said: "Yes and Lisa write". The LisaList disk and the two LisaWrite
disks of 1984 came from the same collection as the others, each into the build's software folder.

**LisaList needs nothing of its own.** Its table is SYS2LIB's table editor, the one LisaCalc's cells are drawn by, so
the red of section 88 is already there. One thing was found in trying it: the example's money column (Getting Started,
"Sales Last Qtr") has the format `$999,999`, and LisaList refuses a minus sign in it ("Sign not allowed. Format is:
$999,999"). With the column's format changed to `-$999,999` (List, What Order & Format?), "-500" and "-1234" are
shown as "-$ 500" and "-$ 1,234" in red, the other amounts black. A list's user who wants red must give the column a
format that allows a sign.

**LisaWrite cannot be built from the release.** Its spelling checker's unit uses three units whose sources are not
in the release (only two of the checker's files are), so it does not compile, and a program calls between its
segments through a jump table fixed at its link: a segment cannot be rebuilt alone. What LisaWrite has of colour is
pictures: a LisaDraw drawing pasted into it keeps its colours as picture comments 108 and 109 (a long colour each, for
the ink and the paper), which LisaDraw writes only when it makes the Clipboard's picture. LisaWrite honours them with
a comment routine of its own, which it installs only while printing; on the screen LisaGraf's `StdComment` gets them,
and Apple's ignores every comment. So the colour went into the library, beside the rest of `colour-lib`:
`LIBQD/PICTURES`, before line 35, at the start of `StdComment`. While a picture is played back (not recorded), a
comment 108 or 109 of four bytes with its data sets the port's ink or paper to the colour, if the port draws on the
screen, Aurora68 answers the probe and the colour plane is offered (register 26 reads 256) and on (register 30 reads
1). DrawPicture keeps the port as it found it and starts with black on white, so the colours last only while the
picture is drawn. Every program that draws a picture with these comments gets them; on a real Lisa, without the
plane, with colour off or with Apple's library, the comments are ignored as before. Printing is untouched.

**A whole oval in colour.** Shown in LisaWrite, the yellow oval of a pasted drawing was yellow only where its pattern
had black bits: the board gives an arc's pair only to the pixels the drawing changes (section 69), and a fill over
white paper leaves the white pixels as they were. LisaGraph's pie (section 86) and LisaDraw (section 87) had each
worked round this in their own code by drawing a shape twice; LisaWrite cannot be changed. The board and the library
now do it for everyone:
- `colourDrawBegin` (`lisa_board.c`) answers 2 instead of 1 for an arc drawn with a pattern in a copy mode (mode 8,
  `patCopy`) when the colour matters: the pair given is not black on white, or some pixel under the clip on the screen
  has a pair that is not (`colourAnyPair`), which the plain fill would leave behind.
- The library's DrawArc hook, answered 2, draws the shape once with the pattern turned over (the mode with bit 2 set,
  `notPatCopy`), writes register 30 with phase 3 ("again": the board takes a new picture of the pixels under the
  shape), and draws it as asked. Every pixel of the shape changes between the two pictures and takes the pair. A
  board that answers only 1 (any before this) gets one drawing, as before; XOR modes and plain black on white are drawn
  once.
- `tools/lisa/drawtest.c` checks it (134 checks): plain over plain is 1, a pair over yellow is 2 and phase 3 colours
  every pixel of a diamond-shaped stand-in for the arc and none around it, phase 3 with nothing begun is refused, a
  plain pair over a red window is 2, XOR is 1.

**Copying the software.** The build at first copied neither program (the one-start copier of section 75):
- LisaList's disk and LisaWrite's first disk open their window by themselves when inserted (their saved desktop
  records the window open); the copier's double-click then closed it. `lisasoft.py` reads the disk's saved desktop
  and does not double-click such a disk.
- LisaWrite's window was too small to hold the copies of its icons beside them. The copier now makes such a window
  larger, by its size box, enough for the copies, as long as the window stays on the screen and leaves the ProFile's
  icon uncovered (a first try covered it).
With both, a build copies the five programs in one start (9 minutes, LisaWrite's dictionary from its second disk).

**Checked** in `lisarun` (1920x720, 128 MB, the one-command build):
- LisaList: the example's money column as above, red where below zero.
- LisaWrite: in LisaDraw a yellow oval with a red frame, a cyan rectangle and a magenta rounded rectangle, Select All,
  Copy; LisaWrite Paper torn off and opened, Paste: the three shapes in their colours. Counted in the oval's box: 10,996
  yellow pixels, 402 red (the frame), the rest white outside the oval and the frame's black corners. The
  black-and-white screen is Apple's drawing in both.
- LisaGraph's example as a pie: every slice whole in its colour, its patterns right on the black-and-white screen.
- `drawtest` 134 checks, `colourtest` 253, `desktest` 113, all passed; `lisapatch.py check --src`: 21 patches, 68
  scripts.
- Not tried: colour switched off, a Lisa without the plane, printing, a LisaWrite document saved and opened again.

**For the Pi.** The kernel changes (the board's answer 2 and phase 3), and the disk must be built again with
LisaList's disk and both LisaWrite disks in the software folder. Not yet tried on the Pi.

## 90. The applications with colour off and on a Lisa without Aurora68, 17 December 2026

The owner: "Check apps behave with colour off and work on a standard black and white Lisa". Every colour change of
sections 69 and 86 to 89 asks first: the probe (a Lisa without Aurora68 does not answer it), then whether the plane is
offered (register 26 reads 256) and, before it draws anything in colour, whether it is on (register 30, which reads 1
only while the plane is offered and not switched off). Three states were tried against the colour one:
- **switched off**, as the Aurora68 tool switches it: the probe answers, the plane is offered, register 30 reads 0;
- **no plane**, as the Pi's `lisa.colour=off`: the probe answers, register 26 reads 0;
- **no Aurora68**, a Lisa as Apple made it (`lisarun --stock`: no probe, no information call, a 68000 with 2 MB and
  the 720 by 364 screen), with a disk built for one.

`lisarun --colour on|off|none` (new) starts the Lisa with the plane on, switched off, or not offered.

**Colour off and no plane.** The disk of section 89 (128 MB, 1920 by 720) with the same four scripts in each state:
LisaGraph's example made a pie; LisaCalc's cells 100, -42, -7.25, 3.5 and two formulas; a yellow oval with a red
frame, a cyan rectangle and a magenta rounded rectangle in LisaDraw, copied and pasted into LisaWrite Paper;
LisaList's example with its money column formatted to take a sign. In both states not one pixel of the five screens
had a colour (against 123 to 74,241 with colour on), and the black-and-white screens were the same, pixel for pixel,
as with colour on and as each other: the colour is only ever in the plane, and the Lisa's own screen is Apple's
drawing in every state. The one difference, 19 pixels in LisaWrite, was its blinking caret. Each run had the same
count of bus errors (the Lisa's memory probes) as its colour run.

**A Lisa without Aurora68.** `build-lisa-os.sh --disk 10 --desktop 1920x720,tall` and no `--ram` builds for a 68000
with 2 MB, a 10 MB ProFile, and still with every colour patch (they are taken with `--desktop` and the cross
compiler): 9 minutes 18, the five applications copied and opened in one start. In `lisarun --stock` the Office System
started, the tools' icons plain black and white, and the four scripts ran as on the larger machine: the pie in its
patterns, LisaCalc's -42 and -84 black, LisaDraw's three shapes, the same three pasted into LisaWrite, LisaList's "-$
500" and "-$ 1,234" black. No colour, no error, and the same bus-error counts.

**Not tried:** colour switched off and on again while an application is open (the plane is then cleared and what is
drawn from then on is in colour, lisa_board.h level 11; the script has no way to write the register), printing, and
a real Lisa: what a real one adds to `--stock` is its own timing and its own ProFile.

## 91. A FujiNet on Serial B, in software, 15 December 2026

### 91.1 What was asked

The owner: on the Pi 3 the Office System's applications run well, but the newer FujiNet programs do not: Lisa
Store says "Looking for the FujiNet...", and LisaFuji and Tim O'Connor's other tools find nothing on Serial B.
They work on LisaEm (the owner's `fuji-media` fork) and on a LisaFPGA with a LisaNet board. The Lisa Mini should
need neither a board in its case nor a second computer, so the FujiNet is software on the Pi: the FujiBus
responder from that LisaEm fork, Riptide's TCP/IP and an HTTPS client in the card's program (`lisa-net.a68`,
section 33; GPL-2.0, outside the kernel as before), and the `M:` device putting a downloaded diskette straight
into the Sony drive. Unmodified Lisa programs; nothing slower while no program talks on Serial B.

### 91.2 How it works

- **The card's side** (Riptide, its docs/LISA.md): `src/lisa/fujibus.c` is the responder (the `N:` network
  device, the clock, `M:`), `fuji_http.c` an HTTP and HTTPS client with BearSSL 0.6 (TLS 1.2, trust anchors
  built in from a CA bundle, no private addresses), `fuji_card.c` the glue. The card answers in the turns the
  kernel already gives the host's own card (section 53.2); it starts with the Lisa's first byte on Serial B, as
  LisaTCP's call starts it, so a Lisa whose programs never use Serial B never runs it. That first byte starts
  it at once, inside the SCC write: a stall of a moment, once. Its first request waits up to 10 s for DHCP to
  have given a name server (Lisa Store asks for its catalog about a second after it opens the port).
- **The block.** `struct lisacard_serial` in `lisacard.h` (the same file in both repositories) rides in the
  extension of LisaTCP's version-3 block: a header of 32 bytes, 512 bytes each way a turn, and 2048 for a piece
  of a diskette image. The kernel offers what waits for the card and the room it has for the answer; the card
  says how much it took (`to_card_taken`; the rest is offered again) and gives at most that room
  (`to_lisa_len`). The kernel sets those two to 0 before each turn and keeps the card's `M:` fields from turn
  to turn. `M:` operations go one at a time (`media_seq`, `media_ack`): BEGIN, DATA..., END, EJECT, STATUS,
  each answered with an `LISACARD_MEDIA_*` code, so that the kernel needs nothing of the GPL side's.
- **The board** (`lisa_board.c`, `lisaSerialTick`): what the Lisa sends on channel B goes into a ring of 4 KB
  for the card (channel A stays the host's), the card's answer into a ring of 8 KB for the Lisa, and that ring
  goes into the SCC's receiver at the rate the Lisa has programmed (17 December 2026; it was a fixed 9600
  baud): a character's time is worked out from channel B (`lisaSccCharUs`): the baud rate generator on
  (WR14 bit 0) and clocking the receiver and transmitter (WR11), its source (WR14 bit 1: RTxC's 3.6864 MHz
  oscillator, or PCLK, the CPU clock), the time constant (WR12, WR13), the clock mode (WR4: x1, x16, x32, x64),
  and a start bit, the WR3 bits, parity and the stop bits of WR4; the rate is clock / (2 × (TC + 2) × mode). Lisa
  OS (`source-rs232`, device control 5) sets x16, one stop bit, 8 bits, the generator from the oscillator, and
  TC = 115200 / baud - 2: it opens the port at 1200 baud, Lisa Store then sets 19200 (TC 4, 521 µs a character)
  and LisaFuji 9600 (TC 10, 1,042 µs). A port not set up that way yet (no generator, a clock from elsewhere,
  synchronous mode) or a rate outside 300 to 57,600 baud is paced at 9600 baud, 1,042 µs, as it always was.
  The k-th byte of a run comes no sooner than k character times after the first, as many as are due at each
  look (the Pi looks each millisecond: at 19200 baud two a look), never into a full FIFO. The one exception: what
  a stall (a full FIFO, a host that did not look) has made due is capped at the FIFO's three characters, so up to 3
  may arrive in one look. The rate is logged when it changes, at most once a second, as `lisa: FujiNet: Serial B
  paced at N baud, as the Lisa set it (M us a character)` (or `... N baud: the Lisa has set no rate for it`);
  lisarun prints it with `--log`, and the Pi, which sets no log hook for the board, does not show it. The bytes the
  Lisa sends are still taken at once, as before. lisarun's `--fujinet` steps the Lisa's time by one character at
  the computed time. The card is given a turn at once while it is taking what waits
  for it or says it has more to do; otherwise every 10 ms. Bytes for a Lisa whose receiver is off are lost, as
  on a wire.
- **`M:` diskettes in memory only.** An image of at most 1 MB is collected in a buffer of the kernel's
  (`media_mem`), checked as a DiskCopy 4.2 image the Sony can take (its sizes in 64 bits, within what came) and
  put into the drive, writable; nothing is written to the card, so what the Lisa writes to it is lost when it
  is ejected or the Lisa restarts. A MOUNT needs an empty drive: with the card's own floppies in rotation
  (`lisa.floppy=`), eject that floppy first and mount within about two seconds, before the rotation puts the
  next one in. Once an `M:` diskette has been ejected, no floppy of the card's goes in by itself until the next
  start (the remote control's still does).
- **Options.** On the Pi `lisa.serialb=fujinet|wire|fast|off`: the FujiNet by default when `lisa-net.a68` is on
  the card (and `lisa.net` is not off) and `lisa.native` is not off; `wire` is `fujinet`; `fast` is the FujiNet
  with its bytes as fast as the Lisa takes them (below); `off` leaves Serial B as before; anything else is said once
  in the boot log and taken as not given. SLIP on Serial B (section 56) wants `lisa.serialb=off`. The boot log says
  `[LISA] Serial B: FujiNet (lisa-net.a68)` (with `, fast (lisa.serialb=fast: ...)` after it in fast mode) or
  `[LISA] Serial B: off`, and the heartbeat counts the bytes each way, those lost and the diskettes mounted.
  The card's clock is UTC from the kernel's network time (section 55). lisarun's `--fujinet` (with `--card`;
  not with `--serial-b`) does the same on a PC, with the PC's clock.
- **`lisa.serialb=fast`** (16 December 2026; the owner: "I think it will make the experience on my emulation
  machines better"). Opt-in, for emulation only: a FujiNet on a real cable cannot beat the baud rate, so a program
  that is quick this way can still be slow on a real Lisa. The Lisa's rate is not kept; `lisaRun` itself puts the
  ring's bytes into channel B's receiver (`serialFast`, at each step of its loop, `nextEvent` ending a step when the
  next byte is due), one at a time, each at least `LISA_SERIALB_FAST_CPU` (1,000) of the CPU's cycles after the
  last (machine time scaled by the speed: at `lisa.speed=` 4 a quarter as long), never into a full FIFO, never while
  the receiver is off (the tick still empties the ring then, as on a wire), and never while the Lisa holds DTR off
  (WR5 bit 7, Lisa OS's receive handshake: it drops DTR when its type-ahead buffer reaches its high mark); a byte that
  cannot go in waits, so nothing is lost. `lisaSerialTick` does the rest of its work but paces nothing and logs no
  rate. The bytes the Lisa sends were never paced and still are not. Why that gap: Lisa OS's receive interrupt
  (`source-rsASM`, RECV / `@50`) reads RR0 after each character and, while bit 0 says another is there, reads it in
  the same interrupt (REREAD, with SR at $2600), so several characters an interrupt are handled; the SCC here never
  sets RR1's error bits and a full FIFO is never overrun, so the special-condition path (INERR) is not reached. No
  gap at all is therefore correct, but then the driver never leaves its level-6 loop until an answer has all come,
  and the Lisa's other interrupts (the COPS's keys and mouse, the retrace, the clock's timer) wait for it. Measured in
  lisarun with Lisa Store's catalog at `--speed 4`: with a gap of 16 cycles the Lisa took 19 to 20 bytes a
  millisecond, about 1,040 of the CPU's cycles a byte, the FIFO found full 67,413 times; with 1,000 the same 19 to
  20 bytes a millisecond, full 1,421 times; with 1,500, 13 to 14 a millisecond. So 1,000 is as fast as no gap and
  lets the driver out between bytes nearly always: about 4,900 bytes a second at the Lisa's own speed (2.5 times
  19200 baud, 5 times 9600), about 19,500 at `--speed 4`. DTR was never dropped in those runs (Lisa Store and
  LisaFuji open Serial B with WR5 $E8 and keep it). The card's turns: the Pi looks at the card after every 1 ms slice
  (`lisaCardIdle`) and turns it at once when the Lisa has sent it something or it said MORE while taking data,
  otherwise every 10 ms (`LISA_LTCP_EVERY_MS`); each FujiBus request is answered in the turn that takes it, so a
  request waits at most a millisecond while its answer takes 13 ms (`--speed 4`) to 50 ms to come in: not the
  bottleneck, and left as it is. lisarun: `--serialb fast` (`--serialb wire` is `--fujinet`) runs the Lisa in steps
  of a millisecond of its time with a look at the card after each, as the Pi; lisarun's looks go by the wall clock,
  so its every-10-ms turns are the wall's.
  **DTR:** fast mode holds the bytes while the Lisa has DTR off. Lisa OS keeps it on except at its type-ahead
  buffer's high mark, but a program that drives the SCC itself and never raises DTR receives nothing in fast mode:
  use `lisa.serialb=wire` (which ignores DTR) for it. When bytes have waited a second with the receiver on and DTR
  off, the board says so once in its log (`lisa: FujiNet: lisa.serialb=fast holds N bytes for the Lisa while it
  keeps DTR off ...`; lisarun `--log`, not shown on the Pi, which sets no log hook for the board; told again only
  after DTR has come on).
- **Lagoon** (section 51), or any tool that loads the card itself, stops the FujiNet while it holds the card:
  Serial B's bytes are lost meanwhile, and the next byte after the tool lets go starts the host's card again.

### 91.3 What was run

- `serialtest` (new, 133 checks since 17 December 2026: the rate the Lisa programs, 9600 and 19200 with Lisa OS's
  time constants, each about its character time and 19200 twice as fast, unprogrammed and absurd values at 9600,
  stop bits, parity, PCLK, a look each millisecond, a stall, the log; before, 107): bytes both ways through a
  stand-in card, the 9600 baud pace and the FIFO, a card that takes a byte a turn, a Lisa that does not read, `M:` mounts and every refusal, a hostile card
  (counts past what it was given, image headers whose sizes wrap), a tool taking the card, the switch off, and
  since the final review a receiver switched off with an answer on the way and a card that never takes, both
  without hurried turns. `cardtest`, `sonytest`, `desktest`, `datetest`, `profiletest`, `scripttest`,
  `colourtest` pass, and the Pi kernel builds.
- Riptide's `make -f Makefile.lisa check`: the responder's tests (`t_fujibus`, `t_fujibus_media`), the HTTPS
  client against a test server on a TAP (`fuji_http_run.sh`, 28 requests), and the card's FujiNet through the
  block alone with a stand-in kernel (`fuji_run.sh`: `N:` with 3 bytes of room a turn, more bytes than the card
  can hold, an 800 KB mount, refusals, the switch off mid-mount).
- `tools/lisa/fujinet-check.sh`, from end to end in lisarun (the Office System built here at 1024x768, LisaFuji
  and Lisa Store installed, Riptide's card as a process on a TAP): LisaFuji's tests 1 to 3 PASS; Lisa Store
  showed 14 programs from the live feed at `https://lisa-feed.wottle.com` with the card's own anchors; with
  `--local` (a copy of the feed over HTTPS from the PC, a test CA) 3 programs. By hand, 1000 Miles mounted
  through `M:`. On 17 December 2026, with the rate the Lisa programs: Lisa Store set 19200 baud and LisaFuji
  9600 (lisarun `--log`), LisaFuji 3 of 3 PASS and the same catalog (1,438 bytes) fetched, the status-line crop
  of Lisa Store the one known mismatch; the logs carry no wall times, so no catalog time is compared. The
  first runs found that Lisa Store asks for its catalog before the card has its
  DHCP answer (the 10 s wait above).
- `lisa.serialb=fast`, 16 December 2026. `serialtest` (174 checks; 36 new): 4,000 bytes at Lisa Store's 19200 baud
  setting all in order, never past the FIFO, in less than half of 19200's time, no two closer than the gap; a Lisa
  that does not read (3 in, the rest waits) then reads at irregular times (pauses of up to 5 ms, 1 to 3 bytes at a
  time); 12,000 bytes through the 8 KB ring read that way, all in order and none lost; the receiver off (nothing put
  in, the ring emptied by the tick and counted lost); DTR off (nothing put in until it is on, then all of it; told once in the log after a second, not again); wire
  mode ignores DTR (400 bytes at 19200 paced in with DTR off); a
  68000 at four times the Lisa's speed (a quarter of the gap); and back to the wire's pace (lisaRun alone puts
  nothing in, 400 bytes at 19200 paced as before). The other board tests pass and the Pi kernel builds with no new
  warning. `fujinet-check.sh` with `SERIALB=fast` and `SERIALB=wire` (lisarun's `--serialb`), live feed,
  `--speed 4`: LisaFuji 3 of 3 PASS both ways; Lisa Store's list from the catalog both ways, the same screen and the
  same bytes (FNV-1a `24661f35` of the 3,409 put into the receiver, in both; 354 from the Lisa); the time bytes
  waited for the Lisa, in its own time: Lisa Store's session 1.771 s at 19200 baud, 0.186 s fast (9.5 times);
  LisaFuji's 1,211 bytes 1.259 s at 9600 baud, 0.064 s fast (19.7 times). The status-line crop of Lisa Store is the
  known mismatch both ways (it now says "Lisa Store 1.3 is available").
- On the owner's Raspberry Pi 3 over WiFi, 15 December 2026: the boot log's `[LISA] Serial B: FujiNet
  (lisa-net.a68)`, LisaFuji's three tests PASS, Lisa Store's catalog, and a game's diskette mounted through
  `M:`.
- The final review (16 December 2026) found that bytes left waiting kept the card turning every 1 ms for ever
  (a program quit in the middle of an answer, or a card's program without the FujiNet); now fixed on both sides
  (above). Riptide's `Makefile.lisa` has `FUJI=0` for a card without the FujiNet; with such a card set
  `lisa.serialb=off`.

### 91.4 Not run

- The changes of 16 December on a Pi (the receiver rule, the card's turns, TLS 1.2 only, the network time
  read as one, `lisa.serialb=fast`): built and tested on the PC only. A large download over Serial B (an
  application of Lisa Store's) in fast mode.
- Lisa Store's applications dragged from a mounted diskette to the ProFile on the Pi; Serial A; a hardware
  FujiNet beside this one. LisaFuji's test 2 shows the responder's stand-in adapter (127.0.0.1, `lisaem-host`),
  as on LisaEm.
