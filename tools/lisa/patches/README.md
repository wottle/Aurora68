<!-- SPDX-License-Identifier: MPL-2.0 -->

# Aurora68's changes to the Lisa OS source, as patches

*Written 14 December 2026, the day the patches were first put out in this form. What each
patch does, and how the larger ones work, is in
[docs/30-lisa-patches.md](../../../docs/30-lisa-patches.md).*

This folder holds every change Aurora68 makes to Apple's Lisa OS 3.1 source release (the
one the Computer History Museum gives out under the Apple Academic License), in a form
anyone who has that release can apply: one **ed script** for each source file a patch
changes. Nothing here is Apple's. Every line in a script is a line Aurora68 wrote; the
lines a script removes are named by their numbers only.

Aurora68's own build (`tools/lisa/build-lisa-os.sh`) changes the source by running these
same scripts, so what is published is what is built.

## Why ed scripts, and not `diff -u` or xdelta

A patch in the usual form (`diff -u`) holds the lines it takes out and three lines either
side of every change. Those lines are Apple's, and the release's licence lets its holder
use and change the source but not pass any of it on. A binary delta (xdelta, bsdiff) of
the built system has the same fault from the other end: the new bytes in it are Apple's
code compiled.

The one long-standing diff format that holds only the new lines is `diff -e`, the ed
script: "replace lines 39 to 41 with these", "add these after line 520", "delete line 77".
`ed`, `patch -e` and `ex` (vi) all apply it.

If you want an ordinary patch for your own use, make it from your own copy of the release:

```bash
python3 tools/lisa/lisapatch.py diff TOP years cpu020 > my.diff
```

`TOP` is the folder that holds `LISA_OS`. That file then holds Apple's lines and is yours
to keep, not to pass on.

## What is here

```
patches/NAME/FILES             the script, the release's file it is for, the file's line
                               count and its SHA-256 (tab-separated)
patches/NAME/SOURCE-X.TEXT.ed  the script for the source file SOURCE/X.TEXT
```

```bash
python3 tools/lisa/lisapatch.py list
```

| Patch | Changes | What it is |
|---|---|---|
| `release` | 4 | Apple's shipping switches, so the kernel matches the Office System 3.0 disks |
| `years` | 5 | The kernel's clock and file dates work in the years 2021 to 2036 |
| `years-from` | 7 | The same with the sixteen years chosen at build time (in `years`' place) |
| `osversion` | 1 | The version the kernel reports, as a number and as text (Apple's: 13.3.1) |
| `clock` | 1 | The Office System's Clock: what it needs to be compiled on the Workshop |
| `clock-years` | 3 | The Clock's year field takes 21 to 36 (with `years`) |
| `clock-from` | 3 | The Clock's year field for the years chosen (with `years-from`) |
| `cpu020` | 19 | A kernel for a 68020 or 68030 (not for a 68000, and see the reference) |
| `mem` | 8 | 3 to 15 MB of memory, on Aurora68's emulated Lisa only |
| `mem128` | 50 | 16 to 128 MB, on Aurora68's emulated Lisa only (in `mem`'s place) |
| `bigdisk` | 1 | The ProFile driver takes a drive of up to 262,136 blocks (128 MB) at its word |
| `desktop` | 25 | The kernel and low-level drivers take a screen larger than 720 by 364 when the machine offers one |
| `desktop-lib` | 19 | The first system library (LisaGraf, the Window Manager) draws on the screen the drivers report |
| `filer` | 1 | The Office System's Desktop Manager: what it needs to be compiled on the Workshop |
| `desktop-filer` | 4 | The Desktop Manager takes the screen's size from LisaGraf: windows and icons go anywhere on a larger screen |
| `colour-icons` | 4 | The Desktop Manager draws a tool's icon in its colours where the colour plane is offered |
| `colour-lib` | 6 | LisaGraf tells the colour plane what it draws, and draws a coloured ink as black where the plane is offered; a picture's colour comments are shown on the screen |
| `shut-down` | 4 | Shut down Lisa in the Desktop Manager's Housekeeping menu: the Lisa puts everything away and turns off, as with its power switch |
| `colour-graph` | 4 | LisaGraph fills its bars, areas and pie slices in their colours on the screen, as it did on paper, where the colour plane is offered |
| `colour-draw` | 12 | LisaDraw shows its shapes, lines and text in the colours its Color menu gives them, as it did on paper, where the colour plane is offered |
| `colour-calc` | 4 | the table editor in SYS2LIB shows a negative number in red in LisaCalc's (and LisaGraph's and LisaList's) tables, where the colour plane is offered |

`release`, `years` (or `years-from`), `osversion`, `bigdisk` and the three Clock patches
change only software and ask nothing of the machine. (`bigdisk` changes the ProFile
driver, a file of its own beside the kernel: the reference says how it is linked and how a
disk comes to be initialised by it.) `cpu020`, `mem` and `mem128` are for hardware no
Lisa of 1983 to 1985 had: the reference says what each needs. `desktop` and `desktop-lib`
change nothing on a machine that offers no larger screen, and only Aurora68's emulated
Lisa offers one. `desktop-lib` is for the system library, which is built and installed
apart from the kernel (`tools/lisa/lisa-syslib.sh`); its scripts are for files under
`LIBS/LIBQD`, `LIBS/LIBWM`, `LIBS/LIBAM` and `LIBS/LIBHW/HWINTL` (16 December 2026), and
`desktop`'s for `OS` and `LIBS/LIBHW`.
`filer` and `desktop-filer` (15 December 2026) are for the Desktop Manager, the program
that is the Office System's desktop, which is built by itself (`tools/lisa/lisa-filer.sh`);
their scripts are for files under `APPS/APDM`. Like the other two for the larger screen,
`desktop-filer` changes nothing on a machine that offers none.
`shut-down` (16 December 2026) is for the Desktop Manager too, and asks nothing of the machine: a
Housekeeping menu item that does what the power switch does (docs/28-lisa.md, section 85).
`colour-graph` (16 December 2026) is for LisaGraph, an application built by itself
(`tools/lisa/lisa-graph.sh`, with `tools/lisa/lisagraph/a68bg.text`); its scripts are for files
under `APPS/APBG`. Where Aurora68 offers the colour plane and LisaGraf leaves a colour's bits
clear (`colour-lib`), the screen gets the back colour LisaGraph gave only the printer, so a
bar is filled in its colour; elsewhere nothing changes (docs/28-lisa.md, section 86).
`colour-draw` (17 December 2026) does the same for LisaDraw (`tools/lisa/lisa-draw.sh`, with
`tools/lisa/lisadraw/a68ld.text`); its scripts are for files under `APPS/APLD`. Where the
colour plane is offered, an object is drawn in its line and fill colours as LisaDraw drew it
only for the printer; elsewhere nothing changes (docs/28-lisa.md, section 87).
`colour-calc` (17 December 2026) is for the second system library, SYS2LIB, built by
`tools/lisa/lisa-sys2lib.sh` (with `tools/lisa/lisacalc/a68te.text`); its script is for
`LISA_OS/LIBS/LIBTE/LIBTE-SHOCELL.TEXT`, the routine of the table editor that draws a cell. Where
the colour plane is offered, a cell whose text is a negative number is drawn in red; elsewhere
nothing changes (docs/28-lisa.md, section 88).
`colour-icons` (later that day) is for the Desktop Manager too: an icon whose font carries
colour layers (`tools/lisa/lisaicon.py`) is drawn again, layer by layer, in each layer's
colour, through Aurora68's information call (register 26 for the colour, register 28 to
say the pointer is hidden: docs/28-lisa.md, section 62). On a machine that does not answer
the call, a real Lisa among them, and for every icon of Apple's, nothing changes.
Later on 16 December 2026 its layers also set the port's ink (ForeColor with Aurora68's code
for a colour of the palette), which the Window Manager's Picture of a window keeps.
`colour-lib` (16 December 2026) is for the system library: RgnBlt, StretchBits, DrawArc and
DrawLine tell the board before and after they draw (register 30), and ColorMap leaves the
mode as it is while the plane is offered (docs/28-lisa.md, section 69). Its scripts are for
files under `LIBS/LIBQD`, beside `desktop-lib`'s. On a machine that does not answer the
probe, a real Lisa among them, the routines run as Apple's.
On 17 December 2026 it gained a script for `LIBS/LIBQD/PICTURES`: `StdComment` sets the port's
ink or paper from a picture's comments 108 and 109 on the screen, so LisaDraw's drawings pasted
into LisaWrite keep their colours; and DrawArc draws a shape twice, its pattern turned over the
first time, when the board answers 2 (docs/28-lisa.md, section 89).

## Applying them

Every script addresses the **unchanged** file of the release, by line number. Check that
your file is the one the script was made from (`sha256sum` against `FILES`) before you
run one; a script run on a different file changes the wrong lines without complaint.

**With lisapatch.py** (it checks every change against a hash of the lines it replaces, and
stops if one does not match):

```bash
python3 tools/lisa/lisapatch.py apply TOP OUT release years cpu020
```

The changed files are written under `OUT` with the release's own folders and names.

**With ed, one patch on one file** (work on a copy):

```bash
(cat patches/release/SOURCE-PASCALDEFS.TEXT.ed; echo w; echo q) | ed -s source-PASCALDEFS.TEXT.unix.txt
```

**With patch:**

```bash
patch -e source-PASCALDEFS.TEXT.unix.txt patches/release/SOURCE-PASCALDEFS.TEXT.ed
```

**More than one patch on a file.** `release`, `mem` and `mem128` all change
`SOURCE/PASCALDEFS.TEXT`, for one. Since each script counts lines in the unchanged file,
two scripts cannot be run one after the other: the first moves the lines the second
counts. Have them merged first:

```bash
python3 tools/lisa/lisapatch.py ed OUT release mem128 cpu020 years
```

That writes one script for each file into `OUT`, and those are applied as above.

**The three with words to fill in.** `years-from`, `clock-from` and `osversion` have words
between `@` signs where a build puts its own numbers. lisapatch.py fills them:

```bash
python3 tools/lisa/lisapatch.py ed OUT years-from osversion --years 2037 --osversion 13.4.0
```

`--set WORD=VALUE` sets any one word by hand.

## How they are kept

The hand-written form is the rule files in `tools/lisa/edits/*.edits`: the same changes
with, before each, the number of lines replaced and a hash of them, and with the reason
for every change in comments. The scripts here are made from the rules by
`lisapatch.py export` and never edited by hand. `lisapatch.py check` fails when the two
differ, and the build runs it before anything else. With `--src TOP` the check also runs
every script on the release and compares the result, byte for byte, with what the build
makes.

What was tried, on 14 December 2026: all 37 scripts (48 by the end of the day, 51 the day after) through
lisapatch.py's own reader and through `ex` (vim), each giving the file the build gets. The machine they were made on
had no `ed`, so `ed` itself and `patch -e` were not run there; the scripts use only the
`a`, `c` and `d` commands with line numbers, which every ed has had since the first.

## Licence

The scripts, the rules and the tools are Aurora68's, under the MPL-2.0. Apple's source is
not here and may not be added: to use any of this you need your own copy of the release
and must keep to its licence, which among other things does not let you pass on the
source, changed or unchanged, or anything built from it.
