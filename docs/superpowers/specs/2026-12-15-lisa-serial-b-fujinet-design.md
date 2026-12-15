# Serial B and a software FujiNet for the Aurora68 Lisa (design)

Status: design approved by Mike, 2026-12-15 (approach 1, software only). For a fork of
farsonic/Aurora68 (branch `lisa`) and farsonic/riptide (branch `lisa-port`), with the aim of sending the work back
to both.

## Why

On the Pi 3 the Aurora68 Lisa is far faster and smoother than LisaEm, and the Office System apps work well. The
modern FujiNet tools do not: Lisa Store shows "Looking for the FujiNet...", and LisaFuji, LisaCheckers and the rest
find nothing on Serial B. On LisaEm (the `fuji-media` fork) and on the LisaFPGA with the LisaNet XIAO they work. The
Lisa Mini should be a self-contained Lisa: no extra board inside the case, no second computer on the network.

## What it is

The Lisa's Serial B (the Z8530's channel B, already modelled in `emu68/src/lisa/lisa_scc.c`) gets a FujiNet on the
other end, entirely in software on the Pi: the FujiBus responder from Mike's LisaEm fork, Riptide's TCP/IP for the
network, BearSSL for HTTPS, and the `M:` disk-mount device putting downloaded disk images straight into the emulated
Sony drive.

## Goals

- Unmodified Lisa programs that speak FujiBus on Serial B work on the Pi: Lisa Store (catalog browse over `N:`, with
  HTTPS to `https://lisa-feed.wottle.com`), LisaFuji (news, Wikipedia, ISS, weather, network clock), and Tim
  O'Connor's other FujiNet tools.
- `M:` (device 0x6D: MOUNT 0x4D, EJECT 0x45, STATUS 0x53, as LisaEm `fuji-media` implements it): Lisa Store downloads
  a disk image over HTTPS and the kernel inserts it into the emulated Sony drive, in seconds. Mounted images are kept
  in memory only (see "Persistence").
- The network clock (whatever LisaNet's FujiBus clock device answers) works from the network time Aurora68 already
  has.
- Works over the Pi 3's WiFi and its wired port (where it has one), through Aurora68's existing network board.
- Off unless asked: the Lisa without the FujiNet file on the card, or with `lisa.serialb=off`, behaves exactly as
  today.
- Upstreamable: each change goes where upstream would put it, in its style (its documents are written as dated
  records in `docs/28-lisa.md` style; its code follows the files around it), and keeps the existing licence split.

## Non-goals

- Serial A. (It can follow the same pattern later.)
- A physical serial port (the Pi's GPIO UART, USB serial adapters). Considered and set aside: Mike chose software.
- The AT-modem personality of LisaNet.
- An ESFloppy link (the software `M:` replaces it).
- Changing Lisa programs. Lisa Store, LisaFuji and the rest stay as they are.
- Running Riptide on the Lisa's 68000.

## Anti-goals

- Anything that slows the Lisa when no FujiNet program is talking. The FujiNet's turns must cost nothing measurable
  while Serial B is idle.
- Pulling GPL-2.0 code (Riptide, the FujiBus responder) into the MPL-2.0 kernel. Upstream deliberately keeps Riptide
  out of the kernel (`docs/28-lisa.md` section 33); this design must not undo that.
- Breaking the Aurora68 Network terminal (tool 71) or the remote control, which share the network board and the
  Lisa's IP address.
- Writing anything to an SD-card file the user did not ask for, beyond `LISASTORE/` images (master disks must stay
  safe, as upstream insists for `lisa.floppywrite`).

## Constraints and facts (as found on 2026-12-15)

- **The SCC** (`lisa_scc.h`): register-level Z8530, a three-byte receive FIFO, a `transmit` hook on `struct LisaScc`,
  `lisaSccReceive()` to feed a byte in (0 if the FIFO is full), no baud-rate timing ("a character sent is in the
  transmit buffer and out again at once"). On the Pi nothing sets the `transmit` hook today; `lisarun` does
  (`--serial-b pty|DEVICE`, paced by `--serial-baud`, 19200 by default, one byte at a time as Lisa time passes).
  Lisa programs run Serial B at 9600 for FujiNet.
- **The network card** (`emu68/src/lisa/lisacard.h`, copied in Riptide's `src/lisa/lisacard.h`; keep in step):
  Riptide runs as an ARM image `lisa-net.a68` (GPL-2.0, built in Riptide's tree), loaded by a Lisa program (the
  terminal, tool 71) through the native call and run **in turns at EL0 on the Lisa's core while the Lisa stands
  still**. The card's clock runs only by turns. Frames pass through a 7,264-byte exchange block; core 3 runs the
  network board (`alice_net`) and moves frames through two 16-frame rings (`psmac_lisa.c`, "the network card").
- **The kernel's own card (LisaTCP T1, upstream commits c44ab40, 503c4fc, 968ece4; docs/28 sections 52 to 56)**:
  `lisa_board.c` already keeps a copy of `lisa-net.a68` run by the kernel itself (`lisaCardIdle`, `LISA_CALL_LTCP`,
  `LISACARD_SERVICE`): a hidden 16 KB service block after the Lisa's RAM, a turn at least every 10 ms
  (`LISA_LTCP_EVERY_MS`) or at once when there is more to do. Tool 71 is now a LisaTCP client and no longer loads
  the card. A tool that loads the card itself (today Lagoon's, tool 72) takes it from the kernel, which stops its
  copy and does not resume it. The service block is nearly full (15,484 of 16,384 bytes; the version-3 extension
  holds the LisaTCP exchange).
- **SLIP on Serial B** (section 56): Aurora68 Network's `serial b BAUD` runs LisaTCP over SLIP through Lisa OS's own
  Serial B driver. That is the one existing user of Serial B.
- **The kernel's FAT writer** (`psmac_card.c`) creates only small files (one cluster) in the card's root, cannot
  make folders or grow a file across clusters, and write-back serves at most eight existing files.
- **The responder's `M:`** keeps the whole image in memory (up to `FUJI_MEDIA_MAX`, 1 MB) and checks its SHA-256
  and Disk Copy 4.2 format before inserting. Riptide's card heap is 1 MB (`card_rt.c`, `CARD_HEAP_BYTES`), shared
  with the TCP/IP stack and BearSSL.
- **The remote control** (`psmac_ip.c`) shares the Lisa's address on WiFi and asks DHCP for it when the card has not.
- **TLS**: Aurora68 already does HTTPS on the ARM with BearSSL and Mozilla's trust anchors in its Macintosh browser
  engine (`mac/browser/engine/http.c`, GPL-2.0-only, anchors from `tools/mkta.py`). The engine reaches the network
  through asks served by the 68k side; ours will reach it through Riptide inside the card instead.
- **The FujiBus responder**: `lisaem-fujimedia/src/lisa/io_board/fujibus.c/.h` (about 1,000 lines, Mike's), pure C,
  no emulator dependencies, unit-testable. HTTP is done by the host through callbacks (`http_start`, then
  `fujibus_http_done()`); `M:` likewise. Its behaviour follows Tim O'Connor's PCFuji.py (RS-232 FujiNet firmware
  1.6). It currently sits in a GPL-3 tree (LisaEm); see "Licence" below.
- **Time**: the Lisa's clock is set from a network time server by the kernel (`lisa.tz`, `lisa.ntp`).
- **Testing without a Pi**: `lisarun` runs the same board code on the Mac/Linux; `lisarun --card COMMAND` runs the
  card as a host process (Riptide's `riptide-lisacard`); QEMU's Raspberry Pi 3 model runs the real kernel
  (upstream's testbed, `docs/28-lisa.md`). Mike's real Pi 3 with the 1024x768 build is the final check.

## Approaches

1. **A FujiNet in the network card's program, on the kernel's own card (chosen).** Riptide's `lisa-net.a68` grows
   a FujiBus responder and BearSSL. It runs on the kernel's existing card (LisaTCP T1, with its turns every 10 ms),
   and the kernel moves Serial B's bytes through new fields of the service block. One TCP/IP stack, one IP address,
   shared with the Aurora68 Network terminal. Keeps the GPL code out of the kernel, so both halves can go upstream.
2. **Everything in the kernel.** Simplest wiring, but GPL Riptide and the responder inside the MPL kernel, against
   upstream's explicit decision: the fork could no longer send changes back. Rejected.
3. **A second, FujiNet-only ARM program beside `lisa-net.a68`.** Separation, but two TCP/IP stacks would fight over
   one network board and one IP address (and the remote control already shares it). Rejected in favour of 1.
4. (Set aside earlier) a physical UART to a LisaNet XIAO, and a TCP bridge to a FujiNet on another computer: Mike
   chose software-only and a self-contained Lisa Mini.

## The design

### Where it runs

On the kernel's own card (LisaTCP T1), which already runs `lisa-net.a68` by itself with a turn every 10 ms or at
once when there is more to do. No new turn mechanism. **Builder's check (decided 2026-12-15):** if the turns are not
frequent enough for 9600 baud with a three-byte receive FIFO, the kernel gives a turn at once whenever Serial B has
bytes waiting either way, through the existing "more to do" path.

When a tool loads the card itself (Lagoon, tool 72), the kernel's copy stops and the FujiNet with it, as LisaTCP
does today; an `N:` request or `M:` download in flight fails and the Lisa program sees the FujiNet stop answering.
Accepted for this version (decided 2026-12-15); moving Lagoon onto the kernel's card is separate work.

### Kernel (MPL-2.0, upstream Aurora68)

- **Serial B plumbing** (`psmac_lisa.c`, `lisa_board.c`): set `scc.transmit` for channel B; bytes go into a ring
  that the next card turn takes. Bytes from the card feed `lisaSccReceive(LISA_SCC_B, ...)` paced to 9600 baud,
  never overrunning the three-byte FIFO, as `lisarun --serial-b` already does.
- **Starting the card**: the kernel's card starts when Serial B is first written to, if it is not running already.
- **The service block**: new Serial B and `M:` fields need room the 16 KB block does not have: a block version 4 or
  a larger `LISACARD_SERVICE_BYTES`, the builder's choice, kept compatible with the version-3 readers.
- **`M:` host side** (decided 2026-12-15): the card streams the download to the host in chunks through the service
  block; the host collects it in its own memory (the Pi has plenty), and the card computes the SHA-256 as the bytes
  pass (BearSSL's), so the card's 1 MB heap holds no image. At the end the host checks the Disk Copy 4.2 format,
  and on a good hash and format inserts it into the Sony drive (refused if a disk is already in, as LisaNet does);
  a failed check discards the collected bytes and the Lisa sees the responder's usual failure. EJECT and STATUS as
  in `fujibus.c`. PERSISTENCE: in memory only (see "Persistence").
- **Settings** (`cmdline.txt`): `lisa.serialb=fujinet|off`, FujiNet by default when the card's file is there
  (decided 2026-12-15). Someone running SLIP on Serial B (section 56) sets `lisa.serialb=off`; the read-me and
  docs/28 say so. No automatic detection.
- **lisacard.h**: new fields for Serial B in and out, `M:` requests and answers, and a flag for host-driven turns.
  Copied to Riptide's tree in step.

### Card (GPL-2.0-only, upstream Riptide `lisa-port`)

- The FujiBus responder from LisaEm `fuji-media`, adapted to Riptide's card OS layer (`card_os.c`), with its HTTP
  callbacks served by an HTTP/1.1 client over Riptide's TCP with BearSSL for `https:` (the trust-anchor approach of
  `mac/browser`: anchors generated by `tools/mkta.py`; Lisa Store's pinned roots if LisaNet pins them).
- `M:` downloads streamed to the host in chunks through the block with an incremental SHA-256, not held whole in
  the card's memory (the responder's media path is reworked for this).
- LisaTCP's optional `SECURE` (`ncTLS`) stays unanswered (`neNoCap`) in this version; BearSSL is used only by the
  FujiNet's HTTP client. A later change may expose it.
- The network clock device answered from the card's time (or the host's, whichever the block offers).
- The existing terminal commands keep working.

### lisarun (host build, for testing)

- `lisarun --card riptide-lisacard` with the new Serial B fields, so the whole FujiNet path can be tested on the Mac
  with scripted Lisa runs, as Lisa Store and LisaFuji would drive it.

## Persistence (decided 2026-12-15: memory only)

Does a mounted image need to outlive power-off? No, not in this version. Keeping it on the card means a new folder and multi-cluster file
writer in the kernel's FAT code, the riskiest new code here. Decided: in memory only for this version (the usual
flow, mount and drag the app to the ProFile, already leaves the app on the ProFile, which persists); saving to the
card later.

## Licence

The FujiBus responder is Mike's own code in a GPL-3 tree. To go into Riptide (GPL-2.0-only) it must be offered by its
author under GPL-2.0 (or MIT). **Decided 2026-12-15: Mike contributes it under GPL-2.0** (MIT also acceptable to him
if upstream prefers). Upstream reads LisaEm as documentation only, so the responder must arrive as Mike's
contribution, not as code taken from LisaEm. Tim O'Connor's LisaFuji is MIT; PCFuji.py's behaviour is followed, not
its code. Carrying the same file over with a GPL-2.0 header, as its author's contribution, is fine.

## Tests and acceptance

- Unit tests for the responder in Riptide's tree (frames, escaping, checksums, ACK/NAK, `N:` open/read/status/close,
  `M:` mount/eject/status), runnable on the Mac.
- `lisarun` with the card process: a scripted Lisa Store browse of the live feed, and a mount of one catalog disk into
  the Sony drive; LisaFuji's tests 1 to 3.
- QEMU Pi 3: the kernel with the card on Serial B, a mount over the testbed network.
- Mike's Pi 3 (1024x768 build, 16 apps): Lisa Store browses and mounts over WiFi, LisaFuji shows news and the ISS;
  the Aurora68 Network terminal still works; no measurable slowdown with Serial B idle (startup time and a window
  drag, compared with today).

## Left to the builder

- Where host-driven turns run (which core, how often), measured.
- Exact new lisacard.h field layout and sizes.
- Whether Serial B pacing follows the programmed baud rate or a fixed 9600.
- How BearSSL is vendored into Riptide's tree (as `mac/browser` does in Aurora68's).
- Splitting the work into upstream-sized pull requests (kernel/lisarun, Riptide card, documents).
