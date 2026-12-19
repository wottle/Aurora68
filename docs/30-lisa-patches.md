<!-- SPDX-License-Identifier: MPL-2.0 -->
# 30. Lisa OS: every patch, a real Lisa, the biggest disk and the compilers

*14 December 2026.* With five changes to Lisa OS built and a system library made from source (docs/28,
sections 37 and 38), the owner wrote four things in one message: "Would be good if people could use our
build on a real Lisa. So we need to consider that all apps or OS patches could be using real hardware";
"Can we also ensure that our os patches are xdelta or diff patches that anyone can use for builds.
Obviously our system needs to use them and keep working the way it does against the original source code.
Ensure you are documenting all the patches and how things like 030, memory enhancements work"; "Is there
source for the Pascal compiler? Wondering if this could become native Linux, OSX app?"; and "What's the
largest profile disk that could be supported?" This note is the answer to all four and the reference for
the patches. Like docs/29 it quotes nothing of Apple's source: files, routines and line numbers are named
so that a reader with their own copy can look.

## 1. The patches as files anyone can apply

Aurora68's changes to the source were edit rules from the first (`tools/lisa/edits/*.edits`, read by
`tools/lisa/lisaedit.py`): for each change the file, a line number, how many lines go, a hash of those
lines, and the new lines, which are ours. Only Aurora68's build could read them.

What was asked for, a `diff -u` or an xdelta, cannot be given out. A unified diff holds the lines it
removes and three lines around every change, and those are Apple's; the release's licence (docs/29,
section 1) lets its holder change the source but not pass any of it on. A binary delta of the built system
holds Apple's code compiled. The one common patch format with only new lines in it is the oldest, `diff -e`,
an ed script: line numbers and the new text. `ed`, `patch -e` and `ex` apply it.

So each rule file is now also kept as ed scripts, in `tools/lisa/patches/NAME/`, one script for each source
file it changes, with a list (`FILES`) giving for each the release's file, its line count and its SHA-256.
There are 37 scripts in ten patches (48 in thirteen since `bigdisk`, `desktop` and `desktop-lib`, and 51 in
fifteen since `filer` and `desktop-filer` of 15 December, and 59 in seventeen on 16 December, the last
one `desktop-lib`'s `HWINTL`, and 68 in twenty-one on 17 December, the last `colour-lib`'s `PICTURES`).
`tools/lisa/patches/README.md` says how to apply them by hand and with
`tools/lisa/lisapatch.py`, which also merges several patches that touch one file (each script counts lines
in the unchanged file, so two cannot simply be run one after the other) and makes an ordinary `diff -u`
from the owner's own copy of the release, for the owner's own use.

"Our system needs to use them": the build's own routine for changing a file (`lisaedit.apply`) now writes
the ed script for the file and runs it, with its own small reader of ed's `a`, `c` and `d` commands. The
rules stay the hand-written form, because they carry the hashes that stop a change landing on the wrong
lines and the comments that say why; the scripts are made from them (`lisapatch.py export`), and
`build-lisa-os.sh` stops before its first step if the two differ (`lisapatch.py check`).

What was checked that day: the source the build prepares was compared, file for file, before and after the
change for six combinations of patches, and was identical; all 37 scripts, run on the release's files
through lisapatch.py's reader and through `ex` (vim), give byte for byte what the build makes; the `diff -u`
goes through `patch`. The machine had no `ed`, so `ed` itself and `patch -e` were not run. And the
one-command build was run from its first step with the scripts doing the changing, on the 68000 with the
`years-from`, `osversion` and `release` patches, to an Office System that started (docs/28, section 39.1).

## 2. The patches at a glance

| Patch | Files | Changes | Needs of the machine | A real Lisa |
|---|---|---|---|---|
| `release` | DRIVERDEFS, PASCALDEFS | 4 | nothing | fit |
| `years` | LIBHW/TIMERS, SOURCE/CLOCK | 5 | nothing | fit |
| `years-from` | the same two | 7 | nothing | fit |
| `osversion` | STARTUP | 1 | nothing | fit |
| `clock` | APCL/CLOCK | 1 | nothing | fit |
| `clock-years` | APCL/CLOCK | 3 | nothing | fit |
| `clock-from` | APCL/CLOCK | 3 | nothing | fit |
| `cpu020` | EXCEPASM, LOAD, MOVER, NMIHANDLER, PROCASM, STARASM1, STARASM3 | 19 | a 68020 or 68030, and help with Apple's boot loader | not as it is (section 4) |
| `mem` | LOAD1, MM4, MMPRIM, MMPRIM2, PASCALDEFS, STARASM1, STARTUP | 8 | Aurora68's wide mode | no: stops with a system error |
| `mem128` | DS3, LOAD1, MM0 to MM4, MMASM, MMPRIM, MMPRIM2, PASCALDEFS, STARASM1, STARTUP | 50 | Aurora68's wide mode | no: the same |
| `bigdisk` | SOURCE/PROFILE | 1 | nothing (it matters with a drive that reports more than 30,000 blocks) | fit (section 8) |
| `desktop` | STARASM2, STARTUP, LIBHW/DRIVERS, MACHINE, CURSOR, MOUSE | 25 | nothing; a larger screen only where Aurora68 offers one | fit: it does nothing there (section 9) |
| `desktop-lib` | LIBQD/GRAFASM, LIBWM/MENUS, FOLDERS, LIBAM/ALERTMGR, LIBHW/HWINTL: the first system library, not the kernel | 19 | nothing | fit (section 9) |
| `filer` | APDM/DESK: the Office System's Desktop Manager, not the kernel | 1 | nothing | fit (section 9.8) |
| `desktop-filer` | APDM/GLOBALS, DESK2: the same program | 4 | nothing | fit (section 9.8) |
| `shut-down` | APDM/DESK, DESK2: the same program | 4 | nothing | fit (section 9.9) |
| `colour-graph` | APBG/TTL, BG1: LisaGraph, an application | 4 | nothing; colour only where Aurora68 offers it | fit: it does nothing there (section 9.10) |
| `colour-draw` | APLD/HDR, DRW, TXT: LisaDraw, an application | 12 | nothing; colour only where Aurora68 offers it | fit: it does nothing there (section 9.11) |
| `colour-calc` | LIBTE/SHOCELL: the second system library (SYS2LIB), not the kernel | 4 | nothing; colour only where Aurora68 offers it | fit: it does nothing there (section 9.12) |

"Fit" means that the patch changes software only and asks nothing of the hardware that a Lisa 2/5 does
not have. It does not mean tried: nothing in this project has run on a real Lisa (section 7).

Which ones a build takes: `release` unless `--switches source`; `years`, or `years-from` and `clock-from`
with `--years YYYY`, or neither with `--years stand-in`; `clock` and `clock-years` for the Office System's
Clock; `osversion` with `--osversion`; `cpu020` with `--cpu 68020` or `68030`; `mem` with `--ram 3` to
`15` and `mem128` with `--ram 16` to `128`; `bigdisk` with `--bigdisk`, or with `--disk 16` to `127`,
which needs it; `desktop`, `desktop-lib`, `filer`, `desktop-filer` and `shut-down` with `--desktop` (and
`filer` and `shut-down` with `--filer colour`); `colour-graph` with `--desktop` and the cross compiler, when
LisaGraph is among the applications copied onto the disk, and `colour-draw` the same way for LisaDraw;
`colour-calc` with `--desktop` and the cross compiler, with `--filer colour` (the default).

## 3. The small ones

**release.** The release's two files of build switches, one for the Pascal units and one for the
assembler's, have the performance measurements and the Twiggy drive's driver switched on. The kernels on
Apple's Office System and Workshop 3.0 disks were built with both off; each switch adds routines and so
entries to the kernel's jump table, and with them the Office System's desktop came up without its menu
bar (docs/28, section 22). Four lines set the two switches as Apple shipped them.

**years.** The clock chip (the COPS) keeps four bits of the year, the year less 1980 in sixteens, and Lisa
OS read them as 1980 to 1995. The patch reads the same bits as 2021 to 2036, in the one routine of the
low-level drivers that both the file system's time stamps and the kernel's clock calls go through, and has
the kernel's clock call take those years (and 1921 to 1936 as standing for them, since the Workshop asks
for a year of two digits). A
real Lisa's clock chip keeps the same four bits, so nothing of the machine is assumed. The same patch
mends a fault of Apple's in turning a time stamp back into a date, which gave the 31 December of every
leap year as a day in the wrong year (docs/28, section 37.3): one line of ours for two of the release's.

**years-from.** The same with the first of the sixteen years filled in by the build (`@FIRST@` and four
more words), for the years after 2036. A system built so counts its time stamps from 1929 in place of
1901, which has the same calendar, so they last to 2065; the price is that dates written by a system that
counts from 1901 read 28 years late (docs/28, section 37.4).

**osversion.** One line of the kernel's start-up unit holds the version as a number and as text; the patch
writes both from the build's `--osversion A.B.C`.

**clock, clock-years, clock-from.** The Office System's Clock is the one application built from source.
`clock` changes how it names the units it uses, so that the Workshop as its disks install it can compile
it; `clock-years` makes its year field take 21 to 36 and hand the kernel a year of this century;
`clock-from` is the same for the years a `--years YYYY` build is for.

## 4. How the 68020 and 68030 kernel works (`cpu020`)

Lisa OS was written for the 68000, and two things in it stop on a later processor.

**The exception frames.** When a 68000 takes a trap or an interrupt it puts three words on the supervisor
stack: the status register and the return address. A 68010 and everything after it puts a fourth, the
format word, and for a bus or address error a 68020 stacks 16 or 46 words where the 68000 stacks seven.
Lisa OS builds and takes apart such frames by hand in many places, counting three words. The patch gives
each of them the format word:

- the scheduler, where it loads a process's registers and returns into it, where it saves them on a trap,
  and where it comes back from an exception handler (`PROCASM`: SETREGS, SCHDTRAP, NILSETUP, FROMHDLR). A
  frame of format 2, which a zero divide, CHK, TRAPV and trace make, has the instruction's address after
  the format word, and that is carried too;
- the frames the exception code makes up to get back into a program (`EXCEPASM`: LAUNCHDL and the way out
  of a handler);
- the two trap 7 handlers, which set the status register for kernel code that asks (`MOVER`, `STARASM1`);
- the debugger's entry (`NMIHANDLER`), from user and from supervisor state;
- the probe for a card in a slot, which takes a bus error on purpose and has to throw the 68020's long
  frame away (`STARASM3`).

**A bus error, which is how Lisa OS pages.** A program that touches a code segment that is not in memory,
or grows its stack, takes a bus error, and the handler brings the segment in or lengthens the stack and
runs the instruction again. On a 68000 the handler works out from the seven-word frame what the
instruction was doing. On a 68020 the frame is a different one, and the processor can itself run any
instruction again from its start. So a routine put in front of the bus and address error handlers
(FRAME20 in `EXCEPASM`) turns the 68020's frame, format $A or $B, into the frame a 68000 would have made,
with a format word under it: a fault on fetching an instruction is made to look like a jump to the address
that faulted, a fault on data like the instruction Lisa OS itself uses to probe the stack. The handler's
own rules then do what they always did, and the return runs the instruction again from its start.

**The status register.** A 68000 lets a program in user state read the status register (MOVE from SR); a
68010 and later make that a privileged instruction. Lisa OS's libraries and the parts of the kernel that
run in user state do it. The privilege violation handler now looks at the instruction that trapped, and if
it is a MOVE from SR in one of the three forms that were found in Lisa OS and its libraries (to a data
register, pushed on the stack, or to a place a fixed distance up the stack) it does the move for the
program and returns past it. It reads the instruction and writes the program's stack with MOVES, through
the program's own MMU context. Anything else goes on to the handler as before.

**One handler that is not rebuilt.** Calls into the shared libraries ("intrinsic units") go through an
A-line trap whose handler comes ready-made in a library file and counts three words. Each call would leave
the format word on the supervisor stack, and did, until the stack ran out; that was found by tracing where
the stack crept down. The kernel now puts a few instructions of its own in front of that handler, in the
segment beside it, which lift the status register and the return address over the format word and jump on
(`LOAD`, Setup_IUInfo).

**Two things about the tools.** The Workshop's assembler is older than the 68010 and has no MOVEC or MOVES,
so those are written as the words they assemble to. And Apple's boot loader is not rebuilt: it still
takes three-word frames. So the emulated machine gives a 68020 the 68000's frames until the moment the
kernel puts its own bus error handler in place, and the 68020's own from then on (`lisarun
--cpu-compat=loader`, `lisa.cpu=68020-loader` on the Pi).

That last point is why this patch is not a real accelerator's patch as it stands. A 68020 on a board in a
real Lisa would give the boot loader four-word frames from the first interrupt. The loader would have to
be rebuilt with the same kind of change, or the board would have to play the 68000 until the kernel
starts, as the emulator does. Neither exists. A kernel built with `cpu020` is for a 68020 or 68030 only
and does not start on a 68000.

The 68030 runs the same kernel as the 68020: it takes the same exception frames. What it adds is unused.
Its caches stay off, and its own MMU is not what the Lisa's memory goes through, which is the board's
MMU, outside the processor, on every one of them (docs/28, section 31).

## 5. How the memory changes work (`mem`, `mem128`)

No Lisa had more than 2 MB, and three things hold it there: the MMU's registers for where a segment
begins hold 12 bits of 512-byte pages; the boot ROM tests and counts no more; and Lisa OS reaches physical
memory through a window of sixteen 128 KB segments in the kernel's address space. More memory therefore
needs hardware that never was. Aurora68's emulated Lisa has it when asked for more than 2 MB (`lisarun
--ram N`, `lisa.ram=N`), as a "wide mode" of the MMU that is off until a kernel asks for it
(`emu68/src/lisa/lisa_mmu.h`). With it off the machine is a Lisa, and the boot ROM and Apple's boot loader
start in the first 2 MB as on any.

### 5.1 The hardware side

A latch among the Lisa's other latches switches the wide mode on. While it is on:

- a segment's origin keeps all 16 bits that are written, in place of 12, so a segment can begin anywhere
  in 32 MB. Origins written before the latch went on keep meaning what they meant, so everything the
  loader set up goes on working;
- addresses whose top byte is $01 are 128 more segments of the kernel's own address space, with their own
  registers. A 68000 ignores the top byte of an address, and Lisa programs rely on that, so every other
  top byte is ignored still;
- a "split", one page number the kernel writes, says where in the numbering of pages the added memory
  comes in. Lisa OS wants its free memory in one piece, between what the loader put at the bottom of
  memory and what it put at the top (the kernel's resident code, the supervisor stack, the screen). With
  the split at the first page of that top part, the added memory appears in the middle, as more of the
  free piece.

For more than 15 MB there are three more parts, which a kernel that does not ask for them never sees: the
size as a word, which the kernel reads and writes back to take; a table beside the MMU for the bits of
each origin above the sixteenth; and, once a size is taken, a window at $01000000 that is all of physical
memory by page number, without registers, since 128 segments can show only 16 MB.

### 5.2 `mem`: 3 to 15 MB, eight changes

The kernel, at the point in start-up where it is about to make its list of free memory:

1. reads the latch, which switches the wide mode on and tells the size. On a machine without the latch,
   a real Lisa among them, it stops with a system error;
2. writes the split: the page where the loader's top part begins;
3. corrects its own table of segments for everything in that top part, whose page numbers are now higher
   by the added memory, and writes those MMU registers again. The memory manager finds a moved segment's
   registers by its page number in that table, so the table has to say what the hardware now does;
4. moves the window on physical memory to $01000000, where there are 128 segments, enough for 16 MB.
   The routine that writes MMU registers is the boot loader's and is not rebuilt; for a segment number
   of 128 and up in the kernel's context it reads the table entry that belongs to context 1, so that
   entry is lent for the call and put back.

Then the free region is made longer by the added memory, and the memory manager's own code, which slides
segments and joins free regions, runs unchanged. Three small changes complete it: a buffer address inside
the window is taken as an offset into physical memory directly (the kernel looked it up in a table of 124
segments); the end stop of the chain of memory regions, which stood at 2 MB's page count, is moved; and on
a system error the wide mode is switched off before the jump to the boot ROM, which draws the error
through the first 2 MB as it knows them.

Fifteen megabytes is the end of this road because Lisa OS keeps page numbers as 16-bit signed integers:
32,767 pages. 15 MB is 30,720.

### 5.3 `mem128`: 16 to 128 MB, fifty changes

This stands in `mem`'s place, not beside it, and takes away the two limits that stopped `mem`:

- **page numbers of 32 bits.** The record that every segment and every free region has holds its first
  page and its length; both become 32 bits, the record grows by four bytes, and the assembler's offsets
  into it follow. So do the count of free pages and every variable a page number passes through in the
  memory manager: the code that slides segments, looks for a hole, takes memory from the top and adds up
  what could be swapped (`MM0` to `MM4`, `MMASM`, `DS3`);
- **origins above 16 bits.** Lisa OS's table of segments keeps 16 bits of a segment's first page, and the
  routine that writes the registers from it is the loader's. So wherever the kernel puts an origin in the
  table, it also writes the bits above the sixteenth to the machine's table, which adds them when the
  register is written; and where the kernel looks a segment up in its table by page number, it compares
  both parts (`MMPRIM`, `STARTUP`);
- **the window.** At start-up the kernel reads the size as a word and writes it back, which opens the
  machine's window on all of memory. No registers are involved, so the lent table entries of `mem` are
  gone;
- the end stop of the chain of regions stands past any page of 128 MB.

One fault of this work is worth recording. A free region keeps the links of the free chain where other
regions keep their flags. Through the old window a link's top byte was 0; through the new one it is 1 to
8, and 2 is the flag "to be released". One walk over the regions read that flag before looking at what
kind of region it had, and at 32 MB handed a free region to the pool (system error 11901). It now looks
first.

The build uses `mem128` from 16 MB up and keeps `mem`, which changes eight places where this changes
fifty, for 3 to 15.

### 5.4 What neither does

The boot ROM's memory test, Apple's boot loader, and Apple's own kernels on its disks see 2 MB whatever
the machine has. Only a kernel built with one of these patches takes more.

## 6. Combinations

Several patches change the same file (`PASCALDEFS` is in `release`, `mem` and `mem128`; `STARTUP` in
`osversion`, `mem`, `mem128` and `desktop`; `STARASM1` in `cpu020`, `mem` and `mem128`). The rules and the scripts
all count lines in the unchanged file, and the build puts every change for a file in place in one pass,
from the bottom up, after checking that no two overlap. By hand: `lisapatch.py ed OUT PATCH...` writes one
merged script for each file.

The combinations the build has made and started that day: `release` with `years`; with `cpu020`; with
`mem`; with `mem128` and `cpu020`; and `years-from` with `osversion`. `mem` and `mem128` are never taken
together. Later that night: `release`, `years-from`, `osversion` and `bigdisk`; those with `desktop`; and
all of them with `cpu020` and `mem128` as well. The first time `desktop` met `mem128` the build stopped
before it began, with both wanting to add variables after the same line of `STARTUP`; `desktop`'s now go
after the last of Apple's.

## 7. A real Lisa

Nothing here has run on a real Lisa: there was none. What follows is what was done so that it can, what
was tried on the nearest thing to hand, and what is known to stand in the way.

### 7.1 Aurora68's own tools

Three of the four tools the build puts on the disk (docs/28, sections 26, 28 and 33) asked the emulated
machine their questions with an instruction no 68000 has ($71A6). On a real Lisa that is an illegal
instruction and Lisa OS ends the program. The clock tool asks only Lisa OS and was fit already.

A program now has a way to ask first. The emulated CPU answers a probe on an instruction that every 68000
has and that changes nothing, EXG D0,D0: run with the four letters `A68?` in D0, Aurora68 leaves `A68!`
there, and a real 68000 leaves D0 alone (`emu68/src/lisa/lisa_board.h`; `A68There` in
`tools/lisa/a68info/a68call.asm`). Each tool asks once, at start, and without Aurora68:

- **Aurora68** (the information tool) shows what Lisa OS itself tells, the free memory and the kernel's
  version, says that Aurora68 is not there, and has no speed boxes and no Speed, Memory or ProFile menu;
- **Mandelbrot** draws with the 68000, times the picture by Lisa OS's own clock, and has no Speed menu;
- **Aurora68 Network** (and, since 16 December 2026, **Aurora68 Terminal**) says that this Lisa has no
  network card, and why.

To try that there is `lisarun --stock`: the emulated Lisa without the instruction and without the probe,
a 68000 with 2 MB. On it the information tool as it was before this change did not get past "Just a
moment, please..."; the three changed ones open and behave as above. On the usual machine the
information tool and the Mandelbrot were opened again and are as they were.

### 7.2 The operating system

Of the patches, section 2's table says which are fit. A build for a real Lisa is the default one:
`--cpu` and `--ram` left alone, any `--years`, any `--osversion`, with or without the system library of
docs/29, section 9. `mem` and `mem128` are for the emulated machine by their nature; `cpu020` needs a
processor board that does not exist and a loader that is not rebuilt (section 4).

The emulated machine is a Lisa 2/5 with the boot ROM of revision H, and that is the Lisa the image is
made for. A Lisa 2/10 has a built-in Widget drive where the 2/5 has its ProFile, and a Lisa 1 has Twiggy
drives. Neither was looked at.

### 7.3 The serial number

Apple's Office System ties each application it copies from its disk to the Lisa's serial number, which
the machine keeps in the video state ROM on its CPU board. The build installs the applications on the
emulated Lisa, so they are tied to the emulated Lisa's number, and on a real Lisa they would refuse to
open. Aurora68 does not and will not change that protection.

What it can do is be the owner's Lisa while it builds. `build-lisa-os.sh --vsrom FILE` takes a dump of
that Lisa's own video state ROM, and every step then runs as a Lisa with that number; what the Office
System ties, it ties to the real machine. (`lisarun` has taken `--vsrom` since the first day; the option
hands it to every run of a build.) The plumbing was tried with a stand-in file; no real ROM dump was to
hand, so no build has been made with one. Without the option the other way is the old one: build without
the applications (`--software off`) and install them on the real Lisa from their disks.

### 7.4 Getting the image there

The build's result is a ProFile image, and most Lisas that run today have a small board where the ProFile
was, playing an image from a memory card. Two of those boards are open designs and document their file:
Cameo/Aphid and ESProFile (with its forerunner ArduinoFile). Both want a file named `profile.image` that
is the drive's blocks one after another, 532 bytes each, the 20 tag bytes and then the 512 data bytes,
with no header: 5,175,296 bytes for a 5 MB drive, 10,350,592 for a 10 MB one. Aurora68's image holds the
same blocks in the same order inside a DiskCopy 4.2 file (a header, all the data, then all the tags).
`tools/lisa/lisaimage.py to-image` writes the one from the other and `from-image` goes back; a file taken
there and back is byte for byte the same, and the sizes are the ones those projects give. It was not
tried on either board.

Other ways, not written here because there was no way to check them: X/ProFile keeps drives in a layout
of its own on its card and takes no image files; BLU, which runs on the Lisa, sends and receives a drive
over the serial port in a format of its own, with a header block and the blocks in the driver's order,
not the drive's. LisaEm's ProFile images are DiskCopy 4.2 files like Aurora68's but in the driver's
order too, so the two emulators' images are not each other's.

For a real Lisa with Apple's driver stay with a 5 MB or 10 MB image (`--disk 5`, the default, or
`--disk 10`): those are the sizes the boards' documents name for Lisa OS. A bigger image (`--disk 16` to
`127`) carries the driver built with `bigdisk`, and is for a board that can play a drive of that many
blocks and say so in the drive's identity block (section 8.3). `lisaimage.py` converts any size and says
which kind it has in hand.

The parameter memory (`lisa-pm.bin`) has no way onto a real Lisa and needs none: the real machine keeps
its own.

## 8. The biggest ProFile, and the `bigdisk` patch

### 8.1 Where the limits are

Four layers set a limit, and the narrowest is Apple's driver.

- **The protocol** counts blocks in 24 bits: 8 GB.
- **Aurora68's model** takes an image of any number of blocks. The Pi's kernel holds the image in memory
  and stops at 140 MB (`PROFILE_MAX_BYTES` in `emu68/src/psmac/psmac_lisa.c`; it was 21 MB until the
  patch below).
- **Lisa OS's file system** keeps its sizes in 32 bits except one: the byte count of the map of free
  pages is a 16-bit integer, in the volume's first block and in the routine that makes a new volume. That
  is 32,767 bytes of map, **262,136 pages, 128 MB**. The map is kept whole in memory while the volume is
  mounted (25,599 bytes for 100 MB, where a 5 MB ProFile's is 1,215).
- **Apple's ProFile driver** asks the drive how many blocks it has and believes the answer only from
  9,729 to 30,000. A drive that says more is used as a 5 MB ProFile.

So with Apple's Lisa OS 3.0 as it is, the biggest ProFile is **30,000 blocks, 14.6 MB**. Seen in lisarun
with Apple's system unchanged: on an empty image of 30,000 blocks the Workshop made a volume of 29,992
blocks and started from it, and the Office System installed and reached its desktop with 26,703 pages
free; on 40,000 blocks the same installer made a 5 MB volume of 9,720. `build-lisa-os.sh --disk 15`,
`lisa-install.sh --size 15`, `lisarun --profile-size 15` and `mkprofile.py OUT 15` make that size. No
ProFile was ever that big, so it is for the emulated Lisa and for boards that play any size. A whole build
with `--disk 15` and the seven applications ended with 24,240 pages free (docs/28, section 39.1); on the
10 MB disk the same left 13,720.

### 8.2 The patch

Later the same day the owner asked for more: "larger profile drives so we can install every piece of
software ever. 100MB? Can we make a patch to the OS to support larger profile disks with this patch
supporting real Lisa and profile systems also?"

Reading the driver (`SOURCE/PROFILE` and its assembly half) for anything else that would stop it found
nothing. Block numbers are 32-bit in the driver, in the requests it is handed and in the boot loader's
reading routine, and three bytes on the cable. The driver's undoing of the ProFile's interleave changes
the low four bits of a block number and nothing else, from a table of sixteen, so a drive's size should
be a multiple of 16 blocks. The layer above the drivers has no 16-bit block count. So `bigdisk` is one
changed line: the upper bound of the size the driver believes goes from 30,000 to 262,136, the file
system's own limit. It asks nothing of the machine. A drive that reports 9,728 or fewer is a 5 MB ProFile
as before, a 10 MB ProFile is what it was, and nothing changes for a system that never meets a bigger
drive.

A changed driver has to be built, and the release has no list of what is linked into
`SYSTEM.CD_PROFILE`. The list was made after the four driver lists the release does have: the two common
driver units, the driver's own two, and the system's interface library, linked as those are
(`tools/lisa/scripts/os-link-profile.lsc`). The driver built that way from unchanged source has the
form of Apple's file (the same length on disk, the same blocks in it); its code is two bytes longer, the
difference lying inside one routine that the Workshop's compiler of the disks turns out slightly unlike
the one Apple shipped. Built with the patch it differs from the unpatched build in the constant and
nowhere else. Both of Lisa OS's loaders of drivers copy the code to wherever there is room, so nothing
depends on where it was linked for. `lisa-osbuild.sh --bigdisk` builds the driver, puts it on the
Workshop's disk in place of Apple's and starts the Workshop from it.

One more thing needs the driver: the Office System's installer runs from its first floppy, with the
driver on that floppy, and it is that system which makes the new volume. So `lisa-install.sh --driver
FILE` makes a copy of the owner's disk 1 with the built driver in the place of Apple's (the file is the
same length, so only its blocks and the image's checksum change; `lisaput.py --replace` on a floppy
image) and installs from the copy. The installer then copies that driver onto the ProFile itself. The
copy of the disk stays in the build's folder with the rest of the owner's files.

The sizes: `--disk`, `--size` and `--profile-size` take 16 to 127, whole megabytes of 2,048 blocks, on
top of 5, 10 and 15. `build-lisa-os.sh --disk 100` does all of the above; `--bigdisk` alone builds the
driver into a system on a smaller disk, for a Lisa that will be given a bigger drive later.

### 8.3 What was seen

All in lisarun, on the 68000 with 2 MB, 14 December 2026:

- The Workshop started from its 10 MB disk with the built driver in place of Apple's.
- On an empty image of 204,800 blocks the installer from the changed copy of disk 1 made a volume of
  **204,792 blocks**; the Office System installed, reached its desktop and left 201,157 pages free. The
  driver on the ProFile was the built one.
- To have Lisa OS use the far end of the disk, five files of 14 MB each were put on that volume from
  outside (`lisaput.py`), leaving the first free space above block 140,000, and then the Office System,
  running on the kernel built from source, copied the seven applications from their disks and opened each
  from the ProFile. Twelve of the files it wrote lie wholly above block 131,072, the applications'
  programs among them near block 164,000, and each application opened.
- The image went to a `profile.image` and back with `lisaimage.py`, byte for byte.

For a real Lisa: the patch is software only and depends on nothing but the number the drive gives, so a
system built with it should run on a Lisa as it does here, with a real 5 MB or 10 MB ProFile as before
and with a stand-in board that plays a bigger drive. The board has to give the size in the identity
block (block $FFFFFF: the block count is its bytes 18 to 20, high byte first) and that size should be a
multiple of 16. Whether a given board can do that is in its own notes; none was at hand. An image built
here goes over with `lisaimage.py` (section 7.4). To make a big volume on the Lisa itself, with the
installer and real floppies, the installer's first disk needs the built driver as above, written to a
floppy from the changed image. None of this was tried on a Lisa or on a board.

Not looked into: the Office System's tools for a damaged disk on a volume this size; a second big drive
on an expansion card; a Lisa 2/10, whose built-in disk has a driver of its own that this does not touch.

The other way to a big disk, emulating the Priam card's drive, whose driver ships with 3.0, was not
started: it would be Aurora68's alone.

## 9. A larger screen (`desktop`, `desktop-lib`, `desktop-filer`)

In the message that asked for the bigger disk the owner also wrote "Let's try the larger desktop". The
account of that night, with the machine's side and what was run, is docs/28, section 41. This is the
reference for the two patches, and section 9.8 for the two that followed the next day for the Desktop
Manager.

### 9.1 What a Lisa OS has to know

A Lisa's screen is 720 by 364 and Lisa OS 3 knows no other. docs/28, section 30, lists where the size is
held. For the Office System it came down to four places:

- the kernel's start-up, which maps the screen's memory from two numbers the boot loader hands it (where,
  and how long), in one MMU segment;
- the low-level drivers (`LIBHW`), whose cursor and mouse code has the numbers in its instructions, and
  which have the one routine that tells the rest of the system the screen's size;
- LisaGraf, which draws into a bitmap whose bounds and bytes a row it sets when it starts;
- the Window Manager and the Alert Manager, which take their ports from LisaGraf and still have the
  width or the height as a number here and there.

So one patch is for the kernel and the drivers, which are linked together as `SYSTEM.OS` and
`SYSTEM.LLD`, and the other for the first system library, `SYS1LIB`, where LisaGraf and the two managers
live. Neither holds a size. A system built with both shows whatever the machine offers when it starts,
and 720 by 364 when it offers nothing.

### 9.2 The machine's part

Four 16-bit words in the Lisa's I/O space, Aurora68's own (the hardware side of this patch, as the wide
mode is of `mem`):

| Address | Read | Written |
|---|---|---|
| `$FCE0E8` | the width offered, in pixels; 0 for none | nothing |
| `$FCE0EA` | the height offered | nothing |
| `$FCE0EC` | the shape of a pixel: 1 the Lisa's, half as tall again as wide; 0 square | the screen's place, in units of 32 KB from the start of memory |
| `$FCE0EE` | 1 while the larger screen is shown | 1 to show it, 0 to go back |

The screen is one bit a pixel, rows from the top, `width / 8` bytes a row, as a Lisa's. The machine
offers only what start-up will take: a width that is a multiple of 16 from 736 to 2,048, a height from
365 to 1,536, and 130,048 bytes at most (195,584 since 16 December 2026: see the end of 9.3). It goes back
to the Lisa's own screen at reset and when the boot ROM returns.

### 9.3 `desktop`: 25 changes in six files

`SOURCE/STARASM2`, one addition before line 235: a routine `A68DESK` that start-up can call. It runs
the probe of section 7.1 (an instruction every 68000 has, which changes nothing; Aurora68 answers it),
and only for the answer reads the first two words. Anywhere else it returns 0 and 0.

`SOURCE/STARTUP`, four additions, all in the routine that sets up free memory:

- after line 104, the declaration of `A68DESK`; after line 336, seven variables;
- before line 405, where the top of free memory is still the loader's figure: the call. For a size
  within the bounds above, and only when there is no second screen for LisaBug, the screen's bytes are
  counted, a place for them is found below the top of free memory on a 32 KB boundary, with 512 bytes
  below it, and free memory is made to end there. Both must fit: the screen, the 512 bytes before it
  and a 512-byte page after it in one 128 KB segment, and the place must leave the kernel its own
  memory. The 512 bytes of console data that lie before the loader's screen are copied to lie before
  the new one, the new screen is cleared, and the two numbers the loader gave are replaced by the new
  ones. Apple's lines below then map the new screen with no further change;
- before line 436, after those lines have mapped it: the two long words in low memory that say where
  the screen is (`$160` and `$110`) are set to it, the drivers' seven words (below) are filled in, the
  third machine word is written with the place and the fourth with 1.

The page after the screen is there because LisaGraf reads a few bytes past the end of a bitmap: docs/28,
section 41.3, has the fault that showed it.

A screen larger than one segment (16 December 2026, docs/28 section 84). The owner asked for "1920x1080";
1920x720 of the Lisa's tall pixels is 172,800 bytes, more than a segment holds with its 512 bytes either
side, and no second segment number is free in a program's context (the kernel rewrites segments 1 to 124
on every switch, and the shared libraries hold most of them). The same lines of `STARTUP` now place the
block (512 bytes, the screen, the page after it) so that it ends at `$FC0000`, the end of the screen's
segment 125: that segment maps the block's last 128 KB, and the machine shows the block's first part at
the top of segment 124, on the pages past that segment's own end, in every context (`lisaMmuSetBelow`).
`$160` and `$110` then hold the screen's address inside segment 124, and the condition allows a block of
up to a segment and a half, so 195,584 bytes of screen. A smaller screen is placed as before.

`LIBHW/DRIVERS`, two additions: after line 301, names for seven words at offset 2,040 of the drivers'
data area (the area is 2,560 bytes and the drivers use 2,026 of them), which is at `$CC0000`:

| Address | Word | On a Lisa |
|---|---|---|
| `$CC07F8` | pixels across | 720 |
| `$CC07FA` | rows | 364 |
| `$CC07FC` | bytes a row | 90 |
| `$CC07FE` | the last column | 719 |
| `$CC0800` | the last row | 363 |
| `$CC0802` | the last column a 32-pixel cursor can start at | 688 |
| `$CC0804` | pixels of the Lisa's shape (1) or square (0) | 1 |

and after line 500, in the drivers' initialisation, the seven instructions that put the right-hand
column there. Start-up overwrites them later if it takes a larger screen.

`LIBHW/MACHINE`, lines 97 and 98: the routine that returns the screen's size returns the first two
words.

`LIBHW/CURSOR`, eleven lines (123, 125, 131, 133, 239, 365, 368, 372, 390, 395, 410): the limits the
cursor's position is kept to, and the row length and edges its drawing and hiding count with, each a
word in place of a number.

`LIBHW/MOUSE`, six changes: the four limits of the mouse's position (291, 293, 299, 301), and the pace.
Apple's code scales a movement for the Lisa's pixels, slow ones by five eighths down the screen, fast
ones by one and a half across it. Line 257 now goes to an addition before line 263 that keeps that for
pixels of the Lisa's shape, and for square ones leaves a slow movement as it is and adds a half to a
fast one in both directions.

### 9.4 `desktop-lib`: 19 changes in five files

`LIBQD/GRAFASM`, line 64. LisaGraf's start-up fetches the screen's address from the drivers and then
sets the size from two numbers. Beside them, behind a conditional-assembly switch set for another
machine, is the call to the drivers' size routine, with a remark that the numbers were there until the
drivers could answer. The patch makes the switch true. Everything LisaGraf derives from the size (the
bytes in a row, the screen's rectangle, the port every program starts with) follows.

`LIBWM/MENUS`, lines 307, 310 and 809: the menu bar's rectangle and the line under it, and the right
edge a pulled-down menu is kept inside, from the screen's bounds.

`LIBWM/FOLDERS`, lines 753, 755, 1354, 1356, 1396 and 1474: the largest a window can be dragged or
grown to, the size of the folder that is the desktop itself, and the width a dialog box is centred in.
Lines 523 and 525 (15 December 2026): while a window is dragged by its tab the pointer's place is
held inside the screen less twenty pixels, and the two far limits were written as the numbers for
720 by 364, so that on a larger screen the outline stopped at row 344 and column 700 whatever the
pointer did. They are taken from the screen's bounds now (docs/28-lisa.md, section 45). Lines 673 and
675 are the same two limits once more, in the routine that drags the outline of a window with rounded
corners (the Clock), and were changed the same day.

`LIBAM/ALERTMGR`, line 931: the bar across the top that flashes with an alert.

`LIBHW/HWINTL`, lines 282, 290, 376 and 384 (16 December 2026), two lines each: the cursor's routines in
the library copy the pointer's picture and mask to 512 bytes below the screen, at an address written as
`$FA0000`. With a screen that starts inside segment 124 that address is the middle of the screen, so they
now ask the drivers where the screen is (the call `_ScreenAddr`) and use the 512 bytes below that, as
start-up placed them. On a Lisa the answer is `$FA0000` and nothing changes.

The library's interface does not change. `lisa-syslib.sh` links it, says that nine of its segments now
hold code that is not Apple's, has the Workshop's IUManager install it, and starts the Office System
from it; the Office System's own programs and the applications, which were linked against Apple's
library, ran on it that night.

### 9.5 Building and using them

`lisa-osbuild.sh --desktop` and `lisa-syslib.sh --desktop` take the patches;
`build-lisa-os.sh --desktop WxH[,tall]` does both and starts the result at that size. The library goes
into the Office System's `INTRINSIC.LIB` as in section 38 of docs/28. By hand, the kernel's scripts are
applied to the release's `OS` and `LIBS/LIBHW` files and the library's to `LIBS/LIBQD`, `LIBWM`,
`LIBAM` and `LIBHW/HWINTL`, as section 1 says.

To see a larger screen: `lisarun --desktop 1024x768` (square pixels) or `--desktop 1024x512,tall` (the
Lisa's), and on the Pi `lisa.screen=1024x768` or `lisa.screen=1024x512,tall` in cmdline.txt.
`1920x720,tall` fills a 1920 by 1080 monitor.

The Lisa's pixels are shown three rows for two. With `lisa.vfilter=off` the second row of each pair is shown twice, so a stroke of text is one row
tall in one place and two in the next; by default (since 18 December 2026) the row between is the average of the pair, which keeps a
stroke one and a half rows tall wherever it falls, at the price of a grey row where two rows differ. It acts wherever the pixels are tall, the
Lisa's own 720 by 364 included.

They go with every other patch. `STARTUP` is also changed by `osversion`, `mem` and `mem128`, at other
lines. With the memory patches the screen still comes from the Lisa's own first 2 MB, which is where
start-up's free memory is.

### 9.6 A real Lisa

Both are fit in the sense of section 2: on a real Lisa the probe finds no Aurora68, start-up takes none
of the new path, and the drivers' words say 720 by 364. The cost is the seven words and a few
instructions. Nothing here gives a real Lisa a larger screen; that would take video hardware that shows
one, and a way for it to say so that start-up could ask. The words in the drivers' data and the two
patches would serve such hardware as they are, with its own question in place of `A68DESK`.

### 9.7 What they do not do

- The Workshop's console writes its letters straight into the screen at ninety bytes a row
  (`CONSOLEASM` and the Workshop's own code). On a larger screen its text is torn. A Workshop is started
  without an offer.
- The Window Manager's screen print sends 364 bytes for each of 720 columns.
- With LisaBug's second screen start-up leaves everything alone.
- Applications keep whatever they hold of their own. What was seen that night: the Desktop Manager's
  windows, the Calculator and a LisaWrite document open and draw on a larger screen, and the Disk
  window and the LisaWrite window were grown to nearly all of it (docs/28, section 41.6). A new
  document's window opens at the size it would on a Lisa. The other applications were not opened.
  The Desktop Manager did hold the screen's size as its own, and it showed the next day, when windows
  were dragged and not only grown: section 9.8.

### 9.8 The Desktop Manager (`filer`, `desktop-filer`), 15 December 2026

On the first day with a larger screen the owner could not drag windows into its lower part, and windows
did not open where they had been left (docs/28, section 45). Half of that was four numbers of the
library (9.4). The other half was the Desktop Manager, the program that is the desktop: `APPS/APDM` in
the release, `shell.Office System` on the disk. It is no part of the kernel or of the library, and
until that day it was Apple's program from the disks. These two patches are for its source, and
`tools/lisa/lisa-filer.sh` builds it on the Workshop.

`filer`, one change, is what the program needs to be compiled at all. `APDM/DESK`, line 7346, is taken
out: it is the mark the release's text files end with, which in this file is followed by one more line
end and so is still there when the compiler comes back from the last file the unit includes. It
changes nothing in the program.

`desktop-filer`, four changes in two files.

`APDM/GLOBALS`, lines 83 and 84: the two constants for the screen's width and height go. Before line
219 two functions of the same names are declared with the unit's other routines, and before line 573
they are written, in the segment that is always in memory: they answer with the right and the bottom
of LisaGraf's screen rectangle. The six places that use the two names are not touched (in `APDM/DESK`,
`DESK2`, `DESK3` and `DESK4`: the cut of a window that has been moved, the limits of a dragged icon,
the test of the place a window is to open in, a dialog's outline); in Pascal a function without
parameters is called by its name alone.

`APDM/DESK2`, before line 2152, two lines of ours ahead of the program's own test of a window's
place: a window left below the screen's last row is brought up to row 40, and one left to the right of
the screen back to column 40, at the size it has. They are for a disk that comes from a larger screen
to a smaller one. The program's own test has nothing for a window below the screen, where none could
be dragged before.

`lisa-filer.sh --desktop` takes both patches, and `build-lisa-os.sh --desktop` runs it as a step after
the library and puts the result on the disk in place of `shell.Office System`. By hand, the scripts
are applied to the release's `APPS/APDM` files; the build also needs three units that are in no
library, which the script compiles first (the kernel's list of system calls, the privileged calls and
the Pascal library's privileged calls), and ten lines to the Linker that put the source's twenty-six
segments into the link map's sixteen. Without `desktop-filer` the build is a check of itself: each
segment must have the length the release's own link map gives it, and has.

The program built this way is the release's, and the release's is not quite the disks': seven of its
sixteen segments are the disks' byte for byte and nine are not (docs/28, section 45.3). A system built
with `--desktop` therefore runs a Desktop Manager a little older than the one on the Office System 3.0
disks. What the later one changed is not known. On the Lisa's own screen one session was run with both,
and its pictures are the same dot for dot.

Both are fit for a real Lisa in the sense of section 2: there the two functions answer 720 and 364 and
the two lines of `DESK2` never do anything.

### 9.9 Shut down Lisa in the Housekeeping menu (`shut-down`), 16 December 2026

The owner, with no power switch on the Pi to press: "create a patch for the operating system to allow the user to
shutdown the system from a menu (like the special menu on a mac)". Four changes to the Desktop Manager:

- `APDM/DESK`, after line 148: the numbers of two new items, 12 (a line) and 13 (Shut down Lisa), after Empty.
- before line 6,430, above the start-up routine `Initialize`: a routine `A68AddOff`. The menus are read from the
  program's phrase file, which is Apple's and not built here, and the Window Manager has no call that adds an item, so
  it appends the two items to the end of the Housekeeping menu's data in the form the menus keep them, disables the
  line and measures the menu again. Apple's code later replaces Repair, Erase and Empty in place with `SetItem`, which
  keeps what follows them.
- after line 6,515, where the menus have been read: the call.
- `APDM/DESK2`, after line 383, in the commands of the Housekeeping menu: item 13 calls the program's own `ShutDown`
  with the Apple key taken as not held, which is what the power switch's event does. It says the Lisa is putting
  things away, puts every document away, takes the disks off line, says the Lisa is turning off and turns it off; a
  document that will not be put away, or the Apple key with a period, stops it as before.

It asks nothing of the machine and does the same on a real Lisa. `lisa-filer.sh` takes it with every build but the
plain one that is compared with the release; `build-lisa-os.sh` builds the Desktop Manager with `--desktop` or
`--filer colour`.

### 9.10 LisaGraph in colour (`colour-graph`), 16 December 2026

The owner: "see about patching some of the existing office Apps to have colour. LisaGraph being the obvious
candidate". LisaGraph already sets each series' colour as the ink before it fills a bar, an area or a pie slice, and
on paper it sets it as the back colour too, so that the pattern's clear bits print in the colour (the fifth series
prints red on yellow, orange). On the screen it left the back colour white: Apple's LisaGraf draws any back colour but
white as black on a one-bit screen. Four changes to `APBG/TTL` and `APBG/BG1`:

- `APBG/TTL`, after line 139, among the unit's variables: `A68BgOn`, set while the screen's back colour is a series'
  colour (BG1 reads it).
- after line 251, at the start of the implementation: `A68BgLib`, set once LisaGraf has been seen to leave a colour's
  bits clear.
- before line 276, above `SetBackColor`: a function `A68BgTint` that answers whether the screen may have the back
  colour. Not for the Clipboard's picture, not for black or white; only on Aurora68 (the probe), with the colour plane
  offered (register 26 reads 256) and on (register 30 reads 1); and only if erasing a bitmap of 16 by 2 pixels of its
  own in red, off the screen, leaves the bits clear, as the library built with `--desktop` does (`colour-lib`) and
  Apple's does not. The two calls are a small assembly file of ours, `tools/lisa/lisagraph/a68bg.text`.
- line 278, in `SetBackColor`: the printer as before; otherwise the back colour when `A68BgTint` allows, and white
  again the next time LisaGraph asks for white or black.
- `APBG/BG1`, before line 707: a pie slice on a colour screen is filled solid first and then with its pattern, since
  the colour plane gives an arc's colour only to the pixels it changes.

The screen's bits are Apple's patterns in every case; on a real Lisa, without the plane, with colour off or with
Apple's library, LisaGraph does exactly what it did. It is built by `tools/lisa/lisa-graph.sh`, which also compiles
ten of LisaCalc's units for the interfaces of LCORBGLIB (the copy the Office System installs has none) and links them
as that library; built without the patch, LisaGraph is Apple's, byte for byte. `build-lisa-os.sh` puts it in place of
Apple's (`{T2}obj`) with `--desktop` and the cross compiler, when LisaGraph is on the disk.

### 9.11 LisaDraw in colour (`colour-draw`), 17 December 2026

Asked "LisaDraw is the next candidate: it keeps colours but sets black for the screen. Shall I patch it the same
way?", the owner said "Yes". LisaDraw keeps a line colour and a fill colour for every object (its Color menu). When it
prints, `SetPenToObj` sets them as the ink and the back colour, so a fill pattern prints in the line colour on the fill
colour; on the screen it sets black and white, and shows a fill colour, when asked to, as a grey pattern of the
colour's initial. Twelve changes to `APLD/HDR`, `APLD/DRW` and `APLD/TXT`, by the unchanged files' line numbers:

- `APLD/HDR`, after line 654, among the program's variables: `A68LdOn`, set while `ShowObj` draws an object in the
  printer's colours (DRW and TXT read it).
- `APLD/DRW`, after line 99: `A68LdLib`, the result of the library test, made once.
- after line 624 and before line 627, in `FillObj`: an oval, a rounded rectangle or an arc is filled first with its
  pattern turned over, so that every pixel of it changes in the fill that follows (the colour plane gives an arc's
  colour only to the pixels it changes).
- before line 746, above `ShowObj`: `A68LdTint`, the same tests as LisaGraph's (Aurora68's probe, register 26 reads
  256, register 30 reads 1, and a bitmap of 16 by 2 pixels erased in red keeps its bits clear), and `A68LdHid`, which
  writes register 28, as the Desktop Manager's colour icons do (docs/28-lisa.md, section 62). The two calls are a
  small assembly file of ours, `tools/lisa/lisadraw/a68ld.text`.
- after line 749, before lines 758 and 760, after lines 766 and 792, in `ShowObj`: never while the Clipboard's
  picture is made or a page printed; the object's own fill pattern in place of the colour's initial; for an object
  that is not black on white, the pointer hidden while it is drawn and the plane told so, then shown again.
- line 1148, in `SetPenToObj`: the printer's colours for the printer, as before, and for the screen while `ShowObj`
  allows.
- `APLD/TXT`, after line 989: a text object's fill is its own pattern, as on paper.

The outlines that follow the mouse (`DrwObj`, in XOR) stay black. The screen's bits are those of Apple's LisaDraw
with "Show Fill Patterns"; on a real Lisa, without the plane, with colour off or with Apple's library, LisaDraw does
exactly what it did. It is built by `tools/lisa/lisa-draw.sh` (nineteen units and Apple's assembly file, linked with
the Workshop's libraries); built without the patch, LisaDraw is Apple's, byte for byte, all sixteen segments.
`build-lisa-os.sh` puts it in place of Apple's (`{T4}obj`) with `--desktop` and the cross compiler, when LisaDraw is
on the disk.

### 9.12 Negative numbers in red (`colour-calc`), 17 December 2026

After LisaGraph and LisaDraw the owner said "LisaCalc next". LisaCalc has no colours of its own (nothing in
APPS/APLC names one), and it does not draw its cells: the table editor in the second system library, SYS2LIB, does,
for LisaCalc and for LisaGraph's and LisaList's tables. Its routine `shoCell` erases a cell, asks the program for
the cell's text, and hands the text to the field editor. The colour chosen is the one a spreadsheet's user knows: a
number below zero in red. Four changes to `LIBTE/SHOCELL` (an include file of `LIBTE/TM`), by the unchanged file's
line numbers:

- before line 5, above `shoCell`: the two calls, `ZA68TeTh` (Aurora68's probe) and `ZA68TeCa` (the information
  call), a small assembly file of ours, `tools/lisa/lisacalc/a68te.text`, linked into the same segment.
- before line 89, in `shoAsFld` (the part of `shoCell` that draws through the field editor): its own variables.
- before line 122: the cell's text is a negative number when it holds a digit, only digits and the characters a
  number is shown with (space, `$ % , . + - ( ) E e`), and a minus sign or an opening bracket before its first digit.
  Such a cell is drawn in red if the port is the screen's, Aurora68 answers the probe, register 26 reads 256 and
  register 30 reads 1: the pointer is hidden, the ink set to red, and register 28 written (docs/28-lisa.md, section
  62).
- after line 125, after the field is drawn: the ink black again and the pointer shown.

Everything else, and everything on a real Lisa, on an emulator without the plane, with colour off or with Apple's
library, is drawn exactly as before. Printing is untouched (the port is not the screen's).

The library is an intrinsic library, which shapes how it is put on a disk. Programs reach its routines through a
jump vector at the start of each segment, one entry for each routine, in the order of the routines' names: the two
calls are named from Z so that their entries come after TEwork1's last (VISRGOFV), and every entry the disk's
programs were linked against keeps its place (the build checks it). The segments also call each other's routines at
their addresses, so making TEwork1 longer changes the calls into it from TEcold and TESCROLL. And the release's
source of SYS2LIB is a little older than the library on the Office System's disks: built without the patch, six of
the eight segments are Apple's byte for byte, including TEwork1, where `shoCell` is, but TEcold and openclos differ
by a few instructions (in TEcold a check in the routine that writes a table to the Clipboard). So
`tools/lisa/lisa-sys2lib.sh` builds the library twice, without and with the patch, and `tools/lisa/lisalib.py
relink` makes the disk's library with only what the patch changes: TEwork1 and TESCROLL from the build with the
patch (both are Apple's without it), Apple's TEcold with its 23 calls into TEwork1 moved (accepted only because the
same move turns the plain build's TEcold into the patched build's exactly), and the other five segments Apple's.
The library directory, INTRINSIC.LIB, which tells the loader where each segment is in its file, is changed the way
the Workshop's IUManager changes it (`lisalib.py iuinstall`; for SYS1LIB it gives, byte for byte, the directory
IUManager wrote). `build-lisa-os.sh` puts both files on the disk with `--desktop`, the cross compiler and the colour
Desktop Manager.

## 10. The Pascal compiler

There is no source for it in the release. Read through by name and by content, the release holds the
operating system, the libraries, the applications and the Pascal run-time library, and none of the
Workshop's tools: no compiler, code generator, assembler, linker, editor or library manager. The build
uses them as programs from the owner's Workshop disks, run on the emulated Lisa, which is why a build
takes the time it does.

What the release does hold that bears on running them elsewhere: the program loader and the reader of
object files, the interface of the system calls (about 80), and the run-time library the tools are linked
with. The tools are ordinary Lisa OS programs: the compiler's first pass of eleven segments, its code
generator of five, the assembler of four and the linker of five, none of them using the two big system
libraries.

Three routes to a build without a booted Lisa, in order of work:

1. **lisarun as a quiet command with a saved start.** Days. The Workshop still runs on the emulated Lisa,
   but from a saved state and without the screen, so a compile is a command. Nothing new to trust.
2. **A runner for the Workshop's own tools.** A 68000 emulator with no Lisa around it that loads a Lisa
   object file and answers its system calls from the host: files, memory, the console. Three to five
   weeks for a first one that runs the assembler, by an estimate that was not tested; the unknown is an
   area the Workshop's shell shares with its tools, which is not documented in the release. It would
   build at the host's speed without ROMs or a ProFile. It still runs Apple's programs from the owner's
   disks, so nothing of it could be given out but the runner.
3. **A new compiler for Lisa Pascal** (and Clascal, for the applications) that makes Lisa object files.
   Months. The only route whose result could be shipped whole. Free Pascal's 68000 back end is not a
   starting point: the dialect, the object format and the calling conventions are all Lisa's own.

None was started. The first is the one to do if build time becomes the trouble; the second is worth a
few days' trial with a log of the system calls the tools really make, taken from lisarun, as its
specification.

## 11. What is not known

- Nothing was run on a real Lisa, on a ProFile stand-in board or on a Raspberry Pi for this note; the
  Pi's kernel was compiled with the change to the CPU, and started once in QEMU (below).
- `ed` and `patch -e` themselves were not run on the scripts.
- A build with a real video state ROM was not made.
- The 15 MB disk and the 100 MB disk were built and started in lisarun on the 68000 with 2 MB. The
  100 MB disk was later started with a kernel for the 68020 and 128 MB put on it (docs/28, section
  41.6); the whole build was not run that way. The Pi's kernel, compiled with room for the bigger
  image, started the 100 MB disk once in QEMU's Raspberry Pi 3 (the same section).
- A drive bigger than 30,000 blocks on a real Lisa, on any stand-in board: section 8.3.
- A whole build with `cpu020`, `mem` or `mem128` has not been run since the scripts took over; the
  source the build prepares for them was compared with the old way's and was the same, and the kernel
  step alone was run with `cpu020` and `mem128` (docs/28, section 41.6).
- A larger screen on a Pi. In QEMU's Raspberry Pi 3 the kernel showed the desktop at 1440 by 720 of
  the Lisa's shape once, untouched by mouse or keyboard (docs/28, section 41.6); no other size, and
  nothing on a monitor. The Workshop and printing the screen on a larger one: section 9.7.
- The Desktop Manager built from source (section 9.8) was run in lisarun on the 68000, at 720 by 364
  and at 1440 by 720 of the Lisa's shape: not in QEMU, not on a Pi, not on a system for the 68020 or
  with more memory. What the disks' later build of it has that the release's has not.
- Whether a Lisa 2/10 or a Lisa 1 takes any of this.
